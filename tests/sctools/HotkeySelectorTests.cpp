#include <array>
#include <bitset>
#include <cstdlib>
#include <iostream>

#include <Utils/HotkeySelector.h>
#include <Keys.h>
#include <imgui.h>

namespace {
    struct Binding {
        long key;
        long mods;
        std::string label;
        bool open = false;
        bool changed = false;
    };

    std::array<Binding, 2> bindings{{{'H', 0, "H"}, {'K', 0, "K"}}};

    void Expect(const bool valid, const char* message)
    {
        if (valid) return;
        std::cerr << "FAIL " << message << '\n';
        std::exit(1);
    }

    void Frame(const bool show = true, const WPARAM earlyKey = 0)
    {
        ImGui::NewFrame();
        if (earlyKey) Expect(HotkeySelector::WndProc(WM_KEYDOWN, earlyKey, 0), "capture between NewFrame and the picker draw");
        if (show) {
            ImGui::SetNextWindowPos({10, 10});
            ImGui::SetNextWindowSize({500, 300});
            ImGui::Begin("SST", nullptr, ImGuiWindowFlags_NoTitleBar);
            for (int i = 0; i < 2; ++i) {
                auto& b = bindings[i];
                ImGui::PushID(i);
                ImGui::SetCursorPos({20.f, 20.f + 60.f * i});
                b.changed = HotkeySelector::Draw(b.key, b.mods, b.label, 80.f);
                b.open = ImGui::IsPopupOpen("Select Hotkey");
                ImGui::PopID();
            }
            ImGui::End();
        }
        HotkeySelector::EndFrame();
        ImGui::EndFrame();
    }

    void Click(const float x, const float y)
    {
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(x, y);
        Frame();
        io.AddMouseButtonEvent(0, true);
        Frame();
        io.AddMouseButtonEvent(0, false);
        Frame();
    }

    void Open(const int i)
    {
        Click(34, 36.f + 60.f * i);
        Expect(bindings[i].open && !bindings[1 - i].open, "only the clicked binding opens");
    }
}

int main()
{
    using HotkeySelector::WndProc;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {800, 600};
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    auto& [trigger, toggle] = bindings;
    std::array<BYTE, 256> keys{};
    keys['H'] = 0x80;
    Expect(SetKeyboardState(keys.data()), "set test thread keyboard state");
    Frame();
    Expect(!WndProc(WM_KEYDOWN, 'H', 0), "normal key passes through when closed");
    Open(0);
    Expect(WndProc(WM_KEYDOWN, 'H', 1L << 30), "ignore the held key repeating");
    Expect(WndProc(WM_SYSKEYDOWN, VK_MENU, 0), "modifier alone does not bind");
    Expect(WndProc(WM_KEYDOWN, 0xff, 0), "ignore invalid virtual key");
    Frame();
    Expect(trigger.open && !trigger.changed && trigger.key == 'H', "held keys leave picker waiting");
    keys[VK_CONTROL] = keys[VK_SHIFT] = 0x80;
    Expect(SetKeyboardState(keys.data()), "hold Ctrl and Shift");
    Expect(WndProc(WM_KEYDOWN, 'J', 0), "new key consumed before script dispatch");
    Expect(WndProc(WM_KEYDOWN, 'L', 0), "only first fresh press applies");
    keys.fill(0);
    Expect(SetKeyboardState(keys.data()), "release modifiers before drawing");
    Expect(!WndProc(WM_KEYUP, 'J', 0), "key releases pass through");
    Frame();
    Expect(trigger.changed && !trigger.open && trigger.key == 'J' && trigger.mods == (ModKey_Control | ModKey_Shift), "rebind from H to Ctrl+Shift+J");
    Expect(trigger.label != "H" && toggle.key == 'K', "updated only the trigger label");
    Expect(!WndProc(WM_KEYDOWN, 'J', 0), "capture ends after a successful change");

    Open(0);
    WndProc(WM_KEYDOWN, VK_ESCAPE, 0);
    Frame();
    Expect(!trigger.open && !trigger.changed && trigger.key == 'J', "Escape preserves existing key");
    Open(0);
    Click(470, 270);
    Expect(!trigger.open && !WndProc(WM_KEYDOWN, 'Q', 0), "clicking outside releases the picker");
    Open(1);
    keys[VK_MENU] = 0x80;
    Expect(SetKeyboardState(keys.data()), "hold Alt");
    Expect(WndProc(WM_SYSKEYDOWN, VK_F6, 0), "Alt combination");
    keys.fill(0);
    Expect(SetKeyboardState(keys.data()), "release Alt");
    Frame();
    Expect(toggle.key == VK_F6 && toggle.mods == ModKey_Alt && trigger.key == 'J', "separate toggle binding");

    Open(0);
    WndProc(WM_KEYDOWN, 'B', 0);
    Expect(!WndProc(WM_KILLFOCUS, 0, 0), "focus loss passes through");
    Frame();
    Expect(!trigger.open && trigger.key == 'J', "focus loss discards pending press");
    Open(0);
    WndProc(WM_KEYDOWN, 'C', 0);
    Frame(false);
    Expect(!WndProc(WM_KEYDOWN, 'D', 0), "hidden UI does not capture input");
    Frame();
    Expect(!trigger.open && trigger.key == 'J', "hidden picker cannot apply stale input");

    for (const auto button : {VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
        Open(0);
        if (button == VK_MBUTTON) WndProc(WM_MBUTTONDOWN, MK_MBUTTON, 0);
        else WndProc(WM_XBUTTONDOWN, MAKEWPARAM(0, button == VK_XBUTTON1 ? XBUTTON1 : XBUTTON2), 0);
        Frame();
        Expect(trigger.changed && trigger.key == button && !trigger.mods, "mouse binding clears previous modifiers");
    }
    Open(0);
    Frame(true, 'H');
    Expect(trigger.changed && trigger.key == 'H' && !trigger.mods, "can reassign original key");
    ImGui::DestroyContext();
    std::cout << "Hotkey selector passed\n";
}
