#include "ToolboxPlugin.h"
#include <PluginApi.h>

namespace {
    ToolboxPlugin& Plugin()
    {
        return *ToolboxPluginInstance();
    }

    const GWToolboxPluginApi plugin_api = {
        .abi_version = GWTOOLBOX_PLUGIN_ABI_VERSION,
        .name = [] { return Plugin().Name(); },
        .icon = [] { return Plugin().Icon(); },
        .has_settings = [] { return Plugin().HasSettings(); },
        .visible_ptr = [] { return Plugin().GetVisiblePtr(); },
        .show_in_main_menu = [] { return Plugin().ShowInMainMenu(); },
        .show_on_world_map = [] { return Plugin().ShowOnWorldMap(); },
        .initialize = [](const GWToolboxHostApi* host_api) {
            Plugin().Initialize(host_api->imgui_context, {host_api->imgui_alloc, host_api->imgui_free, host_api->imgui_allocator_user_data}, host_api->toolbox_dll);
        },
        .signal_terminate = [] { Plugin().SignalTerminate(); },
        .can_terminate = [] { return Plugin().CanTerminate(); },
        .terminate = [] { Plugin().Terminate(); },
        .update = [](const float delta_ms) { Plugin().Update(delta_ms); },
        .draw = [](IDirect3DDevice9* device) { Plugin().Draw(device); },
        .wnd_proc = [](const UINT message, const WPARAM wparam, const LPARAM lparam) { return Plugin().WndProc(message, wparam, lparam); },
        .load_settings = [](const wchar_t* folder) { Plugin().LoadSettings(folder); },
        .save_settings = [](const wchar_t* folder) { Plugin().SaveSettings(folder); },
        .draw_settings = [] { Plugin().DrawSettings(); },
        .draw_tab_button = [](const bool show_icon, const bool show_text, const bool center_align_text) { return Plugin().DrawTabButton(show_icon, show_text, center_align_text); },
    };
}

extern "C" __declspec(dllexport) const GWToolboxPluginApi* __cdecl GWToolboxPlugin_GetApi(const uint32_t host_abi_version)
{
    return host_abi_version == GWTOOLBOX_PLUGIN_ABI_VERSION ? &plugin_api : nullptr;
}
