#pragma once

#include <ToolboxWindow.h>
#include <Modules/Resources.h>
#include <Utils/PluginSetting.h>

bool WasEnabledInDBBox(const char* feature);

// Keep the per-feature files shared across profiles until the plugin settings migration.
template <typename Feature, typename Base = ToolboxWindow>
class PluginSettingsModule : public Base {
public:
    static Feature& Instance()
    {
        static Feature instance;
        return instance;
    }

    void LoadSettings(SettingsDoc&, ToolboxIni*) override
    {
        const auto folder = Resources::GetPath(L"plugins");
        Resources::EnsureFolderExists(folder);
        file = folder / (std::string(this->Name()) + ".json");
        loaded = plugin_doc.LoadFile(file);
        legacy_file.Reset();
        legacy_file.LoadIfExists(folder / (std::string(this->Name()) + ".ini"));
        Base::LoadSettings(plugin_doc, &legacy_file);
        if constexpr (std::is_base_of_v<ToolboxWindow, Base>) {
            LoadSetting("show_title", this->show_titlebar);
        }
    }

    void SaveSettings(SettingsDoc&) override
    {
        SavePluginSettings();
    }

protected:
    bool SavePluginSettings()
    {
        if (!loaded) return false;
        Base::SaveSettings(plugin_doc);
        if constexpr (std::is_base_of_v<ToolboxWindow, Base>) {
            SaveSetting("show_title", this->show_titlebar);
        }
        return plugin_doc.SaveFile(file);
    }

    template <typename T>
    void LoadSetting(const char* key, T& value) const
    {
        ReadPluginSetting(plugin_doc, legacy_file, this->Name(), key, value);
    }

    template <typename T>
    void SaveSetting(const char* key, const T& value)
    {
        plugin_doc.Set(this->Name(), key, value);
    }

    SettingsDoc plugin_doc;
    std::filesystem::path file;

private:
    ToolboxIni legacy_file;
    bool loaded = false;
};

template <typename Feature>
class PluginTimerWindow : public PluginSettingsModule<Feature> {
public:
    bool HasSettings() override { return false; }
    void RegisterSettingsContent() override {}

    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override
    {
        PluginSettingsModule<Feature>::LoadSettings(doc, legacy);
        if (!this->plugin_doc.Has(this->Name(), "native_timer") && !WasEnabledInDBBox(Feature::id)) this->visible = false;
    }

    void SaveSettings(SettingsDoc& doc) override
    {
        this->SaveSetting("native_timer", true);
        PluginSettingsModule<Feature>::SaveSettings(doc);
    }

    void DrawTimerSettings(const char* title)
    {
        ImGui::PushID(this->Name());
        if (ImGui::CollapsingHeader(title)) {
            ImGui::Indent();
            ImGui::Checkbox("Enable", &this->visible);
            this->DrawSettingsInternal();
            if (ImGui::TreeNode("Window settings")) {
                this->DrawSizeAndPositionSettings();
                ImGui::TreePop();
            }
            ImGui::Unindent();
        }
        ImGui::PopID();
    }
};
