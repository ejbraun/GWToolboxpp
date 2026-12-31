#pragma once

#include <Modules/PluginSettingsModule.h>

#include <IconsFontAwesome5.h>

class AgentPopTimer : public PluginTimerWindow<AgentPopTimer> {
public:
    using Parent = PluginTimerWindow<AgentPopTimer>;
    static constexpr auto id = "AgentPopTimer";
    AgentPopTimer();
    ~AgentPopTimer() override = default;

    const char* Name() const override { return "AgentPopTimer"; }
    const char* Icon() const override { return ICON_FA_RING; }

    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;
    void DrawSettingsInternal() override;
    void Draw(IDirect3DDevice9* pDevice) override;

    void Initialize() override;
    void SignalTerminate() override;
    void Terminate() override;

private:
    void drawCircleSegment(float circlePortion, float thickness, IDirect3DTexture9* icon) const;

    float radius = 50.f;
    ImVec4 color = {0.247f, 0.282f, 0.8f, 1.f};
    ImVec2 offset = {0.f, 0.f};
    bool showIcon = true;
    bool showText = false;
    bool showCircle = true;
    bool showBackground = true;
    int fontSizeIndex = 1;
    int imageSizeIndex = 1;
};
