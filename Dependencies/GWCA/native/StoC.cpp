#include <GWCA/stdafx.h>

#include <array>

#include <GWCA/GameContainers/Array.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"
#include "ResolverData.h"
#include "TestSeams.h"

namespace {
    constexpr size_t kHandlerCount = 0x1e8;

    using Handler = GW::Internal::Test::StoCHandler;
    using HandlerLookup = void* (__cdecl*)(uint32_t, uint32_t);
    struct CallbackEntry {
        int altitude;
        GW::HookEntry* entry;
        GW::StoC::PacketCallback callback;
    };

    CRITICAL_SECTION g_lock = {};
    bool g_initialized = false;
    bool g_enabled = false;
    Handler* g_handlers = nullptr;
    size_t g_handler_count = 0;
    HandlerLookup g_handler_lookup = nullptr;
    std::array<Handler, kHandlerCount> g_backup = {};
    std::vector<std::vector<CallbackEntry>> g_callbacks;

    bool __cdecl Dispatch(GW::Packet::StoC::PacketBase* packet)
    {
        if (!packet || packet->header >= g_handler_count || packet->header >= kHandlerCount) return false;
        const auto header = packet->header;
        GW::Hook::EnterHook();
        EnterCriticalSection(&g_lock);
        const auto callbacks = header < g_callbacks.size() ? g_callbacks[header] : std::vector<CallbackEntry>{};
        const auto original = g_backup[header].handler;
        LeaveCriticalSection(&g_lock);

        GW::HookStatus status;
        for (const auto& callback : callbacks) {
            if (callback.altitude > 0) break;
            if (callback.callback) callback.callback(&status, packet);
            ++status.altitude;
        }
        if (!status.blocked && original) original(packet);
        for (const auto& callback : callbacks) {
            if (callback.altitude <= 0) continue;
            if (callback.callback) callback.callback(&status, packet);
            ++status.altitude;
        }
        GW::Hook::LeaveHook();
        return true;
    }

    void RestoreHandler(uint32_t header)
    {
        if (g_handlers && header < g_handler_count && header < kHandlerCount)
            g_handlers[header].handler = g_backup[header].handler;
    }

    void PatchHandler(uint32_t header)
    {
        if (!g_handlers || header >= g_handler_count || header >= kHandlerCount) return;
        if (header < g_callbacks.size() && !g_callbacks[header].empty()) g_handlers[header].handler = &Dispatch;
    }

    void AcquireHandlerTable()
    {
        if (!g_initialized || !g_handler_lookup) return;

        // The legacy DLL walks the same client tree to find key {0, 0}; the resolved
        // lookup routine is the tree's evidence-backed equivalent and returns that node.
        const auto node = static_cast<uint8_t*>(g_handler_lookup(0, 0));
        auto* handlers = node
            ? reinterpret_cast<GW::BaseArray<Handler>*>(node + 0x2c)
            : nullptr;
        if (!handlers || !handlers->valid() || !handlers->m_buffer
            || handlers->m_size != kHandlerCount || handlers->m_capacity < handlers->m_size)
            return;

        EnterCriticalSection(&g_lock);
        g_handlers = handlers->m_buffer;
        g_handler_count = handlers->m_size;
        LeaveCriticalSection(&g_lock);
        GW::Internal::EnableStoCHooks();
    }
}

namespace GW::Internal {
    bool InitializeStoC()
    {
        if (!g_initialized) {
            InitializeCriticalSection(&g_lock);
            g_initialized = true;
        }
        if (!g_handler_lookup) {
            const auto target = Scanner::Find(ResolverData::kStoCHandlerLookupPattern,
                ResolverData::kStoCHandlerLookupMask, -0xb, ScannerSection::Section_TEXT);
            if (target && Scanner::IsValidPtr(target, ScannerSection::Section_TEXT))
                g_handler_lookup = reinterpret_cast<HandlerLookup>(target);
        }
        if (g_handler_lookup)
            GameThread::Enqueue(&AcquireHandlerTable, true);
        return g_handler_lookup != nullptr;
    }

    void ExitStoC()
    {
        if (!g_initialized) return;
        DisableStoCHooks();
        EnterCriticalSection(&g_lock);
        g_callbacks.clear();
        g_handlers = nullptr;
        g_handler_count = 0;
        g_handler_lookup = nullptr;
        g_backup = {};
        LeaveCriticalSection(&g_lock);
        DeleteCriticalSection(&g_lock);
        g_initialized = false;
    }

    void EnableStoCHooks()
    {
        if (!g_initialized || !g_handlers || g_handler_count != kHandlerCount || g_enabled) return;
        EnterCriticalSection(&g_lock);
        std::copy_n(g_handlers, kHandlerCount, g_backup.begin());
        g_enabled = true;
        for (uint32_t header = 0; header < kHandlerCount; ++header) PatchHandler(header);
        LeaveCriticalSection(&g_lock);
    }

    void DisableStoCHooks()
    {
        if (!g_initialized || !g_enabled) return;
        EnterCriticalSection(&g_lock);
        for (uint32_t header = 0; header < g_handler_count && header < kHandlerCount; ++header)
            RestoreHandler(header);
        g_enabled = false;
        LeaveCriticalSection(&g_lock);
    }
}

namespace GW::StoC {
    bool RegisterPacketCallback(HookEntry* entry, uint32_t header, const PacketCallback& callback, int altitude)
    {
        if (!entry || !callback || header >= kHandlerCount) return false;
        if (!g_initialized) Internal::InitializeStoC();
        EnterCriticalSection(&g_lock);
        if (g_callbacks.size() <= header) g_callbacks.resize(static_cast<size_t>(header) + 1);
        auto& callbacks = g_callbacks[header];
        std::erase_if(callbacks, [entry](const CallbackEntry& current) { return current.entry == entry; });
        const auto insertion = std::find_if(callbacks.begin(), callbacks.end(), [altitude](const CallbackEntry& current) {
            return current.altitude > altitude;
        });
        callbacks.insert(insertion, CallbackEntry{altitude, entry, callback});
        if (g_enabled) PatchHandler(header);
        const bool attached = g_enabled && g_handlers && header < g_handler_count;
        LeaveCriticalSection(&g_lock);
        return attached;
    }

    bool RegisterPostPacketCallback(HookEntry* entry, uint32_t header, const PacketCallback& callback)
    {
        return RegisterPacketCallback(entry, header, callback, 0x8000);
    }

    size_t RemoveCallback(uint32_t header, HookEntry* entry)
    {
        if (!g_initialized || header >= g_callbacks.size()) return 0;
        EnterCriticalSection(&g_lock);
        auto& callbacks = g_callbacks[header];
        const auto found = std::find_if(callbacks.begin(), callbacks.end(), [entry](const CallbackEntry& current) {
            return current.entry == entry;
        });
        const size_t removed = found == callbacks.end() ? 0 : 1;
        if (found != callbacks.end()) callbacks.erase(found);
        LeaveCriticalSection(&g_lock);
        return removed;
    }

    size_t RemoveCallbacks(HookEntry* entry)
    {
        if (!g_initialized) return 0;
        size_t removed = 0;
        EnterCriticalSection(&g_lock);
        for (uint32_t header = 0; header < g_callbacks.size(); ++header) {
            auto& callbacks = g_callbacks[header];
            const auto old_size = callbacks.size();
            std::erase_if(callbacks, [entry](const CallbackEntry& current) { return current.entry == entry; });
            removed += old_size - callbacks.size();
        }
        LeaveCriticalSection(&g_lock);
        return removed;
    }

    void RemovePostCallback(uint32_t header, HookEntry* entry)
    {
        RemoveCallback(header, entry);
    }

    bool EmulatePacket(Packet::StoC::PacketBase* packet)
    {
        if (!packet || !g_initialized || packet->header >= g_handler_count || packet->header >= kHandlerCount)
            return false;
        EnterCriticalSection(&g_lock);
        const auto original = g_backup[packet->header].handler;
        if (original) original(packet);
        LeaveCriticalSection(&g_lock);
        return original != nullptr;
    }
}

namespace GW::Internal::Test {
    void AttachStoCHandlers(StoCHandler* handlers, size_t count)
    {
        if (!g_initialized) Internal::InitializeStoC();
        Internal::DisableStoCHooks();
        EnterCriticalSection(&g_lock);
        g_handlers = handlers;
        g_handler_count = std::min(count, kHandlerCount);
        LeaveCriticalSection(&g_lock);
        Internal::EnableStoCHooks();
    }

    bool DispatchStoC(Packet::StoC::PacketBase* packet)
    {
        return Dispatch(packet);
    }

    void DetachStoCHandlers()
    {
        Internal::DisableStoCHooks();
        EnterCriticalSection(&g_lock);
        g_handlers = nullptr;
        g_handler_count = 0;
        LeaveCriticalSection(&g_lock);
    }
}

static_assert(sizeof(GW::Internal::Test::StoCHandler) == 12);
