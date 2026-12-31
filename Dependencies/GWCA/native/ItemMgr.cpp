#include <GWCA/stdafx.h>

#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <limits>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/AccountContext.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/ItemContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/Module.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    using ItemInteraction = void (__cdecl*)(
        GW::UI::InteractionMessage*, GW::UI::UIPacket::kMouseAction*, void*);
    using PingWeaponSetFunction = void (__cdecl*)(uint32_t, uint32_t, uint32_t);
    using MoveItemFunction = void (__cdecl*)(uint32_t, uint32_t, uint32_t, uint32_t);
    using ChangeGold = void (__cdecl*)(void*);
    using ChangeEquipmentVisibility = void (__cdecl*)(uint32_t, uint32_t);
    using GetPvPUpgradeEncodedText = void (__cdecl*)(
        uint32_t, uint32_t, wchar_t**, wchar_t**);
    using VoidFunction = void (__cdecl*)();

    void* g_inventory_action_target = nullptr;
    ItemInteraction g_inventory_action_original = nullptr;
    bool g_inventory_action_hook_created = false;

    void* g_item_kit_target = nullptr;
    ItemInteraction g_item_kit_original = nullptr;
    bool g_item_kit_hook_created = false;

    void* g_use_item_target = nullptr;
    ItemInteraction g_use_item_original = nullptr;
    bool g_use_item_hook_created = false;

    void* g_salvage_popup_target = nullptr;
    GW::UI::UIInteractionCallback g_salvage_popup_original = nullptr;
    bool g_salvage_popup_hook_created = false;

    void* g_ping_weapon_set_target = nullptr;
    PingWeaponSetFunction g_ping_weapon_set_original = nullptr;
    bool g_ping_weapon_set_hook_created = false;

    void* g_move_item_target = nullptr;
    MoveItemFunction g_move_item_original = nullptr;
    bool g_move_item_hook_created = false;

    ItemInteraction g_destroy_item = nullptr;
    ChangeGold g_change_gold = nullptr;
    ChangeEquipmentVisibility g_set_equipment_visibility = nullptr;
    GetPvPUpgradeEncodedText g_get_pvp_upgrade_encoded_text = nullptr;

    // Native salvage functions are characterized for parity and future use. The
    // public legacy API intentionally keeps its frame/button routes below.
    VoidFunction g_native_salvage_cancel = nullptr;
    VoidFunction g_native_salvage_complete = nullptr;
    VoidFunction g_native_salvage_materials = nullptr;

    GW::SalvageSessionInfo* g_salvage_session = nullptr;
    GW::BaseArray<GW::PvPItemUpgradeInfo> g_pvp_item_upgrades;
    GW::BaseArray<GW::PvPItemInfo> g_pvp_items;
    GW::BaseArray<GW::CompositeModelInfo>* g_composite_model_info = nullptr;
    GW::ItemFormula* g_item_formulas = nullptr;
    uint32_t g_item_formula_count = 0;

    GW::HookEntry g_ping_ui_entry;
    GW::HookEntry g_item_action_ui_entry;
    std::unordered_map<GW::HookEntry*, GW::Items::ItemClickCallback> g_item_click_callbacks;
    bool g_hooks_enabled = false;

    template <typename Function>
    Function TextFunction(const uintptr_t address)
    {
        return GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    void* TextTarget(const uintptr_t address)
    {
        return GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
            ? reinterpret_cast<void*>(address) : nullptr;
    }

    template <typename T>
    void SetArray(GW::BaseArray<T>& array, T* buffer, const uint32_t size)
    {
        array.m_buffer = buffer;
        array.m_capacity = size;
        array.m_size = size;
    }

    template <typename T>
    void ResetArray(GW::BaseArray<T>& array)
    {
        SetArray(array, static_cast<T*>(nullptr), 0);
    }

    bool IsStorageItem(const GW::Item* item)
    {
        return item && item->bag
            && item->bag->bag_type == GW::Constants::BagType::Storage;
    }

    GW::Inventory* FindInventoryById(const uint32_t inventory_id)
    {
        if (!inventory_id) return nullptr;
        auto* context = GW::GetItemContext();
        if (!context || !context->inventory_table.m_slotListArray.valid()) return nullptr;

        // The game's THash stores Inventory nodes intrusively. Each bucket's
        // first dword supplies the offset of its embedded link; the next-node
        // pointer is at offset + sizeof(void*). Walking all buckets is
        // equivalent to the legacy Hash32 lookup without importing a second
        // hash implementation into ItemMgr.
        struct RawList {
            size_t link_offset;
            void* previous_link;
            GW::Inventory* next_node;
        };
        static_assert(sizeof(RawList) == 0xc);

        const auto& slots = context->inventory_table.m_slotListArray;
        const auto* bucket = reinterpret_cast<const RawList*>(slots.m_buffer);
        for (uint32_t i = 0; bucket && i < slots.m_size; ++i) {
            auto* inventory = bucket[i].next_node;
            while (inventory && !(reinterpret_cast<uintptr_t>(inventory) & 1u)) {
                if (inventory->inventory_id() == inventory_id) return inventory;
                const auto next_address = reinterpret_cast<const std::byte*>(inventory)
                    + bucket[i].link_offset + sizeof(void*);
                inventory = *reinterpret_cast<GW::Inventory* const*>(next_address);
            }
        }
        return nullptr;
    }

    uint32_t ItemIdFromInteraction(const GW::UI::InteractionMessage* interaction)
    {
        if (!interaction || !interaction->wParam || !*interaction->wParam) return 0;
        const auto* context = static_cast<const std::byte*>(*interaction->wParam);
        return *reinterpret_cast<const uint32_t*>(context + 0x18);
    }

    void InvokeItemClickCallbacks(
        GW::UI::UIPacket::kMouseAction* action, GW::Item* item, GW::HookStatus& status)
    {
        for (auto& [entry, callback] : g_item_click_callbacks) {
            (void)entry;
            callback(&status, action, item);
            ++status.altitude;
        }
    }

    void __cdecl PingWeaponSetDetour(
        const uint32_t agent_id, const uint32_t weapon_item_id, const uint32_t offhand_item_id)
    {
        GW::Hook::EnterHook();
        GW::UI::UIPacket::kSendPingWeaponSet packet{
            agent_id, weapon_item_id, offhand_item_id
        };
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendPingWeaponSet, &packet);
        GW::Hook::LeaveHook();
    }

    void __cdecl MoveItemDetour(
        const uint32_t item_id, const uint32_t quantity,
        const uint32_t bag_index, const uint32_t slot)
    {
        GW::Hook::EnterHook();
        GW::UI::UIPacket::kSendMoveItem packet{item_id, quantity, bag_index, slot};
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendMoveItem, &packet);
        GW::Hook::LeaveHook();
    }

    void __cdecl InventoryActionDetour(
        GW::UI::InteractionMessage* interaction,
        GW::UI::UIPacket::kMouseAction* action,
        void* lparam)
    {
        GW::Hook::EnterHook();
        GW::HookStatus status;
        if (interaction && action
            && interaction->message_id == GW::UI::UIMessage::kMouseClick2) {
            auto* frame = GW::UI::GetFrameById(action->frame_id);
            const auto* frame_context = static_cast<const std::byte*>(GW::UI::GetFrameContext(frame));
            const auto item_id = frame_context
                ? *reinterpret_cast<const uint32_t*>(frame_context + 0x1c) : 0;
            InvokeItemClickCallbacks(action, GW::Items::GetItemById(item_id), status);
        }
        if (!status.blocked && g_inventory_action_original)
            g_inventory_action_original(interaction, action, lparam);
        GW::Hook::LeaveHook();
    }

    void __cdecl ItemKitInteractionDetour(
        GW::UI::InteractionMessage* interaction,
        GW::UI::UIPacket::kMouseAction* action,
        void* lparam)
    {
        GW::Hook::EnterHook();
        bool invoke_original = true;
        if (interaction && action) {
            if (interaction->message_id == GW::UI::UIMessage::kMouseUp
                && (action->current_state == static_cast<GW::UI::UIPacket::ActionState>(0xd)
                    || action->current_state == static_cast<GW::UI::UIPacket::ActionState>(0xe))) {
                const auto item_id = ItemIdFromInteraction(interaction);
                if (item_id) {
                    GW::UI::UIPacket::kUseKitOnItem packet{
                        item_id,
                        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(action->wparam))
                    };
                    const auto message = action->current_state
                        == static_cast<GW::UI::UIPacket::ActionState>(0xd)
                        ? GW::UI::UIMessage::kIdentifyItem
                        : GW::UI::UIMessage::kSalvageItem;
                    if (!GW::UI::SendUIMessage(message, &packet))
                        action->current_state = static_cast<GW::UI::UIPacket::ActionState>(0);
                }
            } else if (interaction->message_id == GW::UI::UIMessage::kMouseClick2
                && action->child_offset_id == 2
                && action->current_state == GW::UI::UIPacket::MouseUp) {
                const auto item_id = ItemIdFromInteraction(interaction);
                if (item_id) {
                    GW::UI::UIPacket::kUseKitOnItem packet{
                        item_id,
                        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(action->wparam))
                    };
                    invoke_original = GW::UI::SendUIMessage(
                        GW::UI::UIMessage::kIdentifyItem, &packet);
                }
            } else if (static_cast<uint32_t>(interaction->message_id) == 0x5d) {
                const auto* context = interaction->wParam && *interaction->wParam
                    ? static_cast<const std::byte*>(*interaction->wParam) : nullptr;
                if (!context || *reinterpret_cast<const uint32_t*>(context + 0xc) != 0)
                    invoke_original = false;
            }
        }
        if (invoke_original && g_item_kit_original)
            g_item_kit_original(interaction, action, lparam);
        GW::Hook::LeaveHook();
    }

    void __cdecl UseItemInteractionDetour(
        GW::UI::InteractionMessage* interaction,
        GW::UI::UIPacket::kMouseAction* action,
        void* lparam)
    {
        GW::Hook::EnterHook();
        GW::Item* item = nullptr;
        GW::HookStatus status;
        if (interaction && action
            && interaction->message_id == GW::UI::UIMessage::kMouseClick2
            && interaction->wParam && *interaction->wParam) {
            const auto* context = static_cast<const std::byte*>(*interaction->wParam);
            if (action->child_offset_id >= 2) {
                const uint32_t slot = action->child_offset_id - 2;
                const uint32_t size = *reinterpret_cast<const uint32_t*>(context + 0x10);
                const auto* buffer = *reinterpret_cast<const uint32_t* const*>(context + 0x8);
                if (buffer && slot < size) item = GW::Items::GetItemById(buffer[slot]);
            }
            InvokeItemClickCallbacks(action, item, status);
            if (!status.blocked
                && action->current_state == GW::UI::UIPacket::MouseDoubleClick) {
                status.blocked = !GW::UI::SendUIMessage(
                    GW::UI::UIMessage::kSendUseItem,
                    reinterpret_cast<void*>(static_cast<uintptr_t>(item ? item->item_id : 0)));
            }
        }
        if (!status.blocked && g_use_item_original)
            g_use_item_original(interaction, action, lparam);
        GW::Hook::LeaveHook();
    }

    void __cdecl SalvagePopupDetour(
        GW::UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        GW::Hook::EnterHook();
        if (g_salvage_popup_original)
            g_salvage_popup_original(interaction, wparam, lparam);
        if (interaction) {
            if (interaction->message_id == GW::UI::UIMessage::kInitFrame) {
                g_salvage_session = interaction->wParam
                    ? *reinterpret_cast<GW::SalvageSessionInfo**>(interaction->wParam) : nullptr;
            } else if (interaction->message_id == GW::UI::UIMessage::kDestroyFrame) {
                g_salvage_session = nullptr;
            }
        }
        GW::Hook::LeaveHook();
    }

    void OnPingUIMessage(
        GW::HookStatus* status, GW::UI::UIMessage message, void* wparam, void*)
    {
        if (!status || status->blocked || message != GW::UI::UIMessage::kSendPingWeaponSet
            || !wparam || !g_ping_weapon_set_original) return;
        const auto* packet = static_cast<const GW::UI::UIPacket::kSendPingWeaponSet*>(wparam);
        g_ping_weapon_set_original(
            packet->agent_id, packet->weapon_item_id, packet->offhand_item_id);
    }

    void OnItemActionUIMessage(
        GW::HookStatus* status, const GW::UI::UIMessage message, void* wparam, void*)
    {
        if (!status) return;
        if (message == GW::UI::UIMessage::kSendMoveItem) {
            if (!wparam || !g_move_item_original) return;
            auto* packet = static_cast<GW::UI::UIPacket::kSendMoveItem*>(wparam);
            auto* item = GW::Items::GetItemById(packet->item_id);
            auto* bag = GW::Items::GetBagByIndex(packet->bag_index);
            if (!status->blocked && !GW::Items::CanAccessXunlaiChest()
                && (IsStorageItem(item)
                    || (bag && bag->bag_type == GW::Constants::BagType::Storage))) {
                status->blocked = true;
            }
            if (status->blocked || !item || !bag) return;
            if (!packet->quantity) packet->quantity = item->quantity;
            packet->quantity = std::min<uint32_t>(packet->quantity, item->quantity);
            g_move_item_original(
                packet->item_id, packet->quantity, packet->bag_index, packet->slot);
            return;
        }
        if (message == GW::UI::UIMessage::kShowXunlaiChest
            && !GW::Items::CanAccessXunlaiChest()) {
            auto* storage = GW::UI::GetFrameByLabel(L"InvAccount");
            GW::UI::SetFrameVisible(GW::UI::GetChildFrame(storage, 2), false);
            GW::UI::SetFrameVisible(GW::UI::GetChildFrame(storage, 3), false);
        }
    }

    void ResolveLegacyItemTargets()
    {
        auto reference = GW::Scanner::FindAssertion("InvSalvage.cpp", "m_toolId", 0, 0);
        g_salvage_popup_target = TextTarget(GW::Scanner::ToFunctionStart(reference, 0x200));

        reference = GW::Scanner::FindAssertion(
            "InvSlot.cpp", "!m_dragOverlayTexture", 0, 0);
        g_item_kit_target = TextTarget(GW::Scanner::ToFunctionStart(reference, 0xfff));

        reference = GW::Scanner::FindUseOfString(
            "InvBag.cpp", 0, GW::ScannerSection::Section_TEXT);
        g_use_item_target = TextTarget(GW::Scanner::ToFunctionStart(reference, 0xfff));

        reference = GW::Scanner::Find(
            "\x6a\x14\xe8\0\0\0\0\x83\xc4\x08\x5d\xc2\x04\0",
            "xxx????xxxxxxx");
        g_change_gold = TextFunction<ChangeGold>(GW::Scanner::ToFunctionStart(reference, 0xff));

        reference = GW::Scanner::FindAssertion(
            "InvElementBag.cpp", "No valid case for switch variable 'msg.code'", 0, 0);
        g_inventory_action_target = TextTarget(GW::Scanner::ToFunctionStart(reference, 0xfff));

        reference = GW::Scanner::FindUseOfString(
            "InvTrash.cpp", 0, GW::ScannerSection::Section_TEXT);
        g_destroy_item = TextFunction<ItemInteraction>(
            GW::Scanner::ToFunctionStart(reference, 0xfff));

        reference = GW::Scanner::FindAssertion(
            "GmItemHelpers.cpp", "quantity == sourceQuantityTotal", 0, 0);
        g_move_item_target = TextTarget(GW::Scanner::ToFunctionStart(reference, 0xff));

        reference = GW::Scanner::Find("\x8b\x42\x04\x51\x23\xc1", "xxxxxx", 7);
        g_set_equipment_visibility = TextFunction<ChangeEquipmentVisibility>(
            GW::Scanner::FunctionFromNearCall(reference));

        reference = GW::Scanner::FindAssertion(
            "\\Code\\Gw\\Ui\\Game\\GmWeaponBar.cpp",
            "slotIndex < ITEM_PLAYER_EQUIP_SETS", 0, 0x128);
        g_ping_weapon_set_target = TextTarget(GW::Scanner::FunctionFromNearCall(reference));
    }

    void ResolveNativeSalvageTargets()
    {
        const auto anchor = GW::Scanner::FindAssertion(
            "\\Code\\Gw\\Ui\\Game\\GmView.cpp", "param.notifyData", 0, 0);
        if (!anchor || anchor < 0x64) return;
        const auto lower_bound = anchor - 0x64;
        auto call = GW::Scanner::FindInRange(
            "\xe8", "x", 0, static_cast<DWORD>(anchor), static_cast<DWORD>(lower_bound));
        g_native_salvage_cancel = TextFunction<VoidFunction>(
            GW::Scanner::FunctionFromNearCall(call));
        if (!call || call <= lower_bound) return;

        call = GW::Scanner::FindInRange(
            "\xe8", "x", 0, static_cast<DWORD>(call - 1), static_cast<DWORD>(lower_bound));
        g_native_salvage_complete = TextFunction<VoidFunction>(
            GW::Scanner::FunctionFromNearCall(call));
        if (!call || call <= lower_bound) return;

        call = GW::Scanner::FindInRange(
            "\xe8", "x", 0, static_cast<DWORD>(call - 1), static_cast<DWORD>(lower_bound));
        g_native_salvage_materials = TextFunction<VoidFunction>(
            GW::Scanner::FunctionFromNearCall(call));
    }

    void ResolveStaticItemData()
    {
        auto reference = GW::Scanner::FindAssertion(
            "\\Code\\Gw\\Const\\ConstItemPvp.cpp",
            "unlockIndex < ITEM_PVP_UNLOCK_COUNT", 0, 0);
        if (reference) {
            const auto address = *reinterpret_cast<const uintptr_t*>(reference + 0x15);
            const auto count = *reinterpret_cast<const uint32_t*>(reference - 0xb);
            if (GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_RDATA))
                SetArray(g_pvp_item_upgrades,
                    reinterpret_cast<GW::PvPItemUpgradeInfo*>(address), count);
        }

        reference = GW::Scanner::FindAssertion(
            "\\Code\\Gw\\Const\\ConstItemPvp.cpp",
            "index < ITEM_PVP_ITEM_COUNT", 0, 0);
        if (reference) {
            const auto address = *reinterpret_cast<const uintptr_t*>(reference + 0x15);
            const auto count = *reinterpret_cast<const uint32_t*>(reference - 0xb);
            if (GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_RDATA))
                SetArray(g_pvp_items, reinterpret_cast<GW::PvPItemInfo*>(address), count);
        }

        const auto composite_operand = GW::Scanner::FindAssertion(
            "\\Code\\Gw\\Composite\\Data\\CpsData.cpp",
            "id < s_items.Count()", 0, -0xb);
        if (composite_operand) {
            const auto address = *reinterpret_cast<const uintptr_t*>(composite_operand) - 8;
            if (GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_DATA))
                g_composite_model_info =
                    reinterpret_cast<GW::BaseArray<GW::CompositeModelInfo>*>(address);
        }

        reference = GW::Scanner::Find(
            "\xff\x75\x0c\x81\xc1\xb4\0\0\0", "xxxxxxxxx", -0x11);
        g_get_pvp_upgrade_encoded_text = TextFunction<GetPvPUpgradeEncodedText>(reference);

        // ConstItem checks the index before computing the table address with a 3 * 8 byte stride.
        const auto use = GW::Scanner::FindUseOfString("formula < ITEM_FORMULAS");
        if (use && memcmp(reinterpret_cast<const void*>(use - 0x13), "\x81\xfe", 2) == 0
            && memcmp(reinterpret_cast<const void*>(use + 9), "\x8d\x04\x76\x8d\x04\xc5", 6) == 0) {
            const auto count = *reinterpret_cast<const uint32_t*>(use - 0x11);
            const auto formulas = *reinterpret_cast<const uintptr_t*>(use + 0xf);
            uintptr_t end = 0;
            GW::Scanner::GetSectionAddressRange(GW::ScannerSection::Section_RDATA, nullptr, &end);
            if (GW::Scanner::IsValidPtr(formulas, GW::ScannerSection::Section_RDATA)
                && count <= (end - formulas) / sizeof(GW::ItemFormula)) {
                g_item_formulas = reinterpret_cast<GW::ItemFormula*>(formulas);
                g_item_formula_count = count;
            }
        }
    }

    void CreateItemHooks()
    {
        if (g_inventory_action_target) {
            g_inventory_action_hook_created = GW::Hook::CreateHook(
                &g_inventory_action_target, reinterpret_cast<void*>(&InventoryActionDetour),
                reinterpret_cast<void**>(&g_inventory_action_original)) == 0;
        }
        if (g_item_kit_target) {
            g_item_kit_hook_created = GW::Hook::CreateHook(
                &g_item_kit_target, reinterpret_cast<void*>(&ItemKitInteractionDetour),
                reinterpret_cast<void**>(&g_item_kit_original)) == 0;
        }
        if (g_use_item_target) {
            g_use_item_hook_created = GW::Hook::CreateHook(
                &g_use_item_target, reinterpret_cast<void*>(&UseItemInteractionDetour),
                reinterpret_cast<void**>(&g_use_item_original)) == 0;
        }
        if (g_salvage_popup_target) {
            g_salvage_popup_hook_created = GW::Hook::CreateHook(
                &g_salvage_popup_target, reinterpret_cast<void*>(&SalvagePopupDetour),
                reinterpret_cast<void**>(&g_salvage_popup_original)) == 0;
        }
        if (g_ping_weapon_set_target) {
            g_ping_weapon_set_hook_created = GW::Hook::CreateHook(
                &g_ping_weapon_set_target, reinterpret_cast<void*>(&PingWeaponSetDetour),
                reinterpret_cast<void**>(&g_ping_weapon_set_original)) == 0;
        }
        if (g_move_item_target) {
            g_move_item_hook_created = GW::Hook::CreateHook(
                &g_move_item_target, reinterpret_cast<void*>(&MoveItemDetour),
                reinterpret_cast<void**>(&g_move_item_original)) == 0;
        }
    }

    bool InitializeItemImpl()
    {
        ResolveLegacyItemTargets();
        ResolveNativeSalvageTargets();
        ResolveStaticItemData();
        CreateItemHooks();
        g_salvage_session = nullptr;
        // The three native salvage helpers are characterized for future use and are
        // deliberately optional. Everything below backs an existing public API or
        // a legacy interaction hook and is required for manager readiness.
        return g_inventory_action_hook_created && g_item_kit_hook_created
            && g_use_item_hook_created && g_salvage_popup_hook_created
            && g_ping_weapon_set_hook_created && g_move_item_hook_created
            && g_destroy_item && g_change_gold && g_set_equipment_visibility
            && g_get_pvp_upgrade_encoded_text
            && g_pvp_item_upgrades.m_buffer && g_pvp_item_upgrades.m_size
            && g_pvp_items.m_buffer && g_pvp_items.m_size
            && g_composite_model_info && g_item_formulas && g_item_formula_count;
    }

    void EnableItemHooksImpl()
    {
        if (g_hooks_enabled) return;
        if (g_inventory_action_hook_created) GW::Hook::EnableHooks(g_inventory_action_target);
        if (g_item_kit_hook_created) GW::Hook::EnableHooks(g_item_kit_target);
        if (g_use_item_hook_created) GW::Hook::EnableHooks(g_use_item_target);
        if (g_salvage_popup_hook_created) GW::Hook::EnableHooks(g_salvage_popup_target);
        if (g_ping_weapon_set_hook_created) GW::Hook::EnableHooks(g_ping_weapon_set_target);
        if (g_move_item_hook_created) GW::Hook::EnableHooks(g_move_item_target);

        if (g_ping_weapon_set_hook_created) {
            GW::UI::RegisterUIMessageCallback(
                &g_ping_ui_entry, GW::UI::UIMessage::kSendPingWeaponSet,
                &OnPingUIMessage, 1);
        }
        if (g_move_item_hook_created) {
            GW::UI::RegisterUIMessageCallback(
                &g_item_action_ui_entry, GW::UI::UIMessage::kSendMoveItem,
                &OnItemActionUIMessage, 1);
        }
        GW::UI::RegisterUIMessageCallback(
            &g_item_action_ui_entry, GW::UI::UIMessage::kShowXunlaiChest,
            &OnItemActionUIMessage, 1);
        g_hooks_enabled = true;
    }

    void DisableItemHooksImpl()
    {
        if (!g_hooks_enabled) return;
        GW::UI::RemoveUIMessageCallback(&g_ping_ui_entry);
        GW::UI::RemoveUIMessageCallback(&g_item_action_ui_entry);
        if (g_inventory_action_hook_created) GW::Hook::DisableHooks(g_inventory_action_target);
        if (g_item_kit_hook_created) GW::Hook::DisableHooks(g_item_kit_target);
        if (g_use_item_hook_created) GW::Hook::DisableHooks(g_use_item_target);
        if (g_salvage_popup_hook_created) GW::Hook::DisableHooks(g_salvage_popup_target);
        if (g_ping_weapon_set_hook_created) GW::Hook::DisableHooks(g_ping_weapon_set_target);
        if (g_move_item_hook_created) GW::Hook::DisableHooks(g_move_item_target);
        g_hooks_enabled = false;
    }

    void ExitItemImpl()
    {
        DisableItemHooksImpl();
        if (g_inventory_action_hook_created) GW::Hook::RemoveHook(g_inventory_action_target);
        if (g_item_kit_hook_created) GW::Hook::RemoveHook(g_item_kit_target);
        if (g_use_item_hook_created) GW::Hook::RemoveHook(g_use_item_target);
        if (g_salvage_popup_hook_created) GW::Hook::RemoveHook(g_salvage_popup_target);
        if (g_ping_weapon_set_hook_created) GW::Hook::RemoveHook(g_ping_weapon_set_target);
        if (g_move_item_hook_created) GW::Hook::RemoveHook(g_move_item_target);

        g_inventory_action_target = nullptr;
        g_inventory_action_original = nullptr;
        g_inventory_action_hook_created = false;
        g_item_kit_target = nullptr;
        g_item_kit_original = nullptr;
        g_item_kit_hook_created = false;
        g_use_item_target = nullptr;
        g_use_item_original = nullptr;
        g_use_item_hook_created = false;
        g_salvage_popup_target = nullptr;
        g_salvage_popup_original = nullptr;
        g_salvage_popup_hook_created = false;
        g_ping_weapon_set_target = nullptr;
        g_ping_weapon_set_original = nullptr;
        g_ping_weapon_set_hook_created = false;
        g_move_item_target = nullptr;
        g_move_item_original = nullptr;
        g_move_item_hook_created = false;
        g_destroy_item = nullptr;
        g_change_gold = nullptr;
        g_set_equipment_visibility = nullptr;
        g_get_pvp_upgrade_encoded_text = nullptr;
        g_native_salvage_cancel = nullptr;
        g_native_salvage_complete = nullptr;
        g_native_salvage_materials = nullptr;
        g_salvage_session = nullptr;
        ResetArray(g_pvp_item_upgrades);
        ResetArray(g_pvp_items);
        g_composite_model_info = nullptr;
        g_item_formulas = nullptr;
        g_item_formula_count = 0;
        g_item_click_callbacks.clear();
    }

}

namespace GW::Internal {
    bool InitializeItem() { return InitializeItemImpl(); }
    void ExitItem() { ExitItemImpl(); }
    void EnableItemHooks() { EnableItemHooksImpl(); }
    void DisableItemHooks() { DisableItemHooksImpl(); }
}

namespace GW {
    bool Item::GetIsZcoin() const
    {
        return model_file_id == 31202 || model_file_id == 31203 || model_file_id == 31204;
    }

    bool Item::GetIsMaterial() const
    {
        return type == Constants::ItemType::Materials_Zcoins && !GetIsZcoin();
    }

    ItemModifier* Item::GetModifier(const uint32_t identifier) const
    {
        for (uint32_t i = 0; mod_struct && i < mod_struct_size; ++i) {
            if (mod_struct[i].identifier() == identifier) return &mod_struct[i];
        }
        return nullptr;
    }
}

namespace GW::Items {
    SalvageSessionInfo* GetSalvageSessionInfo()
    {
        return g_salvage_session;
    }

    ItemArray* GetItemArray()
    {
        auto* context = GetItemContext();
        return context && context->item_array.valid() ? &context->item_array : nullptr;
    }

    Inventory* GetInventory()
    {
        const auto* context = GetItemContext();
        return context ? context->inventory : nullptr;
    }

    Inventory* GetHeroInventory(const Constants::HeroID hero_id)
    {
        const auto* world = GetWorldContext();
        if (!world || !world->hero_flags.valid()) return nullptr;
        for (const auto& hero : world->hero_flags) {
            if (hero.hero_id == hero_id) return FindInventoryById(hero.inventory_id);
        }
        return nullptr;
    }

    Bag** GetBagArray()
    {
        auto* inventory = GetInventory();
        return inventory ? inventory->bags : nullptr;
    }

    Bag* GetBag(const Constants::Bag bag_id)
    {
        const auto id = static_cast<uint8_t>(bag_id);
        auto** bags = GetBagArray();
        return bags && id >= 1 && id <= 22 ? bags[id] : nullptr;
    }

    Bag* GetBagByIndex(const uint32_t bag_index)
    {
        return GetBag(static_cast<Constants::Bag>(static_cast<uint8_t>(bag_index + 1)));
    }

    uint32_t GetMaterialStorageStackSize()
    {
        const auto* game = GetGameContext();
        const auto* account = game ? game->account : nullptr;
        if (account && account->account_unlocked_counts.valid()) {
            for (const auto& unlock : account->account_unlocked_counts) {
                if (unlock.id == 0x83) return unlock.unk1 * 250 + 250;
            }
        }
        return 250;
    }

    Item* GetItemBySlot(const Bag* bag, const uint32_t slot)
    {
        if (!bag || !slot || !bag->items.valid() || slot > bag->items.size()) return nullptr;
        const auto item = bag->items.get(slot - 1);
        return item ? *item : nullptr;
    }

    Item* GetHoveredItem()
    {
        const auto* tooltip = UI::GetCurrentTooltip();
        if (!tooltip || !tooltip->payload) return nullptr;
        uint32_t item_id = 0;
        if (tooltip->payload_len == 8 && tooltip->payload[1] == 0xff) {
            item_id = tooltip->payload[0];
        } else if (tooltip->payload_len == 0xc && tooltip->payload[2] == 0xff) {
            item_id = tooltip->payload[0] ? tooltip->payload[0] : tooltip->payload[1];
        }
        return GetItemById(item_id);
    }

    Item* GetItemById(const uint32_t item_id)
    {
        if (!item_id) return nullptr;
        const auto* items = GetItemArray();
        const auto entry = items ? items->get(item_id) : nullptr;
        return entry ? *entry : nullptr;
    }

    bool UseItem(const Item* item)
    {
        if (!g_use_item_target || !item || !item->bag || !CanInteractWithItem(item)) return false;
        if (item->type != Constants::ItemType::Kit) {
            struct SyntheticBagContext {
                uint32_t bag_index;
                uint32_t h0004;
                const Item* item_buffer;
                uint32_t capacity;
                uint32_t size;
                uint32_t param;
                uint32_t item_id;
                uint32_t h001c;
                uint32_t h0020;
                uint32_t h0024;
            } context{item->bag->index, 0, item, 1, 1, 0, item->item_id, 0, 0, 0};
            static_assert(sizeof(SyntheticBagContext) == 0x28);
            void* context_pointer = &context;
            UI::InteractionMessage interaction{
                0, UI::UIMessage::kMouseClick2, reinterpret_cast<void**>(&context_pointer)
            };
            uint32_t action_context[2] = {item->item_id, item->bag->index};
            UI::UIPacket::kMouseAction action{
                0, 2, UI::UIPacket::MouseDoubleClick, action_context, nullptr
            };
            reinterpret_cast<ItemInteraction>(g_use_item_target)(&interaction, &action, nullptr);
            return true;
        }

        auto* inventory = UI::GetFrameByLabel(L"Inventory");
        auto* button = static_cast<ButtonFrame*>(
            UI::GetChildFrame(inventory, item->bag->index, static_cast<uint32_t>(item->slot) + 2));
        if (!button) {
            auto* aggregate = UI::GetFrameByLabel(L"InvAggregate");
            auto* scrollable = static_cast<ScrollableFrame*>(UI::GetChildFrame(aggregate, 0));
            auto* item_frame = scrollable
                ? UI::GetFrameById(scrollable->GetItemFrameId(item->bag->index)) : nullptr;
            button = static_cast<ButtonFrame*>(
                UI::GetChildFrame(item_frame, static_cast<uint32_t>(item->slot) + 2));
        }
        return button && button->DoubleClick();
    }

    bool EquipItem(const Item* item, uint32_t agent_id)
    {
        if (!CanInteractWithItem(item)) return false;
        if (!agent_id) agent_id = Agents::GetControlledCharacterId();
        if (!item || !agent_id || !Agents::GetAgentByID(agent_id)) return false;
        uint32_t packet[]{item->item_id, agent_id};
        return UI::SendUIMessage(UI::UIMessage::kEquipItem, packet);
    }

    bool DropItem(const Item* item, const uint32_t quantity)
    {
        if (!item) return false;
        auto* frame = UI::GetChildFrame(UI::GetFrameByLabel(L"Game"), 6);
        uint32_t marker = 6;
        UI::UIPacket::kMouseCoordsClick packet{};
        packet.h0008 = 6;
        packet.h000c = item->item_id;
        packet.h0010 = &marker;
        const uint32_t amount = std::min<uint32_t>(quantity, item->quantity);
        if (!UI::SendFrameUIMessage(frame, UI::UIMessage::kMouseUp, &packet)) return false;
        if (item->quantity < 2 || !amount) return true;
        auto* edit = static_cast<EditableTextFrame*>(UI::GetFrameByLabel(L"EditValue"));
        if (!edit) return false;
        wchar_t value[16] = {};
        std::swprintf(value, std::size(value), L"%u", amount);
        edit->SetValue(value);
        return UI::ButtonClick(UI::GetFrameByLabel(L"BtnOk"));
    }

    bool PingWeaponSet(
        const uint32_t agent_id, const uint32_t weapon_item_id, const uint32_t offhand_item_id)
    {
        if (!g_ping_weapon_set_target || !agent_id) return false;
        reinterpret_cast<PingWeaponSetFunction>(g_ping_weapon_set_target)(
            agent_id, weapon_item_id, offhand_item_id);
        return true;
    }

    bool CanInteractWithItem(const Item* item)
    {
        return (item && !IsStorageItem(item)) || CanAccessXunlaiChest();
    }

    bool PickUpItem(const Item* item, const uint32_t call_target)
    {
        if (!item) return false;
        UI::UIPacket::kSendWorldAction packet{
            static_cast<WorldActionId>(3), item->agent_id, call_target == 0
        };
        return UI::SendUIMessage(UI::UIMessage::kSendWorldAction, &packet);
    }

    bool OpenXunlaiWindow(
        const bool anniversary_pane_unlocked, const bool storage_pane_unlocked)
    {
        UI::UIPacket::kShowXunlaiChest packet{
            0, storage_pane_unlocked, anniversary_pane_unlocked
        };
        return UI::SendUIMessage(UI::UIMessage::kShowXunlaiChest, &packet);
    }

    bool CanAccessXunlaiChest()
    {
        if (Map::GetInstanceType() != Constants::InstanceType::Outpost) return false;
        const auto* info = Map::GetMapInfo(Map::GetMapID());
        if (info && info->region == Region::Region_Presearing) return false;
        const auto* player = PlayerMgr::GetPlayerByID(0);
        return player && !(player->reforged_or_dhuums_flags & 2);
    }

    bool DropGold(const uint32_t amount)
    {
        if (GetGoldAmountOnCharacter() < amount) return false;
        auto* frame = UI::GetChildFrame(UI::GetFrameByLabel(L"Game"), 6);
        UI::UIPacket::kMouseAction packet{
            0, 0x78, UI::UIPacket::MouseUp,
            reinterpret_cast<void*>(static_cast<uintptr_t>(amount)), nullptr
        };
        return UI::SendFrameUIMessage(frame, UI::UIMessage::kMouseClick2, &packet);
    }

    bool SalvageStart(const uint32_t salvage_kit_id, const uint32_t item_id)
    {
        if (!g_item_kit_target
            || !CanInteractWithItem(GetItemById(salvage_kit_id))
            || !CanInteractWithItem(GetItemById(item_id))) return false;
        std::array<std::byte, 0x30> context{};
        *reinterpret_cast<uint32_t*>(context.data() + 0x18) = item_id;
        void* context_pointer = context.data();
        UI::InteractionMessage interaction{
            0, UI::UIMessage::kMouseUp, reinterpret_cast<void**>(&context_pointer)
        };
        UI::UIPacket::kMouseAction action{
            0, 0, static_cast<UI::UIPacket::ActionState>(0xe),
            reinterpret_cast<void*>(static_cast<uintptr_t>(salvage_kit_id)), nullptr
        };
        action.lparam = &action.current_state;
        reinterpret_cast<ItemInteraction>(g_item_kit_target)(&interaction, &action, nullptr);
        return true;
    }

    bool IdentifyItem(const uint32_t identification_kit_id, const uint32_t item_id)
    {
        if (!g_item_kit_target
            || !CanInteractWithItem(GetItemById(identification_kit_id))
            || !CanInteractWithItem(GetItemById(item_id))) return false;
        std::array<std::byte, 0x30> context{};
        *reinterpret_cast<uint32_t*>(context.data() + 0x18) = item_id;
        void* context_pointer = context.data();
        UI::InteractionMessage interaction{
            0, UI::UIMessage::kMouseUp, reinterpret_cast<void**>(&context_pointer)
        };
        UI::UIPacket::kMouseAction action{
            0, 0, static_cast<UI::UIPacket::ActionState>(0xd),
            reinterpret_cast<void*>(static_cast<uintptr_t>(identification_kit_id)), nullptr
        };
        action.lparam = &action.current_state;
        reinterpret_cast<ItemInteraction>(g_item_kit_target)(&interaction, &action, nullptr);
        return true;
    }

    bool SalvageSessionCancel()
    {
        const auto* session = g_salvage_session;
        if (!session) return false;
        return UI::ButtonClick(UI::GetChildFrame(UI::GetFrameById(session->frame_id), 1));
    }

    bool DestroyItem(const uint32_t item_id)
    {
        if (!g_destroy_item || !item_id || !GetItemById(item_id)) return false;
        auto* game = UI::GetFrameByLabel(L"Game");
        if (!game) return false;
        const auto previous = game->field105_0x1c4;
        game->field105_0x1c4 = item_id;
        UI::InteractionMessage interaction{0, UI::UIMessage::kMouseClick2, nullptr};
        UI::UIPacket::kMouseAction action{
            game->frame_id, 0x69, UI::UIPacket::DragRelease, nullptr, nullptr
        };
        g_destroy_item(&interaction, &action, nullptr);
        game->field105_0x1c4 = previous;
        return true;
    }

    bool SalvageMaterials()
    {
        auto* session = g_salvage_session;
        if (!session) return false;
        const auto saved = *session;
        const auto frame_id = session->frame_id;
        session->chosen_salvagable = 3;
        session->salvagable_1 = 0;
        session->salvagable_2 = 0;
        session->salvagable_3 = 0;
        const bool result = UI::ButtonClick(
            UI::GetChildFrame(UI::GetFrameById(frame_id), 2));
        if (g_salvage_session) *g_salvage_session = saved;
        return result;
    }

    uint32_t GetGoldAmountOnCharacter()
    {
        const auto* inventory = GetInventory();
        return inventory ? inventory->gold_character : 0;
    }

    uint32_t GetGoldAmountInStorage()
    {
        const auto* inventory = GetInventory();
        return inventory ? inventory->gold_storage : 0;
    }

    uint32_t DepositGold(uint32_t amount)
    {
        if (!CanAccessXunlaiChest() || !g_change_gold) return 0;
        const auto storage = GetGoldAmountInStorage();
        const auto character = GetGoldAmountOnCharacter();
        if (!amount) {
            amount = std::min<uint32_t>(1000000 - storage, character);
        } else if (storage + amount > 1000000 || character < amount) {
            return 0;
        }
        uint32_t packet[5] = {0, 6, 7, amount, 0};
        g_change_gold(packet);
        return amount;
    }

    uint32_t WithdrawGold(uint32_t amount)
    {
        if (!CanAccessXunlaiChest() || !g_change_gold) return 0;
        const auto storage = GetGoldAmountInStorage();
        const auto character = GetGoldAmountOnCharacter();
        if (!amount) {
            amount = std::min<uint32_t>(storage, 100000 - character);
        } else if (character + amount > 100000 || storage < amount) {
            return 0;
        }
        uint32_t packet[5] = {0, 7, 7, amount, 0};
        g_change_gold(packet);
        return amount;
    }

    bool MoveItem(
        const Item* from, const Constants::Bag bag_id,
        const uint32_t slot, const uint32_t quantity)
    {
        return MoveItem(from, GetBag(bag_id), slot, quantity);
    }

    bool MoveItem(
        const Item* item, const Bag* bag, const uint32_t slot, const uint32_t quantity)
    {
        if (!item || !bag) return false;
        UI::UIPacket::kSendMoveItem packet{item->item_id, quantity, bag->index, slot};
        return UI::SendUIMessage(UI::UIMessage::kSendMoveItem, &packet);
    }

    bool MoveItem(const Item* from, const Item* to, const uint32_t quantity)
    {
        return to && MoveItem(from, to->bag, to->slot, quantity);
    }

    bool UseItemByModelId(const uint32_t model_id, const int bag_start, const int bag_end)
    {
        return UseItem(GetItemByModelId(model_id, bag_start, bag_end));
    }

    uint32_t CountItemByModelId(const uint32_t model_id, const int bag_start, const int bag_end)
    {
        uint32_t count = 0;
        for (int bag_id = bag_start; bag_id <= bag_end; ++bag_id) {
            const auto* bag = GetBag(static_cast<Constants::Bag>(bag_id));
            if (!bag || !bag->items.valid()) continue;
            for (const auto* item : bag->items) {
                if (item && item->model_id == model_id) count += item->quantity;
            }
        }
        return count;
    }

    Item* GetItemByModelId(const uint32_t model_id, const int bag_start, const int bag_end)
    {
        for (int bag_id = bag_start; bag_id <= bag_end; ++bag_id) {
            const auto* bag = GetBag(static_cast<Constants::Bag>(bag_id));
            if (!bag || !bag->items.valid()) continue;
            for (auto* item : bag->items) {
                if (item && item->model_id == model_id) return item;
            }
        }
        return nullptr;
    }

    Item* GetItemByModelIdAndModifiers(
        const uint32_t model_id, const ItemModifier* modifiers,
        const uint32_t modifiers_len, const int bag_start, const int bag_end)
    {
        if (!modifiers || !modifiers_len) return nullptr;
        for (int bag_id = bag_start; bag_id <= bag_end; ++bag_id) {
            const auto* bag = GetBag(static_cast<Constants::Bag>(bag_id));
            if (!bag || !bag->items.valid()) continue;
            for (auto* item : bag->items) {
                if (item && item->model_id == model_id
                    && item->mod_struct_size == modifiers_len && item->mod_struct
                    && std::memcmp(item->mod_struct, modifiers,
                        sizeof(*modifiers) * modifiers_len) == 0) return item;
            }
        }
        return nullptr;
    }

    Constants::StoragePane GetStoragePage()
    {
        return static_cast<Constants::StoragePane>(
            UI::GetPreference(UI::NumberPreference::StorageBagPage));
    }

    bool GetIsStorageOpen()
    {
        return UI::GetFrameByLabel(L"InvAccount") != nullptr;
    }

    bool TryRegisterItemClickCallback(HookEntry* entry, const ItemClickCallback& callback)
    {
        return entry && callback && g_item_click_callbacks.emplace(entry, callback).second;
    }

    bool TryRemoveItemClickCallback(HookEntry* entry)
    {
        return g_item_click_callbacks.erase(entry) != 0;
    }

    void RegisterItemClickCallback(HookEntry* entry, const ItemClickCallback& callback)
    {
        TryRegisterItemClickCallback(entry, callback);
    }

    void RemoveItemClickCallback(HookEntry* entry)
    {
        TryRemoveItemClickCallback(entry);
    }

    Constants::MaterialSlot GetMaterialSlot(const Item* item)
    {
        const auto* modifier = item ? item->GetModifier(0x2508) : nullptr;
        if (!modifier || modifier->arg1() > 0x25) return Constants::MaterialSlot::Count;
        return static_cast<Constants::MaterialSlot>(modifier->arg1());
    }

    EquipmentStatus GetEquipmentVisibility(const EquipmentType type)
    {
        const auto* world = GetWorldContext();
        const auto state = world ? world->equipment_status : 0;
        return static_cast<EquipmentStatus>(
            (state >> (static_cast<uint32_t>(type) & 0x1f)) & 3);
    }

    bool SetEquipmentVisibility(const EquipmentType type, const EquipmentStatus state)
    {
        if (GetEquipmentVisibility(type) == state) return true;
        if (!g_set_equipment_visibility) return false;
        const auto shift = static_cast<uint32_t>(type) & 0x1f;
        g_set_equipment_visibility(static_cast<uint32_t>(state) << shift, 3u << shift);
        return true;
    }

    const BaseArray<PvPItemUpgradeInfo>& GetPvPItemUpgradesArray()
    {
        return g_pvp_item_upgrades;
    }

    const PvPItemUpgradeInfo* GetPvPItemUpgrade(const uint32_t index)
    {
        const auto entry = g_pvp_item_upgrades.get(index);
        return entry;
    }

    const PvPItemInfo* GetPvPItemInfo(const uint32_t index)
    {
        return g_pvp_items.get(index);
    }

    const BaseArray<PvPItemInfo>& GetPvPItemInfoArray()
    {
        return g_pvp_items;
    }

    const CompositeModelInfo* GetCompositeModelInfo(const uint32_t model_file_id)
    {
        return g_composite_model_info ? g_composite_model_info->get(model_file_id) : nullptr;
    }

    const BaseArray<CompositeModelInfo>& GetCompositeModelInfoArray()
    {
        static const BaseArray<CompositeModelInfo> empty;
        return g_composite_model_info ? *g_composite_model_info : empty;
    }

    bool GetPvPItemUpgradeEncodedName(const uint32_t index, wchar_t** out)
    {
        if (!GetPvPItemUpgrade(index) || !g_get_pvp_upgrade_encoded_text || !out) return false;
        *out = nullptr;
        wchar_t* description = nullptr;
        g_get_pvp_upgrade_encoded_text(index, 0, out, &description);
        return *out != nullptr;
    }

    bool GetPvPItemUpgradeEncodedDescription(const uint32_t index, wchar_t** out)
    {
        if (!GetPvPItemUpgrade(index) || !g_get_pvp_upgrade_encoded_text || !out) return false;
        *out = nullptr;
        wchar_t* name = nullptr;
        g_get_pvp_upgrade_encoded_text(index, 0, &name, out);
        return *out != nullptr;
    }

    const ItemFormula* GetItemFormula(const Item* item)
    {
        return item && g_item_formulas && item->item_formula < g_item_formula_count
            ? &g_item_formulas[item->item_formula] : nullptr;
    }
}

extern "C" {
    void* GetSalvageSessionInfo() { return GW::Items::GetSalvageSessionInfo(); }
    void* GetInventory() { return GW::Items::GetInventory(); }
    void* GetBag(const uint8_t bag_id) {
        return GW::Items::GetBag(static_cast<GW::Constants::Bag>(bag_id));
    }
    void* GetBagByIndex(const uint32_t bag_index) { return GW::Items::GetBagByIndex(bag_index); }
    void* GetItemBySlot(const void* bag, const uint32_t slot) {
        return GW::Items::GetItemBySlot(static_cast<const GW::Bag*>(bag), slot);
    }
    void* GetHoveredItem() { return GW::Items::GetHoveredItem(); }
    void* GetItemById(const uint32_t item_id) { return GW::Items::GetItemById(item_id); }
    void* GetItemByModelId(const uint32_t model_id, const int bag_start, const int bag_end) {
        return GW::Items::GetItemByModelId(model_id, bag_start, bag_end);
    }
    void* GetItemFormula(const void* item) {
        return const_cast<GW::ItemFormula*>(
            GW::Items::GetItemFormula(static_cast<const GW::Item*>(item)));
    }
    uint32_t GetMaterialStorageStackSize() { return GW::Items::GetMaterialStorageStackSize(); }
    uint32_t GetMaterialSlot(const void* item) {
        return static_cast<uint32_t>(
            GW::Items::GetMaterialSlot(static_cast<const GW::Item*>(item)));
    }
    uint32_t GetStoragePage() { return static_cast<uint32_t>(GW::Items::GetStoragePage()); }
    bool GetIsStorageOpen() { return GW::Items::GetIsStorageOpen(); }
    bool UseItem(const void* item) { return GW::Items::UseItem(static_cast<const GW::Item*>(item)); }
    bool EquipItem(const void* item, const uint32_t agent_id) {
        return GW::Items::EquipItem(static_cast<const GW::Item*>(item), agent_id);
    }
    bool DropItem(const void* item, const uint32_t quantity) {
        return GW::Items::DropItem(static_cast<const GW::Item*>(item), quantity);
    }
    bool PickUpItem(const void* item, const uint32_t call_target) {
        return GW::Items::PickUpItem(static_cast<const GW::Item*>(item), call_target);
    }
    bool CanInteractWithItem(const void* item) {
        return GW::Items::CanInteractWithItem(static_cast<const GW::Item*>(item));
    }
    bool PingWeaponSet(
        const uint32_t agent_id, const uint32_t weapon_item_id, const uint32_t offhand_item_id) {
        return GW::Items::PingWeaponSet(agent_id, weapon_item_id, offhand_item_id);
    }
    bool MoveItemToBag(
        const void* item, const uint8_t bag_id, const uint32_t slot, const uint32_t quantity) {
        return GW::Items::MoveItem(
            static_cast<const GW::Item*>(item), static_cast<GW::Constants::Bag>(bag_id),
            slot, quantity);
    }
    bool MoveItemToItem(const void* from, const void* to, const uint32_t quantity) {
        return GW::Items::MoveItem(
            static_cast<const GW::Item*>(from), static_cast<const GW::Item*>(to), quantity);
    }
    bool UseItemByModelId(const uint32_t model_id, const int bag_start, const int bag_end) {
        return GW::Items::UseItemByModelId(model_id, bag_start, bag_end);
    }
    uint32_t CountItemByModelId(
        const uint32_t model_id, const int bag_start, const int bag_end) {
        return GW::Items::CountItemByModelId(model_id, bag_start, bag_end);
    }
    bool DestroyItem(const uint32_t item_id) { return GW::Items::DestroyItem(item_id); }
    bool SalvageStart(const uint32_t salvage_kit_id, const uint32_t item_id) {
        return GW::Items::SalvageStart(salvage_kit_id, item_id);
    }
    bool SalvageSessionCancel() { return GW::Items::SalvageSessionCancel(); }
    bool SalvageMaterials() { return GW::Items::SalvageMaterials(); }
    bool IdentifyItem(const uint32_t identification_kit_id, const uint32_t item_id) {
        return GW::Items::IdentifyItem(identification_kit_id, item_id);
    }
    uint32_t GetGoldAmountOnCharacter() { return GW::Items::GetGoldAmountOnCharacter(); }
    uint32_t GetGoldAmountInStorage() { return GW::Items::GetGoldAmountInStorage(); }
    uint32_t DepositGold(const uint32_t amount) { return GW::Items::DepositGold(amount); }
    uint32_t WithdrawGold(const uint32_t amount) { return GW::Items::WithdrawGold(amount); }
    bool DropGold(const uint32_t amount) { return GW::Items::DropGold(amount); }
    bool OpenXunlaiWindow(const bool anniversary, const bool storage) {
        return GW::Items::OpenXunlaiWindow(anniversary, storage);
    }
    bool CanAccessXunlaiChest() { return GW::Items::CanAccessXunlaiChest(); }
    uint32_t GetEquipmentVisibility(const uint32_t type) {
        return static_cast<uint32_t>(GW::Items::GetEquipmentVisibility(
            static_cast<GW::EquipmentType>(type)));
    }
    bool SetEquipmentVisibility(const uint32_t type, const uint32_t state) {
        return GW::Items::SetEquipmentVisibility(
            static_cast<GW::EquipmentType>(type), static_cast<GW::EquipmentStatus>(state));
    }
    const void* GetPvPItemUpgrade(const uint32_t index) {
        return GW::Items::GetPvPItemUpgrade(index);
    }
    const void* GetPvPItemInfo(const uint32_t index) { return GW::Items::GetPvPItemInfo(index); }
    const void* GetCompositeModelInfo(const uint32_t model_file_id) {
        return GW::Items::GetCompositeModelInfo(model_file_id);
    }
    bool GetPvPItemUpgradeEncodedName(const uint32_t index, wchar_t** out) {
        return GW::Items::GetPvPItemUpgradeEncodedName(index, out);
    }
    bool GetPvPItemUpgradeEncodedDescription(const uint32_t index, wchar_t** out) {
        return GW::Items::GetPvPItemUpgradeEncodedDescription(index, out);
    }
}
