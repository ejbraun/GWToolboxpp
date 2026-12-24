#include <GWCA/stdafx.h>

#include <cmath>
#include <cwchar>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/PartyContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    using namespace GW;

    using PartyInteractionRoutine = UI::UIInteractionCallback;
    using SearchPartyRoutine = void (__cdecl*)(uint32_t, const wchar_t*, uint32_t);
    using PartyActionRoutine = void (__fastcall*)(void*, void*, uint32_t*);
    using GetHeroConstDataRoutine = HeroConstData* (__cdecl*)(Constants::HeroID);

    struct PatternRecipe {
        const char* pattern;
        const char* mask;
        int offset;
        uint32_t function_scan_range;
    };

    struct AssertionRecipe {
        const char* file;
        const char* message;
        uint32_t line;
        uint32_t function_scan_range;
    };

    struct PartyActionContext {
        uint32_t unknown_00[8];
        uint32_t party_search_id;
        uint32_t hero_id;
        uint32_t henchman_id;
        uint32_t member_type;
        uint32_t unknown_30;
    };
    static_assert(sizeof(PartyActionContext) == 0x34);
    static_assert(offsetof(PartyActionContext, party_search_id) == 0x20);
    static_assert(offsetof(PartyActionContext, hero_id) == 0x24);
    static_assert(offsetof(PartyActionContext, henchman_id) == 0x28);
    static_assert(offsetof(PartyActionContext, member_type) == 0x2c);

    struct PartyActionPacket {
        uint32_t unknown_00;
        uint32_t operation;
        uint32_t category;
        uint32_t unknown_0c;
        uint32_t unknown_10;
    };
    static_assert(sizeof(PartyActionPacket) == 0x14);

    struct PartyTickPacket {
        uint32_t unknown_00;
        uint32_t member_type;
        uint32_t category;
        uint32_t operation;
        uint32_t unknown_10;
    };
    static_assert(sizeof(PartyTickPacket) == 0x14);

    struct PartyPlayerFrameContext {
        uint8_t unknown_00[0x24];
        uint32_t category;
        uint32_t operation;
        uint32_t player_id;
    };
    static_assert(offsetof(PartyPlayerFrameContext, category) == 0x24);
    static_assert(offsetof(PartyPlayerFrameContext, operation) == 0x28);
    static_assert(offsetof(PartyPlayerFrameContext, player_id) == 0x2c);

    constexpr PatternRecipe kPartyInteractionRecipe{
        "\x05\xfb\x0b\x01\x00", "xxxxx", 0, 0xfff};
    constexpr PatternRecipe kSearchPartyRecipe{
        "\x8b\x78\x4c\x8d\x8f\x9c\x00\x00\x00", "xxxxxxxxx", 0, 0xff};
    constexpr AssertionRecipe kPartyActionRecipe{
        "\\Code\\Gw\\Ui\\Game\\Party\\PtSearch.cpp",
        "m_activeList == LIST_HEROES", 0, 0xff};
    constexpr AssertionRecipe kHeroConstDataRecipe{
        "ConstHero.cpp", "index < arrsize(s_heroClientData)", 0, 0xff};

    constexpr auto kFrameMouseClick = static_cast<UI::UIMessage>(0x24);
    constexpr auto kFramePartyTick = static_cast<UI::UIMessage>(0x31);
    constexpr auto kFrameCompassFlag = static_cast<UI::UIMessage>(0x57);
    constexpr auto kFramePartyAction = static_cast<UI::UIMessage>(0x62);

    constexpr std::array<const wchar_t*, 7> kHeroCommanderLabels{
        L"AgentCommander0", L"AgentCommander1", L"AgentCommander2",
        L"AgentCommander3", L"AgentCommander4", L"AgentCommander5",
        L"AgentCommander6"};
    constexpr std::array<UI::ControlAction, 7> kHeroCommanderActions{
        UI::ControlAction_OpenHeroCommander1,
        UI::ControlAction_OpenHeroCommander2,
        UI::ControlAction_OpenHeroCommander3,
        UI::ControlAction_OpenHeroCommander4,
        UI::ControlAction_OpenHeroCommander5,
        UI::ControlAction_OpenHeroCommander6,
        UI::ControlAction_OpenHeroCommander7};
    constexpr std::array<const wchar_t*, 7> kHeroPetCommanderLabels{
        L"PetCommanderHero0", L"PetCommanderHero1", L"PetCommanderHero2",
        L"PetCommanderHero3", L"PetCommanderHero4", L"PetCommanderHero5",
        L"PetCommanderHero6"};
    constexpr std::array<UI::ControlAction, 7> kHeroPetCommanderActions{
        UI::ControlAction_OpenHero1PetCommander,
        UI::ControlAction_OpenHero2PetCommander,
        UI::ControlAction_OpenHero3PetCommander,
        UI::ControlAction_OpenHero4PetCommander,
        UI::ControlAction_OpenHero5PetCommander,
        UI::ControlAction_OpenHero6PetCommander,
        UI::ControlAction_OpenHero7PetCommander};

    void* g_party_interaction_target = nullptr;
    PartyInteractionRoutine g_party_interaction_original = nullptr;
    SearchPartyRoutine g_search_party = nullptr;
    PartyActionRoutine g_party_action = nullptr;
    GetHeroConstDataRoutine g_get_hero_const_data = nullptr;
    bool g_party_tick_enabled = false;
    bool g_party_interaction_hook_created = false;

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return Scanner::IsValidPtr(address, ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    uintptr_t ResolveFunction(const PatternRecipe& recipe)
    {
        const auto raw = Scanner::Find(
            recipe.pattern, recipe.mask, recipe.offset, ScannerSection::Section_TEXT);
        return recipe.function_scan_range
            ? Scanner::ToFunctionStart(raw, recipe.function_scan_range) : raw;
    }

    uintptr_t ResolveFunction(const AssertionRecipe& recipe)
    {
        const auto raw = Scanner::FindAssertion(
            recipe.file, recipe.message, recipe.line, 0);
        return recipe.function_scan_range
            ? Scanner::ToFunctionStart(raw, recipe.function_scan_range) : raw;
    }

    UI::Frame* GetPartyListFrame()
    {
        return UI::GetChildFrame(UI::GetFrameByLabel(L"Party"), 1);
    }

    UI::Frame* GetPartyRequestFrame()
    {
        return UI::GetChildFrame(GetPartyListFrame(), 9);
    }

    UI::Frame* GetPartyPlayerFrame(uint32_t player_id)
    {
        // Exact legacy child path recovered from 0x1000EF2D..0x1000EFFE.
        return UI::GetChildFrame(GetPartyListFrame(), 8, 0, 0, 0, 0, player_id);
    }

    uint32_t GetOwnedHeroOrdinal(uint32_t hero_agent_id)
    {
        const auto party = PartyMgr::GetPartyInfo();
        const auto player_id = PlayerMgr::GetPlayerNumber();
        if (!party || !player_id || !party->heroes.valid()) return 0xff;

        uint32_t ordinal = 0;
        for (const auto& hero : party->heroes) {
            if (hero.owner_player_id != player_id) continue;
            if (hero.agent_id == hero_agent_id) return ordinal;
            ++ordinal;
        }
        return 0xff;
    }

    bool GetHeroCommander(uint32_t hero_agent_id,
        const wchar_t** label, UI::ControlAction* action)
    {
        const auto ordinal = GetOwnedHeroOrdinal(hero_agent_id);
        if (ordinal >= kHeroCommanderLabels.size()) return false;
        if (label) *label = kHeroCommanderLabels[ordinal];
        if (action) *action = kHeroCommanderActions[ordinal];
        return true;
    }

    bool GetPetCommander(uint32_t owner_agent_id,
        const wchar_t** label, UI::ControlAction* action)
    {
        const auto world = GetWorldContext();
        const auto party = PartyMgr::GetPartyInfo();
        if (!world || !world->pets.valid() || !party) return false;

        const auto found = std::find_if(world->pets.begin(), world->pets.end(),
            [owner_agent_id](const PetInfo& pet) {
                return pet.owner_agent_id == owner_agent_id;
            });
        if (found == world->pets.end()) return false;

        if (Agents::GetControlledCharacterId() == owner_agent_id) {
            if (label) *label = L"PetCommanderPlayer";
            if (action) *action = UI::ControlAction_OpenPetCommander;
            return true;
        }

        const auto ordinal = GetOwnedHeroOrdinal(owner_agent_id);
        if (ordinal >= kHeroPetCommanderLabels.size()) return false;
        if (label) *label = kHeroPetCommanderLabels[ordinal];
        if (action) *action = kHeroPetCommanderActions[ordinal];
        return true;
    }

    class ScopedCommanderFrame {
    public:
        ScopedCommanderFrame(const wchar_t* label, UI::ControlAction action)
            : label_(label), action_(action) {}

        ~ScopedCommanderFrame()
        {
            if (opened_ && UI::GetFrameByLabel(label_)) UI::Keypress(action_);
        }

        UI::Frame* Get(bool open)
        {
            if (!label_) return nullptr;
            auto* frame = UI::GetFrameByLabel(label_);
            if (frame || !open) return frame;

            opened_ = true;
            if (action_ != UI::ControlAction_None) UI::Keypress(action_);
            frame = UI::GetFrameByLabel(label_);
            UI::SetFrameVisible(frame, false);
            return frame;
        }

    private:
        const wchar_t* label_ = nullptr;
        UI::ControlAction action_ = UI::ControlAction_None;
        bool opened_ = false;
    };

    bool DispatchPartyAction(const PartyActionContext& context,
        const PartyActionPacket& packet)
    {
        if (!g_party_action) return false;
        auto mutable_context = context;
        auto mutable_packet = packet;
        g_party_action(&mutable_context, nullptr,
            reinterpret_cast<uint32_t*>(&mutable_packet));
        return true;
    }

    void __cdecl PartyInteractionDetour(
        UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        Hook::EnterHook();
        const auto message = interaction
            ? static_cast<uint32_t>(interaction->message_id) : 0u;
        if (g_party_tick_enabled) {
            if (message == 0x24u) {
                PartyMgr::Tick(!PartyMgr::GetIsPlayerTicked());
                Hook::LeaveHook();
                return;
            }
            if (message == 0x2eu) {
                Hook::LeaveHook();
                return;
            }
        }
        if (g_party_interaction_original)
            g_party_interaction_original(interaction, wparam, lparam);
        Hook::LeaveHook();
    }

    void ForceSuppressedKeyAction(HookStatus* status,
        UI::UIMessage, void*, void* lparam)
    {
        if (lparam) *static_cast<bool*>(lparam) = true;
        if (status) status->blocked = true;
    }
}

namespace GW::Internal {
    bool InitializeParty()
    {
        // Find 05 FB 0B 01 00: raw 0x0056C49E (RVA 0x0016C49E),
        // ToFunctionStart(0xfff) => party interaction 0x0056C3B0/0x0016C3B0.
        g_party_interaction_target = reinterpret_cast<void*>(
            ResolveFunction(kPartyInteractionRecipe));

        // Find 8B 78 4C 8D 8F 9C 00 00 00: raw 0x0085754C
        // (RVA 0x0045754C), ToFunctionStart(0xff) => search 0x00857540/0x00457540.
        g_search_party = TextFunction<SearchPartyRoutine>(ResolveFunction(kSearchPartyRecipe));

        // Assertion PtSearch.cpp / m_activeList == LIST_HEROES: use
        // 0x00562F45/0x00162F45, ToFunctionStart(0xff) => 0x00562E70/0x00162E70.
        g_party_action = TextFunction<PartyActionRoutine>(ResolveFunction(kPartyActionRecipe));

        // Assertion ConstHero.cpp / index < arrsize(s_heroClientData): use
        // 0x005A9381/0x001A9381, ToFunctionStart(0xff) => 0x005A9370/0x001A9370.
        g_get_hero_const_data = TextFunction<GetHeroConstDataRoutine>(
            ResolveFunction(kHeroConstDataRecipe));

        if (Scanner::IsValidPtr(reinterpret_cast<uintptr_t>(g_party_interaction_target),
            ScannerSection::Section_TEXT)) {
            g_party_interaction_hook_created = Hook::CreateHook(
                &g_party_interaction_target,
                reinterpret_cast<void*>(&PartyInteractionDetour),
                reinterpret_cast<void**>(&g_party_interaction_original)) == 0;
        }
        return g_party_interaction_hook_created && g_search_party && g_party_action
            && g_get_hero_const_data;
    }

    void EnablePartyHooks()
    {
        // PPCA also hooked the request ID here. GWCA 4.8.5.0 selects a row in the party window.
        if (g_party_interaction_hook_created) Hook::EnableHooks(g_party_interaction_target);
    }

    void DisablePartyHooks()
    {
        if (g_party_interaction_hook_created) Hook::DisableHooks(g_party_interaction_target);
    }

    void ExitParty()
    {
        if (g_party_interaction_hook_created) Hook::RemoveHook(g_party_interaction_target);

        g_party_interaction_target = nullptr;
        g_party_interaction_original = nullptr;
        g_search_party = nullptr;
        g_party_action = nullptr;
        g_get_hero_const_data = nullptr;
        g_party_interaction_hook_created = false;
    }
}

namespace GW::PartyMgr {
    void SetTickToggle(bool enable)
    {
        g_party_tick_enabled = enable;
    }

    bool Tick(bool flag)
    {
        if (!GetPartyInfo() || Map::GetInstanceType() != Constants::InstanceType::Outpost)
            return false;
        if (GetIsPlayerTicked() == flag) return true;

        const auto player_id = PlayerMgr::GetPlayerNumber();
        const auto frame = GetPartyPlayerFrame(player_id);
        PartyTickPacket packet{};
        packet.member_type = 2;
        packet.category = 8;
        packet.operation = (!flag) + 1u;
        return UI::SendFrameUIMessage(frame, kFramePartyTick, &packet);
    }

    Attribute* GetAgentAttributes(uint32_t agent_id)
    {
        const auto world = GetWorldContext();
        if (!world || !world->attributes.valid()) return nullptr;
        for (auto& attributes : world->attributes) {
            if (attributes.agent_id == agent_id) return attributes.attribute;
        }
        return nullptr;
    }

    PartySearch* GetPartySearch(uint32_t party_search_id)
    {
        const auto context = GetPartyContext();
        if (!context) return nullptr;
        for (auto* search : context->party_search) {
            if (search && search->party_search_id == party_search_id) return search;
        }
        return nullptr;
    }

    PartyInfo* GetPartyInfo(uint32_t party_id)
    {
        const auto context = GetPartyContext();
        if (!context || !context->parties.size()) return nullptr;
        if (!party_id) return context->player_party;
        return party_id < context->parties.size() ? context->parties[party_id] : nullptr;
    }

    uint32_t GetPartySize()
    {
        const auto party = GetPartyInfo();
        return party ? static_cast<uint32_t>(
            party->players.size() + party->heroes.size() + party->henchmen.size()) : 0;
    }

    uint32_t GetPartyPlayerCount()
    {
        const auto party = GetPartyInfo();
        return party ? party->players.size() : 0;
    }

    uint32_t GetPartyHeroCount()
    {
        const auto party = GetPartyInfo();
        return party ? party->heroes.size() : 0;
    }

    uint32_t GetPartyHenchmanCount()
    {
        const auto party = GetPartyInfo();
        return party ? party->henchmen.size() : 0;
    }

    bool GetIsPartyDefeated()
    {
        const auto context = GetPartyContext();
        return context && context->IsDefeated();
    }

    bool SetHardMode(bool flag)
    {
        const auto* context = GetPartyContext();
        auto* modes = UI::GetChildFrame(GetPartyListFrame(), 7);
        if (!context || !context->player_party || !modes) return false;
        if (context->InHardMode() == flag) return true;
        if (!UI::GetChildFrame(modes, 0)) return UI::ButtonClick(UI::GetChildFrame(modes, 1, 0));
        UI::UIPacket::kMouseClick click{};
        return UI::SendFrameUIMessage(UI::GetChildFrame(modes, flag ? 0 : 1), kFrameMouseClick, &click);
    }

    bool ReturnToOutpost()
    {
        return UI::ButtonClick(UI::GetChildFrame(UI::GetFrameByLabel(L"DlgRedirect"), 0));
    }

    bool GetIsPartyInHardMode()
    {
        const auto context = GetPartyContext();
        return context && context->InHardMode();
    }

    bool GetIsHardModeUnlocked()
    {
        const auto world = GetWorldContext();
        return world && world->is_hard_mode_unlocked != 0;
    }

    bool GetIsPartyTicked()
    {
        const auto party = GetPartyInfo();
        if (!party || !party->players.valid()) return false;
        return std::all_of(party->players.begin(), party->players.end(),
            [](const PlayerPartyMember& player) { return player.ticked(); });
    }

    bool GetIsPlayerTicked(uint32_t player_index)
    {
        const auto party = GetPartyInfo();
        if (!party || !party->players.valid()) return false;
        if (player_index == 0xffffffffu) {
            const auto player_id = PlayerMgr::GetPlayerNumber();
            const auto found = std::find_if(party->players.begin(), party->players.end(),
                [player_id](const PlayerPartyMember& player) {
                    return player.login_number == player_id;
                });
            return found != party->players.end() && found->ticked();
        }
        return player_index < party->players.size() && party->players[player_index].ticked();
    }

    bool GetIsPartyLoaded()
    {
        const auto party = GetPartyInfo();
        if (!party || !party->players.valid()) return false;
        return std::all_of(party->players.begin(), party->players.end(),
            [](const PlayerPartyMember& player) { return player.connected(); });
    }

    bool GetIsLeader()
    {
        const auto party = GetPartyInfo();
        if (!party || !party->players.valid()) return false;
        const auto player_id = PlayerMgr::GetPlayerNumber();
        for (const auto& player : party->players) {
            if (player.connected()) return player.login_number == player_id;
        }
        return false;
    }

    bool RespondToPartyRequest(uint32_t party_id, bool accept)
    {
        auto* frame = GetPartyRequestFrame();
        auto* requests = static_cast<ScrollableFrame*>(UI::GetChildFrame(frame, 0));
        if (!requests || !party_id) return false;
        uint32_t rows[10]{};
        const auto count = requests->GetItems(rows, std::size(rows));
        if (!count) return false;
        for (uint32_t i = 0; i <= count; ++i) {
            auto* page = requests->GetPage();
            const auto* context = page ? static_cast<const uint8_t*>(UI::GetFrameContext(page)) : nullptr;
            if (!context) return false;
            if (*reinterpret_cast<const uint32_t*>(context + 0x30) == party_id)
                return UI::ButtonClick(UI::GetChildFrame(frame, accept ? 1u : 2u));
            if (i < count) UI::ButtonClick(UI::GetFrameById(rows[i]));
        }
        return false;
    }

    bool LeaveParty()
    {
        return UI::SendFrameUIMessage(
            UI::GetChildFrame(GetPartyListFrame(), 1), kFramePartyAction, nullptr);
    }

    bool AddHero(Constants::HeroID hero_id)
    {
        PartyActionContext context{};
        context.hero_id = static_cast<uint32_t>(hero_id);
        context.member_type = 1;
        PartyActionPacket packet{};
        packet.operation = 1;
        packet.category = 7;
        return DispatchPartyAction(context, packet);
    }

    bool KickHero(Constants::HeroID hero_id)
    {
        PartyActionContext context{};
        context.hero_id = static_cast<uint32_t>(hero_id);
        context.member_type = 1;
        PartyActionPacket packet{};
        packet.operation = 6;
        packet.category = 7;
        return DispatchPartyAction(context, packet);
    }

    bool KickAllHeroes()
    {
        const auto party = GetPartyInfo();
        const auto player_id = PlayerMgr::GetPlayerNumber();
        if (!party || !player_id) return false;
        for (const auto& hero : party->heroes) {
            if (hero.owner_player_id == player_id && !KickHero(hero.hero_id)) return false;
        }
        return true;
    }

    bool AddHenchman(uint32_t agent_id)
    {
        PartyActionContext context{};
        context.henchman_id = agent_id;
        context.member_type = 2;
        PartyActionPacket packet{};
        packet.operation = 2;
        packet.category = 7;
        return DispatchPartyAction(context, packet);
    }

    bool KickHenchman(uint32_t agent_id)
    {
        PartyActionContext context{};
        context.henchman_id = agent_id;
        context.member_type = 2;
        PartyActionPacket packet{};
        packet.operation = 6;
        packet.category = 7;
        return DispatchPartyAction(context, packet);
    }

    bool InvitePlayer(uint32_t player_id)
    {
        const auto player = PlayerMgr::GetPlayerByID(player_id);
        return player && player->name ? InvitePlayer(player->name) : false;
    }

    bool InvitePlayer(const wchar_t* player_name)
    {
        if (!player_name || !*player_name) return false;
        wchar_t command[32]{};
        const int length = std::swprintf(
            command, std::size(command), L"invite %ls", player_name);
        if (length < 0) return false;
        Chat::SendChat('/', command);
        return true;
    }

    bool KickPlayer(uint32_t player_id)
    {
        const auto frame = UI::GetChildFrame(GetPartyListFrame(), 0);
        auto* context = static_cast<PartyPlayerFrameContext*>(UI::GetFrameContext(frame));
        if (!context) return false;
        context->category = 9;
        context->operation = 1;
        context->player_id = player_id;
        return UI::SendFrameUIMessage(frame, kFramePartyAction, nullptr);
    }

    bool FlagHero(uint32_t hero_index, GamePos position)
    {
        if (hero_index) {
            const auto world = GetWorldContext();
            if (!world || hero_index - 1u >= world->hero_flags.size()) return false;
        }
        const auto frame = UI::GetFrameByLabel(L"Compass");
        auto* context = static_cast<uint32_t*>(UI::GetFrameContext(frame));
        if (!context) return false;

        const auto previous = *context;
        *context = hero_index;
        const bool result = UI::SendFrameUIMessage(
            frame, kFrameCompassFlag, &position);
        *context = previous;
        return result;
    }

    bool UnflagHero(uint32_t hero_index)
    {
        return FlagHero(hero_index,
            GamePos(HUGE_VALF, HUGE_VALF, 0));
    }

    bool FlagAll(GamePos position)
    {
        return FlagHero(0, position);
    }

    bool UnflagAll()
    {
        for (uint32_t hero_index = 1; hero_index < 8; ++hero_index)
            UnflagHero(hero_index);
        return FlagAll(GamePos(HUGE_VALF, HUGE_VALF, 0));
    }

    bool SetHeroTarget(uint32_t hero_agent_id, uint32_t target_agent_id)
    {
        const auto world = GetWorldContext();
        if (!world || !world->hero_flags.valid()) return false;
        const auto flag = std::find_if(world->hero_flags.begin(), world->hero_flags.end(),
            [hero_agent_id](const HeroFlag& hero) {
                return hero.agent_id == hero_agent_id;
            });
        if (flag == world->hero_flags.end()) return false;

        const wchar_t* label = nullptr;
        UI::ControlAction action = UI::ControlAction_None;
        if (!GetHeroCommander(hero_agent_id, &label, &action)) return false;
        ScopedCommanderFrame commander(label, action);
        const auto target_button = UI::GetChildFrame(commander.Get(true), 8);
        if (!target_button) return false;

        std::array<uint32_t, 5> packet{};
        const auto previous_target = Agents::GetTargetId();
        if (!target_agent_id) {
            return !flag->locked_target_id
                || UI::SendFrameUIMessage(target_button, kFrameMouseClick, packet.data());
        }
        if (flag->locked_target_id == target_agent_id) return true;

        Agents::ChangeTarget(target_agent_id);
        flag->locked_target_id = 0;
        UI::SendFrameUIMessage(target_button, kFrameMouseClick, packet.data());
        return Agents::ChangeTarget(previous_target);
    }

    bool SetHeroBehavior(uint32_t hero_agent_id, HeroBehavior behavior)
    {
        const wchar_t* label = nullptr;
        UI::ControlAction action = UI::ControlAction_None;
        if (!GetHeroCommander(hero_agent_id, &label, &action)) return false;
        ScopedCommanderFrame commander(label, action);
        const auto frame = UI::GetChildFrame(
            commander.Get(true), static_cast<uint32_t>(behavior));
        std::array<uint32_t, 5> packet{};
        return frame && UI::SendFrameUIMessage(
            frame, kFrameMouseClick, packet.data());
    }

    bool SetPetBehavior(uint32_t owner_agent_id, HeroBehavior behavior)
    {
        const wchar_t* label = nullptr;
        UI::ControlAction action = UI::ControlAction_None;
        if (!GetPetCommander(owner_agent_id, &label, &action)) return false;
        ScopedCommanderFrame commander(label, action);
        const auto frame = UI::GetChildFrame(
            commander.Get(true), static_cast<uint32_t>(behavior));
        std::array<uint32_t, 5> packet{};
        return frame && UI::SendFrameUIMessage(
            frame, kFrameMouseClick, packet.data());
    }

    bool SetHeroSkillDisabled(
        uint32_t hero_agent_id, uint32_t slot_index, bool disabled)
    {
        if (slot_index >= 8) return false;
        const auto skillbar = SkillbarMgr::GetSkillbar(hero_agent_id);
        if (!skillbar) return false;
        const bool currently_disabled = (skillbar->disabled & (1u << slot_index)) != 0;
        if (currently_disabled == disabled) return true;

        HookEntry suppressed_action_entry;
        UI::RegisterUIMessageCallback(&suppressed_action_entry,
            UI::UIMessage::kQuerySuppressedKeyAction,
            &ForceSuppressedKeyAction, -0x8000);

        bool result = false;
        const wchar_t* label = nullptr;
        UI::ControlAction action = UI::ControlAction_None;
        if (GetHeroCommander(hero_agent_id, &label, &action)) {
            ScopedCommanderFrame commander(label, action);
            const auto frame = UI::GetChildFrame(commander.Get(true), 5, slot_index);
            std::array<uint32_t, 5> packet{};
            result = frame && UI::SendFrameUIMessage(
                frame, kFrameMouseClick, packet.data());
        }

        UI::RemoveUIMessageCallback(&suppressed_action_entry);
        return result;
    }

    PetInfo* GetPetInfo(uint32_t owner_agent_id)
    {
        const auto world = GetWorldContext();
        if (!world || !world->pets.valid()) return nullptr;
        if (!owner_agent_id) owner_agent_id = Agents::GetControlledCharacterId();
        const auto found = std::find_if(world->pets.begin(), world->pets.end(),
            [owner_agent_id](const PetInfo& pet) {
                return pet.owner_agent_id == owner_agent_id;
            });
        return found != world->pets.end() ? &*found : nullptr;
    }

    uint32_t GetHeroAgentID(uint32_t hero_index)
    {
        if (!hero_index) return Agents::GetControlledCharacterId();
        const auto party = GetPartyInfo();
        --hero_index;
        return party && party->heroes.valid() && hero_index < party->heroes.size()
            ? party->heroes[hero_index].agent_id : 0;
    }

    HeroInfo* GetHeroInfo(Constants::HeroID hero_id)
    {
        const auto world = GetWorldContext();
        if (!world || !world->hero_info.valid()) return nullptr;
        const auto found = std::find_if(world->hero_info.begin(), world->hero_info.end(),
            [hero_id](const HeroInfo& hero) { return hero.hero_id == hero_id; });
        return found != world->hero_info.end() ? &*found : nullptr;
    }

    HeroConstData* GetHeroConstData(Constants::HeroID hero_id)
    {
        return g_get_hero_const_data
            && static_cast<uint32_t>(hero_id) < 0x28u
            ? g_get_hero_const_data(hero_id) : nullptr;
    }

    bool SearchParty(uint32_t search_type, const wchar_t* advertisement)
    {
        if (!g_search_party) return false;
        g_search_party(search_type, advertisement ? advertisement : L"", 0);
        return true;
    }

    bool SearchPartyCancel()
    {
        PartyActionContext context{};
        context.member_type = 0;
        PartyActionPacket packet{};
        packet.operation = 0xb;
        packet.category = 9;
        return DispatchPartyAction(context, packet);
    }

    bool SearchPartyReply(uint32_t party_search_id, bool accept)
    {
        PartyActionContext context{};
        context.party_search_id = party_search_id;
        context.member_type = 0;
        PartyActionPacket packet{};
        packet.operation = accept ? 0u : 3u;
        packet.category = 7;
        return DispatchPartyAction(context, packet);
    }
}
