#include <GWCA/stdafx.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/AgentContext.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/Cinematic.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/MapContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/MemoryPatcher.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    using GetMapInfoRoutine = GW::AreaInfo* (__cdecl*)(GW::Constants::MapID);
    using QueryAltitudeRoutine = int (__cdecl*)(const GW::GamePos*, float, float*, GW::Vec3f*);
    using CreateMapContextRoutine = GW::MapContext* (__cdecl*)(const wchar_t*, uint32_t, uint32_t, uint32_t, void*);
    using DestroyMapContextRoutine = void (__cdecl*)(GW::MapContext*);
    using WorldMapInteractionRoutine = GW::UI::UIInteractionCallback;

    GetMapInfoRoutine g_get_map_info = nullptr;
    QueryAltitudeRoutine g_query_altitude = nullptr;
    CreateMapContextRoutine g_create_map_context = nullptr;
    DestroyMapContextRoutine g_destroy_map_context = nullptr;
    void* g_world_map_interaction_target = nullptr;
    WorldMapInteractionRoutine g_world_map_interaction_original = nullptr;
    GW::UI::Frame* g_world_map_frame = nullptr;
    GW::MemoryPatcher g_altitude_tolerance_patch;
    bool g_world_map_hook_created = false;

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    void __cdecl WorldMapInteractionDetour(
        GW::UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        GW::Hook::EnterHook();
        if (g_world_map_interaction_original)
            g_world_map_interaction_original(interaction, wparam, lparam);

        if (interaction) {
            if (interaction->message_id == GW::UI::UIMessage::kDestroyFrame) {
                g_world_map_frame = nullptr;
            } else if (!g_world_map_frame) {
                g_world_map_frame = GW::UI::GetFrameById(interaction->frame_id);
            }
        }
        GW::Hook::LeaveHook();
    }
}

namespace GW::Internal {
    bool InitializeMap()
    {
        // ConstMission's index check precedes the assertion and its multiply gives the AreaInfo stride.
        const auto map_use = Scanner::FindUseOfString("index < arrsize(s_missionClientData)");
        if (map_use && memcmp(reinterpret_cast<const void*>(map_use - 0x13), "\x81\xfe", 2) == 0
            && *reinterpret_cast<const uint32_t*>(map_use - 0x11) == static_cast<uint32_t>(Constants::MapID::Count)
            && memcmp(reinterpret_cast<const void*>(map_use + 9), "\x6b\xc6\x7c", 3) == 0)
            g_get_map_info = TextFunction<GetMapInfoRoutine>(Scanner::ToFunctionStart(map_use, 0xff));
        // Pinned raw 0x0070A2CC (RVA 0x0030A2CC), function 0x0070A190.
        g_query_altitude = TextFunction<QueryAltitudeRoutine>(Scanner::ToFunctionStart(
            Scanner::FindUseOfString(
                "MapQueryAltitude() invalid params point=(%f,%f,%u) mapRect=(%f,%f,%f,%f)"),
            0xfff));

        // Pinned branch 0x0065D972 (RVA 0x0025D972).
        const auto tolerance_branch = Scanner::Find("\x74\x1d\x68\xa9\x01\x00\x00", "xxxxxxx");
        if (tolerance_branch)
            g_altitude_tolerance_patch.SetPatch(tolerance_branch, "\xeb", 1);

        // Four string uses exist; legacy selects raw 0x00713421 (RVA 0x00313421),
        // function 0x00713360.
        g_destroy_map_context = TextFunction<DestroyMapContextRoutine>(Scanner::ToFunctionStart(
            Scanner::FindUseOfString("ptr->id < arrsize(s_chunkInfo)"), 0xfff));
        if (g_destroy_map_context) {
            // Pinned raw 0x00707846 (RVA 0x00307846), function 0x00707650.
            g_create_map_context = TextFunction<CreateMapContextRoutine>(Scanner::ToFunctionStart(
                Scanner::FindUseOfString(L"Map file '%s' failed to load.  Attempting to re-bloat."),
                0xfff));
        }

        // Pinned raw 0x0054B27D (RVA 0x0014B27D), function 0x0054B140.
        const auto world_map_reference = Scanner::Find("\xb9\x24\x02\x00\x00\xe8", "xxxxxx");
        const auto world_map_target = Scanner::ToFunctionStart(world_map_reference, 0xfff);
        if (Scanner::IsValidPtr(world_map_target, ScannerSection::Section_TEXT)) {
            g_world_map_interaction_target = reinterpret_cast<void*>(world_map_target);
            g_world_map_hook_created = Hook::CreateHook(
                &g_world_map_interaction_target,
                reinterpret_cast<void*>(&WorldMapInteractionDetour),
                reinterpret_cast<void**>(&g_world_map_interaction_original)) == 0;
        }
        return g_get_map_info && g_query_altitude;
    }

    void EnableMapHooks()
    {
        if (g_altitude_tolerance_patch.IsValid()) g_altitude_tolerance_patch.TogglePatch(true);
        if (g_world_map_hook_created) Hook::EnableHooks(g_world_map_interaction_target);
    }

    void DisableMapHooks()
    {
        if (g_altitude_tolerance_patch.IsValid()) g_altitude_tolerance_patch.TogglePatch(false);
        if (g_world_map_hook_created) Hook::DisableHooks(g_world_map_interaction_target);
    }

    void ExitMap()
    {
        DisableMapHooks();
        if (g_altitude_tolerance_patch.IsValid()) g_altitude_tolerance_patch.Reset();
        if (g_world_map_hook_created) Hook::RemoveHook(g_world_map_interaction_target);
        g_get_map_info = nullptr;
        g_query_altitude = nullptr;
        g_create_map_context = nullptr;
        g_destroy_map_context = nullptr;
        g_world_map_interaction_target = nullptr;
        g_world_map_interaction_original = nullptr;
        g_world_map_frame = nullptr;
        g_world_map_hook_created = false;
    }
}

namespace GW::Map {
    MissionMapContext* GetMissionMapContext()
    {
        return static_cast<MissionMapContext*>(UI::GetFrameContext(UI::GetFrameByLabel(L"MapWindow")));
    }

    WorldMapContext* GetWorldMapContext()
    {
        return static_cast<WorldMapContext*>(UI::GetFrameContext(g_world_map_frame));
    }

    MapContext* CreateMapContext(uint32_t map_file_id)
    {
        wchar_t encoded_file_id[4] = {};
        std::array<uint8_t, 32> scratch = {};
        if (!g_create_map_context || !map_file_id
            || !UI::UInt32ToEncStr(map_file_id, encoded_file_id, std::size(encoded_file_id)))
            return nullptr;
        return g_create_map_context(encoded_file_id, 0, 0, 0, scratch.data());
    }

    bool DestroyMapContext(MapContext* context)
    {
        if (!g_destroy_map_context) return false;
        g_destroy_map_context(context);
        return true;
    }

    float QueryAltitude(const GamePos* position, float radius, MapContext* context)
    {
        if (!context) context = GetMapContext();
        if (!g_query_altitude || !position || !context || radius <= 0.f
            || !context->path || !context->path->staticData
            || position->zplane >= context->path->staticData->map.size()
            || position->x < context->start_pos.x || position->y < context->start_pos.y
            || position->x > context->end_pos.x || position->y > context->end_pos.y)
            return 0.f;

        const auto game = GetGameContext();
        if (!game) return 0.f;
        const auto previous_map = game->map;
        float altitude = 0.f;
        game->map = context;
        g_query_altitude(position, radius, &altitude, nullptr);
        game->map = previous_map;
        return altitude;
    }

    bool GetIsMapLoaded()
    {
        // Match GWCA's canonical readiness definition. MapContext::terrain and
        // the value at +0x8c are implementation details and are not reliable
        // lifecycle sentinels across every map and client transition.
        const auto game = GetGameContext();
        return game && game->map;
    }

    Constants::MapID GetMapID()
    {
        const auto context = GetCharContext();
        return context ? context->current_map_id : static_cast<Constants::MapID>(0);
    }

    bool GetIsMapUnlocked(Constants::MapID map_id)
    {
        const auto world = GetWorldContext();
        if (!world || !world->unlocked_map.valid()) return false;
        const auto raw_id = static_cast<uint32_t>(map_id);
        const auto word_index = raw_id >> 5;
        const auto word = world->unlocked_map.get(word_index);
        return word && (*word & (1u << (raw_id & 0x1f))) != 0;
    }

    Constants::ServerRegion GetRegion()
    {
        return static_cast<Constants::ServerRegion>(
            UI::GetPreference(static_cast<UI::NumberPreference>(4)));
    }

    Constants::Language GetLanguage()
    {
        const auto context = GetCharContext();
        return context ? context->language : static_cast<Constants::Language>(0);
    }

    bool GetIsObserving()
    {
        const auto context = GetCharContext();
        return context && context->current_map_id != context->observe_map_id;
    }

    int GetDistrict()
    {
        const auto context = GetCharContext();
        return context ? static_cast<int>(context->district_number) : 0;
    }

    uint32_t GetDistrictCount()
    {
        auto* dropdown = static_cast<DropdownFrame*>(UI::GetChildFrame(UI::GetFrameByLabel(L"District"), 0));
        if (!dropdown) return 0;
        const auto options = dropdown->GetOptions();
        return static_cast<uint32_t>(std::count_if(options.begin(), options.end(), [](const auto option) {
            return (option & 0x3000) == 0x3000;
        }));
    }

    uint32_t GetInstanceTime()
    {
        const auto context = GetAgentContext();
        return context ? context->instance_timer : 0;
    }

    Constants::InstanceType GetInstanceType()
    {
        const auto context = GetCharContext();
        if (!GetIsMapLoaded() || !context) return Constants::InstanceType::Loading;
        return context->current_map_type;
    }

    bool Travel(Constants::MapID map_id, Constants::ServerRegion region,
        int district_number, Constants::Language language)
    {
        struct TravelRequest {
            Constants::MapID map_id;
            Constants::ServerRegion region;
            Constants::Language language;
            int district_number;
        } request{map_id, region, language, district_number};
        return UI::SendUIMessage(UI::UIMessage::kTravel, &request);
    }

    Constants::ServerRegion RegionFromDistrict(Constants::District district)
    {
        switch (district) {
        case Constants::District::International: return Constants::ServerRegion::International;
        case Constants::District::American: return Constants::ServerRegion::America;
        case Constants::District::EuropeEnglish:
        case Constants::District::EuropeFrench:
        case Constants::District::EuropeGerman:
        case Constants::District::EuropeItalian:
        case Constants::District::EuropeSpanish:
        case Constants::District::EuropePolish:
        case Constants::District::EuropeRussian: return Constants::ServerRegion::Europe;
        case Constants::District::AsiaKorean: return Constants::ServerRegion::Korea;
        case Constants::District::AsiaChinese: return Constants::ServerRegion::China;
        case Constants::District::AsiaJapanese: return Constants::ServerRegion::Japan;
        default: return GetRegion();
        }
    }

    Constants::Language LanguageFromDistrict(Constants::District district)
    {
        switch (district) {
        case Constants::District::EuropeFrench: return Constants::Language::French;
        case Constants::District::EuropeGerman: return Constants::Language::German;
        case Constants::District::EuropeItalian: return Constants::Language::Italian;
        case Constants::District::EuropeSpanish: return Constants::Language::Spanish;
        case Constants::District::EuropePolish: return Constants::Language::Polish;
        case Constants::District::EuropeRussian: return Constants::Language::Russian;
        case Constants::District::International:
        case Constants::District::American:
        case Constants::District::EuropeEnglish:
        case Constants::District::AsiaKorean:
        case Constants::District::AsiaChinese:
        case Constants::District::AsiaJapanese: return Constants::Language::English;
        default: return GetLanguage();
        }
    }

    bool Travel(Constants::MapID map_id, Constants::District district, int district_number)
    {
        return Travel(map_id, RegionFromDistrict(district), district_number, LanguageFromDistrict(district));
    }

    MissionMapIconArray* GetMissionMapIconArray()
    {
        const auto world = GetWorldContext();
        return world && world->mission_map_icons.valid() ? &world->mission_map_icons : nullptr;
    }

    PathingMapArray* GetPathingMap()
    {
        const auto context = GetMapContext();
        return context && context->path && context->path->staticData
            ? &context->path->staticData->map : nullptr;
    }

    uint32_t GetFoesKilled()
    {
        const auto world = GetWorldContext();
        return world ? world->foes_killed : 0;
    }

    uint32_t GetFoesToKill()
    {
        const auto world = GetWorldContext();
        return world ? world->foes_to_kill : 0;
    }

    AreaInfo* GetMapInfo(Constants::MapID map_id)
    {
        if (static_cast<uint32_t>(map_id) == 0) map_id = GetMapID();
        const auto raw_id = static_cast<uint32_t>(map_id);
        return g_get_map_info && raw_id && map_id < Constants::MapID::Count ? g_get_map_info(map_id) : nullptr;
    }

    bool GetIsInCinematic()
    {
        const auto game = GetGameContext();
        return game && game->cinematic && game->cinematic->h0004 != 0;
    }

    bool SkipCinematic()
    {
        return UI::ButtonClick(UI::GetChildFrame(UI::GetFrameByLabel(L"Game"), 6, 1, 0));
    }

    bool EnterChallenge()
    {
        if (UI::ButtonClick(UI::GetChildFrame(UI::GetFrameByLabel(L"PartyMission"), 0, 0)))
            return true;
        return UI::ButtonClick(UI::GetChildFrame(UI::GetFrameByLabel(L"Party"), 1, 2, 0));
    }

    bool CancelEnterChallenge()
    {
        return UI::ButtonClick(UI::GetChildFrame(UI::GetFrameByLabel(L"MissionStatus"), 0, 1, 1));
    }
}

extern "C" {
    void* GetMissionMapContext()
    {
        return GW::Map::GetMissionMapContext();
    }

    void* GetWorldMapContext()
    {
        return GW::Map::GetWorldMapContext();
    }

    void* CreateMapContext(uint32_t map_file_id)
    {
        return GW::Map::CreateMapContext(map_file_id);
    }

    bool DestroyMapContext(void* context)
    {
        return GW::Map::DestroyMapContext(static_cast<GW::MapContext*>(context));
    }

    float QueryAltitude(const float* x, const float* y, float radius, void* context)
    {
        if (!x || !y) return 0.f;
        const GW::GamePos position(*x, *y);
        return GW::Map::QueryAltitude(
            &position, radius, static_cast<GW::MapContext*>(context));
    }

    bool GetIsMapLoaded()
    {
        return GW::Map::GetIsMapLoaded();
    }

    uint32_t GetMapID()
    {
        return static_cast<uint32_t>(GW::Map::GetMapID());
    }

    bool GetIsMapUnlocked(uint32_t map_id)
    {
        return GW::Map::GetIsMapUnlocked(static_cast<GW::Constants::MapID>(map_id));
    }

    uint32_t GetRegion()
    {
        return static_cast<uint32_t>(GW::Map::GetRegion());
    }

    uint32_t GetLanguage()
    {
        return static_cast<uint32_t>(GW::Map::GetLanguage());
    }

    bool GetIsObserving()
    {
        return GW::Map::GetIsObserving();
    }

    int GetDistrict()
    {
        return GW::Map::GetDistrict();
    }

    uint32_t GetInstanceTime()
    {
        return GW::Map::GetInstanceTime();
    }

    uint32_t GetInstanceType()
    {
        return static_cast<uint32_t>(GW::Map::GetInstanceType());
    }

    bool TravelByRegion(
        uint32_t map_id, uint32_t region, int district_number, uint32_t language)
    {
        return GW::Map::Travel(
            static_cast<GW::Constants::MapID>(map_id),
            static_cast<GW::Constants::ServerRegion>(region), district_number,
            static_cast<GW::Constants::Language>(language));
    }

    bool TravelByDistrict(uint32_t map_id, uint32_t district, int district_number)
    {
        return GW::Map::Travel(
            static_cast<GW::Constants::MapID>(map_id),
            static_cast<GW::Constants::District>(district), district_number);
    }

    uint32_t RegionFromDistrict(uint32_t district)
    {
        return static_cast<uint32_t>(GW::Map::RegionFromDistrict(
            static_cast<GW::Constants::District>(district)));
    }

    uint32_t LanguageFromDistrict(uint32_t district)
    {
        return static_cast<uint32_t>(GW::Map::LanguageFromDistrict(
            static_cast<GW::Constants::District>(district)));
    }

    uint32_t GetFoesKilled()
    {
        return GW::Map::GetFoesKilled();
    }

    uint32_t GetFoesToKill()
    {
        return GW::Map::GetFoesToKill();
    }

    void* GetMapInfo(uint32_t map_id)
    {
        return GW::Map::GetMapInfo(static_cast<GW::Constants::MapID>(map_id));
    }

    bool GetIsInCinematic()
    {
        return GW::Map::GetIsInCinematic();
    }

    bool SkipCinematic()
    {
        return GW::Map::SkipCinematic();
    }

    bool EnterChallenge()
    {
        return GW::Map::EnterChallenge();
    }

    bool CancelEnterChallenge()
    {
        return GW::Map::CancelEnterChallenge();
    }
}
