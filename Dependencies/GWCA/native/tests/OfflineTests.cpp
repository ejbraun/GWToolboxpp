#include <GWCA/stdafx.h>

#include <array>
#include <iostream>

#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Friendslist.h>
#include <GWCA/Managers/EventMgr.h>
#include <GWCA/Managers/FriendListMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/Module.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Packets/StoC.h>
#include <GWCA/Utilities/Version.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/Context/MapContext.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/Utilities/FileScanner.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/MemoryPatcher.h>

#include "Internal.h"
#include "ResolverData.h"
#include "TestSeams.h"

namespace {
    int g_failures = 0;
    int g_original_packets = 0;
    std::vector<int>* g_free_library_order = nullptr;
    std::vector<int>* g_module_lifecycle_order = nullptr;
    GW::HookEntry g_owned_ui_entry;
    GW::HookEntry g_first_free_library_entry;
    GW::HookEntry g_last_free_library_entry;
    GW::HookEntry g_leftover_free_library_entry;

    void Check(bool condition, const char* expression)
    {
        if (condition) return;
        ++g_failures;
        std::cerr << "FAILED: " << expression << '\n';
    }

#define CHECK(expression) Check(!!(expression), #expression)

    bool __cdecl OriginalPacketHandler(GW::Packet::StoC::PacketBase*)
    {
        ++g_original_packets;
        return true;
    }

    BOOL WINAPI OriginalFreeLibraryForTest(HMODULE)
    {
        if (g_free_library_order) g_free_library_order->push_back(4);
        return TRUE;
    }

    template <int Value, bool Result>
    bool RecordModuleInitialization()
    {
        if (g_module_lifecycle_order) g_module_lifecycle_order->push_back(Value);
        return Result;
    }

    template <int Value>
    void RecordModuleCleanup()
    {
        if (g_module_lifecycle_order) g_module_lifecycle_order->push_back(Value);
    }

    void TestLayouts()
    {
        static_assert(sizeof(void*) == 4);
        static_assert(sizeof(GW::Module) == 0x18);
        static_assert(sizeof(GW::UI::FrameRelation) == 0x28);
        static_assert(sizeof(GW::UI::Frame) == 0x1c8);
        static_assert(offsetof(GW::UI::Frame, frame_callbacks) == 0xa8);
        static_assert(offsetof(GW::UI::Frame, relation) == 0x128);
        static_assert(offsetof(GW::CharContext, language) == 0x230);
        static_assert(offsetof(GW::CharContext, observe_map_id) == 0x234);
        static_assert(offsetof(GW::CharContext, current_map_id) == 0x238);
        static_assert(sizeof(GW::ItemFormula) == 24);
        static_assert(sizeof(GW::Inventory) == 0xac);
        static_assert(sizeof(GW::PropsContext) == 0x228);
        static_assert(sizeof(GW::PlayerControlledCharacter) == 0x130);
        static_assert(offsetof(GW::PlayerControlledCharacter, flags) == 0x10c);
        static_assert(GAME_SMSG_JUMBO_MESSAGE == 0x190);
        static_assert(GAME_SMSG_INSTANCE_LOAD_SPAWN_POINT == 0x196);
        static_assert(GAME_SMSG_INSTANCE_LOAD_INFO == 0x19a);
        static_assert(sizeof(GW::Packet::StoC::InstanceLoadFile) == 36);
        static_assert(offsetof(GW::Packet::StoC::InstanceLoadFile, server_time) == 28);
        static_assert(sizeof(GW::Packet::StoC::InstanceLoadInfo) == 32);
        static_assert(offsetof(GW::Packet::StoC::InstanceLoadInfo, h001c) == 28);
        static_assert(static_cast<uint32_t>(GW::UI::UIMessage::kAgentSkillCancelled) == 0x10000023);
        static_assert(static_cast<uint32_t>(GW::UI::UIMessage::kAgentSkillInterrupted) == 0x10000026);
        static_assert(GAME_SMSG_PARTY_SEARCH_TYPE == 0x1e2);
        static_assert(static_cast<uint32_t>(GW::UI::UIMessage::kEquipItem) == 0x100001b1);
        static_assert(static_cast<uint32_t>(GW::UI::UIMessage::kSendChangeTarget) >= 0x30000000);
        CHECK(GW::AbiVersionMatches());
        static_assert(sizeof(GW::Internal::Test::StoCHandler) == 0x0c);
    }

    void TestModuleLifecycleWiring()
    {
        const auto modules = GW::Internal::Modules();
        const auto initializers = GW::Internal::ModuleInitializers();
        CHECK(modules.size() == 20);
        CHECK(initializers.size() == modules.size());
        for (size_t i = 0; i < (std::min)(modules.size(), initializers.size()); ++i) {
            CHECK(initializers[i].module == modules[i]);
            const std::string_view name = modules[i]->name;
            CHECK(initializers[i].required == (name == "GameThread" || name == "Render" || name == "UI" || name == "EventMgr"));
            if (!initializers[i].initialize) {
                CHECK(!initializers[i].required);
                CHECK(initializers[i].cleanup == nullptr);
            }
        }

        const auto find_module = [modules](const char* name) -> const GW::Module* {
            const auto found = std::find_if(modules.begin(), modules.end(), [name](const GW::Module* module) {
                return module && std::strcmp(module->name, name) == 0;
            });
            return found == modules.end() ? nullptr : *found;
        };
        const auto check_full_lifecycle = [&find_module](const char* name) {
            const auto* module = find_module(name);
            CHECK(module != nullptr);
            if (!module) return;
            CHECK(module->init_module != nullptr);
            CHECK(module->exit_module != nullptr);
            CHECK(module->enable_hooks != nullptr);
            CHECK(module->disable_hooks != nullptr);
        };

        check_full_lifecycle("MemoryMgr");
        check_full_lifecycle("EventMgr");
        check_full_lifecycle("Render");
        check_full_lifecycle("Camera");
        check_full_lifecycle("Agent");
        check_full_lifecycle("Item");
        check_full_lifecycle("Party");
        check_full_lifecycle("Skillbar");

        const auto player = std::find_if(initializers.begin(), initializers.end(), [](const auto& initializer) {
            return initializer.module && !std::strcmp(initializer.module->name, "Player");
        });
        CHECK(player != initializers.end());
        if (player != initializers.end()) {
            CHECK(player->initialize != nullptr);
            CHECK(player->cleanup != nullptr);
            CHECK(player->module->exit_module == nullptr);
        }
    }

    void TestModuleInitializationReadiness()
    {
        GW::Module alpha{"Alpha", nullptr, nullptr, nullptr, nullptr, nullptr};
        GW::Module required_failure{"RequiredFailure", nullptr, nullptr, nullptr, nullptr, nullptr};
        GW::Module gamma{"Gamma", nullptr, nullptr, nullptr, nullptr, nullptr};
        GW::Module optional_failure{"OptionalFailure", nullptr, nullptr, nullptr, nullptr, nullptr};

        const std::array initializers = {
            GW::Internal::ModuleInitialization{
                &alpha, &RecordModuleInitialization<1, true>, &RecordModuleCleanup<11>, true},
            GW::Internal::ModuleInitialization{
                &required_failure, &RecordModuleInitialization<2, false>, &RecordModuleCleanup<12>, true},
            GW::Internal::ModuleInitialization{
                &gamma, &RecordModuleInitialization<3, true>, &RecordModuleCleanup<13>, true},
            GW::Internal::ModuleInitialization{
                &optional_failure, &RecordModuleInitialization<4, false>, &RecordModuleCleanup<14>, false},
        };

        std::vector<int> order;
        g_module_lifecycle_order = &order;
        GW::Internal::Test::ResetModuleReadinessForTest();

        // A required failure is reported, but all initializers still run and their
        // successfully resolved portions remain available. This mirrors the frozen
        // manager traversal; cleanup happens only during an explicit termination.
        CHECK(!GW::Internal::Test::InitializeModulesForTest(
            initializers.data(), initializers.size()));
        CHECK(!GW::Internal::IsCoreInitialized());
        CHECK((order == std::vector<int>{1, 2, 3, 4}));

        const auto readiness = GW::Internal::GetModuleReadiness();
        CHECK(readiness.size() == initializers.size());
        if (readiness.size() == initializers.size()) {
            CHECK(readiness[0].attempted && readiness[0].succeeded && readiness[0].required);
            CHECK(readiness[1].attempted && !readiness[1].succeeded && readiness[1].required);
            CHECK(readiness[2].attempted && readiness[2].succeeded && readiness[2].required);
            CHECK(readiness[3].attempted && !readiness[3].succeeded && !readiness[3].required);
        }
        const auto failed = GW::Internal::GetFailedModuleNames();
        CHECK(GW::Internal::GetFailedModuleCount() == 2);
        CHECK((failed == std::vector<std::string>{"RequiredFailure", "OptionalFailure"}));
        GW::Internal::Test::CleanupInitializedModulesForTest();
        CHECK((order == std::vector<int>{1, 2, 3, 4, 11, 12, 13, 14}));

        // A successful transaction retains cleanup ownership until termination.
        order.clear();
        const std::array successful = {
            initializers[0], initializers[2],
        };
        CHECK(GW::Internal::Test::InitializeModulesForTest(
            successful.data(), successful.size()));
        CHECK((order == std::vector<int>{1, 3}));
        CHECK(GW::Internal::GetFailedModuleCount() == 0);
        GW::Internal::Test::CleanupInitializedModulesForTest();
        CHECK((order == std::vector<int>{1, 3, 11, 13}));

        // Optional failures are reported but do not reject the transaction.
        order.clear();
        const std::array optional_only = {initializers[3]};
        CHECK(GW::Internal::Test::InitializeModulesForTest(
            optional_only.data(), optional_only.size()));
        CHECK(GW::Internal::GetFailedModuleCount() == 1);
        GW::Internal::Test::CleanupInitializedModulesForTest();
        CHECK((order == std::vector<int>{4, 14}));

        GW::Internal::Test::ResetModuleReadinessForTest();
        CHECK(GW::Internal::GetModuleReadiness().empty());
        g_module_lifecycle_order = nullptr;
    }

    void TestFileScannerRangeBoundaries()
    {
        FileScanner scanner;
        std::array<char, 32> bytes = {};
        const auto base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(bytes.data()));
        constexpr char pattern[] = "\x31\x52\x73";
        constexpr char mask[] = "xxx";

        // Forward ranges are [start, end): both the first and final fitting
        // candidate starts are included.
        std::memcpy(bytes.data() + 4, pattern, 3);
        CHECK(scanner.FindInRange(pattern, mask, 0, base + 4, base + 12) == base + 4);

        bytes.fill(0);
        std::memcpy(bytes.data() + 9, pattern, 3);
        CHECK(scanner.FindInRange(pattern, mask, 0, base + 4, base + 12) == base + 9);

        // A range exactly as long as the pattern has one valid candidate.
        bytes.fill(0);
        std::memcpy(bytes.data() + 7, pattern, 3);
        CHECK(scanner.FindInRange(pattern, mask, 0, base + 7, base + 10) == base + 7);

        // Reverse ranges name inclusive candidate addresses, including the
        // requested lower endpoint.
        bytes.fill(0);
        std::memcpy(bytes.data() + 5, pattern, 3);
        CHECK(scanner.FindInRange(pattern, mask, 0, base + 14, base + 5) == base + 5);

        // Neither direction may accept a candidate outside its stated bounds.
        bytes.fill(0);
        std::memcpy(bytes.data() + 10, pattern, 3);
        CHECK(scanner.FindInRange(pattern, mask, 0, base + 4, base + 12) == 0);

        bytes.fill(0);
        std::memcpy(bytes.data() + 4, pattern, 3);
        CHECK(scanner.FindInRange(pattern, mask, 0, base + 14, base + 5) == 0);
    }

    void TestMemoryPatcher()
    {
        auto* memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        CHECK(memory != nullptr);
        if (!memory) return;
        memory[0] = 0x11;
        memory[1] = 0x22;
        const char replacement[] = {static_cast<char>(0xaa), static_cast<char>(0xbb)};

        GW::MemoryPatcher patch;
        patch.SetPatch(reinterpret_cast<uintptr_t>(memory), replacement, sizeof(replacement));
        CHECK(patch.IsValid());
        CHECK(patch.TogglePatch(true));
        CHECK(memory[0] == 0xaa && memory[1] == 0xbb);
        GW::MemoryPatcher::DisableHooks();
        CHECK(memory[0] == 0x11 && memory[1] == 0x22);
        GW::MemoryPatcher::EnableHooks();
        CHECK(memory[0] == 0xaa && memory[1] == 0xbb);
        CHECK(!patch.TogglePatch(false));
        CHECK(memory[0] == 0x11 && memory[1] == 0x22);
        patch.Reset();
        VirtualFree(memory, 0, MEM_RELEASE);
    }

    void TestTargetsAndEquipment()
    {
        GW::AgentLiving first{}, second{};
        uint32_t vtable[8]{};
        using MatchesFlags = bool (__fastcall*)(const GW::Agent*, uint32_t, GW::AgentTargetFlags, const GW::Agent**);
        const MatchesFlags matches = [](const GW::Agent* agent, uint32_t, GW::AgentTargetFlags flags, const GW::Agent**) {
            return agent->agent_id == 1 && flags == GW::TargetFilter::Any;
        };
        vtable[7] = reinterpret_cast<uint32_t>(matches);
        first.vtable = second.vtable = vtable;
        first.agent_id = 1;
        second.agent_id = 3;
        first.type = second.type = 1;
        GW::Agent* agents[] = {nullptr, &first, nullptr, &second};
        GW::HookStatus status{};
        static std::vector<std::pair<uint32_t, uint32_t>> selected;
        const auto select = [](uint32_t manual, uint32_t automatic) { selected.emplace_back(manual, automatic); };
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 1, 3, select);
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 3, 1, select);
        GW::Agents::SetAllowHiddenNpcTargeting(true);
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 3, 1, select);
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 2, 3, select);
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 1, 4, select);
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 0, 0, select);
        second.login_number = 1;
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 3, 3, select);
        second.login_number = 0;
        GW::Agents::SetAllowHiddenNpcTargeting(false);
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 1, 3, select);
        status.blocked = true;
        GW::Internal::Test::DispatchTarget(agents, 4, &status, 3, 1, select);
        CHECK((selected == decltype(selected){{1, 0}, {0, 1}, {3, 1}, {0, 3}, {1, 0}, {0, 0}, {0, 0}, {1, 0}}));

        GW::EquipmentVTable methods{};
        methods.GetType = [](GW::NPCEquipment*) -> uint32_t { return 42; };
        methods.EquipItem = [](GW::NPCEquipment* equipment, uint32_t, uint32_t slot) { equipment->h0004 = slot; };
        methods.RemoveItem = [](GW::NPCEquipment* equipment, uint32_t, uint32_t slot) { equipment->h0004 = slot + 1; };
        GW::NPCEquipment equipment{};
        equipment.vtable = &methods;
        CHECK(equipment.GetType() == 42);
        CHECK(!equipment.RedrawEquipmentSlot(9));
        CHECK(!equipment.UndrawEquipmentSlot(8));
        equipment.items[8].model_file_id = 1;
        CHECK(equipment.RedrawEquipmentSlot(8) && equipment.h0004 == 8);
        CHECK(equipment.UndrawEquipmentSlot(8) && equipment.h0004 == 9);
    }

    void TestGameThread()
    {
        CHECK(GW::Internal::Test::InitializeGameThread());
        GW::HookEntry low;
        GW::HookEntry high;
        std::vector<int> order;
        std::vector<unsigned> hook_altitudes;

        GW::GameThread::RegisterGameThreadCallback(&high, [&](GW::HookStatus* status) {
            order.push_back(30);
            hook_altitudes.push_back(status->altitude);
        }, 30);
        GW::GameThread::RegisterGameThreadCallback(&low, [&](GW::HookStatus* status) {
            order.push_back(10);
            hook_altitudes.push_back(status->altitude);
            GW::GameThread::Enqueue([&] { order.push_back(11); });
        }, 10);
        GW::GameThread::Enqueue([&] { order.push_back(1); }, true);

        GW::GameThread::EnableHooks();
        GW::Internal::Test::DispatchEvent(1, nullptr, 0);
        CHECK(order.empty());
        GW::Internal::Test::DispatchEvent(2, nullptr, 0);
        CHECK((order == std::vector<int>{1, 10, 11, 30}));
        CHECK((hook_altitudes == std::vector<unsigned>{0, 1}));
        CHECK(!GW::GameThread::IsInGameThread());
        GW::GameThread::RemoveGameThreadCallback(&low);
        GW::GameThread::RemoveGameThreadCallback(&high);
        order.clear();
        GW::GameThread::Enqueue([&] {
            order.push_back(1);
            GW::GameThread::Enqueue([&] { order.push_back(2); }, true);
        });
        GW::Internal::Test::DispatchGameThread();
        CHECK((order == std::vector<int>{1}));
        GW::Internal::Test::DispatchGameThread();
        CHECK((order == std::vector<int>{1, 2}));
        GW::GameThread::RegisterGameThreadCallback(&low, [&](GW::HookStatus*) {
            GW::GameThread::RemoveGameThreadCallback(&low);
            order.push_back(3);
        }, 0);
        GW::Internal::Test::DispatchEvent(2, nullptr, 0);
        GW::Internal::Test::DispatchEvent(2, nullptr, 0);
        CHECK((order == std::vector<int>{1, 2, 3}));
        GW::Internal::Test::ShutdownGameThread();
    }

    void TestStoC()
    {
        constexpr size_t handler_count = 0x1e8;
        std::array<GW::Internal::Test::StoCHandler, handler_count> handlers = {};
        for (auto& handler : handlers) handler.handler = &OriginalPacketHandler;

        GW::HookEntry pre;
        GW::HookEntry post;
        std::vector<int> order;
        CHECK(!GW::StoC::RegisterPacketCallback(&pre, 42,
            [&](GW::HookStatus*, GW::Packet::StoC::PacketBase*) { order.push_back(1); }, -10));
        CHECK(!GW::StoC::RegisterPacketCallback(&post, 42,
            [&](GW::HookStatus*, GW::Packet::StoC::PacketBase*) { order.push_back(3); }, 10));

        GW::Internal::Test::AttachStoCHandlers(handlers.data(), handlers.size());
        GW::Packet::StoC::PacketBase packet = {42};
        g_original_packets = 0;
        CHECK(GW::Internal::Test::DispatchStoC(&packet));
        CHECK((order == std::vector<int>{1, 3}));
        CHECK(g_original_packets == 1);
        CHECK(GW::StoC::EmulatePacket(&packet));
        CHECK(g_original_packets == 2);
        GW::Packet::StoC::PacketBase last{handler_count - 1};
        CHECK(GW::StoC::RegisterPacketCallback(&pre, last.header, [&](auto* status, auto*) { status->blocked = true; }, 0));
        CHECK(handlers.back().handler(&last));
        CHECK(g_original_packets == 2);
        CHECK(!GW::StoC::RegisterPacketCallback(&pre, handler_count, [](auto*, auto*) {}, 0));
        CHECK(!GW::StoC::RegisterPacketCallback(&pre, UINT32_MAX, [](auto*, auto*) {}, 0));
        CHECK(GW::StoC::RemoveCallback(last.header, &pre) == 1);
        CHECK(handlers.back().handler(&last));
        CHECK(g_original_packets == 3);
        GW::Internal::Test::DetachStoCHandlers();
        CHECK(handlers.back().handler == &OriginalPacketHandler);
        GW::Internal::ExitStoC();
    }

    void TestUICallbackOrdering()
    {
        GW::HookEntry pre;
        GW::HookEntry post;
        std::vector<int> order;
        const auto message = GW::UI::UIMessage::kMapLoaded;
        GW::UI::RegisterUIMessageCallback(&post, message,
            [&](GW::HookStatus*, GW::UI::UIMessage, void*, void*) { order.push_back(2); }, 10);
        GW::UI::RegisterUIMessageCallback(&pre, message,
            [&](GW::HookStatus*, GW::UI::UIMessage, void*, void*) { order.push_back(1); }, -10);
        // Offline there is no resolved client trampoline, so callbacks run but dispatch reports failure.
        CHECK(!GW::UI::SendUIMessage(message));
        CHECK((order == std::vector<int>{1, 2}));
        GW::UI::RemoveUIMessageCallback(&pre);
        GW::UI::RemoveUIMessageCallback(&post);
    }

    void TestTemplateViewer()
    {
        using namespace GW;
        static_assert(sizeof(UI::ChatTemplate) == 0x1c);
        static_assert(offsetof(UI::ChatTemplate, name) == 0x18);
        static UI::ChatTemplate* expected;
        static const wchar_t* expected_code;
        static unsigned calls;
        calls = 0;
        Internal::Test::SetUIMessageHandlerForTest([](UI::UIMessage message, void* packet, void* context) {
            ++calls;
            CHECK(message == UI::UIMessage::kOpenTemplate);
            CHECK(packet == expected);
            CHECK(expected->code.m_buffer == expected_code);
            CHECK(expected->name == context);
        });

        // Chat links and the saved-build preview both use a named, encoded template.
        wchar_t name[] = L"Example";
        UI::ChatTemplate packet{};
        expected = &packet;
        packet.name = name;
        HookEntry observer;
        unsigned observed = 0;
        UI::RegisterUIMessageCallback(&observer, UI::UIMessage::kOpenTemplate,
            [&](HookStatus*, UI::UIMessage, void* data, void*) {
                CHECK(data == &packet);
                ++observed;
            });
        const auto check_template = [&](std::wstring code) {
            expected_code = code.data();
            packet.code.m_buffer = code.data();
            packet.code.m_capacity = packet.code.m_size = static_cast<uint32_t>(code.size() + 1);
            packet.code.m_param = 0x80;
            CHECK(UI::SendUIMessage(UI::UIMessage::kOpenTemplate, &packet, name));
            CHECK(packet.code.m_buffer == code.data() && packet.name == name);
            packet.code.m_buffer = nullptr;
            expected_code = nullptr;
        };
        check_template(L"OAKkYZYq4Si01kjj3E0Ru42hcJdJ");
        CHECK(calls == 1 && observed == 1);
        UI::RemoveUIMessageCallback(&observer);
        check_template(L"OgoTcZ8kZ6uE5Y86ViuEG8UyxAA");
        CHECK(calls == 2 && observed == 1);

        UI::ChatTemplate blank{};
        expected = &blank;
        CHECK(UI::SendUIMessage(UI::UIMessage::kOpenTemplate, &blank));
        CHECK(calls == 3);
        UI::RegisterUIMessageCallback(&observer, UI::UIMessage::kOpenTemplate,
            [](HookStatus* status, UI::UIMessage, void*, void*) { status->blocked = true; });
        CHECK(!UI::SendUIMessage(UI::UIMessage::kOpenTemplate, &blank));
        CHECK(calls == 3);
        UI::RemoveUIMessageCallback(&observer);
        Internal::Test::SetUIMessageHandlerForTest(nullptr);
        expected = nullptr;
    }

    void TestFriendEvents()
    {
        using namespace GW;
        HookEntry entry;
        unsigned notifications = 0;
        FriendListMgr::RegisterFriendStatusCallback(&entry, [&](HookStatus*, const Friend* before, const Friend* after) {
            CHECK(!before && !after);
            ++notifications;
        });
        Internal::EnableFriendListHooks();
        constexpr auto event = static_cast<uint32_t>(EventMgr::EventID::kFriend);
        uint32_t data[20]{};
        data[0] = static_cast<uint32_t>(EventMgr::FriendEventType::kStatusChanged);
        data[5] = 1;
        Internal::Test::DispatchEvent(event, data, 8);
        Internal::Test::DispatchEvent(event, nullptr, 0);
        CHECK(notifications == 0);
        Internal::Test::DispatchEvent(event, data, sizeof(data));
        data[0] = static_cast<uint32_t>(EventMgr::FriendEventType::kLocationChanged);
        data[3] = L'X';
        Internal::Test::DispatchEvent(event, data, sizeof(data));
        CHECK(notifications == 2);
        Internal::DisableFriendListHooks();
        Internal::Test::DispatchEvent(event, data, sizeof(data));
        CHECK(notifications == 2);
        FriendListMgr::RemoveFriendStatusCallback(&entry);
        Internal::ExitFriendList();
    }

    void TestEventCallbackRegistry()
    {
        using GW::EventMgr::EventID;
        const auto event = static_cast<EventID>(0x42);
        GW::HookEntry low;
        GW::HookEntry equal_first;
        GW::HookEntry equal_second;
        GW::HookEntry high;
        std::vector<int> order;
        std::vector<unsigned> hook_altitudes;

        GW::EventMgr::RegisterEventCallback(&high, event,
            [&](GW::HookStatus* status, EventID, void*, uint32_t) {
                order.push_back(40);
                hook_altitudes.push_back(status->altitude);
            }, 10);
        GW::EventMgr::RegisterEventCallback(&equal_first, event,
            [&](GW::HookStatus* status, EventID, void*, uint32_t) {
                order.push_back(20);
                hook_altitudes.push_back(status->altitude);
                status->blocked = true;
            }, 0);
        GW::EventMgr::RegisterEventCallback(&low, event,
            [&](GW::HookStatus* status, EventID, void*, uint32_t) {
                order.push_back(10);
                hook_altitudes.push_back(status->altitude);
            }, -10);
        GW::EventMgr::RegisterEventCallback(&equal_second, event,
            [&](GW::HookStatus* status, EventID, void*, uint32_t) {
                order.push_back(30);
                hook_altitudes.push_back(status->altitude);
            }, 0);

        CHECK(!GW::EventMgr::SendEventMessage(event, nullptr, 0));
        CHECK(order.empty());
        GW::Internal::Test::DispatchEvent(static_cast<uint32_t>(event), nullptr, 0);
        CHECK((order == std::vector<int>{10, 20, 30, 40}));
        CHECK((hook_altitudes == std::vector<unsigned>{0, 1, 2, 3}));

        GW::EventMgr::RemoveEventCallback(&equal_first, event);
        GW::EventMgr::RemoveEventCallback(&low);
        GW::EventMgr::RemoveEventCallback(&equal_second);
        GW::EventMgr::RemoveEventCallback(&high);
        order.clear();
        GW::Internal::Test::DispatchEvent(static_cast<uint32_t>(event), nullptr, 0);
        CHECK(order.empty());
    }

    void TestMemoryMgrUnloadLifecycle()
    {
        HMODULE owner = GW::MemoryMgr::GetModuleForPointer(&g_owned_ui_entry, true);
        CHECK(owner != nullptr);
        CHECK(GW::MemoryMgr::GetModuleForPointer(nullptr, true) == nullptr);
        if (!owner) return;

        std::vector<int> order;
        g_free_library_order = &order;
        GW::MemoryMgr::RegisterFreeLibraryCallback(&g_first_free_library_entry,
            [&](HMODULE unloaded) {
                CHECK(unloaded == owner);
                CHECK(GW::Internal::Test::CountUICallbacksForEntryForTest(&g_owned_ui_entry) == 3);
                order.push_back(1);
            });
        GW::Internal::Test::InitializeUIUnloadTrackingForTest();
        GW::MemoryMgr::RegisterFreeLibraryCallback(&g_last_free_library_entry,
            [&](HMODULE unloaded) {
                CHECK(unloaded == owner);
                CHECK(GW::Internal::Test::CountUICallbacksForEntryForTest(&g_owned_ui_entry) == 0);
                order.push_back(3);
            });

        const auto message = GW::UI::UIMessage::kMapLoaded;
        GW::UI::RegisterUIMessageCallback(&g_owned_ui_entry, message,
            [](GW::HookStatus*, GW::UI::UIMessage, void*, void*) {});
        GW::UI::RegisterFrameUIMessageCallback(&g_owned_ui_entry, message,
            [](GW::HookStatus*, const GW::UI::Frame*, GW::UI::UIMessage, void*, void*) {});
        GW::UI::RegisterCreateUIComponentCallback(&g_owned_ui_entry,
            [](GW::UI::CreateUIComponentPacket*) {});

        CHECK(GW::Internal::Test::CountUICallbacksForEntryForTest(&g_owned_ui_entry) == 3);
        // One ownership record is appended for each of the three registrations.
        CHECK(GW::Internal::Test::CountOwnedUIEntriesForTest(owner) == 3);
        CHECK(GW::Internal::Test::GetFreeLibraryCallbackCountForTest() == 3);

        CHECK(GW::Internal::Test::DispatchFreeLibraryForTest(owner, &OriginalFreeLibraryForTest));
        CHECK((order == std::vector<int>{1, 3, 4}));
        CHECK(GW::Internal::Test::CountUICallbacksForEntryForTest(&g_owned_ui_entry) == 0);
        CHECK(GW::Internal::Test::CountOwnedUIEntriesForTest(owner) == 0);
        CHECK(GW::MemoryMgr::GetModuleForPointer(&g_owned_ui_entry, false) == owner);
        CHECK(GW::Hook::GetInHookCount() == 0);

        GW::MemoryMgr::RemoveFreeLibraryCallback(&g_first_free_library_entry);
        GW::MemoryMgr::RemoveFreeLibraryCallback(&g_last_free_library_entry);
        GW::Internal::Test::ShutdownUIUnloadTrackingForTest();
        CHECK(GW::Internal::Test::GetFreeLibraryCallbackCountForTest() == 0);

        // Exit must drain any callback still owned by a client module.
        GW::MemoryMgr::RegisterFreeLibraryCallback(&g_leftover_free_library_entry, [](HMODULE) {});
        CHECK(GW::Internal::Test::GetFreeLibraryCallbackCountForTest() == 1);
        GW::Internal::ExitMemoryMgr();
        CHECK(GW::Internal::Test::GetFreeLibraryCallbackCountForTest() == 0);
        g_free_library_order = nullptr;
    }

}

int main()
{
    TestLayouts();
    TestModuleLifecycleWiring();
    TestModuleInitializationReadiness();
    TestFileScannerRangeBoundaries();
    TestMemoryPatcher();
    TestTargetsAndEquipment();
    TestGameThread();
    TestStoC();
    TestUICallbackOrdering();
    TestTemplateViewer();
    TestFriendEvents();
    TestEventCallbackRegistry();
    TestMemoryMgrUnloadLifecycle();
    if (g_failures) std::cerr << g_failures << " GWCA offline test(s) failed\n";
    else std::cout << "GWCA offline tests passed\n";
    return g_failures ? 1 : 0;
}
