#include <GWCA/stdafx.h>

#include <array>
#include <mutex>

#include <Psapi.h>

#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/Module.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "TestSeams.h"

namespace {
    using GetPersonalDirectory = int (__cdecl*)(size_t, wchar_t*);
    using GetGWVersion = uint32_t (__cdecl*)();
    using GetSkillTimer = DWORD (__cdecl*)();
    using GameHeapAlloc = void* (__stdcall*)(size_t, uint8_t, const char*, int);
    using GameHeapRealloc = void* (__stdcall*)(void*, size_t, uint8_t, const char*, int);
    using FreeLibraryRoutine = BOOL (WINAPI*)(HMODULE);

    struct ModuleRange {
        HMODULE module;
        uintptr_t begin;
        uintptr_t end;
    };

    struct FreeLibraryCallbackEntry {
        GW::HookEntry* entry;
        std::function<void(HMODULE)> callback;
    };

    struct HookDispatchScope {
        HookDispatchScope() { GW::Hook::EnterHook(); }
        ~HookDispatchScope() { GW::Hook::LeaveHook(); }
    };

    GetPersonalDirectory g_get_personal_directory = nullptr;
    GetGWVersion g_get_gw_version = nullptr;
    GetSkillTimer g_get_skill_timer = nullptr;
    GameHeapAlloc g_game_heap_alloc = nullptr;
    GameHeapRealloc g_game_heap_realloc = nullptr;

    void* g_free_library_target = nullptr;
    FreeLibraryRoutine g_free_library_original = nullptr;
    bool g_free_library_hook_created = false;

    std::recursive_mutex g_free_library_callback_mutex;
    std::vector<FreeLibraryCallbackEntry> g_free_library_callbacks;
    std::mutex g_process_module_ranges_mutex;
    std::vector<ModuleRange> g_process_module_ranges;

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    bool RefreshProcessModuleRanges()
    {
        // The frozen DLL uses a 1024-entry stack buffer. Clamp the reported count to
        // that capacity; EnumProcessModules can report the required size of a larger
        // buffer and the legacy implementation would otherwise walk off the stack.
        std::array<HMODULE, 1024> modules = {};
        DWORD bytes_needed = 0;
        const HANDLE process = GetCurrentProcess();
        if (!K32EnumProcessModules(process, modules.data(),
                static_cast<DWORD>(sizeof(modules)), &bytes_needed)) {
            return false;
        }

        const size_t module_count = (std::min)(
            static_cast<size_t>(bytes_needed) / sizeof(HMODULE), modules.size());
        std::vector<ModuleRange> refreshed;
        refreshed.reserve(module_count);
        for (size_t i = 0; i < module_count; ++i) {
            MODULEINFO information = {};
            if (!K32GetModuleInformation(process, modules[i], &information, sizeof(information))) continue;
            if (!information.lpBaseOfDll || !information.SizeOfImage) continue;

            const auto begin = reinterpret_cast<uintptr_t>(information.lpBaseOfDll);
            const auto end = begin + static_cast<uintptr_t>(information.SizeOfImage);
            if (end <= begin) continue;
            refreshed.push_back({modules[i], begin, end});
        }

        const std::scoped_lock lock(g_process_module_ranges_mutex);
        g_process_module_ranges = std::move(refreshed);
        return true;
    }

    BOOL DispatchFreeLibrary(HMODULE module, FreeLibraryRoutine original)
    {
        const HookDispatchScope dispatch_scope;
        {
            // The legacy detour walks the live callback vector in insertion order.
            // A recursive guard prevents cross-thread mutation. Same-thread mutation
            // during dispatch remains unsupported, as it was in the frozen vector walk.
            const std::scoped_lock lock(g_free_library_callback_mutex);
            for (const auto& registered : g_free_library_callbacks)
                registered.callback(module);
        }

        const BOOL result = original ? original(module) : FALSE;
        // Refresh even when FreeLibrary fails or merely decrements a reference count;
        // this is the exact ordering at gwca.dll RVA 0xCF5C.
        RefreshProcessModuleRanges();
        return result;
    }

    BOOL WINAPI FreeLibraryDetour(HMODULE module)
    {
        return DispatchFreeLibrary(module, g_free_library_original);
    }

    bool InitializeMemoryMgrImpl()
    {
        // These assertion transforms select the same pinned functions as the legacy
        // scans while removing ambiguity from repeated byte/string references.
        g_get_personal_directory = TextFunction<GetPersonalDirectory>(
            GW::Scanner::FindAssertion("\\Code\\Base\\Os\\Win32\\OsAnsi.cpp", "chars>=MAX_PATH", 0, -0x24));

        const auto version_call = GW::Scanner::FindAssertion(
            "\\Code\\Engine\\Event\\EvtRec.cpp", "filename", 0, 0x4b);
        g_get_gw_version = TextFunction<GetGWVersion>(GW::Scanner::FunctionFromNearCall(version_call));

        const auto alloc_reference = GW::Scanner::Find(
            "\x57\xe8\0\0\0\0\x8b\xf0\x83\xc4\x04\x85\xf6\x75\0\x8b",
            "xx????xxxxxxxx?x");
        g_game_heap_alloc = TextFunction<GameHeapAlloc>(GW::Scanner::ToFunctionStart(alloc_reference));

        const auto realloc_reference = GW::Scanner::Find(
            "\x56\xe8\0\0\0\0\x8b\xf8\x83\xc4\x04\x85\xff\x75\0\x8b",
            "xx????xxxxxxxx?x");
        g_game_heap_realloc = TextFunction<GameHeapRealloc>(GW::Scanner::ToFunctionStart(realloc_reference));

        // The legacy library deliberately takes the first matching timer callsite.
        // Build-profile validation makes that ordering a pinned-image property.
        const auto skill_timer_call = GW::Scanner::Find("\x3d\x18\x79\0\0", "xxxxx", -8);
        g_get_skill_timer = TextFunction<GetSkillTimer>(GW::Scanner::FunctionFromNearCall(skill_timer_call));

        const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
        g_free_library_target = kernel32
            ? reinterpret_cast<void*>(GetProcAddress(kernel32, "FreeLibrary")) : nullptr;
        if (g_free_library_target) {
            g_free_library_hook_created = GW::Hook::CreateHook(
                &g_free_library_target, reinterpret_cast<void*>(&FreeLibraryDetour),
                reinterpret_cast<void**>(&g_free_library_original)) == 0;
        }
        const bool ranges_ready = RefreshProcessModuleRanges();
        return g_get_personal_directory && g_get_gw_version && g_get_skill_timer
            && g_game_heap_alloc && g_game_heap_realloc
            && g_free_library_hook_created && g_free_library_original && ranges_ready;
    }

}

namespace GW::Internal {
    bool InitializeMemoryMgr()
    {
        return InitializeMemoryMgrImpl();
    }

    void EnableMemoryMgrHooks()
    {
        if (g_free_library_hook_created) Hook::EnableHooks(g_free_library_target);
    }

    void DisableMemoryMgrHooks()
    {
        if (g_free_library_hook_created) Hook::DisableHooks(g_free_library_target);
    }

    void ExitMemoryMgr()
    {
        DisableMemoryMgrHooks();
        if (g_free_library_hook_created) Hook::RemoveHook(g_free_library_target);

        {
            const std::scoped_lock lock(g_free_library_callback_mutex);
            g_free_library_callbacks.clear();
        }
        {
            const std::scoped_lock lock(g_process_module_ranges_mutex);
            g_process_module_ranges.clear();
        }

        g_free_library_hook_created = false;
        g_free_library_original = nullptr;
        g_free_library_target = nullptr;
        g_get_personal_directory = nullptr;
        g_get_gw_version = nullptr;
        g_get_skill_timer = nullptr;
        g_game_heap_alloc = nullptr;
        g_game_heap_realloc = nullptr;
    }
}

namespace GW::MemoryMgr {
    HMODULE GetModuleForPointer(void* pointer, bool refresh)
    {
        if (!pointer) return nullptr;
        if (refresh) RefreshProcessModuleRanges();

        const auto address = reinterpret_cast<uintptr_t>(pointer);
        const std::scoped_lock lock(g_process_module_ranges_mutex);
        const auto found = std::find_if(g_process_module_ranges.begin(), g_process_module_ranges.end(),
            [address](const ModuleRange& range) {
                return range.begin <= address && address < range.end;
            });
        return found == g_process_module_ranges.end() ? nullptr : found->module;
    }

    void RemoveFreeLibraryCallback(HookEntry* entry)
    {
        const std::scoped_lock lock(g_free_library_callback_mutex);
        std::erase_if(g_free_library_callbacks,
            [entry](const FreeLibraryCallbackEntry& registered) { return registered.entry == entry; });
    }

    void RegisterFreeLibraryCallback(HookEntry* entry, std::function<void(HMODULE)> callback)
    {
        const std::scoped_lock lock(g_free_library_callback_mutex);
        std::erase_if(g_free_library_callbacks,
            [entry](const FreeLibraryCallbackEntry& registered) { return registered.entry == entry; });
        // Replacement is appended, preserving the frozen DLL's insertion order.
        g_free_library_callbacks.push_back({entry, std::move(callback)});
    }

    uint32_t GetGWVersion()
    {
        return g_get_gw_version ? g_get_gw_version() : 0;
    }

    DWORD GetSkillTimer()
    {
        return g_get_skill_timer ? g_get_skill_timer() : 0;
    }

    bool GetPersonalDir(size_t buffer_length, wchar_t* buffer)
    {
        return g_get_personal_directory && buffer && buffer_length
            && g_get_personal_directory(buffer_length, buffer) > 0;
    }

    HWND GetGWWindowHandle()
    {
        return Render::GetWindowHandle();
    }

    void* MemAlloc(size_t size)
    {
        return g_game_heap_alloc ? g_game_heap_alloc(size, 0, "", 0xd6) : nullptr;
    }

    void* MemRealloc(void* buffer, size_t new_size)
    {
        return g_game_heap_realloc
            ? g_game_heap_realloc(buffer, new_size, 0, "", 0xe0) : nullptr;
    }

    void MemFree(void* buffer)
    {
        if (!buffer) return;
        // The legacy action object ultimately calls this process-heap primitive on
        // the game thread; scheduling preserves its thread and ownership contract.
        GameThread::Enqueue([buffer] {
            HeapFree(GetProcessHeap(), 0, buffer);
        });
    }
}

namespace GW::Internal::Test {
    BOOL DispatchFreeLibraryForTest(HMODULE module, BOOL (WINAPI* original)(HMODULE))
    {
        return DispatchFreeLibrary(module, original);
    }

    size_t GetFreeLibraryCallbackCountForTest()
    {
        const std::scoped_lock lock(g_free_library_callback_mutex);
        return g_free_library_callbacks.size();
    }
}
