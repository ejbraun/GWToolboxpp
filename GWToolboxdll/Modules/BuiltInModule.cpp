#include <Modules/BuiltInModule.h>

#include <GWToolbox.h>
#include <Modules/Resources.h>
#include <Modules/SCTracker/SCTracker.h>
#include <Widgets/TacticalMinimap/TacticalMinimap.h>
#include <Windows/DhuumCalculator.h>
#include <Windows/PitsSoulsWindow.h>
#include <Windows/TrackerAdvanced/TrackerAdvancedPlugin.h>

#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/UIMgr.h>

namespace {
    template <typename T>
    std::unique_ptr<ToolboxPlugin> CreateFeature()
    {
        return std::make_unique<T>();
    }
}

std::span<BuiltInModule> BuiltInModule::All()
{
    static BuiltInModule modules[] = {
        {"SCTracker", "Log speedclear runs locally. A machine key enables sync and voting on gwsctracker.com.",
         CreateFeature<SCTracker>, nullptr, "Third Party Integrations"},
        {"Dhuum Calculator", "Track Dhuum's health and predict the encounter timeline.",
         CreateFeature<DhuumCalculator>, "DhuumCalculator"},
        {"Pits and Souls", "Track the souls in the Underworld's Bone Pits.",
         CreateFeature<PitsSoulsWindow>, "PitsSoulsWindow"},
        {"Tactical Minimap", "Show terrain, party markers and compass drawings.",
         CreateFeature<TacticalMinimap>, "TacticalMinimap"},
        {"Tracker Advanced", "Track objectives, actions and run history with custom profiles.",
         CreateFeature<TrackerAdvanced::TrackerAdvancedPlugin>, "TrackerAdvanced"}
    };
    return modules;
}

BuiltInModule::BuiltInModule(const char* label, const char* help, Factory create, const char* id, const char* group)
    : name(label), description(help), factory(create), legacy_id(id), section(group)
{
}

BuiltInModule::~BuiltInModule() = default;

const char* BuiltInModule::Icon() const
{
    return section ? ICON_FA_HEADSET : feature ? feature->Icon() : nullptr;
}

ToolboxPlugin* BuiltInModule::MenuFeature() const
{
    return !stopping && feature && feature->ShowInMainMenu() ? feature.get() : nullptr;
}

void BuiltInModule::Initialize()
{
    feature = factory();
    stopping = false;
    ToolboxModule::Initialize();
    ImGuiAllocFns allocators;
    ImGui::GetAllocatorFunctions(&allocators.alloc_func, &allocators.free_func, &allocators.user_data);
    feature->Initialize(ImGui::GetCurrentContext(), allocators, GWToolbox::GetDLLModule());
}

void BuiltInModule::LoadSettings(SettingsDoc&, ToolboxIni*)
{
    const auto folder = Resources::GetPath(L"plugins");
    feature->LoadSettings(folder.c_str());
}

void BuiltInModule::SaveSettings(SettingsDoc&)
{
    const auto folder = Resources::GetPath(L"plugins");
    feature->SaveSettings(folder.c_str());
}

void BuiltInModule::Update(const float delta)
{
    feature->Update(delta);
}

void BuiltInModule::Draw(IDirect3DDevice9* device)
{
    if (GW::UI::GetIsWorldMapShowing() && !feature->ShowOnWorldMap()) return;
    const auto visible = feature->GetVisiblePtr();
    if (!visible || *visible) feature->Draw(device);
}

bool BuiltInModule::WndProc(const UINT message, const WPARAM wparam, const LPARAM lparam)
{
    return feature->WndProc(message, wparam, lparam);
}

void BuiltInModule::DrawSettingsInternal()
{
    ImGui::PushID(name);
    if (section) ImGui::SeparatorText(name);
    if (const auto visible = feature->GetVisiblePtr()) ImGui::Checkbox("Visible", visible);
    feature->DrawSettings();
    ImGui::PopID();
}

void BuiltInModule::SignalTerminate()
{
    stopping = true;
    feature->SignalTerminate();
    // Let work queued before disable finish before destroying this feature's state.
    drained = false;
    GW::GameThread::Enqueue([this] { drained = true; });
}

bool BuiltInModule::CanTerminate()
{
    return drained && feature->CanTerminate();
}

void BuiltInModule::Terminate()
{
    feature->Terminate();
    feature.reset();
    ToolboxModule::Terminate();
}
