#include "ToolboxPlugin.h"
#include "PluginUtils.h"
#ifdef GWToolboxdll_EXPORTS
#include <Utils/ExtendedSettings.h>
#endif

std::filesystem::path ToolboxPlugin::GetSettingFile(const wchar_t* folder) const
{
    const auto wname = PluginUtils::StringToWString(Name());
    return std::filesystem::path(folder) / (wname + L".json");
}

std::filesystem::path ToolboxPlugin::GetLegacySettingFile(const wchar_t* folder) const
{
    const auto wname = PluginUtils::StringToWString(Name());
    return std::filesystem::path(folder) / (wname + L".ini");
}

void ToolboxPlugin::Initialize(ImGuiContext* ctx, const ImGuiAllocFns allocator_fns, const HMODULE toolbox_dll)
{
    ImGui::SetCurrentContext(ctx);
    ImGui::SetAllocatorFunctions(allocator_fns.alloc_func, allocator_fns.free_func, allocator_fns.user_data);
    toolbox_handle = toolbox_dll;
}

void ToolboxPlugin::LoadSettings(const wchar_t* folder)
{
#ifdef GWToolboxdll_EXPORTS
    ExtendedSettings::Load(folder, Name(), settings, legacy_ini);
#else
    if (!settings.LoadFile(GetSettingFile(folder))) settings.location_on_disk.clear();
    legacy_ini.Reset();
    legacy_ini.LoadIfExists(GetLegacySettingFile(folder));
#endif
}

void ToolboxPlugin::SaveSettings([[maybe_unused]] const wchar_t* folder)
{
    // A failed read must never let an inactive settings panel overwrite the original file.
#ifdef GWToolboxdll_EXPORTS
    if (!settings.location_on_disk.empty()) ExtendedSettings::Save(Name(), settings);
#else
    if (!settings.location_on_disk.empty()) settings.SaveFile(GetSettingFile(folder));
#endif
}
