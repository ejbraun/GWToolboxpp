#include <Modules/SCTools.h>

#include <GWToolbox.h>
#include <Modules/SCTools/ArmorSwap.h>
#include <Modules/SCTools/PartyReorder.h>
#include <Modules/SCTools/ProjectileIndicator.h>
#include <Modules/SCTools/Slowload.h>
#include <Modules/SCTools/ShadowstepPredictor.h>
#include <Modules/SCTools/SpeedrunScriptingTools.h>
#include <Modules/SCTools/TargetDetector.h>
#include <Utils/AsyncStringDecoder.h>
#include <Utils/Rendering.h>

struct SCTools::Feature {
    enum class State { Stopped, Running, Stopping };

    const char* id;
    const char* label;
    std::unique_ptr<ToolboxPlugin> instance;
    bool enabled = false;
    bool settings_in_use = false;
    State state = State::Stopped;

    bool Active() const { return enabled && state == State::Running; }
};

SCTools::SCTools() = default;
SCTools::~SCTools() = default;

void SCTools::Initialize()
{
    Parent::Initialize();
    terminating = false;
    features.reserve(7);
    features.push_back({"ArmorSwap", "ArmorSwap", std::make_unique<ArmorSwap::Plugin>()});
    features.push_back({"ProjectileIndicator", "ProjectileIndicator", std::make_unique<ProjectileIndicator>()});
    features.push_back({"Slowload", "Slowload", std::make_unique<Slowload>()});
    features.push_back({"ShadowstepPredictor", "Shadowstep Predictor", std::make_unique<ShadowstepPredictor>()});
    features.push_back({"SpeedrunScriptingTools", "SpeedrunScriptingTools", std::make_unique<SpeedrunScriptingTools>()});
    features.push_back({"TargetDetector", "TargetDetector", std::make_unique<TargetDetector>()});
    features.push_back({"PartyReorder", "Party Reorder", std::make_unique<PartyReorder>()});
}

void SCTools::LoadSettings(SettingsDoc& doc, ToolboxIni* legacy)
{
    const ExtendedSettings::Batch batch(ExtendedSettings::Batch::Mode::Load);
    Parent::LoadSettings(doc, legacy);
    const auto folder = file.parent_path();
    std::vector<std::string> enabled;
    plugin_doc.Get(Name(), "enabled_features", enabled);
    for (auto& feature : features) {
        feature.enabled = std::ranges::contains(enabled, feature.id);
        feature.settings_in_use = feature.enabled;
        feature.instance->LoadSettings(folder.c_str());
    }
}

void SCTools::SaveSettings(SettingsDoc& doc)
{
    ExtendedSettings::Batch batch(ExtendedSettings::Batch::Mode::Save);
    const auto folder = file.parent_path();
    std::vector<std::string> enabled;
    for (const auto& feature : features) {
        if (feature.enabled) enabled.emplace_back(feature.id);
        // Leave unopened, disabled features' migrated settings and backups untouched.
        if (feature.settings_in_use) feature.instance->SaveSettings(folder.c_str());
    }
    SaveSetting("enabled_features", enabled);
    Parent::SaveSettings(doc);
    if (!batch.Commit()) Log::Error("Could not save SCTools settings to GWTBExtended.json");
}

void SCTools::DrawSettingsInternal()
{
    ImGui::SeparatorText("Features");
    for (auto& feature : features) {
        ImGui::Checkbox(feature.label, &feature.enabled);
    }

    ImGui::SeparatorText("Feature settings");
    for (auto& feature : features) {
        ImGui::PushID(feature.id);
        const auto title = std::format("{} ({})###settings", feature.label, feature.enabled ? "Enabled" : "Disabled");
        if (ImGui::CollapsingHeader(title.c_str())) {
            feature.settings_in_use = true;
            ImGui::Indent();
            if (const auto visible = feature.instance->GetVisiblePtr()) ImGui::Checkbox("Visible", visible);
            feature.instance->DrawSettings();
            ImGui::Unindent();
        }
        ImGui::PopID();
    }
}

void SCTools::Update(const float delta)
{
    for (auto& feature : features) {
        auto& instance = *feature.instance;
        if (feature.state == Feature::State::Stopping) {
            if (!instance.CanTerminate()) continue;
            instance.Terminate();
            feature.state = Feature::State::Stopped;
        }
        if (terminating || !feature.enabled) {
            if (feature.state == Feature::State::Running) {
                instance.SignalTerminate();
                // Let queued game-thread work finish before the next update can restart this feature.
                feature.state = Feature::State::Stopping;
            }
            continue;
        }
        if (feature.state == Feature::State::Stopped) {
            feature.settings_in_use = true;
            ImGuiAllocFns allocators;
            ImGui::GetAllocatorFunctions(&allocators.alloc_func, &allocators.free_func, &allocators.user_data);
            instance.Initialize(ImGui::GetCurrentContext(), allocators, GWToolbox::GetDLLModule());
            feature.state = Feature::State::Running;
        }
        instance.Update(delta);
    }
}

void SCTools::Draw(IDirect3DDevice9* device)
{
    if (terminating || GW::UI::GetIsWorldMapShowing()) return;
    for (const auto& feature : features) {
        if (!feature.Active()) continue;
        const auto visible = feature.instance->GetVisiblePtr();
        if (!visible || *visible) feature.instance->Draw(device);
    }
}

bool SCTools::WndProc(const UINT message, const WPARAM wparam, const LPARAM lparam)
{
    if (terminating) return false;
    auto captured = false;
    for (const auto& feature : features) {
        if (feature.Active()) captured |= feature.instance->WndProc(message, wparam, lparam);
    }
    return captured;
}

void SCTools::AppendMenuFeatures(std::vector<ToolboxPlugin*>& items) const
{
    if (terminating) return;
    for (const auto& feature : features) {
        if (feature.Active() && feature.instance->ShowInMainMenu()) items.push_back(feature.instance.get());
    }
}

void SCTools::SignalTerminate()
{
    terminating = true;
}

bool SCTools::CanTerminate()
{
    return std::ranges::all_of(features, [](const auto& feature) {
        return feature.state == Feature::State::Stopped;
    }) && AsyncStringDecoder::PendingCount() == 0;
}

void SCTools::Terminate()
{
    features.clear();
    RenderingUtils::shutdown();
    Parent::Terminate();
}
