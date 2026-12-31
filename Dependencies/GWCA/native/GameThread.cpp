#include <GWCA/stdafx.h>

#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/EventMgr.h>

#include <memory>

#include "Internal.h"
#include "TestSeams.h"

namespace {
    using GW::EventMgr::EventID;

    struct CallbackEntry {
        int altitude;
        GW::HookEntry* entry;
        GW::GameThread::GameThreadCallback callback;
    };

    CRITICAL_SECTION g_lock = {};
    bool g_lock_initialized = false;
    bool g_initialized = false;
    std::atomic_bool g_in_game_thread = false;
    std::vector<std::function<void()>> g_pending;
    std::shared_ptr<std::vector<CallbackEntry>> g_callbacks = std::make_shared<std::vector<CallbackEntry>>();
    GW::HookEntry g_render_finished;

    std::vector<CallbackEntry>& MutableCallbacks()
    {
        // A callback may change the list while the current frame is iterating it.
        if (g_callbacks.use_count() > 1)
            g_callbacks = std::make_shared<std::vector<CallbackEntry>>(*g_callbacks);
        return *g_callbacks;
    }

    void EnsureLock()
    {
        if (!g_lock_initialized) {
            InitializeCriticalSection(&g_lock);
            g_lock_initialized = true;
        }
    }

    void Dispatch()
    {
        if (!g_initialized) return;
        EnterCriticalSection(&g_lock);
        g_in_game_thread.store(true, std::memory_order_release);
        auto executing = std::move(g_pending);
        g_pending.clear();
        for (auto& call : executing) {
            if (call) call();
        }

        GW::HookStatus status;
        const auto callbacks = g_callbacks;
        for (const auto& callback : *callbacks) {
            if (callback.callback) callback.callback(&status);
            ++status.altitude;
        }
        g_in_game_thread.store(false, std::memory_order_release);
        LeaveCriticalSection(&g_lock);
    }
}

namespace GW::Internal {
    bool InitializeGameThread()
    {
        EnsureLock();
        g_initialized = true;
        return true;
    }

    void ExitGameThread()
    {
        if (!g_lock_initialized) return;
        EnterCriticalSection(&g_lock);
        DisableGameThreadHooks();
        GameThread::ClearCalls();
        g_initialized = false;
        LeaveCriticalSection(&g_lock);
        DeleteCriticalSection(&g_lock);
        g_lock_initialized = false;
    }

    void EnableGameThreadHooks()
    {
        if (!g_initialized) return;
        EnterCriticalSection(&g_lock);
        EventMgr::RegisterEventCallback(&g_render_finished, EventID::kRenderFinished,
            [](HookStatus*, EventID, void*, uint32_t) { Dispatch(); }, -0x8000);
        LeaveCriticalSection(&g_lock);
    }

    void DisableGameThreadHooks()
    {
        if (!g_initialized) return;
        EnterCriticalSection(&g_lock);
        EventMgr::RemoveEventCallback(&g_render_finished, EventID::kRenderFinished);
        LeaveCriticalSection(&g_lock);
    }
}

namespace GW::GameThread {
    void EnableHooks()
    {
        Internal::EnableGameThreadHooks();
    }

    void ClearCalls()
    {
        if (!g_initialized) return;
        EnterCriticalSection(&g_lock);
        g_pending.clear();
        MutableCallbacks().clear();
        LeaveCriticalSection(&g_lock);
    }

    bool TryEnqueue(std::function<void()> function, bool force_enqueue)
    {
        if (!function || !g_initialized) return false;
        EnterCriticalSection(&g_lock);
        if (!force_enqueue && g_in_game_thread.load(std::memory_order_acquire)) function();
        else g_pending.push_back(std::move(function));
        LeaveCriticalSection(&g_lock);
        return true;
    }

    bool TryRegisterGameThreadCallback(HookEntry* entry, const GameThreadCallback& callback, int altitude)
    {
        if (!entry || !callback || !g_initialized) return false;
        EnterCriticalSection(&g_lock);
        auto& callbacks = MutableCallbacks();
        std::erase_if(callbacks, [entry](const CallbackEntry& current) { return current.entry == entry; });
        const auto insertion = std::find_if(callbacks.begin(), callbacks.end(), [altitude](const CallbackEntry& current) {
            return current.altitude > altitude;
        });
        callbacks.insert(insertion, CallbackEntry{altitude, entry, callback});
        LeaveCriticalSection(&g_lock);
        return true;
    }

    bool TryRemoveGameThreadCallback(HookEntry* entry)
    {
        if (!g_initialized) return false;
        EnterCriticalSection(&g_lock);
        auto& callbacks = MutableCallbacks();
        const auto removed = std::erase_if(callbacks, [entry](const CallbackEntry& current) { return current.entry == entry; });
        LeaveCriticalSection(&g_lock);
        return removed != 0;
    }

    void Enqueue(std::function<void()> function, bool force_enqueue)
    {
        TryEnqueue(std::move(function), force_enqueue);
    }

    void RegisterGameThreadCallback(HookEntry* entry, const GameThreadCallback& callback, int altitude)
    {
        TryRegisterGameThreadCallback(entry, callback, altitude);
    }

    void RemoveGameThreadCallback(HookEntry* entry)
    {
        TryRemoveGameThreadCallback(entry);
    }

    bool IsInGameThread()
    {
        if (!g_initialized) return false;
        EnterCriticalSection(&g_lock);
        const bool result = g_in_game_thread.load(std::memory_order_acquire);
        LeaveCriticalSection(&g_lock);
        return result;
    }
}

namespace GW::Internal::Test {
    bool InitializeGameThread()
    {
        return Internal::InitializeGameThread();
    }

    void DispatchGameThread()
    {
        Dispatch();
    }

    void ShutdownGameThread()
    {
        Internal::ExitGameThread();
    }
}

extern "C" {
    void Enqueue(GW_GameThreadCallback callback, bool force_enqueue)
    {
        GW::GameThread::Enqueue(callback ? std::function<void()>(callback) : std::function<void()>(), force_enqueue);
    }

    bool IsInGameThread()
    {
        return GW::GameThread::IsInGameThread();
    }

    void RegisterGameThreadCallback(GW::HookEntry* entry, GW_GameThreadHookCallback callback, int altitude)
    {
        GW::GameThread::RegisterGameThreadCallback(entry,
            [callback](GW::HookStatus* status) { if (callback) callback(status); }, altitude);
    }

    void RemoveGameThreadCallback(GW::HookEntry* entry)
    {
        GW::GameThread::RemoveGameThreadCallback(entry);
    }
}
