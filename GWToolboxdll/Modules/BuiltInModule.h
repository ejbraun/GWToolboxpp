#pragma once

#include <ToolboxModule.h>
#include <atomic>
#include <memory>
#include <span>

class ToolboxPlugin;

class BuiltInModule final : public ToolboxModule {
public:
    static std::span<BuiltInModule> All();
    ~BuiltInModule() override;

    const char* Name() const override { return name; }
    const char* Description() const override { return description; }
    const char* SettingsName() const override { return section ? section : name; }
    const char* Icon() const override;
    const char* LegacyId() const { return legacy_id; }
    ToolboxPlugin* MenuFeature() const;

    void Initialize() override;
    void SignalTerminate() override;
    bool CanTerminate() override;
    void Terminate() override;
    void Update(float delta) override;
    void Draw(IDirect3DDevice9* device) override;
    bool WndProc(UINT message, WPARAM wparam, LPARAM lparam) override;
    void LoadSettings(SettingsDoc&, ToolboxIni*) override;
    void SaveSettings(SettingsDoc&) override;
    void DrawSettingsInternal() override;

private:
    using Factory = std::unique_ptr<ToolboxPlugin> (*)();
    BuiltInModule(const char* name, const char* description, Factory factory, const char* legacy_id, const char* section = nullptr);
    const char* name;
    const char* description;
    Factory factory;
    const char* legacy_id;
    const char* section;
    std::unique_ptr<ToolboxPlugin> feature;
    std::atomic_bool drained = true;
    bool stopping = false;
};
