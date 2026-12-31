#pragma once

#include <Windows.h>
#include <filesystem>
#include <string>

namespace GWCAForwarder {
    bool Load(HMODULE toolbox, const std::filesystem::path& path, std::string& error);
    bool Ready();
    void Unload();
}
