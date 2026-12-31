#include <GWCA/stdafx.h>

#include <atomic>

#include <GWCA/Context/AgentContext.h>
#include <GWCA/Context/GadgetContext.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Camera.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/NPC.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/Module.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "TestSeams.h"

namespace {
    using ChangeSelection = void (__cdecl*)(uint32_t, uint32_t);
    using CallTarget = void (__cdecl*)(GW::CallTargetType, uint32_t);
    using MoveAgent = void (__cdecl*)(float*);
    using WorldAction = void (__cdecl*)(GW::WorldActionId, uint32_t, bool);

    GW::AgentArray* g_agent_array = nullptr;
    std::atomic_bool allow_hidden_npc_targeting{false};
    GW::Array<GW::AgentCharData*>* g_agent_char_data = nullptr;
    MoveAgent g_move_agent = nullptr;
    uint32_t g_current_target_id = 0;
    uint32_t g_evaluated_target_id = 0;

    void* g_change_selection_target = nullptr;
    ChangeSelection g_change_selection_original = nullptr;
    bool g_change_selection_hook_created = false;
    void* g_call_target_target = nullptr;
    CallTarget g_call_target_original = nullptr;
    bool g_call_target_hook_created = false;
    void* g_world_action_target = nullptr;
    WorldAction g_world_action_original = nullptr;
    bool g_world_action_hook_created = false;
    GW::HookEntry g_ui_message_entry;

    void __cdecl ChangeSelectionDetour(uint32_t target_id, uint32_t auto_target_id)
    {
        GW::Hook::EnterHook();
        GW::UI::UIPacket::kSendChangeTarget packet{target_id, auto_target_id};
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendChangeTarget, &packet);
        GW::Hook::LeaveHook();
    }

    void __cdecl CallTargetDetour(GW::CallTargetType type, uint32_t agent_id)
    {
        GW::Hook::EnterHook();
        GW::UI::UIPacket::kSendCallTarget packet{type, agent_id};
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendCallTarget, &packet);
        GW::Hook::LeaveHook();
    }

    void __cdecl WorldActionDetour(GW::WorldActionId action, uint32_t agent_id, bool suppress_call_target)
    {
        GW::Hook::EnterHook();
        GW::UI::UIPacket::kSendWorldAction packet{action, agent_id, suppress_call_target};
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendWorldAction, &packet);
        GW::Hook::LeaveHook();
    }

    void OnUIMessage(GW::HookStatus* status, GW::UI::UIMessage message, void* wparam, void*)
    {
        if (status && status->blocked) return;

        switch (message) {
        case GW::UI::UIMessage::kChangeTarget:
            if (const auto* packet = static_cast<GW::UI::UIPacket::kChangeTarget*>(wparam)) {
                g_current_target_id = packet->manual_target_id;
                g_evaluated_target_id = packet->evaluated_target_id;
            }
            break;
        case GW::UI::UIMessage::kSendChangeTarget:
            if (g_change_selection_original) {
                auto* packet = static_cast<GW::UI::UIPacket::kSendChangeTarget*>(wparam);
                if (!packet) break;
                // The client accepts filtered targets but asserts on stale agent IDs.
                const auto can_target = [allow = allow_hidden_npc_targeting.load()](uint32_t id) {
                    const auto* agent = GW::Agents::GetAgentByID(id);
                    if (!agent) return false;
                    const auto* living = agent->GetAsAgentLiving();
                    return (allow && living && living->IsNPC()) || GW::Agents::GetAgentMatchesFlags(agent);
                };
                if (!can_target(packet->target_id)) packet->target_id = 0;
                if (!can_target(packet->auto_target_id)) packet->auto_target_id = 0;
                g_change_selection_original(packet->target_id, packet->auto_target_id);
            }
            break;
        case GW::UI::UIMessage::kSendCallTarget:
            if (g_call_target_original) {
                const auto* packet = static_cast<GW::UI::UIPacket::kSendCallTarget*>(wparam);
                if (packet) g_call_target_original(packet->call_type, packet->agent_id);
            }
            break;
        case GW::UI::UIMessage::kSendWorldAction:
            if (g_world_action_original) {
                const auto* packet = static_cast<GW::UI::UIPacket::kSendWorldAction*>(wparam);
                if (packet)
                    g_world_action_original(packet->action_id, packet->agent_id, packet->suppress_call_target);
            }
            break;
        default:
            break;
        }
    }

    GW::UI::Frame* FindDialogFrame(uint32_t dialog_id)
    {
        auto* root = GW::UI::GetFrameByLabel(L"NPCInteract");
        if (!root) return nullptr;

        std::vector<GW::UI::Frame*> candidates;
        const auto append_children = [&candidates](GW::UI::Frame* parent, bool accept_type_two) {
            if (!parent) return;
            for (auto& relation : parent->relation.children) {
                auto* frame = relation.GetFrame();
                if (frame && (frame->type == 1 || (accept_type_two && frame->type == 2)))
                    candidates.push_back(frame);
            }
        };

        append_children(GW::UI::GetChildFrame(root, 2, 0, 0), true);
        append_children(root, false);
        const auto found = std::find_if(candidates.begin(), candidates.end(), [dialog_id](const auto* frame) {
            return frame->field105_0x1c4 == dialog_id;
        });
        return found == candidates.end() ? nullptr : *found;
    }

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    bool InitializeAgentImpl()
    {
        const auto selection_reference = GW::Scanner::FindUseOfString(
            "!(manualAgentId && !ManagerFindAgent(manualAgentId))");
        const auto selection_target = GW::Scanner::ToFunctionStart(selection_reference);
        if (GW::Scanner::IsValidPtr(selection_target, GW::ScannerSection::Section_TEXT))
            g_change_selection_target = reinterpret_cast<void*>(selection_target);

        const auto agent_array_operand = GW::Scanner::Find(
            "\x8b\x0c\x90\x85\xc9\x74\x19", "xxxxxxx", -4);
        if (agent_array_operand) {
            const auto agent_array_address = *reinterpret_cast<const uintptr_t*>(agent_array_operand);
            if (GW::Scanner::IsValidPtr(agent_array_address, GW::ScannerSection::Section_DATA))
                g_agent_array = reinterpret_cast<GW::AgentArray*>(agent_array_address);
        }

        const auto call_target_anchor = GW::Scanner::Find("\x81\xf9\x26\x0b\0\0", "xxxxxx");
        if (call_target_anchor) {
            const auto call_target_call = GW::Scanner::FindInRange(
                "\x6a\x08\xe8", "xxx", 2,
                static_cast<DWORD>(call_target_anchor), static_cast<DWORD>(call_target_anchor + 0xff));
            const auto call_target = GW::Scanner::FunctionFromNearCall(call_target_call);
            if (GW::Scanner::IsValidPtr(call_target, GW::ScannerSection::Section_TEXT))
                g_call_target_target = reinterpret_cast<void*>(call_target);
        }

        const auto move_call = GW::Scanner::Find(
            "\x83\xc4\x0c\x85\xff\x74\x0b\x56\x6a\x03", "xxxxxxxxxx", -5);
        g_move_agent = TextFunction<MoveAgent>(GW::Scanner::FunctionFromNearCall(move_call));

        const auto world_action_reference = GW::Scanner::FindAssertion(
            "GmCoreAction.cpp", "action < WORLD_ACTIONS", 0, 0);
        const auto world_action = GW::Scanner::ToFunctionStart(world_action_reference);
        if (GW::Scanner::IsValidPtr(world_action, GW::ScannerSection::Section_TEXT))
            g_world_action_target = reinterpret_cast<void*>(world_action);

        const auto char_data_reference = GW::Scanner::Find(
            "\x8d\x34\x80\xd9\x44\xb2\x14", "xxxxxxx");
        const auto char_data_function = GW::Scanner::ToFunctionStart(char_data_reference);
        if (char_data_function) {
            const auto table_operand = GW::Scanner::FindInRange(
                "\x0f\x83\xc5\0\0\0\xa1", "xxxxxxx", 7,
                static_cast<DWORD>(char_data_function), static_cast<DWORD>(char_data_function + 0xff));
            if (table_operand) {
                const auto table_address = *reinterpret_cast<const uintptr_t*>(table_operand);
                if (GW::Scanner::IsValidPtr(table_address, GW::ScannerSection::Section_DATA))
                    g_agent_char_data = reinterpret_cast<GW::Array<GW::AgentCharData*>*>(table_address);
            }
        }

        if (g_change_selection_target) {
            g_change_selection_hook_created = GW::Hook::CreateHook(
                &g_change_selection_target, reinterpret_cast<void*>(&ChangeSelectionDetour),
                reinterpret_cast<void**>(&g_change_selection_original)) == 0;
        }
        if (g_call_target_target) {
            g_call_target_hook_created = GW::Hook::CreateHook(
                &g_call_target_target, reinterpret_cast<void*>(&CallTargetDetour),
                reinterpret_cast<void**>(&g_call_target_original)) == 0;
        }
        if (g_world_action_target) {
            g_world_action_hook_created = GW::Hook::CreateHook(
                &g_world_action_target, reinterpret_cast<void*>(&WorldActionDetour),
                reinterpret_cast<void**>(&g_world_action_original)) == 0;
        }
        return g_agent_array && g_agent_char_data && g_move_agent
            && g_change_selection_hook_created && g_call_target_hook_created
            && g_world_action_hook_created;
    }

    void EnableAgentHooksImpl()
    {
        if (g_change_selection_hook_created) GW::Hook::EnableHooks(g_change_selection_target);
        if (g_call_target_hook_created) GW::Hook::EnableHooks(g_call_target_target);
        if (g_world_action_hook_created) GW::Hook::EnableHooks(g_world_action_target);
        GW::UI::RegisterUIMessageCallback(
            &g_ui_message_entry, GW::UI::UIMessage::kChangeTarget, &OnUIMessage, 1);
        GW::UI::RegisterUIMessageCallback(
            &g_ui_message_entry, GW::UI::UIMessage::kSendChangeTarget, &OnUIMessage, 1);
        GW::UI::RegisterUIMessageCallback(
            &g_ui_message_entry, GW::UI::UIMessage::kSendCallTarget, &OnUIMessage, 1);
        GW::UI::RegisterUIMessageCallback(
            &g_ui_message_entry, GW::UI::UIMessage::kSendWorldAction, &OnUIMessage, 1);
    }

    void DisableAgentHooksImpl()
    {
        GW::UI::RemoveUIMessageCallback(&g_ui_message_entry);
        if (g_change_selection_hook_created) GW::Hook::DisableHooks(g_change_selection_target);
        if (g_call_target_hook_created) GW::Hook::DisableHooks(g_call_target_target);
        if (g_world_action_hook_created) GW::Hook::DisableHooks(g_world_action_target);
    }

    void ExitAgentImpl()
    {
        DisableAgentHooksImpl();
        if (g_change_selection_hook_created) GW::Hook::RemoveHook(g_change_selection_target);
        if (g_call_target_hook_created) GW::Hook::RemoveHook(g_call_target_target);
        if (g_world_action_hook_created) GW::Hook::RemoveHook(g_world_action_target);
        g_change_selection_hook_created = false;
        g_call_target_hook_created = false;
        g_world_action_hook_created = false;
        g_change_selection_target = nullptr;
        g_call_target_target = nullptr;
        g_world_action_target = nullptr;
        g_change_selection_original = nullptr;
        g_call_target_original = nullptr;
        g_world_action_original = nullptr;
        g_agent_array = nullptr;
        g_agent_char_data = nullptr;
        g_move_agent = nullptr;
        g_current_target_id = 0;
        g_evaluated_target_id = 0;
    }

}

namespace GW::Internal {
    bool InitializeAgent() { return InitializeAgentImpl(); }
    void ExitAgent() { ExitAgentImpl(); }
    void EnableAgentHooks() { EnableAgentHooksImpl(); }
    void DisableAgentHooks() { DisableAgentHooksImpl(); }
}

namespace GW::Internal::Test {
    void DispatchTarget(Agent** agents, uint32_t count, HookStatus* status, uint32_t manual, uint32_t automatic,
                        ChangeSelection select)
    {
        AgentArray array;
        array.m_buffer = agents;
        array.m_capacity = array.m_size = count;
        const auto previous_agents = g_agent_array;
        const auto previous_select = g_change_selection_original;
        g_agent_array = &array;
        g_change_selection_original = select;
        UI::UIPacket::kSendChangeTarget packet{manual, automatic};
        OnUIMessage(status, UI::UIMessage::kSendChangeTarget, &packet, nullptr);
        g_change_selection_original = previous_select;
        g_agent_array = previous_agents;
    }
}

namespace GW {
    uint32_t NPCEquipment::GetType()
    {
        return vtable->GetType(this);
    }

    bool NPCEquipment::RedrawEquipmentSlot(uint32_t slot)
    {
        if (slot >= std::size(items) || !items[slot].model_file_id) return false;
        vtable->EquipItem(this, 0, slot);
        return true;
    }

    bool NPCEquipment::UndrawEquipmentSlot(uint32_t slot)
    {
        if (slot >= std::size(items) || !items[slot].model_file_id) return false;
        vtable->RemoveItem(this, 0, slot);
        return true;
    }
}

namespace GW::Agents {
    bool RefreshAgentNameTag(const Agent* agent)
    {
        if (!agent || !agent->vtable || !agent->vtable[1]) return false;
        const auto flags = agent->name_properties;
        const auto transient = (flags & 0x1db8) == 0x1020;
        if ((flags & NameTagFlags_Suppressed) || (!(flags & 0x598) && !transient)) return false;
        const auto highlighted = (flags & NameTagFlags_Highlighted) != 0;
        const auto evaluated = (flags & NameTagFlags_EvaluatedTarget) != 0;
        const auto alternate = transient && !evaluated;

        struct Label {
            wchar_t* text;
            uint32_t style;
            uint32_t color;
            uint32_t transient_color;
            uint32_t attributes;
        };
        using GetLabels = void (__thiscall*)(const Agent*, Label*, Label*);
        Label primary{}, extra{};
        reinterpret_cast<GetLabels>(agent->vtable[1])(agent, &primary, highlighted ? &extra : nullptr);
        if (!primary.text) return false;

        UI::AgentNameTagInfo tag{};
        tag.agent_id = agent->agent_id;
        tag.h0004 = tag.h0008 = primary.style || !alternate;
        tag.name_enc = primary.text;
        tag.highlight = highlighted ? 2 : evaluated;
        tag.underline = highlighted;
        tag.text_color = alternate ? primary.transient_color : primary.color;
        tag.label_attributes = primary.attributes;
        tag.extra_info_enc = extra.text;
        tag.extra_info_color = extra.color;
        tag.extra_info_attributes = extra.attributes;
        return UI::SendUIMessage(UI::UIMessage::kSetAgentNameTagAttribs, &tag);
    }

    bool SendDialog(uint32_t dialog_id)
    {
        return UI::ButtonClick(FindDialogFrame(dialog_id));
    }

    uint32_t GetObservingId()
    {
        const auto* camera = CameraMgr::GetCamera();
        return camera ? camera->look_at_agent_id : 0;
    }

    uint32_t GetControlledCharacterId()
    {
        const auto* world = GetWorldContext();
        return world && world->playerControlledChar ? world->playerControlledChar->agent_id : 0;
    }

    uint32_t GetTargetId()
    {
        return g_current_target_id;
    }

    uint32_t GetEvaluatedTargetId()
    {
        return g_evaluated_target_id;
    }

    AgentArray* GetAgentArray()
    {
        return g_agent_array && g_agent_array->valid() ? g_agent_array : nullptr;
    }

    Agent* GetAgentByID(uint32_t agent_id)
    {
        if (!agent_id) return nullptr;
        const auto* agents = GetAgentArray();
        const auto slot = agents ? agents->get(agent_id) : nullptr;
        return slot ? *slot : nullptr;
    }

    Agent* GetPlayerByID(uint32_t player_id)
    {
        return GetAgentByID(GetAgentIdByLoginNumber(player_id));
    }

    AgentLiving* GetControlledCharacter()
    {
        auto* agent = GetAgentByID(GetControlledCharacterId());
        return agent ? agent->GetAsAgentLiving() : nullptr;
    }

    void SetAllowHiddenNpcTargeting(bool allow)
    {
        allow_hidden_npc_targeting = allow;
    }

    bool GetAgentMatchesFlags(const Agent* agent, AgentTargetFlags flags)
    {
        if (!agent || !agent->vtable) return false;
        using MatchesFlags = bool (__fastcall*)(const Agent*, uint32_t, AgentTargetFlags, const Agent**);
        const auto matches = reinterpret_cast<MatchesFlags>(agent->vtable[7]);
        if (!matches) return false;
        const Agent* matched_agent = nullptr;
        return matches(agent, 0, flags, &matched_agent);
    }

    bool IsObserving()
    {
        return !Map::GetIsObserving() && GetControlledCharacterId() != GetObservingId();
    }

    AgentLiving* GetTargetAsAgentLiving()
    {
        auto* target = GetAgentByID(GetTargetId());
        return target ? target->GetAsAgentLiving() : nullptr;
    }

    uint32_t GetAmountOfPlayersInInstance()
    {
        const auto* players = GetPlayerArray();
        return players && players->size() ? players->size() - 1 : 0;
    }

    MapAgentArray* GetMapAgentArray()
    {
        auto* world = GetWorldContext();
        return world ? &world->map_agents : nullptr;
    }

    uint32_t CountAllegianceInRange(Constants::Allegiance allegiance, float square_range)
    {
        const auto* controlled = GetControlledCharacter();
        const auto* agents = GetAgentArray();
        if (!controlled || !agents) return 0;

        uint32_t count = 0;
        for (const auto* agent : *agents) {
            const auto* living = agent ? agent->GetAsAgentLiving() : nullptr;
            if (!living || living->allegiance != allegiance) continue;
            const float dx = controlled->x - living->x;
            const float dy = controlled->y - living->y;
            if (dx * dx + dy * dy <= square_range) ++count;
        }
        return count;
    }

    AgentCharData* GetAgentCharData(uint32_t agent_id)
    {
        if (!g_agent_char_data || !g_agent_char_data->valid()) return nullptr;
        const auto slot = g_agent_char_data->get(agent_id);
        return slot ? *slot : nullptr;
    }

    MapAgent* GetMapAgentByID(uint32_t agent_id)
    {
        if (!agent_id) return nullptr;
        auto* agents = GetMapAgentArray();
        return agents && agents->valid() ? agents->get(agent_id) : nullptr;
    }

    Constants::ProfessionByte GetAgentPrimary(uint32_t agent_id)
    {
        if (const auto* agent = GetAgentByID(agent_id)) {
            if (const auto* living = agent->GetAsAgentLiving()) return living->primary;
        }
        const auto* data = GetAgentCharData(agent_id);
        return data ? data->primary : Constants::ProfessionByte::None;
    }

    Constants::ProfessionByte GetAgentSecondary(uint32_t agent_id)
    {
        if (const auto* agent = GetAgentByID(agent_id)) {
            if (const auto* living = agent->GetAsAgentLiving()) return living->secondary;
        }
        const auto* data = GetAgentCharData(agent_id);
        return data ? data->secondary : Constants::ProfessionByte::None;
    }

    PlayerArray* GetPlayerArray()
    {
        auto* world = GetWorldContext();
        return world && world->players.valid() ? &world->players : nullptr;
    }

    NPCArray* GetNPCArray()
    {
        auto* world = GetWorldContext();
        return world && world->npcs.valid() ? &world->npcs : nullptr;
    }

    NPC* GetNPCByID(uint32_t npc_id)
    {
        auto* npcs = GetNPCArray();
        return npcs ? npcs->get(npc_id) : nullptr;
    }

    bool ChangeTarget(const Agent* agent)
    {
        return agent && ChangeTarget(agent->agent_id);
    }

    bool ChangeTarget(AgentID agent_id)
    {
        UI::UIPacket::kSendChangeTarget packet{agent_id, 0};
        return UI::SendUIMessage(UI::UIMessage::kSendChangeTarget, &packet);
    }

    bool Move(float x, float y, uint32_t zplane)
    {
        return Move(GamePos{x, y, zplane});
    }

    bool Move(GamePos position)
    {
        if (!g_move_agent) return false;
        const auto* controlled = GetControlledCharacter();
        if (!controlled || !controlled->model_state) return false;
        float coordinates[4] = {
            position.x,
            position.y,
            static_cast<float>(position.zplane),
            0.f,
        };
        g_move_agent(coordinates);
        return true;
    }

    bool InteractAgent(const Agent* agent, bool call_target)
    {
        if (!agent) return false;
        WorldActionId action;
        if (agent->GetIsItemType()) {
            action = WorldActionId::InteractItem;
        } else if (agent->GetIsGadgetType()) {
            action = WorldActionId::InteractGadget;
        } else if (const auto* living = agent->GetAsAgentLiving()) {
            if (living->allegiance == Constants::Allegiance::Enemy)
                action = WorldActionId::InteractEnemy;
            else if (living->allegiance == Constants::Allegiance::Npc_Minipet)
                action = WorldActionId::InteractNPC;
            else
                action = WorldActionId::InteractPlayerOrOther;
        } else {
            return false;
        }

        UI::UIPacket::kSendWorldAction packet{action, agent->agent_id, !call_target};
        return UI::SendUIMessage(UI::UIMessage::kSendWorldAction, &packet);
    }

    wchar_t* GetPlayerNameByLoginNumber(uint32_t login_number)
    {
        if (!login_number) {
            const auto* controlled = GetControlledCharacter();
            login_number = controlled ? controlled->login_number : 0;
        }
        const auto* players = GetPlayerArray();
        const auto* player = players ? players->get(login_number) : nullptr;
        return player ? player->name : nullptr;
    }

    uint32_t GetAgentIdByLoginNumber(uint32_t login_number)
    {
        if (!login_number) {
            const auto* controlled = GetControlledCharacter();
            login_number = controlled ? controlled->login_number : 0;
        }
        const auto* players = GetPlayerArray();
        const auto* player = players ? players->get(login_number) : nullptr;
        return player ? player->agent_id : 0;
    }

    AgentID GetHeroAgentID(uint32_t hero_index)
    {
        if (!hero_index) return GetControlledCharacterId();
        const auto* party = PartyMgr::GetPartyInfo();
        if (!party || !party->heroes.valid()) return 0;
        const auto* hero = party->heroes.get(hero_index - 1);
        return hero ? hero->agent_id : 0;
    }

    wchar_t* GetAgentEncName(uint32_t agent_id)
    {
        if (const auto* agent = GetAgentByID(agent_id)) return GetAgentEncName(agent);
        const auto* world = GetWorldContext();
        if (!world || !world->agent_infos.valid()) return nullptr;
        const auto* info = world->agent_infos.get(agent_id);
        return info ? info->name_enc : nullptr;
    }

    wchar_t* GetAgentEncName(const Agent* agent)
    {
        if (!agent) return nullptr;
        if (const auto* living = agent->GetAsAgentLiving()) {
            if (living->login_number) {
                const auto* players = GetPlayerArray();
                const auto* player = players ? players->get(living->login_number) : nullptr;
                if (player) return player->name_enc;
            }

            const auto* world = GetWorldContext();
            if (!world) return nullptr;
            if (world->agent_infos.valid()) {
                const auto* info = world->agent_infos.get(agent->agent_id);
                if (info && info->name_enc) return info->name_enc;
            }
            if (world->npcs.valid()) {
                const auto* npc = world->npcs.get(living->player_number);
                if (npc) return npc->name_enc;
            }
            return nullptr;
        }

        if (const auto* gadget = agent->GetAsAgentGadget()) {
            const auto* agent_context = GetAgentContext();
            const auto* game_context = GetGameContext();
            if (!agent_context || !game_context || !game_context->gadget
                || !agent_context->agent_summary_info.valid()) return nullptr;
            const auto* summary = agent_context->agent_summary_info.get(agent->agent_id);
            const auto* extra = summary ? summary->extra_info_sub : nullptr;
            if (!extra) return nullptr;
            if (extra->gadget_name_enc) return extra->gadget_name_enc;
            if (!game_context->gadget->GadgetInfo.valid()) return nullptr;
            const auto* info = game_context->gadget->GadgetInfo.get(extra->gadget_id);
            return info ? info->name_enc : nullptr;
        }

        if (const auto* item_agent = agent->GetAsAgentItem()) {
            const auto* item = Items::GetItemById(item_agent->item_id);
            return item ? item->name_enc : nullptr;
        }
        return nullptr;
    }
}

extern "C" {
    bool SendDialog(const uint32_t dialog_id) { return GW::Agents::SendDialog(dialog_id); }
    uint32_t GetObservingId() { return GW::Agents::GetObservingId(); }
    uint32_t GetControlledCharacterId() { return GW::Agents::GetControlledCharacterId(); }
    uint32_t GetTargetId() { return GW::Agents::GetTargetId(); }
    uint32_t GetEvaluatedTargetId() { return GW::Agents::GetEvaluatedTargetId(); }
    void* GetAgentByID(const uint32_t agent_id) { return GW::Agents::GetAgentByID(agent_id); }
    void* GetPlayerByID(const uint32_t player_id) { return GW::Agents::GetPlayerByID(player_id); }
    void* GetControlledCharacter() { return GW::Agents::GetControlledCharacter(); }
    void* GetTargetAsAgentLiving() { return GW::Agents::GetTargetAsAgentLiving(); }
    void* GetMapAgentByID(const uint32_t agent_id) {
        return GW::Agents::GetMapAgentByID(agent_id);
    }
    void* GetNPCByID(const uint32_t npc_id) { return GW::Agents::GetNPCByID(npc_id); }
    bool IsObserving() { return GW::Agents::IsObserving(); }
    uint32_t GetAmountOfPlayersInInstance() {
        return GW::Agents::GetAmountOfPlayersInInstance();
    }
    uint32_t CountAllegianceInRange(const uint32_t allegiance, const float square_range) {
        return GW::Agents::CountAllegianceInRange(
            static_cast<GW::Constants::Allegiance>(allegiance), square_range);
    }
    bool ChangeTargetByAgent(const void* agent) {
        return GW::Agents::ChangeTarget(static_cast<const GW::Agent*>(agent));
    }
    bool ChangeTargetById(const uint32_t agent_id) {
        return GW::Agents::ChangeTarget(agent_id);
    }
    bool Move(const float x, const float y, const uint32_t zplane) {
        return GW::Agents::Move(x, y, zplane);
    }
    bool InteractAgent(const void* agent, const bool call_target) {
        return GW::Agents::InteractAgent(static_cast<const GW::Agent*>(agent), call_target);
    }
    const wchar_t* GetPlayerNameByLoginNumber(const uint32_t login_number) {
        return GW::Agents::GetPlayerNameByLoginNumber(login_number);
    }
    uint32_t GetAgentIdByLoginNumber(const uint32_t login_number) {
        return GW::Agents::GetAgentIdByLoginNumber(login_number);
    }
    uint32_t GetHeroAgentID(const uint32_t hero_index) {
        return GW::Agents::GetHeroAgentID(hero_index);
    }
    const wchar_t* GetAgentEncNameByAgent(const void* agent) {
        return GW::Agents::GetAgentEncName(static_cast<const GW::Agent*>(agent));
    }
    const wchar_t* GetAgentEncNameById(const uint32_t agent_id) {
        return GW::Agents::GetAgentEncName(agent_id);
    }
}
