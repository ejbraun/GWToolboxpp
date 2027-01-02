#pragma once

#include <cstddef>
#include <cstdint>

#include <Windows.h>

namespace GW {
    struct Agent;
    struct HookStatus;
    namespace Internal { struct ModuleInitialization; }
    namespace UI { enum class UIMessage : uint32_t; }
    namespace Packet::StoC { struct PacketBase; }
}

namespace GW::Internal::Test {
    bool InitializeModulesForTest(const ModuleInitialization* initializers, size_t count);
    void CleanupInitializedModulesForTest();
    void ResetModuleReadinessForTest();

    BOOL DispatchFreeLibraryForTest(HMODULE module, BOOL (WINAPI* original)(HMODULE));
    size_t GetFreeLibraryCallbackCountForTest();

    bool InitializeGameThread();
    void DispatchGameThread();
    void ShutdownGameThread();
    void DispatchEvent(uint32_t id, void* data, uint32_t size);
    void DispatchTarget(Agent** agents, uint32_t count, HookStatus* status, uint32_t manual, uint32_t automatic,
                        void (__cdecl* select)(uint32_t, uint32_t));

    struct StoCHandler {
        void* packet_template;
        uint32_t field_count;
        bool (__cdecl* handler)(Packet::StoC::PacketBase*);
    };

    void AttachStoCHandlers(StoCHandler* handlers, size_t count);
    bool DispatchStoC(Packet::StoC::PacketBase* packet);
    void DetachStoCHandlers();

    void SetUIMessageHandlerForTest(void (__cdecl* handler)(UI::UIMessage, void*, void*));
    void InitializeUIUnloadTrackingForTest();
    void ShutdownUIUnloadTrackingForTest();
    size_t CountUICallbacksForEntryForTest(HookEntry* entry);
    size_t CountOwnedUIEntriesForTest(HMODULE module);
}
