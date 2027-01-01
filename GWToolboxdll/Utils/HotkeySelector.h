#pragma once

#include <Windows.h>
#include <string>

namespace HotkeySelector {
    bool Draw(long& key, long& modifiers, std::string& description, float width);
    void EndFrame();
    bool WndProc(UINT message, WPARAM wparam, LPARAM lparam);
}
