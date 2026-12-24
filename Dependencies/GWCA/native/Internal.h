#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <GWCA/Managers/Module.h>

namespace GW::Internal {
    enum class ResolverConfidence : uint8_t {
        ConfirmedCurrent,
        Ambiguous,
    };

    struct PatternResolver {
        const char* symbol;
        const char* pattern;
        const char* mask;
        int offset;
        uint8_t section;
        ResolverConfidence confidence;
    };

    struct AssertionResolver {
        const char* symbol;
        const char* file;
        const char* message;
        uint32_t line;
        int offset;
        ResolverConfidence confidence;
    };

    // Parallel lifecycle metadata keeps the public Module ABI frozen while allowing
    // the core to observe initialization failures and use private rollback helpers.
    struct ModuleInitialization {
        Module* module;
        bool (*initialize)();
        void (*cleanup)();
        bool required;
    };

    struct ModuleReadiness {
        std::string name;
        bool required;
        bool attempted;
        bool succeeded;
    };

    std::span<Module* const> Modules();
    std::span<const ModuleInitialization> ModuleInitializers();
    bool InitializeModules();
    void CleanupInitializedModules();
    void ResetModuleReadiness();
    std::vector<ModuleReadiness> GetModuleReadiness();
    std::vector<std::string> GetFailedModuleNames();
    size_t GetFailedModuleCount();
    bool InitializeContexts();
    void CaptureGameContext();
    void ResetContexts();
    bool IsCoreInitialized();

    bool InitializeGameThread();
    void ExitGameThread();
    void EnableGameThreadHooks();
    void DisableGameThreadHooks();
    bool InitializeMemoryMgr();
    void ExitMemoryMgr();
    void EnableMemoryMgrHooks();
    void DisableMemoryMgrHooks();

    bool InitializeRender();
    void ExitRender();
    void EnableRenderHooks();
    void DisableRenderHooks();

    bool InitializeUI();
    void ExitUI();
    void EnableUIHooks();
    void DisableUIHooks();

    bool InitializeCamera();
    void ExitCamera();
    void EnableCameraHooks();
    void DisableCameraHooks();

    bool InitializeAgent();
    void ExitAgent();
    void EnableAgentHooks();
    void DisableAgentHooks();

    bool InitializeStoC();
    void ExitStoC();
    void EnableStoCHooks();
    void DisableStoCHooks();

    bool InitializeEffects();
    void ExitEffects();

    bool InitializeEvents();
    void ExitEvents();
    void EnableEventHooks();
    void DisableEventHooks();

    bool InitializeMap();
    void ExitMap();
    void EnableMapHooks();
    void DisableMapHooks();

    bool InitializeChat();
    void ExitChat();
    void EnableChatHooks();
    void DisableChatHooks();

    bool InitializeParty();
    void ExitParty();
    void EnablePartyHooks();
    void DisablePartyHooks();

    bool InitializeItem();
    void ExitItem();
    void EnableItemHooks();
    void DisableItemHooks();

    bool InitializePlayer();
    void ExitPlayer();

    bool InitializeFriendList();
    void ExitFriendList();
    void EnableFriendListHooks();
    void DisableFriendListHooks();

    bool InitializeMerchant();
    void ExitMerchant();
    void EnableMerchantHooks();
    void DisableMerchantHooks();

    bool InitializeSkillbar();
    void ExitSkillbar();
    void EnableSkillbarHooks();
    void DisableSkillbarHooks();

    bool InitializeQuest();
    void ExitQuest();
    void EnableQuestHooks();
    void DisableQuestHooks();
}
