#include <GWCA/stdafx.h>

#include <GWCA/Context/TradeContext.h>
#include <GWCA/Managers/TradeMgr.h>
#include <GWCA/Managers/UIMgr.h>

namespace {
    GW::UI::Frame* GetTradeWindow()
    {
        return GW::UI::GetFrameByLabel(L"DlgTrade");
    }

    bool IsTradeInitiated()
    {
        const auto* context = GW::GetTradeContext();
        return context && context->flags == GW::TradeContext::TRADE_INITIATED;
    }
}

namespace GW::Trade {
    bool OpenTradeWindow(const uint32_t agent_id)
    {
        return UI::SendUIMessage(UI::UIMessage::kInitiateTrade, reinterpret_cast<void*>(agent_id));
    }

    bool AcceptTrade()
    {
        return UI::ButtonClick(UI::GetChildFrame(GetTradeWindow(), 2));
    }

    bool CancelTrade()
    {
        auto* trade_window = GetTradeWindow();
        return UI::ButtonClick(UI::GetChildFrame(trade_window, 0xd))
            || UI::ButtonClick(UI::GetChildFrame(trade_window, 1));
    }

    bool ChangeOffer()
    {
        return UI::ButtonClick(UI::GetChildFrame(GetTradeWindow(), 0));
    }

    bool SubmitOffer(uint32_t)
    {
        return ChangeOffer();
    }

    bool RemoveItem(const uint32_t slot)
    {
        if (!IsTradeInitiated()) return false;
        auto* frame = UI::GetFrameByLabel(L"CartPlayer");
        struct RemoveItemPacket {
            uint32_t h0000 = 0;
            uint32_t action = 9;
            uint32_t state = 7;
            uint32_t slot;
            uint32_t h0010 = 0;
        } packet{0, 9, 7, slot, 0};
        return frame && IsItemOffered(slot)
            && UI::SendFrameUIMessage(frame, UI::UIMessage::kMouseClick2, &packet);
    }

    TradeItem* IsItemOffered(const uint32_t item_id)
    {
        auto* context = GetTradeContext();
        if (!context || !context->player.items.valid()) return nullptr;
        for (auto& item : context->player.items) {
            if (item.item_id == item_id) return &item;
        }
        return nullptr;
    }

    bool OfferItem(const uint32_t item_id, const uint32_t quantity)
    {
        if (!IsTradeInitiated()) return false;
        auto* frame = UI::GetFrameByLabel(L"CartPlayer");
        struct OfferItemPacket {
            uint32_t h0000 = 0;
            uint32_t action = 2;
            uint32_t state = 7;
            uint32_t* item_id_ptr;
            uint32_t h0010 = 0;
            uint32_t item_id;
            uint32_t quantity;
        } packet{0, 2, 7, nullptr, 0, item_id, quantity};
        packet.item_id_ptr = &packet.item_id;
        return frame && !IsItemOffered(item_id)
            && UI::SendFrameUIMessage(frame, UI::UIMessage::kMouseClick2, &packet);
    }
}

extern "C" {
    bool OpenTradeWindow(const uint32_t agent_id) { return GW::Trade::OpenTradeWindow(agent_id); }
    bool AcceptTrade() { return GW::Trade::AcceptTrade(); }
    bool CancelTrade() { return GW::Trade::CancelTrade(); }
    bool ChangeOffer() { return GW::Trade::ChangeOffer(); }
    bool SubmitOffer(const uint32_t gold) { return GW::Trade::SubmitOffer(gold); }
    bool OfferItem(const uint32_t item_id, const uint32_t quantity) {
        return GW::Trade::OfferItem(item_id, quantity);
    }
    bool RemoveOfferedItem(const uint32_t slot) { return GW::Trade::RemoveItem(slot); }
    void* IsItemOffered(const uint32_t item_id) { return GW::Trade::IsItemOffered(item_id); }
}
