#pragma once

#include <Modules/PluginSettingsModule.h>

#include <IconsFontAwesome5.h>

class DeathPenaltyTimer : public PluginTimerWindow<DeathPenaltyTimer> {
public:
    using Parent = PluginTimerWindow<DeathPenaltyTimer>;
    static constexpr auto id = "DeathPenaltyTimer";
    DeathPenaltyTimer();
    ~DeathPenaltyTimer() override = default;

    const char* Name() const override { return "DeathPenaltyTimer"; }
    const char* Icon() const override { return ICON_FA_CIRCLE; }

    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;
    void DrawSettingsInternal() override;
    void Draw(IDirect3DDevice9* pDevice) override;
    void Update(float) override;

    void Initialize() override;
    void SignalTerminate() override;
    void Terminate() override;

private:
    void drawCircleSegment(float circlePortion, float thickness) const;

    float radius = 50.f;
    ImVec4 color = {0.925f, 0.11f, 0.141f, 1.f};
    ImVec2 offset = {0.f, 0.f};
    bool showIcon = true;
    bool showText = false;
    bool showCircle = true;
    bool showBackground = true;
    int fontSizeIndex = 1;
    int imageSizeIndex = 1;
};
