#pragma once

#include <ToolboxIni.h>
#include <Utils/SettingsDoc.h>

template <typename T>
void ReadPluginSetting(const SettingsDoc& settings, const ToolboxIni& legacy_ini, const char* section, const char* key, T& value)
{
    if (settings.Get(section, key, value)) {
        return;
    }
    if (!legacy_ini.KeyExists(section, key)) {
        return;
    }
    if constexpr (std::same_as<T, bool>) {
        value = legacy_ini.GetBoolValue(section, key, value);
    }
    else if constexpr (std::floating_point<T>) {
        value = static_cast<T>(legacy_ini.GetDoubleValue(section, key, static_cast<double>(value)));
    }
    else if constexpr (std::integral<T> || std::is_enum_v<T>) {
        value = static_cast<T>(legacy_ini.GetLongValue(section, key, static_cast<long>(value)));
    }
    else if constexpr (std::same_as<T, std::string>) {
        value = std::string(legacy_ini.GetValue(section, key, ""));
    }
    // other types have no legacy ini representation; JSON only
}
