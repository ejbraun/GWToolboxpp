#include <Modules/PluginSettingsModule.h>

bool WasEnabledInDBBox(const char* feature)
{
    SettingsDoc dbbox;
    std::vector<std::string> enabled;
    return dbbox.LoadFile(Resources::GetPath(L"plugins", L"DBBox.json"))
        && dbbox.Get("DBBox", "enabled_features", enabled) && std::ranges::contains(enabled, feature);
}
