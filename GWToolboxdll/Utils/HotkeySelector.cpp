#include "HotkeySelector.h"

#include <bitset>
#include <imgui.h>
#include <Keys.h>

namespace {
    struct Capture {
        ImGuiID popup = 0;
        bool drawn = false;
        long key = 0;
        long modifiers = 0;
    } capture;
}

bool HotkeySelector::WndProc(const UINT message, const WPARAM wparam, const LPARAM lparam)
{
    if (!capture.popup) return false;

    long key;
    switch (message) {
        case WM_KILLFOCUS:
            capture = {};
            return false;
        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_IME_CHAR:
            return true;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            // Ignore repeats from keys held before the picker opened.
            if ((lparam & (1L << 30)) || !wparam || wparam >= 0xff) return true;
            if (wparam == VK_CONTROL || wparam == VK_SHIFT || wparam == VK_MENU
                || (wparam >= VK_LSHIFT && wparam <= VK_RMENU) || wparam == VK_LBUTTON || wparam == VK_RBUTTON) return true;
            key = static_cast<long>(wparam);
            break;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
            key = VK_MBUTTON;
            break;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONDBLCLK:
            key = GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
            break;
        default:
            return false;
    }

    // Keep the first press and its modifiers even if the whole chord is released before the next draw.
    if (!capture.key) {
        capture.key = key;
        if (GetKeyState(VK_CONTROL) < 0) capture.modifiers |= ModKey_Control;
        if (GetKeyState(VK_SHIFT) < 0) capture.modifiers |= ModKey_Shift;
        if (GetKeyState(VK_MENU) < 0) capture.modifiers |= ModKey_Alt;
    }
    return true;
}

void HotkeySelector::EndFrame()
{
    // Retire a hidden picker after drawing, so a key between NewFrame and Draw still reaches it.
    if (!capture.drawn) capture = {};
    capture.drawn = false;
}

bool HotkeySelector::Draw(long& key, long& modifiers, std::string& description, const float width)
{
    constexpr auto popup = "Select Hotkey";
    const auto id = ImGui::GetID(popup);
    ImGui::PushItemWidth(width);
    if (ImGui::Button(description.c_str())) {
        capture = {.popup = id};
        ImGui::OpenPopup(popup);
    }
    ImGui::PopItemWidth();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to change hotkey");
    if (!ImGui::BeginPopup(popup)) return false;

    const auto cancelled = capture.popup != id || capture.key == VK_ESCAPE;
    capture.drawn = true;
    ImGui::TextUnformatted("Press a key, middle mouse or a side button.\nEsc cancels.");
    bool changed = false;
    if (cancelled || capture.key) {
        if (!cancelled && (key != capture.key || modifiers != capture.modifiers)) {
            key = capture.key;
            modifiers = capture.modifiers;
            char name[256];
            ModKeyName(name, _countof(name), modifiers, key);
            description = name;
            changed = true;
        }
        capture = {};
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return changed;
}
