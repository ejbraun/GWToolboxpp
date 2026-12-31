#include <GWCA/stdafx.h>

#include <mutex>

#include <GWCA/Utilities/Debug.h>
#include <GWCA/Utilities/MemoryPatcher.h>

namespace {
    std::recursive_mutex g_patch_mutex;
    std::vector<GW::MemoryPatcher*> g_patches;
    bool g_hooks_enabled = true;
}

namespace GW {
    void MemoryPatcher::PatchActual(bool patch)
    {
        if (!m_addr || !m_size || !m_patch || !m_backup) return;
        DWORD old_protection = 0;
        if (!VirtualProtect(m_addr, m_size, PAGE_EXECUTE_READWRITE, &old_protection)) return;
        memcpy(m_addr, patch ? m_patch : m_backup, m_size);
        FlushInstructionCache(GetCurrentProcess(), m_addr, m_size);
        DWORD ignored = 0;
        VirtualProtect(m_addr, m_size, old_protection, &ignored);
    }

    void MemoryPatcher::Reset()
    {
        const std::scoped_lock lock(g_patch_mutex);
        if (m_active && g_hooks_enabled) PatchActual(false);
        std::erase(g_patches, this);
        delete[] m_patch;
        delete[] m_backup;
        m_addr = nullptr;
        m_patch = nullptr;
        m_backup = nullptr;
        m_size = 0;
        m_active = false;
    }

    void MemoryPatcher::SetPatch(uintptr_t address, const char* patch, size_t size)
    {
        Reset();
        if (!address || !patch || !size) return;

        auto* patch_copy = new (std::nothrow) uint8_t[size];
        auto* backup = new (std::nothrow) uint8_t[size];
        if (!patch_copy || !backup) {
            delete[] patch_copy;
            delete[] backup;
            return;
        }

        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), backup, size, nullptr)) {
            delete[] patch_copy;
            delete[] backup;
            return;
        }
        memcpy(patch_copy, patch, size);

        const std::scoped_lock lock(g_patch_mutex);
        m_addr = reinterpret_cast<void*>(address);
        m_patch = patch_copy;
        m_backup = backup;
        m_size = size;
        g_patches.push_back(this);
    }

    bool MemoryPatcher::SetRedirect(uintptr_t call_instruction_address, void* redirect_func)
    {
        if (IsValid()) FatalAssert("!IsValid()", __FILE__, __LINE__, __FUNCTION__);
        if (!call_instruction_address || !redirect_func) return false;
        const auto opcode = *reinterpret_cast<const uint8_t*>(call_instruction_address);
        if (opcode != 0xe8 && opcode != 0xe9) return false;

        char patch[5] = {static_cast<char>(opcode)};
        const auto relative = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(redirect_func) - call_instruction_address - sizeof(patch));
        memcpy(patch + 1, &relative, sizeof(relative));
        SetPatch(call_instruction_address, patch, sizeof(patch));
        return IsValid();
    }

    bool MemoryPatcher::TogglePatch(bool flag)
    {
        const std::scoped_lock lock(g_patch_mutex);
        if (!IsValid()) return false;
        m_active = flag;
        if (g_hooks_enabled) PatchActual(flag);
        return flag;
    }

    void MemoryPatcher::DisableHooks()
    {
        const std::scoped_lock lock(g_patch_mutex);
        if (!g_hooks_enabled) return;
        for (auto* patch : g_patches) {
            if (patch && patch->m_active) patch->PatchActual(false);
        }
        g_hooks_enabled = false;
    }

    void MemoryPatcher::EnableHooks()
    {
        const std::scoped_lock lock(g_patch_mutex);
        if (g_hooks_enabled) return;
        g_hooks_enabled = true;
        for (auto* patch : g_patches) {
            if (patch && patch->m_active) patch->PatchActual(true);
        }
    }
}
