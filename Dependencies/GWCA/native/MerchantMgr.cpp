#include <GWCA/stdafx.h>

#include <GWCA/GameEntities/Frame.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MerchantMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    using MerchantInteractionRoutine = void (__cdecl*)(GW::UI::InteractionMessage*, void*, void*);

    MerchantInteractionRoutine g_merchant_sell_target = nullptr;
    MerchantInteractionRoutine g_merchant_sell_original = nullptr;
    MerchantInteractionRoutine g_merchant_buy_target = nullptr;
    MerchantInteractionRoutine g_merchant_buy_original = nullptr;
    bool g_merchant_sell_hook_created = false;
    bool g_merchant_buy_hook_created = false;

    GW::TabsFrame* GetVendorTabs()
    {
        return static_cast<GW::TabsFrame*>(GW::UI::GetChildFrame(GW::UI::GetFrameByLabel(L"Vendor"), 0));
    }

    GW::UI::Frame* GetVendorTab(const wchar_t* label)
    {
        auto* tabs = GetVendorTabs();
        return tabs ? tabs->GetTabByLabel(label) : nullptr;
    }

    bool ChooseVendorTab(const wchar_t* label)
    {
        auto* tabs = GetVendorTabs();
        return tabs && tabs->ChooseTab(tabs->GetTabByLabel(label));
    }

    void AppendVisibleChildren(GW::UI::Frame* parent, std::vector<GW::UI::Frame*>& frames)
    {
        if (!parent || parent->IsHidden()) return;
        for (auto& relation : parent->relation.children) {
            auto* frame = relation.GetFrame();
            if (frame && !frame->IsHidden()) frames.push_back(frame);
        }
    }

    void AppendScrollablePage(GW::UI::Frame* tab, const uint32_t child_offset,
        std::vector<GW::UI::Frame*>& frames)
    {
        auto* scrollable = static_cast<GW::ScrollableFrame*>(GW::UI::GetChildFrame(tab, child_offset));
        AppendVisibleChildren(scrollable ? scrollable->GetPage() : nullptr, frames);
    }

    void AppendPagedSaleItems(GW::UI::Frame* tab, const uint32_t first_child,
        std::vector<GW::UI::Frame*>& frames)
    {
        auto* scrollable = static_cast<GW::ScrollableFrame*>(GW::UI::GetChildFrame(tab, first_child, 2));
        if (!scrollable) return;
        for (uint32_t offset = 8; offset <= 12; ++offset) {
            AppendVisibleChildren(GW::UI::GetFrameById(scrollable->GetItemFrameId(offset)), frames);
        }
    }

    std::vector<GW::UI::Frame*> GetMerchantItemFrames(const GW::Merchant::TransactionType type)
    {
        std::vector<GW::UI::Frame*> frames;
        switch (type) {
        case GW::Merchant::TransactionType::MerchantBuy:
            AppendScrollablePage(GetVendorTab(L"\x04c4"), 2, frames);
            break;
        case GW::Merchant::TransactionType::MerchantSell:
            AppendPagedSaleItems(GetVendorTab(L"\x0515"), 2, frames);
            break;
        case GW::Merchant::TransactionType::TraderBuy:
            AppendScrollablePage(GetVendorTab(L"\x0519"), 0x12, frames);
            break;
        case GW::Merchant::TransactionType::TraderSell:
            AppendPagedSaleItems(GetVendorTab(L"\x0520"), 6, frames);
            break;
        default:
            break;
        }
        return frames;
    }

    void __cdecl MerchantBuyDetour(GW::UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        GW::Hook::EnterHook();
        const auto* action = static_cast<GW::UI::UIPacket::kMouseAction*>(wparam);
        const auto frame_context = interaction && interaction->wParam ? *interaction->wParam : nullptr;
        if (interaction && interaction->message_id == GW::UI::UIMessage::kMouseClick2 && frame_context
            && action && action->child_offset_id == 0xe
            && action->current_state == GW::UI::UIPacket::MouseUp) {
            auto* frame = GW::UI::GetFrameById(interaction->frame_id);
            auto* list = static_cast<GW::ScrollableFrame*>(GW::UI::GetChildFrame(frame, 0x12));
            uint32_t item_id = 0;
            if (list && list->GetSelectedValue(&item_id)) {
                GW::UI::UIPacket::kSendMerchantRequestQuote packet{
                    GW::Merchant::TransactionType::TraderBuy, item_id};
                if (!GW::UI::SendUIMessage(GW::UI::UIMessage::kSendMerchantRequestQuote, &packet)) {
                    GW::Hook::LeaveHook();
                    return;
                }
            }
        }
        if (g_merchant_buy_original) g_merchant_buy_original(interaction, wparam, lparam);
        GW::Hook::LeaveHook();
    }

    void __cdecl MerchantSellDetour(GW::UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        GW::Hook::EnterHook();
        const auto* action = static_cast<GW::UI::UIPacket::kMouseAction*>(wparam);
        const auto* frame_context = static_cast<const uint32_t*>(
            interaction && interaction->wParam ? *interaction->wParam : nullptr);
        if (interaction && interaction->message_id == GW::UI::UIMessage::kMouseClick2 && frame_context
            && action && action->child_offset_id == 2
            && action->current_state == GW::UI::UIPacket::MouseUp && frame_context[7]) {
            GW::UI::UIPacket::kSendMerchantRequestQuote packet{
                GW::Merchant::TransactionType::TraderSell, frame_context[7]};
            if (!GW::UI::SendUIMessage(GW::UI::UIMessage::kSendMerchantRequestQuote, &packet)) {
                GW::Hook::LeaveHook();
                return;
            }
        }
        if (g_merchant_sell_original) g_merchant_sell_original(interaction, wparam, lparam);
        GW::Hook::LeaveHook();
    }
}

namespace GW::Internal {
    bool InitializeMerchant()
    {
        const auto sell_reference = Scanner::FindAssertion("VnTradeSell.cpp", "listItemFrameId", 0, 0);
        const auto sell_target = Scanner::ToFunctionStart(sell_reference, 0x500);
        if (sell_target && Scanner::IsValidPtr(sell_target, ScannerSection::Section_TEXT)) {
            g_merchant_sell_target = reinterpret_cast<MerchantInteractionRoutine>(sell_target);
            g_merchant_sell_hook_created = Hook::CreateHook(
                reinterpret_cast<void**>(&g_merchant_sell_target),
                reinterpret_cast<void*>(&MerchantSellDetour),
                reinterpret_cast<void**>(&g_merchant_sell_original)) == 0;
        }

        const auto buy_reference = Scanner::FindAssertion("VnTradeBuy.cpp", "listItemFrameId", 0, 0);
        const auto buy_target = Scanner::ToFunctionStart(buy_reference, 0x500);
        if (buy_target && Scanner::IsValidPtr(buy_target, ScannerSection::Section_TEXT)) {
            g_merchant_buy_target = reinterpret_cast<MerchantInteractionRoutine>(buy_target);
            g_merchant_buy_hook_created = Hook::CreateHook(
                reinterpret_cast<void**>(&g_merchant_buy_target),
                reinterpret_cast<void*>(&MerchantBuyDetour),
                reinterpret_cast<void**>(&g_merchant_buy_original)) == 0;
        }
        return g_merchant_sell_hook_created && g_merchant_buy_hook_created;
    }

    void ExitMerchant()
    {
        DisableMerchantHooks();
        if (g_merchant_sell_hook_created) Hook::RemoveHook(reinterpret_cast<void*>(g_merchant_sell_target));
        if (g_merchant_buy_hook_created) Hook::RemoveHook(reinterpret_cast<void*>(g_merchant_buy_target));
        g_merchant_sell_target = nullptr;
        g_merchant_sell_original = nullptr;
        g_merchant_buy_target = nullptr;
        g_merchant_buy_original = nullptr;
        g_merchant_sell_hook_created = false;
        g_merchant_buy_hook_created = false;
    }

    void EnableMerchantHooks()
    {
        if (g_merchant_sell_hook_created) Hook::EnableHooks(reinterpret_cast<void*>(g_merchant_sell_target));
        if (g_merchant_buy_hook_created) Hook::EnableHooks(reinterpret_cast<void*>(g_merchant_buy_target));
    }

    void DisableMerchantHooks()
    {
        if (g_merchant_sell_hook_created) Hook::DisableHooks(reinterpret_cast<void*>(g_merchant_sell_target));
        if (g_merchant_buy_hook_created) Hook::DisableHooks(reinterpret_cast<void*>(g_merchant_buy_target));
    }
}

namespace GW::Merchant {
    bool TransactItems()
    {
        auto* frame = UI::GetFrameByLabel(L"BtnSell");
        if ((!frame || frame->IsDisabled()) && !(frame = UI::GetFrameByLabel(L"BtnBuy"))) return false;
        return !frame->IsDisabled() && static_cast<ButtonFrame*>(frame)->Click();
    }

    bool RequestQuote(const TransactionType type, const uint32_t item_id)
    {
        if (!Items::GetItemById(item_id)) return false;
        uint32_t quote_child = 0;
        switch (type) {
        case TransactionType::TraderBuy:
            if (!ChooseVendorTab(L"\x0519")) return false;
            quote_child = 0xe;
            break;
        case TransactionType::TraderSell:
            if (!ChooseVendorTab(L"\x0520")) return false;
            quote_child = 2;
            break;
        default:
            return false;
        }

        auto* tabs = GetVendorTabs();
        auto* current_tab = tabs ? tabs->GetCurrentTab() : nullptr;
        auto* quote_button = UI::GetChildFrame(current_tab, quote_child);
        auto frames = GetMerchantItemFrames(type);
        if (!quote_button || frames.empty()) return false;

        const auto* context = static_cast<const uint32_t*>(UI::GetFrameContext(current_tab));
        if (context && context[1] == item_id && context[2]) return true;

        const auto found = std::find_if(frames.begin(), frames.end(), [item_id](const UI::Frame* frame) {
            return frame && frame->child_offset_id == item_id;
        });
        if (found == frames.end()) return false;
        return static_cast<ButtonFrame*>(*found)->MouseAction(UI::UIPacket::MouseClick)
            && UI::ButtonClick(quote_button);
    }

    size_t GetMerchantItems(const TransactionType type, const size_t buffer_len, uint32_t* buffer)
    {
        const auto frames = GetMerchantItemFrames(type);
        if (buffer) {
            const auto copy_count = (std::min)(buffer_len, frames.size());
            for (size_t index = 0; index < copy_count; ++index)
                buffer[index] = frames[index]->child_offset_id;
        }
        return frames.size();
    }
}
