#pragma once

#include <ToolboxWindow.h>
#include <Modules/Resources.h>
#include <Utils/PluginSetting.h>
#include <Utils/ExtendedSettings.h>

bool WasEnabledInDBBox(const char* feature);

// Merged features are shared across profiles. Backups still use the legacy plugin directory.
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
        loaded = ExtendedSettings::Load(folder, this->Name(), plugin_doc, legacy_file);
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
    bool SavePluginSettings(ExtendedSettings::OnSaved on_saved = nullptr)
    {
        if (!loaded) return false;
        Base::SaveSettings(plugin_doc);
        if constexpr (std::is_base_of_v<ToolboxWindow, Base>) {
            SaveSetting("show_title", this->show_titlebar);
        }
        return ExtendedSettings::Save(this->Name(), plugin_doc, on_saved);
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
