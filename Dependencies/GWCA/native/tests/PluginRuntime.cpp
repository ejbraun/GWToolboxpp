#include <GWCA/Runtime.h>
#include <PluginApi.h>
#include <Utils/GWCAForwarder.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string_view>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s failed (%lu) %s\n", __LINE__, #expr, GetLastError(), error.c_str()); return 1; } } while (false)

namespace {
    bool received = false;
}

int wmain(int argc, wchar_t* argv[])
{
    namespace fs = std::filesystem;
    using namespace GW::Runtime;
    std::string error;
    CHECK(argc == 4 || argc == 5);
    const auto toolbox = LoadLibraryW(argv[1]);
    CHECK(toolbox);
    const auto root = fs::current_path() / (L"fixture-settings-" + std::to_wstring(GetCurrentProcessId()));
    CHECK(fs::create_directory(root));
    const auto path = root / L"compatibility" / L"gwca.dll";
    CHECK(GWCAForwarder::Load(toolbox, path, error));
    const auto module = GetModuleHandleW(L"gwca.dll");
    CHECK(module && GWCAForwarder::Ready());
    const auto modified = fs::last_write_time(path);
    CHECK(BindGWCA(module, &api) == Status::Success);
    const auto base = reinterpret_cast<const unsigned char*>(module);
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    CHECK(!nt->OptionalHeader.AddressOfEntryPoint && !nt->OptionalHeader.SizeOfCode);
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const auto exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + directory.VirtualAddress);
    const auto names = reinterpret_cast<const DWORD*>(base + exports->AddressOfNames);
    CHECK(exports->NumberOfNames == 790 + 1 + std::count_if(std::begin(ExportNames), std::end(ExportNames),
        [](const auto name) { return name != nullptr; }));
    for (DWORD i = 0; i < exports->NumberOfNames; ++i) {
        const auto name = reinterpret_cast<const char*>(base + names[i]);
        const auto expected = GetProcAddress(toolbox, name);
        CHECK(expected && GetProcAddress(module, name) == expected);
    }
    const auto validate = reinterpret_cast<ValidateApi>(GetProcAddress(module, "GWCA_ValidateApi"));
    CHECK(validate);
    auto request = ClientRequest();
    CHECK(validate(nullptr) == Status::InvalidArgument);
    request.reserved = 1;
    CHECK(validate(&request) == Status::InvalidArgument);
    request = ClientRequest();
    request.schema ^= 1;
    CHECK(validate(&request) == Status::IncompatibleApi);
    request = ClientRequest();
    request.pointer_size = 8;
    CHECK(validate(&request) == Status::IncompatibleArchitecture);
    const auto legacy = reinterpret_cast<uint32_t(__cdecl*)()>(GetProcAddress(module, "gwca_abi_version"));
    CHECK(legacy && legacy() == 0x04080A00u);
    const auto legacy_plugin = LoadLibraryW(argv[3]);
    CHECK(legacy_plugin);
    const auto check_version = reinterpret_cast<bool(__cdecl*)()>(GetProcAddress(legacy_plugin, "CheckLegacyVersion"));
    CHECK(check_version && check_version());
    CHECK(FreeLibrary(legacy_plugin));
    const auto plugin = LoadLibraryW(argv[2]);
    CHECK(plugin);
    const auto get = reinterpret_cast<GWToolboxPluginGetApiFn>(GetProcAddress(plugin, GWTOOLBOX_PLUGIN_GET_API_EXPORT));
    CHECK(get && !get(0));
    const auto table = get(GWTOOLBOX_PLUGIN_ABI_VERSION);
    CHECK(table && table->abi_version == GWTOOLBOX_PLUGIN_ABI_VERSION);
    GWToolboxHostApi host{};
    host.abi_version = GWTOOLBOX_PLUGIN_ABI_VERSION;
    host.toolbox_dll = toolbox;
    host.log = [](GWToolboxLogLevel level, const char* text) {
        received = level == GWToolboxLog_Info && std::string_view(text) == "bound";
    };
    table->initialize(&host);
    CHECK(received && !table->can_terminate());
    table->signal_terminate();
    CHECK(table->can_terminate());
    table->terminate();
    CHECK(FreeLibrary(plugin));
    if (argc == 5) {
        host.imgui_alloc = [](size_t bytes, void*) { return std::malloc(bytes); };
        host.imgui_free = [](void* ptr, void*) { std::free(ptr); };
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            const auto example = LoadLibraryW(argv[4]);
            CHECK(example);
            const auto entry = reinterpret_cast<GWToolboxPluginGetApiFn>(GetProcAddress(example, GWTOOLBOX_PLUGIN_GET_API_EXPORT));
            CHECK(entry && !entry(0));
            const auto upstream = entry(GWTOOLBOX_PLUGIN_ABI_VERSION);
            CHECK(upstream && upstream->abi_version == GWTOOLBOX_PLUGIN_ABI_VERSION);
            CHECK(std::string_view(upstream->name()) == "Example Plugin" && upstream->has_settings());
            upstream->initialize(&host);
            upstream->signal_terminate();
            CHECK(upstream->can_terminate());
            upstream->terminate();
            CHECK(FreeLibrary(example));
            CHECK(!GetModuleHandleW(argv[4]));
        }
    }
    GWCAForwarder::Unload();
    CHECK(!GetModuleHandleW(L"gwca.dll"));
    CHECK(GWCAForwarder::Load(toolbox, path, error));
    CHECK(fs::last_write_time(path) == modified);
    GWCAForwarder::Unload();
    const auto foreign = LoadLibraryW(path.c_str());
    CHECK(foreign && !GWCAForwarder::Load(toolbox, path, error));
    CHECK(GetModuleHandleW(L"gwca.dll") == foreign);
    CHECK(FreeLibrary(foreign));
    std::ofstream(path, std::ios::binary) << "obsolete";
    CHECK(GWCAForwarder::Load(toolbox, path, error));
    CHECK(BindGWCA(GetModuleHandleW(L"gwca.dll"), &api) == Status::Success);
    GWCAForwarder::Unload();
    CHECK(FreeLibrary(toolbox));
    CHECK(!GetModuleHandleW(L"GWToolboxdll.dll"));
    CHECK(fs::remove(path));
    CHECK(fs::remove(path.parent_path()));
    CHECK(fs::remove(root));
    return 0;
}
