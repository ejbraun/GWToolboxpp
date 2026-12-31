#include <GWCA/stdafx.h>

#include <atomic>
#include <intrin.h>

#include <GWCA/Context/AccountContext.h>
#include <GWCA/Context/AgentContext.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/GameplayContext.h>
#include <GWCA/Context/GuildContext.h>
#include <GWCA/Context/ItemContext.h>
#include <GWCA/Context/MapContext.h>
#include <GWCA/Context/PartyContext.h>
#include <GWCA/Context/PreGameContext.h>
#include <GWCA/Context/TradeContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"
#include "ResolverData.h"

namespace {
    std::atomic<GW::GameContext*> g_game_context = nullptr;
    GW::GameplayContext** g_gameplay_context = nullptr;
    GW::PreGameContext** g_pregame_context = nullptr;
    GW::Array<GW::CharacterInformation>* g_available_chars = nullptr;

    template <typename T>
    T* ResolveData(uintptr_t operand)
    {
        if (!operand) return nullptr;
        const auto location = *reinterpret_cast<uintptr_t*>(operand);
        return GW::Scanner::IsValidPtr(location, GW::ScannerSection::Section_DATA)
            ? reinterpret_cast<T*>(location) : nullptr;
    }
}

namespace GW::Internal {
    bool InitializeContexts()
    {
        const auto gameplay = ResolverData::kAssertions[0];
        g_gameplay_context = ResolveData<GameplayContext*>(
            Scanner::FindAssertion(gameplay.file, gameplay.message, gameplay.line, gameplay.offset));

        const auto pregame = ResolverData::kAssertions[1];
        g_pregame_context = ResolveData<PreGameContext*>(
            Scanner::FindAssertion(pregame.file, pregame.message, pregame.line, pregame.offset));

        g_available_chars = ResolveData<Array<CharacterInformation>>(
            Scanner::Find(ResolverData::kAvailableCharsPattern, ResolverData::kAvailableCharsMask,
                2, ScannerSection::Section_TEXT));

        return Scanner::GetGameTlsIndex() != TLS_OUT_OF_INDEXES
            && g_gameplay_context && g_pregame_context && g_available_chars;
    }

    void CaptureGameContext()
    {
        // GWCA 4.8.5.0 reads the third entry of the game's static TLS block on its game thread.
        const auto index = Scanner::GetGameTlsIndex();
        const auto slots = reinterpret_cast<uintptr_t*>(__readfsdword(0x2c));
        if (index == TLS_OUT_OF_INDEXES || !slots || !slots[index]) return;
        g_game_context = *reinterpret_cast<GameContext**>(slots[index] + 8);
    }

    void ResetContexts()
    {
        g_game_context = nullptr;
        g_gameplay_context = nullptr;
        g_pregame_context = nullptr;
        g_available_chars = nullptr;
    }
}

namespace GW {
    GameContext* GetGameContext()
    {
        return g_game_context.load();
    }
    GameplayContext* GetGameplayContext() { return g_gameplay_context ? *g_gameplay_context : nullptr; }
    PreGameContext* GetPreGameContext() { return g_pregame_context ? *g_pregame_context : nullptr; }
    Array<CharacterInformation>* GetAvailableChars() { return g_available_chars; }

    AccountContext* GetAccountContext() { const auto context = GetGameContext(); return context ? context->account : nullptr; }
    AgentContext* GetAgentContext() { const auto context = GetGameContext(); return context ? context->agent : nullptr; }
    CharContext* GetCharContext() { const auto context = GetGameContext(); return context ? context->character : nullptr; }
    GuildContext* GetGuildContext() { const auto context = GetGameContext(); return context ? context->guild : nullptr; }
    ItemContext* GetItemContext() { const auto context = GetGameContext(); return context ? context->items : nullptr; }
    MapContext* GetMapContext() { const auto context = GetGameContext(); return context ? context->map : nullptr; }
    PartyContext* GetPartyContext() { const auto context = GetGameContext(); return context ? context->party : nullptr; }
    TradeContext* GetTradeContext() { const auto context = GetGameContext(); return context ? context->trade : nullptr; }
    WorldContext* GetWorldContext() { const auto context = GetGameContext(); return context ? context->world : nullptr; }
}

extern "C" void* GetAvailableChars()
{
    return GW::GetAvailableChars();
}
