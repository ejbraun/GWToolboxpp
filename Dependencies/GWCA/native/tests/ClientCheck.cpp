#include <GWCA/stdafx.h>

#include <cstdio>
#include <set>
#include <MinHook.h>
#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/PreGameContext.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    uintptr_t image_base = 0;
    std::set<uintptr_t> targets;
    bool valid = true;
}

// Resolve manager targets without installing hooks or calling into the mapped client.
MH_STATUS WINAPI MH_CreateHook(void* target, void*, void** original)
{
    if (target == reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "FreeLibrary"))) {
        if (original) *original = target;
        return MH_OK;
    }
    if (original) *original = nullptr;
    const auto address = reinterpret_cast<uintptr_t>(target);
    if (!GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
        || !targets.insert(address - image_base).second) {
        std::fprintf(stderr, "Invalid or duplicate target %p\n", target);
        valid = false;
        return MH_ERROR_UNSUPPORTED_FUNCTION;
    }
    return MH_OK;
}

MH_STATUS WINAPI MH_Initialize() { return MH_OK; }
MH_STATUS WINAPI MH_Uninitialize() { return MH_OK; }
MH_STATUS WINAPI MH_EnableHook(void*) { valid = false; return MH_ERROR_NOT_INITIALIZED; }
MH_STATUS WINAPI MH_DisableHook(void*) { return MH_OK; }
MH_STATUS WINAPI MH_RemoveHook(void*) { return MH_OK; }

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "Usage: gwca_client_check.exe <Gw.exe>\n");
        return 2;
    }
    const auto client = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!client) {
        std::fprintf(stderr, "Cannot map client, error %lu\n", GetLastError());
        return 2;
    }
    image_base = reinterpret_cast<uintptr_t>(client);
    GW::Scanner::Initialize(client);
    uintptr_t start = 0, end = 0;
    GW::Scanner::GetSectionAddressRange(GW::ScannerSection::Section_TEXT, &start, &end);
    DWORD protection = 0;
    if (!start || start >= end || !VirtualProtect(reinterpret_cast<void*>(start), end - start, PAGE_READONLY, &protection))
        return 2;
    if (!GW::Internal::InitializeContexts()) {
        std::fprintf(stderr, "Context resolution failed\n");
        return 1;
    }
    static_assert(sizeof(GW::CharacterInformation) == 0x84);
    if (!GW::Scanner::IsValidPtr(reinterpret_cast<uintptr_t>(GW::GetAvailableChars()), GW::ScannerSection::Section_DATA))
        return 1;
    const auto initialized = GW::Internal::InitializeModules();
    for (const auto& module : GW::Internal::GetModuleReadiness()) {
        if (!module.succeeded) valid = false;
        if (module.attempted)
            std::printf("%s %s\n", module.name.c_str(), module.succeeded ? "OK" : "FAILED");
    }
    GW::Item item{};
    item.item_formula = 1508;
    const auto* last = GW::Items::GetItemFormula(&item);
    ++item.item_formula;
    if (!last || last->material_cost_count != 1 || !last->material_cost_buffer || GW::Items::GetItemFormula(&item)) {
        std::fprintf(stderr, "Unexpected item formula table\n");
        valid = false;
    }
    std::printf("%u skills, %u maps\n", GW::SkillbarMgr::GetSkillCount(), static_cast<unsigned>(GW::Constants::MapID::Count));
    if (GW::SkillbarMgr::GetSkillCount() != 0xdab) valid = false;
    for (const auto rva : targets) std::printf("Target RVA 0x%08x\n", rva);
    std::printf("%zu client targets\n", targets.size());
    GW::Internal::CleanupInitializedModules();
    GW::Internal::ResetContexts();
    FreeLibrary(client);
    return initialized && valid && targets.size() == 40 ? 0 : 1;
}
