#include <GWCA/stdafx.h>

#include <MinHook.h>

#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    std::atomic_int g_initialize_count = 0;
    std::atomic_int g_active_hook_count = 0;
}

namespace GW::Hook {
    void Initialize()
    {
        g_initialize_count.fetch_add(1, std::memory_order_acq_rel);
        MH_Initialize();
    }

    void Deinitialize()
    {
        if (g_initialize_count.fetch_sub(1, std::memory_order_acq_rel) == 1) MH_Uninitialize();
    }

    void EnableHooks(HookTarget target)
    {
        MH_EnableHook(reinterpret_cast<void*>(target.value));
    }

    void DisableHooks(HookTarget target)
    {
        MH_DisableHook(reinterpret_cast<void*>(target.value));
    }

    int CreateHook(void** target, HookTarget detour, void** trampoline)
    {
        if (!target || !*target) return -1;
        if (const auto function = Scanner::FunctionFromNearCall(reinterpret_cast<uintptr_t>(*target), false))
            *target = reinterpret_cast<void*>(function);
        return static_cast<int>(MH_CreateHook(*target, reinterpret_cast<void*>(detour.value), trampoline));
    }

    void RemoveHook(HookTarget target)
    {
        if (target) MH_RemoveHook(reinterpret_cast<void*>(target.value));
    }

    void EnterHook()
    {
        g_active_hook_count.fetch_add(1, std::memory_order_acq_rel);
    }

    void LeaveHook()
    {
        g_active_hook_count.fetch_sub(1, std::memory_order_acq_rel);
    }

    int GetInHookCount()
    {
        return g_active_hook_count.load(std::memory_order_acquire);
    }
}
