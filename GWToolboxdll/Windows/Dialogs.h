#pragma once

#include <Modules/PluginSettingsModule.h>

#include <IconsFontAwesome5.h>

class DialogsWindow final : public PluginSettingsModule<DialogsWindow> {
public:
    using Parent = PluginSettingsModule<DialogsWindow>;

    [[nodiscard]] const char* Name() const override { return "Dialogs"; }
    [[nodiscard]] const char* Icon() const override { return ICON_FA_COMMENT_DOTS; }

    void Draw(IDirect3DDevice9* device) override;
    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;
    void DrawSettingsInternal() override;

private:
    int fav_count = 0;
    std::vector<int> fav_index;

    bool show_foundry_reward = true;
    bool show_tower_of_strength = true;
    bool show_demon_assassin = true;
    bool show_four_horsemen = true;
    bool show_dhuum = true;
    bool show_uwteles = true;
    bool show_favorites = true;
    bool show_custom = true;

    int custom_dialog_index = 0;
    std::array<char, 64> custom_dialog_buffer{};
};
