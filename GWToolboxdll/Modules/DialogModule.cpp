#include "stdafx.h"

#include <GWCA/Constants/QuestIDs.h>

#include <GWCA/GameEntities/Agent.h>

#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>

#include <Defines.h>
#include <Utils/GuiUtils.h>
#include <Modules/DialogModule.h>
#include <Modules/ToSSettings.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <Constants/EncStrings.h>
#include <GWCA/Utilities/Scanner.h>
#include <Logger.h>
#include <Timer.h>
#include <Utils/TextUtils.h>

namespace {
    std::vector<GW::UI::DialogButtonInfo*> dialog_buttons;
    std::vector<std::unique_ptr<GuiUtils::EncString>> dialog_button_messages;

    GW::UI::DialogBodyInfo dialog_info;
    uint32_t last_agent_id = 0;
    GuiUtils::EncString dialog_body;

    GW::HookEntry dialog_pre_hook;
    GW::HookEntry dialog_hook;
    uintptr_t dialog_generation = 0;
    using RawSendDialog = void(__cdecl*)(uint32_t dialog_id);
    using GoSignpost = void(__cdecl*)(uint32_t agent_id, uint32_t call_target);
    RawSendDialog raw_send_dialog = nullptr;
    RawSendDialog send_chest_dialog = nullptr;
    GoSignpost go_signpost = nullptr;

    std::map<uint32_t, clock_t> queued_dialogs_to_send;
    uint32_t queued_agent_id = 0;

    struct ChestRequest {
        uint32_t agent_id;
        uint32_t gadget_id;
        GW::Constants::MapID map_id;
        clock_t started;
        GuiUtils::EncString name;
        bool remote;
        uint32_t required_item = 0;
        clock_t interaction_time = 0;
    };
    std::optional<ChestRequest> chest_request;

    void FindDialogActions()
    {
        constexpr auto pattern = "\x89\x4b\x24\x8b\x4b\x28\x83\xe9\x00";
        const auto address = GW::Scanner::Find(pattern, "xxxxxxxxx");
        if (!address || GW::Scanner::FindNth(pattern, "xxxxxxxxx", 1)) return;
        const auto resolve = [address](const uintptr_t offset) -> RawSendDialog {
            const auto sender = GW::Scanner::FunctionFromNearCall(address + offset);
            if (!sender || !GW::Scanner::IsValidPtr(sender + 0x29, GW::ScannerSection::Section_TEXT)
                || *reinterpret_cast<const uint8_t*>(sender + 0x25) != 0xe9) return nullptr;
            return reinterpret_cast<RawSendDialog>(GW::Scanner::FunctionFromNearCall(sender + 0x25));
        };
        raw_send_dialog = resolve(0x15);
        send_chest_dialog = resolve(0x25);
        constexpr auto interact = "\x8b\x45\x08\x89\x45\xf4\x8b\x45\x0c\x89\x45\xf8\x8d\x45\xf0\x50\x6a\x0c\xc7\x45\xf0\x51\x00\x00\x00";
        constexpr auto mask = "xxxxxxxxxxxxxxxxxxxxxxxxx";
        const auto match = GW::Scanner::Find(interact, mask);
        if (!match || GW::Scanner::FindNth(interact, mask, 1)) return;
        const auto start = GW::Scanner::ToFunctionStart(match);
        if (start && start + 0x10 == match) go_signpost = reinterpret_cast<GoSignpost>(start);
    }

    const GW::AgentGadget* TargetedChestCandidate(bool& remote)
    {
        if (!GW::Map::GetIsMapLoaded()
            || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable || GW::Map::GetIsObserving()) return nullptr;
        const auto* player = GW::Agents::GetControlledCharacter();
        const auto* target = GW::Agents::GetTarget();
        const auto* gadget = target ? target->GetAsAgentGadget() : nullptr;
        if (!player || player->GetIsDead() || !gadget || !GW::Agents::GetAgentMatchesFlags(gadget, GW::TargetFilter::Gadgets)) return nullptr;
        if (dialog_info.agent_id && dialog_info.agent_id != gadget->agent_id) return nullptr;
        remote = GetDistance(gadget->pos, player->pos) >= GW::Constants::Range::Area;
        return gadget;
    }

    void UpdateChest()
    {
        auto& request = *chest_request;
        bool remote = false;
        const auto* chest = TargetedChestCandidate(remote);
        const auto* name = chest ? GW::Agents::GetAgentEncName(chest) : nullptr;
        if (!chest || chest->agent_id != request.agent_id || chest->gadget_id != request.gadget_id
            || GW::Map::GetMapID() != request.map_id || !name || request.name.encoded() != name
            || remote != request.remote || TIMER_DIFF(request.started) > 3000) {
            chest_request.reset();
            return;
        }

        constexpr auto lockpick = GW::Constants::ItemID::Lockpick;
        if (!request.required_item) {
            if (request.name.encoded() == GW::EncStrings::LockedChest) {
                request.required_item = lockpick;
            }
            else {
                // Other gadgets include portals, reward chests and storage. Only accept known regional chests.
                static const std::map<std::wstring_view, uint32_t> keys = {
                    {L"Phantom Chest", 5882}, {L"Elonian Chest", 5960}, {L"Miner's Chest", 5961},
                    {L"Shiverpeak Chest", 5962}, {L"Darkstone Chest", 5963}, {L"Krytan Chest", 5964},
                    {L"Maguuma Chest", 5965}, {L"Ascalonian Chest", 5966}, {L"Steel Chest", 5967},
                    {L"Obsidian Chest", 5971}, {L"Forbidden Chest", 6534}, {L"Kurzick Chest", 6535},
                    {L"Stoneroot Chest", 6536}, {L"Shing Jea Chest", 6537}, {L"Luxon Chest", 6538},
                    {L"Deep Jade Chest", 6539}, {L"Canthan Chest", 6540}, {L"Ancient Elonian Chest", 15556},
                    {L"Istani Chest", 15557}, {L"Vabbi Chest", 15558}, {L"Kournan Chest", 15559},
                    {L"Margonite Chest", 15560}, {L"Demonic Chest", 19174}, {L"Locked Chest", lockpick}
                };
                const auto& decoded = request.name.wstring();
                if (request.name.IsDecoding()) return;
                const auto it = keys.find(decoded);
                if (it == keys.end()) {
                    chest_request.reset();
                    return Log::Warning("Target an unopened locked or keyed chest.");
                }
                request.required_item = GW::Items::GetItemByModelId(it->second) ? it->second : lockpick;
            }
        }
        if (remote && !ToSSettings::Instance().AllowsRemoteChests()) {
            chest_request.reset();
            return Log::Warning("Enable remote chest opening in ToS settings before attempting to open chests remotely");
        }
        if (remote && (!go_signpost || !send_chest_dialog)) {
            chest_request.reset();
            return Log::Warning("Remote chest opening is unavailable for this client.");
        }
        if (!GW::Items::GetItemByModelId(request.required_item)) {
            chest_request.reset();
            return Log::Warning("No matching key or lockpick in inventory.");
        }
        if (dialog_info.agent_id == request.agent_id) {
            const auto* message = request.required_item == lockpick ? GW::EncStrings::UseChestLockpick : GW::EncStrings::UseChestKey;
            std::optional<uint32_t> offered;
            for (const auto* button : dialog_buttons) {
                if (!button->message) continue;
                // Game Settings may have already queued the actual chest button.
                if (queued_dialogs_to_send.contains(button->dialog_id)
                    && (wcseq(button->message, GW::EncStrings::UseChestKey) || wcseq(button->message, GW::EncStrings::UseChestLockpick))) {
                    chest_request.reset();
                    return;
                }
                if (wcseq(button->message, message)) offered = button->dialog_id;
            }
            if (offered) {
                chest_request.reset();
                GW::Agents::SendDialog(*offered);
            }
            return;
        }
        if (!request.interaction_time) {
            request.interaction_time = TIMER_INIT();
            if (remote) go_signpost(request.agent_id, 0);
            else if (!GW::Agents::InteractAgent(chest)) chest_request.reset();
            return;
        }
        // Keep the original chest interaction delay without sleeping on the game thread.
        if (!remote || TIMER_DIFF(request.interaction_time) < 250) return;
        const auto action = request.required_item == lockpick ? 2u : 1u;
        chest_request.reset();
        send_chest_dialog(action);
    }

    uint32_t last_dialog_id = 0;

    void OnDialogButtonAdded(const GW::UI::DialogButtonInfo* wparam)
    {
        const auto button_info = new GW::UI::DialogButtonInfo();
        memcpy(button_info, wparam, sizeof(*button_info));

        auto button_message = std::make_unique<GuiUtils::EncString>(button_info->message);
        button_info->message = const_cast<wchar_t*>(button_message->encoded().data());

        dialog_button_messages.push_back(std::move(button_message));
        dialog_buttons.push_back(button_info);
    }

    void OnDialogBodyDecoded(void* context, const wchar_t* decoded) {
        if (!decoded || reinterpret_cast<uintptr_t>(context) != dialog_generation) return;
        static constexpr ctll::fixed_string button_pattern = LR"(<a=([0-9]+)>([^<]+)(<|$))";

        std::wstring_view subject(decoded);
        GW::UI::DialogButtonInfo embedded_button{};
        embedded_button.dialog_id = 0;
        embedded_button.skill_id = 0xFFFFFFF;

        for (auto m : ctre::search_all<button_pattern>(subject)) {
            if (!TextUtils::ParseUInt(m.get<1>().to_string().c_str(), &embedded_button.dialog_id)) {
                Log::ErrorW(L"Failed to parse dialog id for %s, %s", m.get<1>().to_string().c_str(), m.get<2>().to_string().c_str());
                return;
            }

            // Technically, there's no encoded string for this button, wrap it to avoid issues later.
            std::wstring msg = L"\x108\x107";
            msg += m.get<2>().to_string();
            msg += L"\x1";

            embedded_button.message = msg.data();
            OnDialogButtonAdded(&embedded_button);
        }
    }

    void ResetDialog()
    {
        ++dialog_generation;
        for (const auto d : dialog_buttons) {
            delete d;
        }
        dialog_buttons.clear();
        dialog_button_messages.clear();

        dialog_body.reset(nullptr);
        // Remember who we were talking to; needed to re-open the dialog if the server closes it mid-conversation
        if (dialog_info.agent_id) {
            last_agent_id = dialog_info.agent_id;
        }
        dialog_info = {};
    }

    void ResetDialogState()
    {
        ResetDialog();
        chest_request.reset();
        queued_dialogs_to_send.clear();
        queued_agent_id = last_agent_id = last_dialog_id = 0;
    }

    // Not a hook on the frame's callback: TextToSpeechModule and GWCA hook that same function,
    // and GWCA fatally asserts when its own CreateHook then collides on the already-hooked target.
    void OnNPCDialogFrameDestroyed(GW::HookStatus*, const GW::UI::Frame* frame, GW::UI::UIMessage, void*, void*)
    {
        if (frame == GW::UI::GetFrameByLabel(L"NPCInteract")) {
            ResetDialog();
        }
    }

    void OnDialogClosedByServer()
    {
        if (queued_dialogs_to_send.empty() || queued_dialogs_to_send.contains(0)) {
            return;
        }
        // dialog_info may not have been reset yet, depending on which of the close messages arrived first
        const auto agent_id = dialog_info.agent_id ? dialog_info.agent_id : last_agent_id;
        if (queued_agent_id && agent_id != queued_agent_id) return;
        const auto npc = GW::Agents::GetAgentByID(agent_id);
        const auto me =  npc ? GW::Agents::GetControlledCharacter() : nullptr;
        if (me && GetDistance(npc->pos, me->pos) < GW::Constants::Range::Area) {
            GW::Agents::InteractAgent(npc);
        }
    }

    bool IsDialogButtonAvailable(uint32_t dialog_id)
    {
        return !dialog_body.encoded().empty() && std::ranges::any_of(dialog_buttons, [dialog_id](const GW::UI::DialogButtonInfo* d) {
            return d->dialog_id == dialog_id;
        });
    }
}

void DialogModule::OnPreUIMessage(
    GW::HookStatus* status, const GW::UI::UIMessage message_id, void* wparam, void*)
{
    switch (message_id) {
        case GW::UI::UIMessage::kDialogBody: {
            const auto new_dialog_info = static_cast<GW::UI::DialogBodyInfo*>(wparam);
            if (!new_dialog_info->message_enc) {
                OnDialogClosedByServer();
            }
        }
        break;
        case GW::UI::UIMessage::kSendDialog: {
            const auto dialog_id = reinterpret_cast<uint32_t>(wparam);
            if ((dialog_id & 0xff000000) != 0) {
                break; // Don't handle merchant interaction dialogs.
            }
            if (!IsDialogButtonAvailable(dialog_id)) {
                status->blocked = true;
            }
            else {
                ResetDialog();
            }
        }
        break;
    }
}

void DialogModule::OnPostUIMessage(const GW::HookStatus* status, const GW::UI::UIMessage message_id, void* wparam, void*)
{
    if (status->blocked) {
        // Blocked elsewhere.
        return;
    }
    switch (message_id) {
        case GW::UI::UIMessage::kDialogBody: {
            ResetDialog();
            const auto new_dialog_info = static_cast<GW::UI::DialogBodyInfo*>(wparam);
            if (!new_dialog_info->message_enc) {
                return; // Dialog closed.
            }
            dialog_info = *new_dialog_info;
            if (queued_agent_id && queued_agent_id != dialog_info.agent_id) queued_dialogs_to_send.clear();
            queued_agent_id = dialog_info.agent_id;
            dialog_body.reset(dialog_info.message_enc);
            dialog_info.message_enc = (wchar_t*)dialog_body.encoded().data();
            GW::UI::AsyncDecodeStr(dialog_info.message_enc, OnDialogBodyDecoded, reinterpret_cast<void*>(dialog_generation));
        }
        break;
        case GW::UI::UIMessage::kDialogButton: {
            OnDialogButtonAdded(static_cast<GW::UI::DialogButtonInfo*>(wparam));
        }
        break;
        case GW::UI::UIMessage::kSendDialog: {
            OnDialogSent(reinterpret_cast<uint32_t>(wparam));
        }
        break;
    }
}

void DialogModule::ReloadDialog()
{
    if (!dialog_info.message_enc)
        return;

    // Careful to copy the strings; once the dialog body ui message is sent, everything used will be freed

    auto dialog_cpy = dialog_info;
    std::wstring dialog_body_cpy = dialog_info.message_enc;
    dialog_cpy.message_enc = dialog_body_cpy.data();

    std::vector<std::wstring*> dialog_btn_messages;
    std::vector<GW::UI::DialogButtonInfo> buttons;
    for (const auto btn : GetDialogButtons()) {
        auto btn_cpy = *btn;
        auto msg = new std::wstring(btn->message);
        dialog_btn_messages.push_back(msg);
        btn_cpy.message = msg->data();
        buttons.push_back(std::move(btn_cpy));
    }

    GW::UI::SendUIMessage(GW::UI::UIMessage::kDialogBody, &dialog_cpy);
    for (auto& btn : buttons) {
        GW::UI::SendUIMessage(GW::UI::UIMessage::kDialogButton, &btn);
    }
    for (const auto msg : dialog_btn_messages) {
        delete msg;
    }
}

void DialogModule::OnDialogSent(const uint32_t dialog_id)
{
    if (chest_request) chest_request.reset();
    last_dialog_id = dialog_id;
    const auto queued_at = queued_dialogs_to_send.contains(dialog_id) ? queued_dialogs_to_send.at(dialog_id) : 0;
    queued_dialogs_to_send.erase(dialog_id);
    if (IsQuest(dialog_id)) {
        const auto quest_id = GetQuestID(dialog_id);
        switch (GetQuestDialogType(dialog_id)) {
            case QuestDialogType::TAKE:
            case QuestDialogType::REWARD:
                break;
            default:
                return;
        }
        std::erase_if(queued_dialogs_to_send, [quest_id, queued_at](const auto& pair) {
            return GetQuestID(pair.first) == quest_id && queued_at == pair.second;
        });
    }
    if (IsUWTele(dialog_id)) {
        queued_dialogs_to_send.erase(GW::Constants::DialogID::UwTeleEnquire);
        queued_dialogs_to_send.erase(dialog_id - 0x7);
    }
}

void DialogModule::Initialize()
{
    ToolboxModule::Initialize();
    FindDialogActions();
    RegisterUIMessageCallback(&dialog_hook, GW::UI::UIMessage::kMapChange,
        [](GW::HookStatus*, GW::UI::UIMessage, void*, void*) { ResetDialogState(); });
    constexpr GW::UI::UIMessage dialog_ui_messages[] = {
        GW::UI::UIMessage::kSendDialog,
        GW::UI::UIMessage::kDialogBody,
        GW::UI::UIMessage::kDialogButton
    };
    for (const auto message_id : dialog_ui_messages) {
        RegisterUIMessageCallback(&dialog_pre_hook, message_id, OnPreUIMessage, -0x1);
        RegisterUIMessageCallback(&dialog_hook, message_id, OnPostUIMessage, 0x500);
    }

    GW::UI::RegisterFrameUIMessageCallback(&dialog_hook, GW::UI::UIMessage::kDestroyFrame, OnNPCDialogFrameDestroyed);
}

void DialogModule::Terminate()
{
    ResetDialogState();
    go_signpost = nullptr;
    raw_send_dialog = send_chest_dialog = nullptr;
    ToolboxModule::Terminate();
    GW::UI::RemoveUIMessageCallback(&dialog_pre_hook);
    GW::UI::RemoveUIMessageCallback(&dialog_hook);
    GW::UI::RemoveCreateUIComponentCallback(&dialog_hook);
    GW::UI::RemoveFrameUIMessageCallback(&dialog_hook);
}

void DialogModule::OpenChest()
{
    if (chest_request) return;
    bool remote = false;
    const auto* target = TargetedChestCandidate(remote);
    const auto* name = target ? GW::Agents::GetAgentEncName(target) : nullptr;
    if (!name || !*name) return Log::Warning("Target an unopened locked or keyed chest while alive in an explorable area.");
    auto& request = chest_request.emplace(target->agent_id, target->gadget_id, GW::Map::GetMapID(), TIMER_INIT(), GuiUtils::EncString(name), remote);
    request.name.language(GW::Constants::Language::English);
    UpdateChest();
}

void DialogModule::SendRawDialog(const uint32_t dialog_id)
{
    const auto& tos = ToSSettings::Instance();
    if (!tos.AllowsRawDialogs()) return Log::Warning("Enable raw dialogs in ToS first.");
    if (!GW::Map::GetIsMapLoaded() || GW::Map::GetIsObserving()) return;
    const auto* player = GW::Agents::GetControlledCharacter();
    if (!player || player->GetIsDead()) return;
    const auto* agent = GetDialogAgent() ? GW::Agents::GetAgentByID(GetDialogAgent()) : GW::Agents::GetTarget();
    const auto* npc = agent ? agent->GetAsAgentLiving() : nullptr;
    if (agent && agent->GetIsGadgetType()) return Log::Warning("Use /openchest for chests.");
    if (!tos.AllowsDialogsInCombat() && (player->GetInCombatStance() || (npc && npc->GetInCombatStance()))) {
        return Log::Warning("Dialogs in combat are disabled in ToS.");
    }
    if (!raw_send_dialog) return Log::Warning("Raw dialogs are unavailable for this client.");
    raw_send_dialog(dialog_id);
}

void DialogModule::SendDialog(const uint32_t dialog_id, clock_t time)
{
    time = time ? time : TIMER_INIT();
    if (queued_dialogs_to_send.empty()) queued_agent_id = GetDialogAgent();
    if (!dialog_id && !GetDialogAgent()) queued_agent_id = GW::Agents::GetTargetId();
    queued_dialogs_to_send[dialog_id] = time;

    if (IsQuest(dialog_id)) {
        const uint32_t quest_id = GetQuestID(dialog_id);
        switch (GetQuestDialogType(dialog_id)) {
            case QuestDialogType::TAKE: // Dialog is for taking a quest
                queued_dialogs_to_send[GetDialogIDForQuestDialogType(quest_id, QuestDialogType::ENQUIRE_NEXT)] = time;
                queued_dialogs_to_send[GetDialogIDForQuestDialogType(quest_id, QuestDialogType::ENQUIRE)] = time;
                break;
            case QuestDialogType::REWARD: // Dialog is for accepting a quest reward
                queued_dialogs_to_send[GetDialogIDForQuestDialogType(quest_id, QuestDialogType::ENQUIRE_NEXT)] = time;
                queued_dialogs_to_send[GetDialogIDForQuestDialogType(quest_id, QuestDialogType::ENQUIRE_REWARD)] = time;
                break;
            default:
                return;
        }
    }

    if ((dialog_id & 0xf84) == dialog_id && (dialog_id & 0xfff) >> 8 != 0) {
        // Dialog is for changing profession; queue up the enquire dialog option aswell
        const uint32_t profession_id = (dialog_id & 0xfff) >> 8;
        const uint32_t enquire_dialog_id = profession_id << 8 | 0x85;
        queued_dialogs_to_send[enquire_dialog_id] = time;
        return;
    }

    if (IsUWTele(dialog_id)) {
        // Reaper teleport dialog; queue up prerequisites.
        queued_dialogs_to_send[GW::Constants::DialogID::UwTeleEnquire] = time;
        queued_dialogs_to_send[dialog_id - 0x7] = time;
    }
}

void DialogModule::SendDialog(const uint32_t dialog_id)
{
    SendDialog(dialog_id, TIMER_INIT());
}

void DialogModule::SendDialogs(const std::initializer_list<uint32_t> dialog_ids)
{
    const auto timestamp = TIMER_INIT();
    for (const auto dialog_id : dialog_ids) {
        SendDialog(dialog_id, timestamp);
    }
}

void DialogModule::Update(float)
{
    if (chest_request) UpdateChest();
    for (const auto [dialog_id, time] : queued_dialogs_to_send) {
        if (TIMER_DIFF(time) > 3000) {
            // NB: Show timeout error message for explicit dialog IDs too?
            if (!dialog_id) Log::Warning("No available quest, reward or bounty found. Talk to a nearby NPC and try again.");
            queued_dialogs_to_send.erase(dialog_id);
            break;
        }
        if (!GetDialogAgent()) {
            continue;
        }
        if (dialog_id == 0) {
            // If dialog queued is id 0, this means the player wants to take (or accept reward for) the first available quest.
            // Buttons and embedded links can arrive after the body.
            if (AcceptFirstAvailableQuest() || AcceptFirstAvailableBounty()) queued_dialogs_to_send.erase(0);
            break;
        }
        if (IsDialogButtonAvailable(dialog_id) && GW::Agents::SendDialog(dialog_id)) {
            // A native button click can succeed without a kSendDialog notification.
            if (queued_dialogs_to_send.contains(dialog_id)) OnDialogSent(dialog_id);
            break;
        }
    }
}

const wchar_t* DialogModule::GetDialogBody()
{
    return dialog_body.encoded().c_str();
}

const std::vector<std::unique_ptr<GuiUtils::EncString>>& DialogModule::GetDialogButtonMessages()
{
    return dialog_button_messages;
}

uint32_t DialogModule::LastDialogId() {
    return last_dialog_id;
}

uint32_t DialogModule::AcceptFirstAvailableQuest()
{
    if (dialog_buttons.empty()) {
        return 0;
    }
    std::vector<uint32_t> available_quests;
    uint32_t tick_dialog_id = 0;
    for (const auto dialog_button : dialog_buttons) {
        const uint32_t dialog_id = dialog_button->dialog_id;
        switch (dialog_button->button_icon) {
            case 0xb:
            case 0xd:
            case 0x18:
                tick_dialog_id = dialog_id;
                break;
        }
        if (!IsQuest(dialog_id)) {
            continue;
        }
        uint32_t quest_id = GetQuestID(dialog_id);
        switch (GetQuestDialogType(dialog_id)) {
            case QuestDialogType::TAKE:
            case QuestDialogType::ENQUIRE:
            case QuestDialogType::ENQUIRE_NEXT:
            case QuestDialogType::ENQUIRE_REWARD:
            case QuestDialogType::REWARD:
                available_quests.push_back(quest_id);
                break;
            default:
                break;
        }
    }

    const auto take_quest = [](const uint32_t quest_id) {
        SendDialogs({
            GetDialogIDForQuestDialogType(quest_id, QuestDialogType::TAKE),
            GetDialogIDForQuestDialogType(quest_id, QuestDialogType::REWARD)
        });
        return quest_id;
    };

    // restore -> escort -> uwg
    for (const auto quest_id : {GW::Constants::QuestID::UW_Restore, GW::Constants::QuestID::UW_Escort}) {
        const auto uquest_id = std::to_underlying(quest_id);
        if (std::ranges::contains(available_quests, uquest_id)) {
            return take_quest(uquest_id);
        }
    }
    if (!available_quests.empty()) {
        return take_quest(available_quests[0]);
    }
    if (tick_dialog_id) {
        SendDialog(tick_dialog_id);
        return tick_dialog_id;
    }
    return 0;
}

uint32_t DialogModule::AcceptFirstAvailableBounty() {
    if (dialog_buttons.empty()) {
        return 0;
    }
    
    // NB: Be careful - GW allows you to grab factions blessings more than once!

    const wchar_t* luxon_priest = L"\x3F69\xBAA2\xF307\x2CC1";
    const wchar_t* kurzick_priest = L"\x3E98\xDA05\xAA38\x45D";

    const auto agent_name = GW::Agents::GetAgentEncName(GW::Agents::GetAgentByID(GetDialogAgent()));
    if (!agent_name)
        return 0;

    const auto has_bounty = [](GW::Constants::SkillID skill_id) {
        return GW::Effects::GetPlayerEffectBySkillId(skill_id) != nullptr;
    };

    // NB: Be careful - GW allows you to grab factions blessings more than once!
    if (wcscmp(agent_name, luxon_priest) == 0) {
        if (has_bounty(GW::Constants::SkillID::Blessing_of_the_Luxons))
            return 0;
        SendDialogs({ 0x85, 0x86, 0x2, 0x84 });
        return 1;
    }
    if (wcscmp(agent_name, kurzick_priest) == 0) {
        if (has_bounty(GW::Constants::SkillID::Blessing_of_the_Kurzicks))
            return 0;
        // Interested > Thanks || Lets talk this over > Bribe > Thanks
        SendDialogs({ 0x85, 0x86, 0x81, 0x2, 0x84 });
        return 1;
    }
    // NB: For all other bounties, we don't need to check because the dialog will no longer be available.
    for (auto dialog : dialog_buttons) {
        if (dialog->button_icon == 0x1b 
            && dialog->skill_id != 0xffffffff) {
            SendDialog(dialog->dialog_id);
            return 1;
        }
    }
    return 0;
}

uint32_t DialogModule::GetDialogAgent()
{
    return dialog_info.agent_id;
}

const std::vector<GW::UI::DialogButtonInfo*>& DialogModule::GetDialogButtons()
{
    return dialog_buttons;
}
