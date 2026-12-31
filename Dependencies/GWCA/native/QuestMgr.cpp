#include <GWCA/stdafx.h>

#include <cwchar>

#include <GWCA/Constants/QuestIDs.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/Managers/QuestMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    using QuestActionRoutine = void (__cdecl*)(uint32_t quest_id);
    using RequestQuestDataRoutine = void (__cdecl*)(uint32_t quest_id, bool update_markers);

    constexpr char kSetActiveQuestPattern[] = "\x89\xb9\x28\x05\x00\x00";
    constexpr char kSetActiveQuestMask[] = "xxxxxx";
    constexpr char kQuestFunctionEpilogue[] = "\x8b\xe5\x5d\xc3";
    constexpr char kQuestFunctionEpilogueMask[] = "xxxx";
    constexpr char kChallengeLookupAssertion[] = "context->challengeSortArray.Find(challenge)";

    QuestActionRoutine g_set_active_quest_target = nullptr;
    QuestActionRoutine g_set_active_quest_original = nullptr;
    QuestActionRoutine g_abandon_quest_target = nullptr;
    QuestActionRoutine g_abandon_quest_original = nullptr;
    QuestActionRoutine g_request_quest_info = nullptr;
    RequestQuestDataRoutine g_request_quest_data = nullptr;
    GW::HookEntry g_set_active_quest_ui_entry;
    GW::HookEntry g_abandon_quest_ui_entry;
    bool g_set_active_hook_created = false;
    bool g_abandon_hook_created = false;

    bool IsTextFunction(const uintptr_t address)
    {
        return address && GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
            && memcmp(reinterpret_cast<const void*>(address), "\x55\x8b\xec", 3) == 0;
    }

    void __cdecl SetActiveQuestDetour(const uint32_t quest_id)
    {
        GW::Hook::EnterHook();
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendSetActiveQuest,
            reinterpret_cast<void*>(quest_id));
        GW::Hook::LeaveHook();
    }

    void __cdecl AbandonQuestDetour(const uint32_t quest_id)
    {
        GW::Hook::EnterHook();
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendAbandonQuest,
            reinterpret_cast<void*>(quest_id));
        GW::Hook::LeaveHook();
    }

    void OnSetActiveQuestMessage(GW::HookStatus* status, const GW::UI::UIMessage message,
        void* wparam, void*)
    {
        if (message == GW::UI::UIMessage::kSendSetActiveQuest && status && !status->blocked
            && g_set_active_quest_original) {
            g_set_active_quest_original(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wparam)));
        }
    }

    void OnAbandonQuestMessage(GW::HookStatus* status, const GW::UI::UIMessage message,
        void* wparam, void*)
    {
        if (message == GW::UI::UIMessage::kSendAbandonQuest && wparam && status && !status->blocked
            && g_abandon_quest_original) {
            g_abandon_quest_original(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wparam)));
        }
    }
}

namespace GW::Internal {
    bool InitializeQuest()
    {
        const auto abandon_reference = Scanner::FindUseOfString(kChallengeLookupAssertion);
        const auto abandon_address = Scanner::ToFunctionStart(abandon_reference, 0xff);
        if (IsTextFunction(abandon_address))
            g_abandon_quest_target = reinterpret_cast<QuestActionRoutine>(abandon_address);

        const auto request_reference = Scanner::FindNthUseOfString(kChallengeLookupAssertion, 1);
        const auto request_address = Scanner::ToFunctionStart(request_reference, 0xff);
        if (IsTextFunction(request_address))
            g_request_quest_info = reinterpret_cast<QuestActionRoutine>(request_address);

        const auto set_active_reference = Scanner::Find(kSetActiveQuestPattern, kSetActiveQuestMask,
            0, ScannerSection::Section_TEXT);
        const auto set_active_address = Scanner::ToFunctionStart(set_active_reference, 0xff);
        if (IsTextFunction(set_active_address)) {
            g_set_active_quest_target = reinterpret_cast<QuestActionRoutine>(set_active_address);
            const auto epilogue_call = Scanner::FindInRange(kQuestFunctionEpilogue,
                kQuestFunctionEpilogueMask, -0xb, static_cast<DWORD>(set_active_address),
                static_cast<DWORD>(set_active_address + 0xfff));
            const auto request_data_address = Scanner::FunctionFromNearCall(epilogue_call);
            if (IsTextFunction(request_data_address))
                g_request_quest_data = reinterpret_cast<RequestQuestDataRoutine>(request_data_address);
        }

        if (g_abandon_quest_target) {
            g_abandon_hook_created = Hook::CreateHook(
                reinterpret_cast<void**>(&g_abandon_quest_target),
                reinterpret_cast<void*>(&AbandonQuestDetour),
                reinterpret_cast<void**>(&g_abandon_quest_original)) == 0;
            if (g_abandon_hook_created) {
                UI::RegisterUIMessageCallback(&g_abandon_quest_ui_entry,
                    UI::UIMessage::kSendAbandonQuest, &OnAbandonQuestMessage, 1);
            }
        }
        if (g_set_active_quest_target) {
            g_set_active_hook_created = Hook::CreateHook(
                reinterpret_cast<void**>(&g_set_active_quest_target),
                reinterpret_cast<void*>(&SetActiveQuestDetour),
                reinterpret_cast<void**>(&g_set_active_quest_original)) == 0;
            if (g_set_active_hook_created) {
                UI::RegisterUIMessageCallback(&g_set_active_quest_ui_entry,
                    UI::UIMessage::kSendSetActiveQuest, &OnSetActiveQuestMessage, 1);
            }
        }

        return g_set_active_hook_created && g_abandon_hook_created
            && g_request_quest_info && g_request_quest_data;
    }

    void ExitQuest()
    {
        DisableQuestHooks();
        UI::RemoveUIMessageCallback(&g_set_active_quest_ui_entry);
        UI::RemoveUIMessageCallback(&g_abandon_quest_ui_entry);
        if (g_set_active_hook_created) Hook::RemoveHook(reinterpret_cast<void*>(g_set_active_quest_target));
        if (g_abandon_hook_created) Hook::RemoveHook(reinterpret_cast<void*>(g_abandon_quest_target));
        g_set_active_quest_target = nullptr;
        g_set_active_quest_original = nullptr;
        g_abandon_quest_target = nullptr;
        g_abandon_quest_original = nullptr;
        g_request_quest_info = nullptr;
        g_request_quest_data = nullptr;
        g_set_active_hook_created = false;
        g_abandon_hook_created = false;
    }

    void EnableQuestHooks()
    {
        if (g_set_active_hook_created) Hook::EnableHooks(reinterpret_cast<void*>(g_set_active_quest_target));
        if (g_abandon_hook_created) Hook::EnableHooks(reinterpret_cast<void*>(g_abandon_quest_target));
    }

    void DisableQuestHooks()
    {
        if (g_set_active_hook_created) Hook::DisableHooks(reinterpret_cast<void*>(g_set_active_quest_target));
        if (g_abandon_hook_created) Hook::DisableHooks(reinterpret_cast<void*>(g_abandon_quest_target));
    }
}

namespace GW::QuestMgr {
    Constants::QuestID GetActiveQuestId()
    {
        const auto* world = GetWorldContext();
        return world ? world->active_quest_id : static_cast<Constants::QuestID>(0);
    }

    bool SetActiveQuestId(const Constants::QuestID quest_id)
    {
        if (!g_set_active_quest_target || !GetQuest(quest_id)) return false;
        g_set_active_quest_target(static_cast<uint32_t>(quest_id));
        return true;
    }

    Quest* GetActiveQuest()
    {
        return GetQuest(GetActiveQuestId());
    }

    bool SetActiveQuest(Quest* quest)
    {
        return quest && SetActiveQuestId(quest->quest_id);
    }

    bool AbandonQuest(Quest* quest)
    {
        return quest && AbandonQuestId(quest->quest_id);
    }

    bool AbandonQuestId(const Constants::QuestID quest_id)
    {
        if (!g_abandon_quest_target || !GetQuest(quest_id)) return false;
        g_abandon_quest_target(static_cast<uint32_t>(quest_id));
        return true;
    }

    QuestLog* GetQuestLog()
    {
        auto* world = GetWorldContext();
        return world && world->quest_log.valid() ? &world->quest_log : nullptr;
    }

    Quest* GetQuest(const Constants::QuestID quest_id)
    {
        if (quest_id == static_cast<Constants::QuestID>(0)) return nullptr;
        auto* quest_log = GetQuestLog();
        if (!quest_log) return nullptr;
        for (auto& quest : *quest_log) {
            if (quest.quest_id == quest_id) return &quest;
        }
        return nullptr;
    }

    bool GetQuestEntryGroupName(const Constants::QuestID quest_id, wchar_t* out, const size_t out_len)
    {
        const auto* quest = GetQuest(quest_id);
        if (!quest || !out || !out_len) return false;
        switch (quest->log_state & 0xf0u) {
        case 0x20:
            return std::swprintf(out, out_len, L"\x564") != -1;
        case 0x40:
            return quest->location
                && std::swprintf(out, out_len, L"\x8102\x1978\x10a%s\x1", quest->location) != -1;
        case 0x00:
            return quest->location
                && std::swprintf(out, out_len, L"\x565\x10a%s\x1", quest->location) != -1;
        default:
            return false;
        }
    }

    bool RequestQuestInfo(const Quest* quest, const bool update_markers)
    {
        return quest && RequestQuestInfoId(quest->quest_id, update_markers);
    }

    bool RequestQuestInfoId(const Constants::QuestID quest_id, const bool update_markers)
    {
        if (!g_request_quest_info || !g_request_quest_data || !GetQuest(quest_id)) return false;
        g_request_quest_info(static_cast<uint32_t>(quest_id));
        g_request_quest_data(static_cast<uint32_t>(quest_id), update_markers);
        return true;
    }
}

extern "C" {
    uint32_t GetActiveQuestId() { return static_cast<uint32_t>(GW::QuestMgr::GetActiveQuestId()); }
    bool SetActiveQuestId(const uint32_t quest_id) {
        return GW::QuestMgr::SetActiveQuestId(static_cast<GW::Constants::QuestID>(quest_id));
    }
    void* GetActiveQuest() { return GW::QuestMgr::GetActiveQuest(); }
    bool SetActiveQuest(void* quest) { return GW::QuestMgr::SetActiveQuest(static_cast<GW::Quest*>(quest)); }
    bool AbandonQuest(void* quest) { return GW::QuestMgr::AbandonQuest(static_cast<GW::Quest*>(quest)); }
    bool AbandonQuestId(const uint32_t quest_id) {
        return GW::QuestMgr::AbandonQuestId(static_cast<GW::Constants::QuestID>(quest_id));
    }
    void* GetQuest(const uint32_t quest_id) {
        return GW::QuestMgr::GetQuest(static_cast<GW::Constants::QuestID>(quest_id));
    }
    bool GetQuestEntryGroupName(const uint32_t quest_id, wchar_t* out, const uint32_t out_len) {
        return GW::QuestMgr::GetQuestEntryGroupName(
            static_cast<GW::Constants::QuestID>(quest_id), out, out_len);
    }
    bool RequestQuestInfo(const void* quest, const bool update_markers) {
        return GW::QuestMgr::RequestQuestInfo(static_cast<const GW::Quest*>(quest), update_markers);
    }
    bool RequestQuestInfoId(const uint32_t quest_id, const bool update_markers) {
        return GW::QuestMgr::RequestQuestInfoId(
            static_cast<GW::Constants::QuestID>(quest_id), update_markers);
    }
    void* GetQuestLog(size_t* count) {
        auto* quests = GW::QuestMgr::GetQuestLog();
        if (count) *count = quests ? quests->size() : 0;
        return quests ? quests->m_buffer : nullptr;
    }
}
