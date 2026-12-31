#include <GWCA/stdafx.h>

#include <d3d9.h>

#include <GWCA/GameEntities/Camera.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/Module.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"

namespace {
    using FlushCommandQueue = bool (__thiscall*)(void*);
    using RenderDispatch = uint32_t (__cdecl*)(uint32_t, void*, void*, uint32_t);
    using DeviceReset = bool (__cdecl*)(void*);
    using GlesUpdate = uint32_t (__cdecl*)(GW::Render::GlesDevice*, void*);
    constexpr size_t kBackendOffset = 0x34;
    constexpr size_t kDeviceOffset = 0x1b8;
    constexpr size_t kViewportWidthOffset = 0xd44;
    constexpr size_t kViewportHeightOffset = 0xd48;
    constexpr size_t kWindowWidthOffset = 0xde0;
    constexpr size_t kWindowHeightOffset = 0xde4;
    constexpr size_t kRendererValuesOffset = 0x50;
    constexpr size_t kRendererValidMasksOffset = 0x188;
    constexpr size_t kRendererModeOffset = 0x194;
    constexpr size_t kRendererQueueStateOffset = 0x1cc;
    constexpr size_t kRendererDirtyMaskOffset = 0x1e0;

    CRITICAL_SECTION g_render_lock = {};
    bool g_render_lock_initialized = false;
    bool g_fog_enabled = true;
    void* g_render_context = nullptr;
    void* g_renderer_config = nullptr;
    uintptr_t g_geoset_registry = 0;
    std::atomic<GW::Render::GrObjectReleasedCallback> g_gr_released = nullptr;
    HWND g_game_window = nullptr;
    GW::Render::RenderCallback g_render_callback = nullptr;
    GW::Render::RenderCallback g_reset_callback = nullptr;
    GW::Render::FrameCallback g_frame_callback = nullptr;
    GW::Render::GlesRenderCallback g_gles_callback = nullptr;
    GW::Render::GlesRenderCallback g_gles_reset_callback = nullptr;
    GW::Render::GlesDevice* g_gles_device = nullptr;
    GlesUpdate g_gles_update = nullptr;
    GlesUpdate g_gles_original = nullptr;

    void* g_flush_target = nullptr;
    FlushCommandQueue g_flush_original = nullptr;
    bool g_flush_hook_created = false;
    void* g_dispatch_target = nullptr;
    RenderDispatch g_dispatch_original = nullptr;
    bool g_dispatch_hook_created = false;
    void* g_reset_target = nullptr;
    DeviceReset g_reset_original = nullptr;
    bool g_reset_hook_created = false;

    template <typename Value>
    Value& Field(void* object, size_t offset)
    {
        return *reinterpret_cast<Value*>(static_cast<uint8_t*>(object) + offset);
    }

    IDirect3DDevice9* DeviceFromContext(void* context)
    {
        return context ? Field<IDirect3DDevice9*>(context, kDeviceOffset) : nullptr;
    }

    bool __fastcall FlushDetour(void* renderer_config, void*)
    {
        GW::Hook::EnterHook();
        g_renderer_config = renderer_config;
        if (g_gles_device && GW::Render::GetBackend() == GW::Render::Backend::GLES3) {
            if (!g_fog_enabled) g_gles_device->fragment_state.fog_color[0] = -1.f;
            if (g_gles_callback) g_gles_callback(g_gles_device);
        }
        const bool result = g_flush_original && g_flush_original(renderer_config);
        if (g_frame_callback) g_frame_callback();
        GW::Hook::LeaveHook();
        return result;
    }

    uint32_t __cdecl GlesUpdateDetour(GW::Render::GlesDevice* device, void* state)
    {
        GW::Hook::EnterHook();
        g_gles_device = device;
        if (g_gles_reset_callback) g_gles_reset_callback(device);
        const auto result = g_gles_original(device, state);
        GW::Hook::LeaveHook();
        return result;
    }

    bool __cdecl ResetDetour(void* render_context)
    {
        GW::Hook::EnterHook();
        g_render_context = render_context;
        if (g_reset_callback) g_reset_callback(DeviceFromContext(render_context));
        const bool result = g_reset_original && g_reset_original(render_context);
        GW::Hook::LeaveHook();
        return result;
    }

    uint32_t __cdecl DispatchDetour(uint32_t argument1, void* render_context, void* command, uint32_t argument4)
    {
        GW::Hook::EnterHook();
        const auto command_id = command ? Field<uint32_t>(command, 4) : UINT32_MAX;
        uint32_t result = 0;

        if (command_id == 0xf) {
            EnterCriticalSection(&g_render_lock);
            g_render_context = render_context;
            if (g_render_callback) g_render_callback(DeviceFromContext(render_context));
            if (g_dispatch_original)
                result = g_dispatch_original(argument1, render_context, command, argument4);
            LeaveCriticalSection(&g_render_lock);
        } else {
            if (command_id == 0x10 && !GW::UI::GetIsShiftScreenShot() && g_render_callback)
                g_render_callback(DeviceFromContext(render_context));

            if (command_id == 0x15) g_render_context = render_context;
            if (g_dispatch_original)
                result = g_dispatch_original(argument1, render_context, command, argument4);

            if (command_id == 0x1d) {
                if (const auto released = g_gr_released.load())
                    released(Field<GW::GrObjectType>(command, 8), Field<uint32_t>(command, 12));
            }
            if (command_id == 0x15 && !g_fog_enabled && GW::Render::GetBackend() == GW::Render::Backend::D3D9) {
                if (auto* device = DeviceFromContext(g_render_context))
                    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
            }
        }

        GW::Hook::LeaveHook();
        return result;
    }

    BOOL CALLBACK FindGameWindow(HWND window, LPARAM)
    {
        DWORD process_id = 0;
        GetWindowThreadProcessId(window, &process_id);
        if (process_id != GetCurrentProcessId()) return TRUE;

        char class_name[256] = {};
        GetClassNameA(window, class_name, static_cast<int>(std::size(class_name)));
        if (strcmp(class_name, "ArenaNet_Dx_Window_Class") != 0) return TRUE;
        g_game_window = window;
        return FALSE;
    }

    void EnableRenderHooksImpl()
    {
        if (g_gles_original) GW::Hook::EnableHooks(g_gles_update);
        if (g_dispatch_hook_created) GW::Hook::EnableHooks(g_dispatch_target);
        if (g_reset_hook_created) GW::Hook::EnableHooks(g_reset_target);
        if (g_flush_hook_created) GW::Hook::EnableHooks(g_flush_target);
    }

    void DisableRenderHooksImpl()
    {
        if (g_gles_original) GW::Hook::DisableHooks(g_gles_update);
        if (g_dispatch_hook_created) GW::Hook::DisableHooks(g_dispatch_target);
        if (g_reset_hook_created) GW::Hook::DisableHooks(g_reset_target);
        if (g_flush_hook_created) GW::Hook::DisableHooks(g_flush_target);
    }

    bool InitializeRenderImpl()
    {
        if (!g_render_lock_initialized) {
            InitializeCriticalSection(&g_render_lock);
            g_render_lock_initialized = true;
        }

        const auto reset_anchor = GW::Scanner::Find("\xf7\x46\x10\0\x20\0\0", "xxxxxxx");
        if (reset_anchor) {
            const auto reset_call = GW::Scanner::FindInRange(
                "\x56\xe8", "xx", 1,
                static_cast<DWORD>(reset_anchor), static_cast<DWORD>(reset_anchor + 0x20));
            const auto reset_target = GW::Scanner::FunctionFromNearCall(reset_call);
            if (GW::Scanner::IsValidPtr(reset_target, GW::ScannerSection::Section_TEXT))
                g_reset_target = reinterpret_cast<void*>(reset_target);
        }

        const auto registry = GW::Scanner::Find("\xb9\x00\x00\x00\x00\x57\xc7\x47\x04\x00\x00\x00\x00\xc7\x07\x00\x00\x00\x00\xc7\x47\x0c\x04\x00\x00\x00\xe8", "x????xxxxxxxxxx????xxxxxxxx", 1);
        if (registry) {
            const auto manager = *reinterpret_cast<const uintptr_t*>(registry);
            if (GW::Scanner::IsValidPtr(manager, GW::ScannerSection::Section_DATA)) g_geoset_registry = manager;
        }

        const auto dispatch_reference = GW::Scanner::Find("\xb9\x10\x19\0\0", "xxxxx");
        const auto dispatch_target = GW::Scanner::ToFunctionStart(dispatch_reference, 0x300);
        if (GW::Scanner::IsValidPtr(dispatch_target, GW::ScannerSection::Section_TEXT))
            g_dispatch_target = reinterpret_cast<void*>(dispatch_target);

        const auto flush_assertion = GW::Scanner::FindAssertion(
            "GrDev.cpp", "m_queueFlushing == GR_QUEUES", 0, 0);
        const auto flush_target = GW::Scanner::ToFunctionStart(flush_assertion);
        if (GW::Scanner::IsValidPtr(flush_target, GW::ScannerSection::Section_TEXT))
            g_flush_target = reinterpret_cast<void*>(flush_target);

        const auto gl_assertion = GW::Scanner::FindAssertion("GlDev.cpp", "!s_updating", 0, 0);
        const auto gl_target = GW::Scanner::ToFunctionStart(gl_assertion);
        if (GW::Scanner::IsValidPtr(gl_target, GW::ScannerSection::Section_TEXT)) {
            g_gles_update = reinterpret_cast<GlesUpdate>(gl_target);
            GW::Hook::CreateHook(&g_gles_update, &GlesUpdateDetour, &g_gles_original);
        }
        if (g_flush_target) {
            g_flush_hook_created = GW::Hook::CreateHook(
                &g_flush_target, reinterpret_cast<void*>(&FlushDetour),
                reinterpret_cast<void**>(&g_flush_original)) == 0;
        }
        if (g_dispatch_target) {
            g_dispatch_hook_created = GW::Hook::CreateHook(
                &g_dispatch_target, reinterpret_cast<void*>(&DispatchDetour),
                reinterpret_cast<void**>(&g_dispatch_original)) == 0;
        }
        if (g_reset_target) {
            g_reset_hook_created = GW::Hook::CreateHook(
                &g_reset_target, reinterpret_cast<void*>(&ResetDetour),
                reinterpret_cast<void**>(&g_reset_original)) == 0;
        }
        return g_render_lock_initialized && g_dispatch_hook_created
            && g_reset_hook_created && g_flush_hook_created;
    }

    void ExitRenderImpl()
    {
        DisableRenderHooksImpl();
        if (g_gles_original) GW::Hook::RemoveHook(g_gles_update);
        g_gles_update = nullptr;
        g_gles_original = nullptr;
        g_gles_device = nullptr;
        if (g_dispatch_hook_created) GW::Hook::RemoveHook(g_dispatch_target);
        if (g_reset_hook_created) GW::Hook::RemoveHook(g_reset_target);
        if (g_flush_hook_created) GW::Hook::RemoveHook(g_flush_target);
        g_dispatch_hook_created = false;
        g_reset_hook_created = false;
        g_flush_hook_created = false;
        g_dispatch_target = nullptr;
        g_reset_target = nullptr;
        g_flush_target = nullptr;
        g_dispatch_original = nullptr;
        g_reset_original = nullptr;
        g_flush_original = nullptr;
        g_render_context = nullptr;
        g_renderer_config = nullptr;
        g_gr_released = nullptr;
        g_geoset_registry = 0;
        if (g_render_lock_initialized) {
            DeleteCriticalSection(&g_render_lock);
            g_render_lock_initialized = false;
        }
    }

}

namespace GW::Internal {
    bool InitializeRender() { return InitializeRenderImpl(); }
    void ExitRender() { ExitRenderImpl(); }
    void EnableRenderHooks() { EnableRenderHooksImpl(); }
    void DisableRenderHooks() { DisableRenderHooksImpl(); }
}

namespace GW::Render {
    Backend GetBackend()
    {
        if (g_renderer_config) {
            const auto backend = Field<Backend>(g_renderer_config, kBackendOffset);
            if (backend == Backend::D3D9 || backend == Backend::GLES3) return backend;
        }
        static const auto fallback = GetModuleHandleW(L"libGLESv2.dll") ? Backend::GLES3 : Backend::D3D9;
        return fallback;
    }

    RendererMode GetRendererMode()
    {
        return g_renderer_config ? Field<RendererMode>(g_renderer_config, kRendererModeOffset)
                                 : static_cast<RendererMode>(UINT32_MAX);
    }

    GlesDevice* GetGlesDevice()
    {
        return GetBackend() == Backend::GLES3 ? g_gles_device : nullptr;
    }

    RenderCallback GetResetCallback() { return g_reset_callback; }
    void SetGrObjectReleasedCallback(GrObjectReleasedCallback callback) { g_gr_released = callback; }
    GrObjectReleasedCallback GetGrObjectReleasedCallback() { return g_gr_released.load(); }

    Dx9DrawContext* GetDx9DrawContext()
    {
        return GetBackend() == Backend::D3D9 ? static_cast<Dx9DrawContext*>(g_render_context) : nullptr;
    }

    GrIdManager* GetGrIdManager(GrObjectType type)
    {
        const auto index = static_cast<uint32_t>(type);
        if (!g_geoset_registry || index < 2 || index > 5) return nullptr;
        constexpr uintptr_t stride = 0x38;
        return reinterpret_cast<GrIdManager*>(g_geoset_registry - 4 * stride + index * stride);
    }

    void SetFrameCallback(FrameCallback callback) { g_frame_callback = callback; }
    FrameCallback GetFrameCallback() { return g_frame_callback; }
    void SetGlesRenderCallback(GlesRenderCallback callback) { g_gles_callback = callback; }
    GlesRenderCallback GetGlesRenderCallback() { return g_gles_callback; }
    void SetGlesResetCallback(GlesRenderCallback callback) { g_gles_reset_callback = callback; }
    GlesRenderCallback GetGlesResetCallback() { return g_gles_reset_callback; }

    void EnableHooks()
    {
        Internal::EnableRenderHooks();
    }

    float GetFieldOfView()
    {
        const auto* camera = CameraMgr::GetCamera();
        if (!camera) return 0.f;
        constexpr float kHorizontalScale = 5.f / 3.f;
        const float tangent = std::tan(camera->field_of_view * .5f);
        return 2.f * std::atan2(1.f, kHorizontalScale / tangent);
    }

    void SetRenderCallback(RenderCallback callback)
    {
        g_render_callback = callback;
    }

    RenderCallback GetRenderCallback()
    {
        return g_render_callback;
    }

    void FlushCommandQueue()
    {
        if (g_flush_original && g_renderer_config
            && Field<uint32_t>(g_renderer_config, kRendererQueueStateOffset) == 3)
            (void)g_flush_original(g_renderer_config);
    }

    uint32_t GetGraphicsRendererValue(Metric metric, uint32_t renderer_mode)
    {
        const auto metric_id = static_cast<uint32_t>(metric);
        if (!g_renderer_config || metric_id >= static_cast<uint32_t>(Metric::Count)) return 0;
        if (renderer_mode >= 3)
            renderer_mode = Field<uint32_t>(g_renderer_config, kRendererModeOffset);
        if (renderer_mode >= 3) return 0;

        const auto valid_mask = Field<uint32_t>(
            g_renderer_config, kRendererValidMasksOffset + renderer_mode * sizeof(uint32_t));
        if ((valid_mask & (1u << metric_id)) == 0) return 0;
        const auto value_index = renderer_mode * static_cast<uint32_t>(Metric::Count) + metric_id;
        return Field<uint32_t>(g_renderer_config, kRendererValuesOffset + value_index * sizeof(uint32_t));
    }

    bool SetGraphicsRendererValue(
        const Metric metric, const uint32_t value, uint32_t renderer_mode)
    {
        const auto metric_id = static_cast<uint32_t>(metric);
        if (!g_renderer_config || metric_id >= static_cast<uint32_t>(Metric::Count)
            || metric_id == 0x17 || metric_id == 0x18) return false;
        if (renderer_mode >= 3)
            renderer_mode = Field<uint32_t>(g_renderer_config, kRendererModeOffset);
        if (renderer_mode >= 3) return false;

        const auto value_index = renderer_mode * static_cast<uint32_t>(Metric::Count) + metric_id;
        Field<uint32_t>(
            g_renderer_config, kRendererValuesOffset + value_index * sizeof(uint32_t)) = value;
        Field<uint32_t>(
            g_renderer_config, kRendererValidMasksOffset + renderer_mode * sizeof(uint32_t))
            |= 1u << (metric_id & 0x1f);

        if (renderer_mode != Field<uint32_t>(g_renderer_config, kRendererModeOffset)) return true;
        uint32_t dirty_bits = 0;
        switch (metric_id) {
        case 0: dirty_bits = 0x1; break;
        case 1: dirty_bits = 0x4; break;
        case 2: dirty_bits = 0x8; break;
        case 3: dirty_bits = 0x10; break;
        case 4: dirty_bits = 0x20; break;
        case 5: dirty_bits = 0x100; break;
        case 6:
        case 7: dirty_bits = 0x400; break;
        case 8:
        case 0xf: dirty_bits = 0x800; break;
        case 9: dirty_bits = 0x1000; break;
        case 0xa:
        case 0xb: dirty_bits = 0x2000; break;
        case 0xc: dirty_bits = 0x4000; break;
        case 0xd: dirty_bits = 0x8000; break;
        case 0xe: dirty_bits = 0x20000; break;
        case 0x10: dirty_bits = 0x82400; break;
        default: break;
        }
        Field<uint32_t>(g_renderer_config, kRendererDirtyMaskOffset) |= dirty_bits;
        return true;
    }

    uint32_t GetFrameLimit()
    {
        uint32_t command_line_limit = 0;
        UI::GetCommandLinePref(L"fps", &command_line_limit);
        if (command_line_limit) return command_line_limit;

        auto refresh_rate = GetGraphicsRendererValue(Metric::MonitorRefreshRate);
        uint32_t frame_limit = 60;
        if (!refresh_rate) refresh_rate = frame_limit;

        const auto preference = UI::GetPreference(UI::EnumPreference::FrameLimiter);
        if (preference == 1) {
            frame_limit = 30;
        } else if (preference != 2) {
            frame_limit = 90;
            if (preference == 3) {
                if (refresh_rate > 90) return 90;
                frame_limit = refresh_rate && refresh_rate < 15 ? 15 : refresh_rate;
                if (GetGraphicsRendererValue(Metric::Vsync)) frame_limit = 0;
                return frame_limit;
            }
        }
        if (frame_limit < refresh_rate) return frame_limit;
        return GetGraphicsRendererValue(Metric::Vsync) ? 0 : frame_limit;
    }

    bool SetFrameLimit(uint32_t value)
    {
        return UI::SetCommandLinePref(L"fps", value);
    }

    void SetResetCallback(RenderCallback callback)
    {
        g_reset_callback = callback;
    }

    int GetIsFullscreen()
    {
        const auto mode = GetRendererMode();
        if (mode == RendererMode::Windowed) return 0;
        if (mode == RendererMode::WindowedBorderless || mode == RendererMode::WindowedFullscreen) return 1;
        if (!g_render_context) return -1;
        return Field<uint32_t>(g_render_context, kViewportWidthOffset)
                    == Field<uint32_t>(g_render_context, kWindowWidthOffset)
            && Field<uint32_t>(g_render_context, kViewportHeightOffset)
                    == Field<uint32_t>(g_render_context, kWindowHeightOffset);
    }

    bool SetFog(bool enabled)
    {
        g_fog_enabled = enabled;
        return enabled;
    }

    HWND GetWindowHandle()
    {
        if (!g_game_window) EnumWindows(&FindGameWindow, 0);
        return g_game_window;
    }

    IDirect3DDevice9* GetDevice()
    {
        return DeviceFromContext(g_render_context);
    }

    uint32_t GetViewportWidth()
    {
        if (g_render_context) return Field<uint32_t>(g_render_context, kViewportWidthOffset);
        return g_gles_device ? g_gles_device->width : 0;
    }

    uint32_t GetViewportHeight()
    {
        if (g_render_context) return Field<uint32_t>(g_render_context, kViewportHeightOffset);
        return g_gles_device ? g_gles_device->height : 0;
    }
}
