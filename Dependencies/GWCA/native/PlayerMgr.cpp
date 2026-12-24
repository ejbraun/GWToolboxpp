#include <GWCA/stdafx.h>

#include <cwchar>
#include <cwctype>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/GameEntities/Title.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    using SetActiveTitleRoutine = void (__cdecl*)(GW::Constants::TitleID);
    using RemoveActiveTitleRoutine = void (__cdecl*)();

    SetActiveTitleRoutine g_set_active_title = nullptr;
    RemoveActiveTitleRoutine g_remove_active_title = nullptr;
    GW::TitleClientData* g_title_data = nullptr;

    int WideCaseCompare(const wchar_t* lhs, const wchar_t* rhs, size_t count)
    {
        if (lhs == rhs) return 0;
        if (!lhs) return -static_cast<int>(*rhs);
        if (!rhs) return static_cast<int>(*lhs);
        for (size_t index = 0; index < count; ++index) {
            const auto left = std::towlower(lhs[index]);
            const auto right = std::towlower(rhs[index]);
            if (left != right || lhs[index] == L'\0')
                return static_cast<int>(lhs[index]) - static_cast<int>(rhs[index]);
        }
        return 0;
    }
}

namespace GW::Internal {
    bool InitializePlayer()
    {
        // Pinned assertion use 0x008A9AE3 (RVA 0x004A9AE3; two candidates).
        const auto title_anchor = Scanner::ToFunctionStart(
            Scanner::FindAssertion("AttribTitles.cpp", "!*hdr.param", 0, 0), 0xff);
        if (title_anchor) {
            // Pinned call operand 0x008A9BB4; near-call target 0x00921090.
            const auto set_title_call = Scanner::FindInRange(
                "\xff\x76\x08\xe8", "xxxx", 3,
                static_cast<DWORD>(title_anchor), static_cast<DWORD>(title_anchor + 0x3ff));
            const auto set_title = Scanner::FunctionFromNearCall(set_title_call);
            if (Scanner::IsValidPtr(set_title, ScannerSection::Section_TEXT)) {
                g_set_active_title = reinterpret_cast<SetActiveTitleRoutine>(set_title);
                // Two prologues match; legacy first-selection is 0x009210C0
                // (RVA 0x005210C0).
                const auto remove_title = Scanner::FindInRange(
                    "\x55\x8b\xec\x51", "xxxx", 0,
                    static_cast<DWORD>(set_title + 0x10), static_cast<DWORD>(set_title + 0xff));
                if (Scanner::IsValidPtr(remove_title, ScannerSection::Section_TEXT))
                    g_remove_active_title = reinterpret_cast<RemoveActiveTitleRoutine>(remove_title);
            }
        }

        // Pinned RDATA result 0x00A35B80 (RVA 0x00635B80).
        const auto title_data = Scanner::Find(
            "\x00\x00\x00\x00\x23\x40\x00\x00", "xxxxxxxx", -4,
            ScannerSection::Section_RDATA);
        if (Scanner::IsValidPtr(title_data, ScannerSection::Section_RDATA))
            g_title_data = reinterpret_cast<TitleClientData*>(title_data);
        return g_set_active_title && g_remove_active_title && g_title_data;
    }

    void ExitPlayer()
    {
        // The frozen public Module descriptor is init-only. The readiness
        // transaction still needs a private rollback for a later module failure.
        g_set_active_title = nullptr;
        g_remove_active_title = nullptr;
        g_title_data = nullptr;
    }
}

namespace GW::PlayerMgr {
    bool SetActiveTitle(Constants::TitleID title_id)
    {
        if (!g_set_active_title) return false;
        g_set_active_title(title_id);
        return true;
    }

    bool RemoveActiveTitle()
    {
        if (!g_remove_active_title) return false;
        g_remove_active_title();
        return true;
    }

    uint32_t GetPlayerAgentId(uint32_t player_id)
    {
        const auto player = GetPlayerByID(player_id);
        return player ? player->agent_id : 0;
    }

    uint32_t GetAmountOfPlayersInInstance()
    {
        const auto world = GetWorldContext();
        return world && world->players.valid() ? world->players.size() - 1u : 0u;
    }

    PlayerArray* GetPlayerArray()
    {
        return Agents::GetPlayerArray();
    }

    PlayerNumber GetPlayerNumber()
    {
        const auto context = GetCharContext();
        return context ? context->player_number : 0;
    }

    Player* GetPlayerByID(uint32_t player_id)
    {
        if (!player_id) player_id = GetPlayerNumber();
        const auto players = GetPlayerArray();
        return players ? players->get(player_id) : nullptr;
    }

    wchar_t* GetPlayerName(uint32_t player_id)
    {
        const auto player = GetPlayerByID(player_id);
        return player ? player->name : nullptr;
    }

    wchar_t* SetPlayerName(uint32_t player_id, const wchar_t* replace_name)
    {
        const auto player = GetPlayerByID(player_id);
        return player ? std::wcsncpy(player->name_enc + 2, replace_name, 20) : nullptr;
    }

    bool ChangeSecondProfession(Constants::Profession profession, uint32_t hero_index)
    {
        return SkillbarMgr::ChangeSecondProfession(Agents::GetHeroAgentID(hero_index), profession);
    }

    Player* GetPlayerByName(const wchar_t* name)
    {
        const auto players = name ? GetPlayerArray() : nullptr;
        if (!players) return nullptr;
        for (auto& player : *players) {
            if (player.name && WideCaseCompare(name, player.name, 32) == 0) return &player;
        }
        return nullptr;
    }

    Title* GetTitleTrack(Constants::TitleID title_id)
    {
        const auto world = GetWorldContext();
        if (!world || !world->titles.valid()) return nullptr;
        return world->titles.get(static_cast<uint32_t>(title_id));
    }

    Constants::TitleID GetActiveTitleId()
    {
        const auto player = GetPlayerByID();
        const auto world = GetWorldContext();
        if (!player || !player->active_title_tier || !world || !world->titles.valid())
            return Constants::TitleID::None;
        for (uint32_t title_id = 0; title_id < world->titles.size(); ++title_id) {
            if (world->titles[title_id].current_title_tier_index == player->active_title_tier)
                return static_cast<Constants::TitleID>(title_id);
        }
        return Constants::TitleID::None;
    }

    Title* GetActiveTitle()
    {
        return GetTitleTrack(GetActiveTitleId());
    }

    TitleClientData* GetTitleData(Constants::TitleID title_id)
    {
        return g_title_data ? &g_title_data[static_cast<uint32_t>(title_id)] : nullptr;
    }
}

extern "C" {
    bool SetActiveTitle(uint32_t title_id)
    {
        return GW::PlayerMgr::SetActiveTitle(static_cast<GW::Constants::TitleID>(title_id));
    }

    bool RemoveActiveTitle()
    {
        return GW::PlayerMgr::RemoveActiveTitle();
    }

    uint32_t GetPlayerAgentId(uint32_t player_id)
    {
        return GW::PlayerMgr::GetPlayerAgentId(player_id);
    }

    uint32_t GetPlayerNumber()
    {
        return GW::PlayerMgr::GetPlayerNumber();
    }

    const wchar_t* SetPlayerName(uint32_t player_id, const wchar_t* replace_name)
    {
        return GW::PlayerMgr::SetPlayerName(player_id, replace_name);
    }

    bool ChangeSecondProfession(uint32_t profession, uint32_t hero_index)
    {
        return GW::PlayerMgr::ChangeSecondProfession(
            static_cast<GW::Constants::Profession>(profession), hero_index);
    }

    void* GetTitleTrack(uint32_t title_id)
    {
        return GW::PlayerMgr::GetTitleTrack(static_cast<GW::Constants::TitleID>(title_id));
    }

    uint32_t GetActiveTitleId()
    {
        return static_cast<uint32_t>(GW::PlayerMgr::GetActiveTitleId());
    }

    void* GetActiveTitle()
    {
        return GW::PlayerMgr::GetActiveTitle();
    }

    void* GetTitleData(uint32_t title_id)
    {
        return GW::PlayerMgr::GetTitleData(static_cast<GW::Constants::TitleID>(title_id));
    }
}
