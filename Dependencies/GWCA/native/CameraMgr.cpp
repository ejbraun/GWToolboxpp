#include <GWCA/stdafx.h>

#include <GWCA/GameEntities/Camera.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/Module.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Utilities/MemoryPatcher.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    GW::Camera* g_camera = nullptr;
    GW::MemoryPatcher g_camera_update_patch;
    GW::MemoryPatcher g_max_camera_distance_patch;
    bool g_restore_max_camera_distance = false;

    bool InitializeCameraImpl()
    {
        const auto camera_anchor = GW::Scanner::FindAssertion("GmCam.cpp", "fov", 0, 0xf);
        if (camera_anchor) {
            const auto camera_operand = GW::Scanner::FindInRange(
                "\xd9\xee\xb9", "xxx", 3,
                static_cast<DWORD>(camera_anchor), static_cast<DWORD>(camera_anchor + 0xf));
            if (camera_operand) {
                const auto camera_address = *reinterpret_cast<const uintptr_t*>(camera_operand);
                if (GW::Scanner::IsValidPtr(camera_address, GW::ScannerSection::Section_DATA))
                    g_camera = reinterpret_cast<GW::Camera*>(camera_address);
            }
        }

        const auto camera_update = GW::Scanner::Find(
            "\x8b\x45\xe8\x8b\x4d\xec\x8b\x55\xf0", "xxxxxxxxx");
        if (camera_update) {
            constexpr char kUnlockPatch[] = {static_cast<char>(0xeb), 0x0f};
            g_camera_update_patch.SetPatch(camera_update, kUnlockPatch, sizeof(kUnlockPatch));
        }

        const auto max_distance_operand = GW::Scanner::Find(
            "\x83\x60\x2c\xf3\xd9\x58\x68", "xxxxxxx", -4);
        if (max_distance_operand) {
            const auto max_distance_address = *reinterpret_cast<const uintptr_t*>(max_distance_operand);
            if (GW::Scanner::IsValidPtr(max_distance_address, GW::ScannerSection::Section_RDATA)) {
                g_max_camera_distance_patch.SetPatch(
                    max_distance_address, reinterpret_cast<const char*>(max_distance_address), sizeof(float));
            }
        }
        return g_camera && g_camera_update_patch.IsValid()
            && g_max_camera_distance_patch.IsValid();
    }

    void ExitCameraImpl()
    {
        g_camera_update_patch.Reset();
        g_max_camera_distance_patch.Reset();
        g_camera = nullptr;
        g_restore_max_camera_distance = false;
    }

    void EnableCameraHooksImpl()
    {
        if (g_max_camera_distance_patch.IsValid() && g_restore_max_camera_distance)
            g_max_camera_distance_patch.TogglePatch(true);
    }

    void DisableCameraHooksImpl()
    {
        if (g_camera_update_patch.IsValid()) g_camera_update_patch.TogglePatch(false);
        if (g_max_camera_distance_patch.IsValid()) {
            g_restore_max_camera_distance = g_max_camera_distance_patch.GetIsActive();
            g_max_camera_distance_patch.TogglePatch(false);
        }
    }

}

namespace GW::Internal {
    bool InitializeCamera() { return InitializeCameraImpl(); }
    void ExitCamera() { ExitCameraImpl(); }
    void EnableCameraHooks() { EnableCameraHooksImpl(); }
    void DisableCameraHooks() { DisableCameraHooksImpl(); }
}

namespace GW::CameraMgr {
    Camera* GetCamera()
    {
        return g_camera;
    }

    bool SetMaxDist(float distance)
    {
        if (!g_max_camera_distance_patch.IsValid()) return false;
        const auto address = reinterpret_cast<uintptr_t>(g_max_camera_distance_patch.GetAddress());
        g_max_camera_distance_patch.SetPatch(
            address, reinterpret_cast<const char*>(&distance), sizeof(distance));
        g_max_camera_distance_patch.TogglePatch(true);
        return true;
    }

    bool SetFieldOfView(float field_of_view)
    {
        if (!g_camera) return false;
        g_camera->field_of_view = field_of_view;
        return true;
    }

    Vec3f ComputeCamPos(float distance)
    {
        if (!g_camera) return {};
        if (distance == 0.f) distance = g_camera->distance;

        const float horizontal_pitch = std::sqrt(1.f - g_camera->pitch * g_camera->pitch);
        auto position = g_camera->look_at_target;
        position.x -= distance * horizontal_pitch * std::cos(g_camera->yaw);
        position.y -= distance * horizontal_pitch * std::sin(g_camera->yaw);
        position.z -= distance * .95f * g_camera->pitch;
        return position;
    }

    bool UpdateCameraPos()
    {
        if (!g_camera) return false;
        g_camera->position = ComputeCamPos();
        return true;
    }

    float GetFieldOfView()
    {
        return g_camera ? g_camera->field_of_view : 0.f;
    }

    float GetYaw()
    {
        return g_camera ? g_camera->yaw : 0.f;
    }

    bool UnlockCam(bool unlock)
    {
        if (GetCameraUnlock() == unlock) return true;
        g_camera_update_patch.TogglePatch(unlock);
        return GetCameraUnlock() == unlock;
    }

    bool GetCameraUnlock()
    {
        return g_camera_update_patch.GetIsActive();
    }

    bool SetFog(bool enabled)
    {
        return Render::SetFog(enabled);
    }
}

extern "C" {
    void* GetCamera() { return GW::CameraMgr::GetCamera(); }
    bool SetMaxDist(const float distance) { return GW::CameraMgr::SetMaxDist(distance); }
    bool SetFieldOfView(const float field_of_view) {
        return GW::CameraMgr::SetFieldOfView(field_of_view);
    }
    void ComputeCamPos(
        const float distance, float* out_x, float* out_y, float* out_z)
    {
        const auto position = GW::CameraMgr::ComputeCamPos(distance);
        if (out_x) *out_x = position.x;
        if (out_y) *out_y = position.y;
        if (out_z) *out_z = position.z;
    }
    bool UpdateCameraPos() { return GW::CameraMgr::UpdateCameraPos(); }
    float GetFieldOfView() { return GW::CameraMgr::GetFieldOfView(); }
    float GetYaw() { return GW::CameraMgr::GetYaw(); }
    bool UnlockCam(const bool unlock) { return GW::CameraMgr::UnlockCam(unlock); }
    bool GetCameraUnlock() { return GW::CameraMgr::GetCameraUnlock(); }
    bool SetFog(const bool enabled) { return GW::CameraMgr::SetFog(enabled); }
}
