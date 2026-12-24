#include <GWCA/stdafx.h>

#include <cwchar>
#include <memory>
#include <optional>

#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Friendslist.h>
#include <GWCA/Managers/EventMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/FriendListMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    using namespace GW;
    using EventMgr::EventID;
    using AddFriendRoutine = void (__cdecl*)(const wchar_t*, const wchar_t*, FriendType);
    FriendList* g_friend_list = nullptr;
    AddFriendRoutine g_add_friend = nullptr;
    HookEntry g_before_entry;
    HookEntry g_after_entry;
    std::unordered_map<HookEntry*, FriendListMgr::FriendStatusCallback> g_status_callbacks;
    std::vector<std::optional<Friend>> g_previous;

    bool EventFriend(void* data, uint32_t size, Friend*& result)
    {
        if (!data || size < sizeof(EventMgr::FriendEventType)) return false;
        const auto* bytes = static_cast<const uint8_t*>(data);
        uint32_t offset = 0;
        switch (*static_cast<const EventMgr::FriendEventType*>(data)) {
        case EventMgr::FriendEventType::kStatusChanged:
            if (size < 0x24) return false;
            if (std::any_of(bytes + 0x14, bytes + 0x24, [](auto value) { return value != 0; })) {
                result = FriendListMgr::GetFriend(bytes + 0x14);
                return true;
            }
            offset = 0x24;
            break;
        case EventMgr::FriendEventType::kLocationChanged:
            offset = 0x0c;
            break;
        case EventMgr::FriendEventType::kFriendAddedOrRemoved:
            offset = 0x1c;
            break;
        default:
            return false;
        }
        if (size < offset + sizeof(wchar_t)) return false;
        wchar_t alias[21]{};
        std::memcpy(alias, bytes + offset, (std::min)(size - offset, sizeof(Friend::alias)));
        if (!alias[0]) return false;
        result = FriendListMgr::GetFriend(alias, nullptr, FriendType::Unknow);
        return true;
    }

    struct FriendsWindow {
        bool opened = false;

        UI::Frame* Get()
        {
            auto* window = UI::GetFrameByLabel(L"Friends");
            if (!window && !opened) {
                opened = UI::Keypress(UI::ControlAction_OpenFriends);
                window = UI::GetFrameByLabel(L"Friends");
            }
            if (opened && window) UI::SetFrameVisible(window, false);
            return window;
        }

        ~FriendsWindow()
        {
            if (opened && UI::GetFrameByLabel(L"Friends"))
                UI::Keypress(UI::ControlAction_OpenFriends);
        }
    };

    void RemoveWhenReady(const std::shared_ptr<FriendsWindow>& window, const Friend& saved, uint32_t group, unsigned retries)
    {
        auto* frame = window->Get();
        if (!frame || !frame->IsCreated()) {
            if (retries)
                GameThread::Enqueue([=] { RemoveWhenReady(window, saved, group, retries - 1); }, true);
            return;
        }
        // The list may have reused this index while the Friends window was opening.
        const auto* current = FriendListMgr::GetFriend(saved.friend_id);
        if (!current || current->type != saved.type || std::memcmp(current->uuid, saved.uuid, sizeof(saved.uuid))
            || std::wcsncmp(current->alias, saved.alias, std::size(saved.alias))) return;
        auto* list = static_cast<ScrollableFrame*>(UI::GetChildFrame(frame, 0, 0));
        if (!list) return;
        auto* parent = UI::GetChildFrame(list->GetPage(), group + 2);
        if (!parent) return;
        using namespace UI::UIPacket;
        uint32_t remove[] = {0, saved.friend_id, MouseUp, 2, 0};
        kMouseAction row{0, 3, MouseUp, remove};
        kMouseAction click{0, 0, MouseUp, &row};
        UI::SendFrameUIMessage(parent, UI::UIMessage::kMouseClick2, &click);
    }

    bool AddFriendOfType(const wchar_t* name, const wchar_t* alias, GW::FriendType type)
    {
        if (!g_add_friend || !name || !*name) return false;
        wchar_t* owned_alias = nullptr;
        if (!alias) {
            const auto length = std::wcslen(name);
            owned_alias = new wchar_t[length + 1];
            std::wcscpy(owned_alias, name);
            alias = owned_alias;
        }
        g_add_friend(name, alias, type);
        delete[] owned_alias;
        return true;
    }
}

namespace GW::Internal {
    bool InitializeFriendList()
    {
        // Pinned assertion 0x0083D709 and inner operand 0x0083D787
        // (RVAs 0x0043D709/0x0043D787), data location 0x01087AF0.
        const auto friend_assertion = Scanner::FindAssertion(
            "FriendApi.cpp", "friendName && *friendName", 0, 0);
        if (friend_assertion) {
            const auto operand = Scanner::FindInRange(
                "\x57\xb9", "xx", 2,
                static_cast<DWORD>(friend_assertion), static_cast<DWORD>(friend_assertion + 0xff));
            if (operand) {
                const auto friend_list = *reinterpret_cast<uintptr_t*>(operand);
                if (Scanner::IsValidPtr(friend_list, ScannerSection::Section_DATA))
                    g_friend_list = reinterpret_cast<FriendList*>(friend_list);
            }
        }

        // The older FriendApi status and event detours were replaced with UI and EventMgr callbacks in 4.8.5.0.
        const auto add = Scanner::ToFunctionStart(
            Scanner::FindAssertion("FriendApi.cpp", "characterName && *characterName", 0, 0), 0xff);
        if (Scanner::IsValidPtr(add, ScannerSection::Section_TEXT))
            g_add_friend = reinterpret_cast<AddFriendRoutine>(add);
        return g_friend_list && g_add_friend;
    }

    void EnableFriendListHooks()
    {
        EventMgr::RegisterEventCallback(&g_before_entry, EventID::kFriend,
            [](HookStatus*, EventID, void* data, uint32_t size) {
                Friend* before = nullptr;
                if (EventFriend(data, size, before))
                    g_previous.push_back(before ? std::optional<Friend>(*before) : std::nullopt);
            }, -0x8000);
        EventMgr::RegisterEventCallback(&g_after_entry, EventID::kFriend,
            [](HookStatus*, EventID, void* data, uint32_t size) {
                Friend* after = nullptr;
                if (!EventFriend(data, size, after) || g_previous.empty()) return;
                const auto before = g_previous.back();
                g_previous.pop_back();
                HookStatus status;
                const auto callbacks = g_status_callbacks;
                for (const auto& [entry, callback] : callbacks) {
                    callback(&status, before ? &*before : nullptr, after);
                    ++status.altitude;
                }
            }, 1);
    }

    void DisableFriendListHooks()
    {
        EventMgr::RemoveEventCallback(&g_before_entry, EventID::kFriend);
        EventMgr::RemoveEventCallback(&g_after_entry, EventID::kFriend);
    }

    void ExitFriendList()
    {
        DisableFriendListHooks();
        g_previous.clear();
        g_status_callbacks.clear();
        g_friend_list = nullptr;
        g_add_friend = nullptr;
    }
}

namespace GW::FriendListMgr {
    FriendList* GetFriendList()
    {
        return g_friend_list;
    }

    Friend* GetFriend(const wchar_t* alias, const wchar_t* charname, FriendType type)
    {
        const auto list = alias || charname ? GetFriendList() : nullptr;
        if (!list) return nullptr;
        for (auto* friend_entry : list->friends) {
            if (!friend_entry || (type != FriendType::Unknow && friend_entry->type != type)) continue;
            if (alias && std::wcsncmp(friend_entry->alias, alias, std::size(friend_entry->alias)) == 0)
                return friend_entry;
            if (charname && std::wcsncmp(friend_entry->charname, charname, std::size(friend_entry->charname)) == 0)
                return friend_entry;
        }
        return nullptr;
    }

    Friend* GetFriend(uint32_t index)
    {
        const auto list = GetFriendList();
        const auto slot = list ? list->friends.get(index) : nullptr;
        return slot ? *slot : nullptr;
    }

    Friend* GetFriend(const uint8_t* uuid)
    {
        const auto list = uuid ? GetFriendList() : nullptr;
        if (!list) return nullptr;
        for (auto* friend_entry : list->friends) {
            if (friend_entry && std::memcmp(friend_entry->uuid, uuid, 16) == 0) return friend_entry;
        }
        return nullptr;
    }

    uint32_t GetNumberOfFriends(FriendType type)
    {
        const auto list = GetFriendList();
        if (!list) return 0;
        switch (type) {
        case FriendType::Friend: return list->number_of_friend;
        case FriendType::Ignore: return list->number_of_ignore;
        case FriendType::Player: return list->number_of_partner;
        case FriendType::Trade: return list->number_of_trade;
        default: return 0;
        }
    }

    uint32_t GetNumberOfIgnores() { return GetNumberOfFriends(FriendType::Ignore); }
    uint32_t GetNumberOfPartners() { return GetNumberOfFriends(FriendType::Player); }
    uint32_t GetNumberOfTraders() { return GetNumberOfFriends(FriendType::Trade); }

    FriendStatus GetMyStatus()
    {
        const auto list = GetFriendList();
        return list ? list->player_status : FriendStatus::Offline;
    }

    bool SetFriendListStatus(FriendStatus status)
    {
        constexpr uint32_t options[] = {3, 0, 2, 1};
        const auto index = static_cast<uint32_t>(status);
        FriendsWindow window;
        return index < std::size(options) && window.Get()
            && UI::SelectDropdownOption(UI::GetFrameByLabel(L"StatusList"), options[index]);
    }

    void RegisterFriendStatusCallback(HookEntry* entry, const FriendStatusCallback& callback)
    {
        if (!entry || !callback) return;
        RemoveFriendStatusCallback(entry);
        g_status_callbacks.emplace(entry, callback);
    }

    void RemoveFriendStatusCallback(HookEntry* entry)
    {
        g_status_callbacks.erase(entry);
    }

    bool AddFriend(const wchar_t* name, const wchar_t* alias)
    {
        return AddFriendOfType(name, alias, FriendType::Friend);
    }

    bool AddIgnore(const wchar_t* name, const wchar_t* alias)
    {
        return AddFriendOfType(name, alias, FriendType::Ignore);
    }

    bool ChangeFriendType(Friend* friend_entry, FriendType type)
    {
        return friend_entry && AddFriendOfType(friend_entry->charname, friend_entry->alias, type);
    }

    bool RemoveFriend(Friend* friend_entry)
    {
        if (!friend_entry || GetFriend(friend_entry->friend_id) != friend_entry) return false;
        auto group = static_cast<uint32_t>(friend_entry->type);
        if (group == 0 || group > 4) return false;
        if (friend_entry->type == FriendType::Friend)
            group = friend_entry->status == FriendStatus::Offline || friend_entry->status == FriendStatus::Unknown;
        RemoveWhenReady(std::make_shared<FriendsWindow>(), *friend_entry, group, 10);
        return true;
    }
}

extern "C" {
    void* GetFriendList()
    {
        return GW::FriendListMgr::GetFriendList();
    }

    void* GetFriendByIndex(uint32_t index)
    {
        return GW::FriendListMgr::GetFriend(index);
    }

    void* GetFriendByUuid(const uint8_t* uuid)
    {
        return GW::FriendListMgr::GetFriend(uuid);
    }

    void* GetFriendByName(const wchar_t* alias, const wchar_t* charname, uint32_t type)
    {
        return GW::FriendListMgr::GetFriend(
            alias, charname, static_cast<GW::FriendType>(type));
    }

    uint32_t GetNumberOfFriends(uint32_t type)
    {
        return GW::FriendListMgr::GetNumberOfFriends(static_cast<GW::FriendType>(type));
    }

    uint32_t GetNumberOfIgnores()
    {
        return GW::FriendListMgr::GetNumberOfIgnores();
    }

    uint32_t GetNumberOfPartners()
    {
        return GW::FriendListMgr::GetNumberOfPartners();
    }

    uint32_t GetNumberOfTraders()
    {
        return GW::FriendListMgr::GetNumberOfTraders();
    }

    uint32_t GetMyStatus()
    {
        return static_cast<uint32_t>(GW::FriendListMgr::GetMyStatus());
    }

    bool SetFriendListStatus(uint32_t status)
    {
        return GW::FriendListMgr::SetFriendListStatus(static_cast<GW::FriendStatus>(status));
    }

    bool AddFriend(const wchar_t* name, const wchar_t* alias)
    {
        return GW::FriendListMgr::AddFriend(name, alias);
    }

    bool AddIgnore(const wchar_t* name, const wchar_t* alias)
    {
        return GW::FriendListMgr::AddIgnore(name, alias);
    }

    bool RemoveFriend(void* friend_entry)
    {
        return GW::FriendListMgr::RemoveFriend(static_cast<GW::Friend*>(friend_entry));
    }

    bool ChangeFriendType(void* friend_entry, uint32_t type)
    {
        return GW::FriendListMgr::ChangeFriendType(
            static_cast<GW::Friend*>(friend_entry), static_cast<GW::FriendType>(type));
    }
}
