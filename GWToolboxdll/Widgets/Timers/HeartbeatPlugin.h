#pragma once

#include <Modules/PluginSettingsModule.h>

class HeartbeatPlugin final : public PluginTimerWindow<HeartbeatPlugin> {
public:
    using Parent = PluginTimerWindow<HeartbeatPlugin>;
    static constexpr auto id = "HeartbeatPlugin";

    [[nodiscard]] const char* Name() const override { return "Heartbeat Timer"; }
    [[nodiscard]] const char* Icon() const override { return ICON_FA_HEARTBEAT; }

    void Initialize() override;
    void SignalTerminate() override;
    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;
    void DrawSettingsInternal() override;
    void Draw(IDirect3DDevice9*) override;

private:
    GW::HookEntry defeat_entry;
    float green_min = 1.5f;
    float green_max = 2.8f;
    bool show_sync = true;
    bool show_reset = true;
};
