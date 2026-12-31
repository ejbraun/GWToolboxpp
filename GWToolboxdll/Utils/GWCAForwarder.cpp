#ifdef GWCA_NATIVE
#include "GWCAForwarder.h"

#include <Utils/FilePersistence.h>
#include <resource.h>

#include <cstring>
#include <vector>

namespace {
    HMODULE forwarder = nullptr;

    // Hold a read-only handle across LoadLibraryExW so the verified file cannot be replaced.
    HANDLE OpenMatchingFile(const std::filesystem::path& path, std::string_view image)
    {
        const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
        LARGE_INTEGER length{};
        if (GetFileSizeEx(file, &length) && length.QuadPart == static_cast<LONGLONG>(image.size())) {
            std::vector<char> bytes(image.size());
            DWORD count = 0;
            if (ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)
                && count == image.size() && std::memcmp(bytes.data(), image.data(), count) == 0)
                return file;
        }
        CloseHandle(file);
        return INVALID_HANDLE_VALUE;
    }
}

bool GWCAForwarder::Ready()
{
    return forwarder && GetModuleHandleW(L"gwca.dll") == forwarder;
}

bool GWCAForwarder::Load(HMODULE toolbox, const std::filesystem::path& path, std::string& error)
{
    error.clear();
    if (Ready()) return true;
    if (!toolbox || toolbox != GetModuleHandleW(L"GWToolboxdll.dll")) {
        error = "The GWCA compatibility exports require the host name GWToolboxdll.dll";
        return false;
    }
    if (forwarder || GetModuleHandleW(L"gwca.dll")) {
        error = "Another gwca.dll is already loaded. Restart Guild Wars with a single Toolbox instance.";
        return false;
    }
    if (!path.is_absolute() || path.filename() != L"gwca.dll") {
        error = "Invalid GWCA compatibility path";
        return false;
    }
    const auto resource = FindResourceW(toolbox, MAKEINTRESOURCEW(IDR_GWCA_DLL), MAKEINTRESOURCEW(10));
    const auto data = resource ? LoadResource(toolbox, resource) : nullptr;
    const auto bytes = data ? static_cast<const char*>(LockResource(data)) : nullptr;
    const auto size = resource ? SizeofResource(toolbox, resource) : 0;
    if (!bytes || !size) {
        error = "GWCA compatibility resource is missing";
        return false;
    }
    const std::string_view image(bytes, size);
    const FilePersistence::ScopedConfigLock lock;
    if (!lock.Acquired()) {
        error = lock.Error();
        return false;
    }
    auto file = OpenMatchingFile(path, image);
    if (file == INVALID_HANDLE_VALUE) {
        if (!FilePersistence::AtomicWrite(path, image, error)) return false;
        file = OpenMatchingFile(path, image);
        if (file == INVALID_HANDLE_VALUE) {
            error = "GWCA compatibility file did not match the embedded copy";
            return false;
        }
    }
    const auto module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto code = GetLastError();
    CloseHandle(file);
    if (!module) {
        error = std::format("Unable to load GWCA compatibility file (Windows error {})", code);
        return false;
    }
    for (const auto name : {"GWCA_ValidateApi", "GW_GetAbiVersion", "gwca_abi_version"}) {
        const auto expected = GetProcAddress(toolbox, name);
        if (!expected || GetProcAddress(module, name) != expected || GetModuleHandleW(L"gwca.dll") != module) {
            FreeLibrary(module);
            error = "GWCA compatibility exports did not resolve to this Toolbox instance";
            return false;
        }
    }
    forwarder = module;
    return true;
}

void GWCAForwarder::Unload()
{
    if (forwarder && FreeLibrary(forwarder)) forwarder = nullptr;
}
#endif
