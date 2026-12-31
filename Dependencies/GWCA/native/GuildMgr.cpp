#include <GWCA/stdafx.h>

#include <GWCA/Context/GuildContext.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/GuildMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/UIMgr.h>

namespace GW::GuildMgr {
    wchar_t* GetPlayerGuildAnnouncer()
    {
        const auto context = GetGuildContext();
        return context ? context->announcement_author : nullptr;
    }

    wchar_t* GetPlayerGuildAnnouncement()
    {
        const auto context = GetGuildContext();
        return context ? context->announcement : nullptr;
    }

    uint32_t GetPlayerGuildIndex()
    {
        const auto context = GetGuildContext();
        return context ? context->player_guild_index : 0;
    }

    GuildArray* GetGuildArray()
    {
        const auto context = GetGuildContext();
        return context && context->guilds.valid() ? &context->guilds : nullptr;
    }

    Guild* GetPlayerGuild()
    {
        return GetGuildInfo(GetPlayerGuildIndex());
    }

    Guild* GetCurrentGH()
    {
        const auto map_info = Map::GetCurrentMapInfo();
        if (!map_info || map_info->type != RegionType::GuildHall) return nullptr;

        const auto guilds = GetGuildArray();
        if (!guilds) return nullptr;
        for (auto* guild : *guilds) {
            if (guild) return guild;
        }
        return nullptr;
    }

    Guild* GetGuildInfo(uint32_t guild_id)
    {
        const auto guilds = GetGuildArray();
        return guilds && guild_id < guilds->size() ? guilds->at(guild_id) : nullptr;
    }

    bool TravelGH()
    {
        const auto context = GetGuildContext();
        return context && TravelGH(context->player_gh_key);
    }

    bool TravelGH(GHKey key)
    {
        return UI::SendUIMessage(UI::UIMessage::kGuildHall, &key);
    }

    bool LeaveGH()
    {
        return UI::SendUIMessage(UI::UIMessage::kLeaveGuildHall);
    }
}

extern "C" {
    void* GetPlayerGuild()
    {
        return GW::GuildMgr::GetPlayerGuild();
    }

    void* GetCurrentGH()
    {
        return GW::GuildMgr::GetCurrentGH();
    }

    void* GetGuildInfo(uint32_t guild_id)
    {
        return GW::GuildMgr::GetGuildInfo(guild_id);
    }

    uint32_t GetPlayerGuildIndex()
    {
        return GW::GuildMgr::GetPlayerGuildIndex();
    }

    const wchar_t* GetPlayerGuildAnnouncement()
    {
        return GW::GuildMgr::GetPlayerGuildAnnouncement();
    }

    const wchar_t* GetPlayerGuildAnnouncer()
    {
        return GW::GuildMgr::GetPlayerGuildAnnouncer();
    }

    bool TravelGH()
    {
        return GW::GuildMgr::TravelGH();
    }

    bool LeaveGH()
    {
        return GW::GuildMgr::LeaveGH();
    }
}
