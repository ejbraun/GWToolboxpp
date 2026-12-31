#include <Modules/PluginSettingsModule.h>

bool WasEnabledInDBBox(const char* feature)
{
    return ExtendedSettings::InitiallyEnabled(Resources::GetPath(L"plugins"), feature);
}
