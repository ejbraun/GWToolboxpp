#include <GWCA/stdafx.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/Utilities/Version.h>
#include <GWCA/Managers/UIMgr.h>
#include <PluginApi.h>

namespace {
    bool initialized = false;
    bool visible = false;

    const GWToolboxPluginApi api{
        .abi_version = GWTOOLBOX_PLUGIN_ABI_VERSION,
        .name = [] { return "SDK fixture"; },
        .icon = []() -> const char* { return nullptr; },
        .has_settings = [] { return false; },
        .visible_ptr = [] { return &visible; },
        .show_in_main_menu = [] { return false; },
        .show_on_world_map = [] { return false; },
        .initialize = [](const GWToolboxHostApi* host) {
            initialized = host && host->abi_version == GWTOOLBOX_PLUGIN_ABI_VERSION && GW::AbiVersionMatches();
            if (!initialized || GW::GetNorm(GW::Vec2f{3, 4}) != 5.f) return;
            constexpr auto message = static_cast<GW::UI::UIMessage>(0x3fffffffu);
            GW::HookEntry entry;
            unsigned calls = 0;
            const auto callback = [](GW::HookStatus* status, GW::UI::UIMessage id, void* arg, void*, void* context) {
                if (id == message && context && arg == context) {
                    ++*static_cast<unsigned*>(context);
                    status->blocked = true;
                }
            };
            if (!GW::UI::RegisterUIMessageCallback(&entry, message, callback, &calls)) return;
            const auto blocked = !GW::UI::SendUIMessage(message, &calls);
            GW::UI::RemoveUIMessageCallback(&entry);
            if (blocked && GW::UI::SendUIMessage(message, &calls) && calls == 1)
                host->log(GWToolboxLog_Info, "bound");
        },
        .signal_terminate = [] { initialized = false; },
        .can_terminate = [] { return !initialized; },
        .terminate = [] {},
        .update = [](float) {},
        .draw = [](IDirect3DDevice9*) {},
        .wnd_proc = [](UINT, WPARAM, LPARAM) { return false; },
        .load_settings = [](const wchar_t*) {},
        .save_settings = [](const wchar_t*) {},
        .draw_settings = [] {},
        .draw_tab_button = [](bool, bool, bool) { return false; },
    };
}

extern "C" __declspec(dllexport) const GWToolboxPluginApi* __cdecl GWToolboxPlugin_GetApi(uint32_t version)
{
    return version == api.abi_version ? &api : nullptr;
}

BOOL WINAPI DllMain(HMODULE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        return GW::Runtime::BindGWCA(GetModuleHandleW(L"gwca.dll"), &GW::Runtime::api) == GW::Runtime::Status::Success;
    if (reason == DLL_PROCESS_DETACH) GW::Runtime::api = {};
    return TRUE;
}
