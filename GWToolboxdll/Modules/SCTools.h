#pragma once

#include <Modules/PluginSettingsModule.h>

class ToolboxPlugin;

class SCTools final : public PluginSettingsModule<SCTools, ToolboxModule> {
public:
    using Parent = PluginSettingsModule<SCTools, ToolboxModule>;

    SCTools();
    ~SCTools() override;

    [[nodiscard]] const char* Name() const override { return "SCTools"; }
    [[nodiscard]] const char* Icon() const override { return ICON_FA_STOPWATCH; }

    void Initialize() override;
    void SignalTerminate() override;
    bool CanTerminate() override;
    void Terminate() override;
    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;
    void DrawSettingsInternal() override;
    void Update(float delta) override;
    void Draw(IDirect3DDevice9* device) override;
    bool WndProc(UINT message, WPARAM wparam, LPARAM lparam) override;
    void AppendMenuFeatures(std::vector<ToolboxPlugin*>& items) const;

private:
    struct Feature;
    std::vector<Feature> features;
    bool terminating = false;
};
