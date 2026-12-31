#pragma once

#include <filesystem>
#include <string_view>

class SettingsDoc;
class ToolboxIni;

namespace ExtendedSettings {
    bool LoadProfile(SettingsDoc& profile);
    bool SaveProfile(const SettingsDoc& profile);
    void StripProfile(SettingsDoc& profile);
    bool CopyProfile(const std::filesystem::path& source, const std::filesystem::path& destination);
    bool Load(const std::filesystem::path& plugins, std::string_view name, SettingsDoc& settings, ToolboxIni& legacy);
    bool Save(std::string_view name, const SettingsDoc& settings);
    bool InitiallyEnabled(const std::filesystem::path& plugins, std::string_view id);
}
