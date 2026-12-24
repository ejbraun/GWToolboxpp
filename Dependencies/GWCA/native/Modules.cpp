#include <GWCA/stdafx.h>

#include <array>

#include <GWCA/Managers/Module.h>

#include "Internal.h"

namespace {
    void InitMemory() { (void)GW::Internal::InitializeMemoryMgr(); }
    void InitGameThread() { (void)GW::Internal::InitializeGameThread(); }
    void InitRender() { (void)GW::Internal::InitializeRender(); }
    void InitUI() { (void)GW::Internal::InitializeUI(); }
    void InitCamera() { (void)GW::Internal::InitializeCamera(); }
    void InitAgent() { (void)GW::Internal::InitializeAgent(); }
    void InitStoC() { (void)GW::Internal::InitializeStoC(); }
    void InitEffects() { (void)GW::Internal::InitializeEffects(); }
    void InitEvents() { (void)GW::Internal::InitializeEvents(); }
    void InitMap() { (void)GW::Internal::InitializeMap(); }
    void InitChat() { (void)GW::Internal::InitializeChat(); }
    void InitParty() { (void)GW::Internal::InitializeParty(); }
    void InitItem() { (void)GW::Internal::InitializeItem(); }
    void InitPlayer() { (void)GW::Internal::InitializePlayer(); }
    void InitFriendList() { (void)GW::Internal::InitializeFriendList(); }
    void InitMerchant() { (void)GW::Internal::InitializeMerchant(); }
    void InitSkillbar() { (void)GW::Internal::InitializeSkillbar(); }
    void InitQuest() { (void)GW::Internal::InitializeQuest(); }
}

namespace GW {
    Module MemoryMgrModule = {"MemoryMgr", nullptr, &InitMemory,
        &Internal::ExitMemoryMgr, &Internal::EnableMemoryMgrHooks, &Internal::DisableMemoryMgrHooks};
    Module GameThreadModule = {"GameThread", nullptr, &InitGameThread, &Internal::ExitGameThread,
        &Internal::EnableGameThreadHooks, &Internal::DisableGameThreadHooks};
    Module RenderModule = {"Render", nullptr, &InitRender, &Internal::ExitRender,
        &Internal::EnableRenderHooks, &Internal::DisableRenderHooks};
    Module UIModule = {"UI", nullptr, &InitUI, &Internal::ExitUI, &Internal::EnableUIHooks, &Internal::DisableUIHooks};
    Module CameraModule = {"Camera", nullptr, &InitCamera, &Internal::ExitCamera,
        &Internal::EnableCameraHooks, &Internal::DisableCameraHooks};
    Module AgentModule = {"Agent", nullptr, &InitAgent, &Internal::ExitAgent,
        &Internal::EnableAgentHooks, &Internal::DisableAgentHooks};
    Module MapModule = {"Map", nullptr, &InitMap, &Internal::ExitMap,
        &Internal::EnableMapHooks, &Internal::DisableMapHooks};
    Module ChatModule = {"Chat", nullptr, &InitChat, &Internal::ExitChat,
        &Internal::EnableChatHooks, &Internal::DisableChatHooks};
    Module ItemModule = {"Item", nullptr, &InitItem, &Internal::ExitItem,
        &Internal::EnableItemHooks, &Internal::DisableItemHooks};
    Module StoCModule = {"StoC", nullptr, &InitStoC, &Internal::ExitStoC,
        &Internal::EnableStoCHooks, &Internal::DisableStoCHooks};
    Module GuildModule = {"Guild", nullptr, nullptr, nullptr, nullptr, nullptr};
    Module PartyModule = {"Party", nullptr, &InitParty, &Internal::ExitParty,
        &Internal::EnablePartyHooks, &Internal::DisablePartyHooks};
    Module TradeModule = {"Trade", nullptr, nullptr, nullptr, nullptr, nullptr};
    Module EffectModule = {"Effect", nullptr, &InitEffects, &Internal::ExitEffects, nullptr, nullptr};
    Module PlayerModule = {"Player", nullptr, &InitPlayer, nullptr, nullptr, nullptr};
    Module MerchantModule = {"Merchant", nullptr, &InitMerchant, &Internal::ExitMerchant,
        &Internal::EnableMerchantHooks, &Internal::DisableMerchantHooks};
    Module SkillbarModule = {"Skillbar", nullptr, &InitSkillbar, &Internal::ExitSkillbar,
        &Internal::EnableSkillbarHooks, &Internal::DisableSkillbarHooks};
    Module FriendListModule = {"FriendList", nullptr, &InitFriendList, &Internal::ExitFriendList,
        &Internal::EnableFriendListHooks, &Internal::DisableFriendListHooks};
    Module QuestModule = {"Quest", nullptr, &InitQuest, &Internal::ExitQuest,
        &Internal::EnableQuestHooks, &Internal::DisableQuestHooks};

    Module EventMgrModule = {"EventMgr", nullptr, &InitEvents, &Internal::ExitEvents,
        &Internal::EnableEventHooks, &Internal::DisableEventHooks};

    // The frame descriptor is retained for source/link compatibility outside the lifecycle.
    Module FrameModule = {"Frame", nullptr, nullptr, nullptr, nullptr, nullptr};
}

namespace GW::Internal {
    std::span<Module* const> Modules()
    {
        static constexpr std::array modules = {
            &MemoryMgrModule,
            &GameThreadModule,
            &RenderModule,
            &UIModule,
            &CameraModule,
            &AgentModule,
            &MapModule,
            &ChatModule,
            &ItemModule,
            &StoCModule,
            &GuildModule,
            &PartyModule,
            &TradeModule,
            &EffectModule,
            &PlayerModule,
            &MerchantModule,
            &SkillbarModule,
            &EventMgrModule,
            &FriendListModule,
            &QuestModule,
        };
        return modules;
    }

    std::span<const ModuleInitialization> ModuleInitializers()
    {
        // Toolbox needs the frame events, render and UI callbacks to complete startup and shutdown.
        // Player has private cleanup because its public module has no exit slot.
        static constexpr std::array initializers = {
            ModuleInitialization{&MemoryMgrModule, &InitializeMemoryMgr, &ExitMemoryMgr, false},
            ModuleInitialization{&GameThreadModule, &InitializeGameThread, &ExitGameThread, true},
            ModuleInitialization{&RenderModule, &InitializeRender, &ExitRender, true},
            ModuleInitialization{&UIModule, &InitializeUI, &ExitUI, true},
            ModuleInitialization{&CameraModule, &InitializeCamera, &ExitCamera, false},
            ModuleInitialization{&AgentModule, &InitializeAgent, &ExitAgent, false},
            ModuleInitialization{&MapModule, &InitializeMap, &ExitMap, false},
            ModuleInitialization{&ChatModule, &InitializeChat, &ExitChat, false},
            ModuleInitialization{&ItemModule, &InitializeItem, &ExitItem, false},
            ModuleInitialization{&StoCModule, &InitializeStoC, &ExitStoC, false},
            ModuleInitialization{&GuildModule, nullptr, nullptr, false},
            ModuleInitialization{&PartyModule, &InitializeParty, &ExitParty, false},
            ModuleInitialization{&TradeModule, nullptr, nullptr, false},
            ModuleInitialization{&EffectModule, &InitializeEffects, &ExitEffects, false},
            ModuleInitialization{&PlayerModule, &InitializePlayer, &ExitPlayer, false},
            ModuleInitialization{&MerchantModule, &InitializeMerchant, &ExitMerchant, false},
            ModuleInitialization{&SkillbarModule, &InitializeSkillbar, &ExitSkillbar, false},
            ModuleInitialization{&EventMgrModule, &InitializeEvents, &ExitEvents, true},
            ModuleInitialization{&FriendListModule, &InitializeFriendList, &ExitFriendList, false},
            ModuleInitialization{&QuestModule, &InitializeQuest, &ExitQuest, false},
        };
        return initializers;
    }
}

static_assert(sizeof(GW::Module) == 24);
