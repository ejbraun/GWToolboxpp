#include <GWCA/stdafx.h>

#include <mutex>

#include <GWCA/GWCA.h>
#include <GWCA/GWCAVersion.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Utilities/Version.h>
#include <GWCA/Utilities/Debug.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/MemoryPatcher.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    std::recursive_mutex g_lifecycle_mutex;
    bool g_initialized = false;
    bool g_hooks_enabled = false;
    std::vector<GW::Internal::ModuleReadiness> g_module_readiness;
    std::vector<GW::Internal::ModuleInitialization> g_attempted_modules;

    bool RunModuleInitializers(std::span<const GW::Internal::ModuleInitialization> initializers)
    {
        g_module_readiness.clear();
        g_attempted_modules.clear();
        g_module_readiness.reserve(initializers.size());
        g_attempted_modules.reserve(initializers.size());

        bool required_modules_ready = true;
        for (const auto& initializer : initializers) {
            GW::Internal::ModuleReadiness readiness{
                initializer.module && initializer.module->name
                    ? initializer.module->name : "<unnamed>",
                initializer.required,
                initializer.initialize != nullptr,
                !initializer.required && initializer.initialize == nullptr,
            };

            if (initializer.initialize) {
                // Record the attempt before calling into manager code so a partial
                // initialization, a false result, or an exception is still unwound.
                g_attempted_modules.push_back(initializer);
                try {
                    readiness.succeeded = initializer.initialize();
                } catch (...) {
                    readiness.succeeded = false;
                }
            } else if (!initializer.required) {
                readiness.succeeded = true;
            }

            if (!readiness.succeeded) {
                GWCA_ERR("GWCA manager initialization failed: %s", readiness.name.c_str());
                if (readiness.required) required_modules_ready = false;
            }
            g_module_readiness.push_back(std::move(readiness));
            // Continue after a failure to report the complete pinned-profile gap set.
            // The old initializer also invoked every manager; top-level hooks remain
            // disabled here, and every attempted manager is transactionally unwound.
        }
        return required_modules_ready;
    }

    void CleanupAttemptedModules()
    {
        // The frozen library tears managers down in registration order. Include the
        // failed manager itself because it may have created a subset of its hooks.
        for (const auto& initializer : g_attempted_modules) {
            if (!initializer.cleanup) continue;
            try {
                initializer.cleanup();
            } catch (...) {
                GWCA_ERR("GWCA manager cleanup failed: %s",
                    initializer.module && initializer.module->name
                        ? initializer.module->name : "<unnamed>");
            }
        }
        g_attempted_modules.clear();
    }
}

namespace GW::Internal {
    bool IsCoreInitialized()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        return g_initialized;
    }

    bool InitializeModules()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        return RunModuleInitializers(ModuleInitializers());
    }

    void CleanupInitializedModules()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        CleanupAttemptedModules();
    }

    void ResetModuleReadiness()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        CleanupAttemptedModules();
        g_module_readiness.clear();
    }

    std::vector<ModuleReadiness> GetModuleReadiness()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        return g_module_readiness;
    }

    std::vector<std::string> GetFailedModuleNames()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        std::vector<std::string> failed;
        for (const auto& readiness : g_module_readiness) {
            if (!readiness.succeeded)
                failed.push_back(readiness.name);
        }
        return failed;
    }

    size_t GetFailedModuleCount()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        return static_cast<size_t>(std::count_if(
            g_module_readiness.begin(), g_module_readiness.end(),
            [](const ModuleReadiness& readiness) {
                return !readiness.succeeded;
            }));
    }
}

namespace GW {
    bool Initialize()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (g_initialized) return true;
        Internal::ResetModuleReadiness();

        Scanner::Initialize(GetModuleHandleW(nullptr));
        uintptr_t text_start = 0;
        uintptr_t text_end = 0;
        Scanner::GetSectionAddressRange(ScannerSection::Section_TEXT, &text_start, &text_end);
        if (!text_start || !text_end) return false;

        Hook::Initialize();
        if (!Internal::InitializeContexts()) {
            Hook::Deinitialize();
            Internal::ResetContexts();
            return false;
        }

        if (!Internal::InitializeModules()) {
            Internal::CleanupInitializedModules();
            Internal::ResetContexts();
            Hook::Deinitialize();
            return false;
        }
        GameThread::Enqueue(&Internal::CaptureGameContext, true);
        g_initialized = true;
        EnableHooks();
        return true;
    }

    void EnableHooks()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (!g_initialized || g_hooks_enabled) return;
        MemoryPatcher::EnableHooks();
        for (auto* module : Internal::Modules()) {
            if (module && module->enable_hooks) module->enable_hooks();
        }
        g_hooks_enabled = true;
    }

    void DisableHooks()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (!g_hooks_enabled) return;
        for (auto* module : Internal::Modules()) {
            if (module && module->disable_hooks) module->disable_hooks();
        }
        MemoryPatcher::DisableHooks();
        g_hooks_enabled = false;
    }

    void Terminate()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (!g_initialized) return;
        DisableHooks();
        for (size_t attempt = 0; attempt < 10 && Hook::GetInHookCount() > 0; ++attempt)
            Sleep(16);
        if (Hook::GetInHookCount() > 0)
            FatalAssert("Hook::GetInHookCount() == 0", __FILE__, __LINE__, __FUNCTION__);

        Internal::CleanupInitializedModules();
        Internal::ResetContexts();
        Hook::Deinitialize();
        g_initialized = false;
    }
}

namespace GW::Internal::Test {
    bool InitializeModulesForTest(const ModuleInitialization* initializers, const size_t count)
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (g_initialized || (!initializers && count)) return false;
        return RunModuleInitializers(
            std::span<const ModuleInitialization>(initializers, count));
    }

    void CleanupInitializedModulesForTest()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (!g_initialized) CleanupAttemptedModules();
    }

    void ResetModuleReadinessForTest()
    {
        const std::scoped_lock lock(g_lifecycle_mutex);
        if (g_initialized) return;
        CleanupAttemptedModules();
        g_module_readiness.clear();
    }
}

extern "C" {
    GWCA_API const char* GWCAVersion = GWCA_VERSION;
}

extern "C" uint32_t gwca_abi_version()
{
    return GWCA_ABI_VERSION;
}
