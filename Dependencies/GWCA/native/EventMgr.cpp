#include <GWCA/stdafx.h>

#include <mutex>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Managers/EventMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    struct CallbackEntry {
        int altitude;
        GW::HookEntry* entry;
        GW::EventMgr::EventCallback callback;
    };

    using GW::EventMgr::EventID;
    using Dispatch = uint32_t (__fastcall*)(void*, uintptr_t, uintptr_t, EventID, uint32_t, void*, uintptr_t);
    Dispatch g_dispatch = nullptr;
    Dispatch g_original = nullptr;
    std::recursive_mutex g_mutex;
    std::unordered_map<EventID, std::vector<CallbackEntry>> g_callbacks;

    uint32_t __fastcall OnDispatch(void* context, uintptr_t edx, uintptr_t arg, EventID event_id,
                                  uint32_t size, void* data, uintptr_t flags)
    {
        GW::Hook::EnterHook();
        std::vector<CallbackEntry> callbacks;
        {
            const std::scoped_lock lock(g_mutex);
            const auto found = g_callbacks.find(event_id);
            if (found != g_callbacks.end()) callbacks = found->second;
        }
        GW::HookStatus status;
        auto it = callbacks.begin();
        for (; it != callbacks.end() && it->altitude <= 0; ++it) {
            it->callback(&status, event_id, data, size);
            ++status.altitude;
        }
        const auto result = status.blocked || !g_original ? 1u : g_original(context, edx, arg, event_id, size, data, flags);
        for (; it != callbacks.end(); ++it) {
            it->callback(&status, event_id, data, size);
            ++status.altitude;
        }
        GW::Hook::LeaveHook();
        return result;
    }
}

namespace GW::Internal {
    bool InitializeEvents()
    {
        const auto assertion = Scanner::FindAssertion("EvtDispatch.cpp", "id < arrsize(m_handler)", 0, 0);
        const auto target = Scanner::ToFunctionStart(assertion, 0xfff);
        if (!Scanner::IsValidPtr(target, ScannerSection::Section_TEXT)) return false;
        g_dispatch = reinterpret_cast<Dispatch>(target);
        return Hook::CreateHook(&g_dispatch, &OnDispatch, &g_original) == 0;
    }

    void EnableEventHooks() { if (g_original) Hook::EnableHooks(g_dispatch); }
    void DisableEventHooks() { if (g_original) Hook::DisableHooks(g_dispatch); }

    void ExitEvents()
    {
        if (g_original) Hook::RemoveHook(g_dispatch);
        g_dispatch = nullptr;
        g_original = nullptr;
        const std::scoped_lock lock(g_mutex);
        g_callbacks.clear();
    }
}

namespace GW::EventMgr {
    void RegisterEventCallback(
        HookEntry* entry, EventID event_id, const EventCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_mutex);
        RemoveEventCallback(entry, event_id);
        auto& callbacks = g_callbacks[event_id];
        const auto insertion = std::find_if(callbacks.begin(), callbacks.end(), [altitude](const auto& current) {
            return current.altitude > altitude;
        });
        callbacks.insert(insertion, CallbackEntry{altitude, entry, callback});
    }

    void RemoveEventCallback(HookEntry* entry, EventID event_id)
    {
        const std::scoped_lock lock(g_mutex);
        if (event_id == EventID::kNone) {
            for (auto& [id, callbacks] : g_callbacks)
                std::erase_if(callbacks, [entry](const auto& current) { return current.entry == entry; });
            return;
        }
        const auto found = g_callbacks.find(event_id);
        if (found == g_callbacks.end()) return;
        std::erase_if(found->second, [entry](const auto& current) { return current.entry == entry; });
    }

    bool SendEventMessage(EventID event_id, void* data, uint32_t size)
    {
        const auto* game = GetGameContext();
        if (!g_dispatch || !game || !game->event) return false;
        auto* dispatcher = reinterpret_cast<uint8_t*>(game->event) + 0x1c;
        g_dispatch(dispatcher, 0, 0, event_id, size, data, 0);
        return true;
    }
}

namespace GW::Internal::Test {
    void DispatchEvent(uint32_t id, void* data, uint32_t size)
    {
        OnDispatch(nullptr, 0, 0, static_cast<EventMgr::EventID>(id), size, data, 0);
    }
}
