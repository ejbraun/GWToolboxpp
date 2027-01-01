#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <span>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <Utils/PluginSetting.h>

#define ICON_FA_STOPWATCH ""
#define ICON_FA_HEADSET "headset"
struct IDirect3DDevice9 {};
struct ImGuiAllocFns { void* alloc_func; void* free_func; void* user_data; };
namespace Resources {
    auto folder = std::filesystem::current_path() / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    auto GetPath(const wchar_t* dir) { return folder / dir; }
    void EnsureFolderExists(const std::filesystem::path& path) { std::filesystem::create_directories(path); }
}
namespace GW::GameThread {
    std::function<void()> queued;
    void Enqueue(std::function<void()> callback) { queued = std::move(callback); }
}
namespace PluginUtils {
    void StrCopy(char* out, const char* in, size_t size) { strcpy_s(out, size, in); }
    std::wstring StringToWString(const std::string& s) { return {s.begin(), s.end()}; }
}
namespace GWToolbox { HMODULE GetDLLModule() { return nullptr; } }
namespace Log { void Error(const char* message) { throw std::runtime_error(message); } }
namespace GW::UI { bool map = false; bool GetIsWorldMapShowing() { return map; } }
namespace AsyncStringDecoder { int pending = 0; int PendingCount() { return pending; } }
namespace RenderingUtils { void shutdown() {} }
namespace ImGui {
    std::vector<std::string> boxes, headers;
    std::string click;
    void Checkbox(const char* name, bool* enabled) {
        if (std::string_view(name) != "Visible") boxes.emplace_back(name);
        if (click == name) *enabled = !*enabled;
    }
    bool CollapsingHeader(const char* title) { headers.emplace_back(title); return true; }
    void PushID(const char*) {}
    void PopID() {}
    void Indent() {}
    void Unindent() {}
    void SeparatorText(const char*) {}
    void GetAllocatorFunctions(void**, void**, void**) {}
    void* GetCurrentContext() { return nullptr; }
}
struct ToolboxModule {
    virtual ~ToolboxModule() = default;
    virtual const char* Name() const = 0;
    virtual const char* Icon() const = 0;
    virtual const char* SettingsName() const { return Name(); }
    virtual const char* Description() const { return ""; }
    virtual void Initialize() {}
    virtual void SignalTerminate() {}
    virtual bool CanTerminate() { return true; }
    virtual void Terminate() {}
    virtual void LoadSettings(SettingsDoc&, ToolboxIni*) {}
    virtual void SaveSettings(SettingsDoc&) {}
    virtual void DrawSettingsInternal() {}
    virtual void Update(float) {}
    virtual void Draw(IDirect3DDevice9*) {}
    virtual bool WndProc(UINT, WPARAM, LPARAM) { return false; }
};
struct ToolboxWindow : ToolboxModule {};

struct ToolboxPlugin {
    static inline std::vector<ToolboxPlugin*> created;
    const char* name;
    bool running = false, drained = true, visible = true;
    int starts = 0, stops = 0, finishes = 0, draws = 0, updates = 0, panels = 0;
    SettingsDoc settings;
    ToolboxIni legacy_ini;
    explicit ToolboxPlugin(const char* label) : name(label) { created.push_back(this); }
    virtual ~ToolboxPlugin() = default;
    const char* Name() const { return name; }
    std::filesystem::path GetSettingFile(const wchar_t*) const;
    std::filesystem::path GetLegacySettingFile(const wchar_t*) const;
    virtual void LoadSettings(const wchar_t*);
    virtual void SaveSettings(const wchar_t*);
    template<typename T> void LoadSetting(const char* key, T& value) { ReadPluginSetting(settings, legacy_ini, Name(), key, value); }
    template<typename T> void SaveSetting(const char* key, const T& value) { settings.Set(Name(), key, value); }
    const char* Icon() const { return ""; }
    bool ShowOnWorldMap() const { return false; }
    void Initialize(void*, ImGuiAllocFns, HMODULE) { running = true; ++starts; }
    void SignalTerminate() { running = false; ++stops; }
    virtual bool CanTerminate() { return drained; }
    void Terminate() { ++finishes; }
    void DrawSettings() { ++panels; }
    bool* GetVisiblePtr() { return &visible; }
    bool ShowInMainMenu() const { return name == std::string_view("Armor Swap"); }
    void Draw(IDirect3DDevice9*) { ++draws; }
    virtual void Update(float) { ++updates; }
    bool WndProc(UINT, WPARAM, LPARAM) const { return running; }
};
namespace ArmorSwap { struct Plugin : ToolboxPlugin { Plugin() : ToolboxPlugin("Armor Swap") {} }; }
struct ProjectileIndicator : ToolboxPlugin { ProjectileIndicator() : ToolboxPlugin("ProjectileIndicator") {} };
struct Slowload : ToolboxPlugin { Slowload() : ToolboxPlugin("Slowload") {} };
struct ShadowstepPredictor : ToolboxPlugin { ShadowstepPredictor() : ToolboxPlugin("Shadowstep Predictor") {} };
struct SpeedrunScriptingTools : ToolboxPlugin { SpeedrunScriptingTools() : ToolboxPlugin("SpeedrunScriptingTools") {} };
struct TargetDetector : ToolboxPlugin { TargetDetector() : ToolboxPlugin("TargetDetector") {} };
struct PartyReorder : ToolboxPlugin { PartyReorder() : ToolboxPlugin("PartyReorder") {} };
struct SCTracker : ToolboxPlugin {
    struct Request {
        bool done = false;
        bool IsCompleted() const { return done; }
    };
    SCTracker() : ToolboxPlugin("SCTracker") {}
    void LoadSettings(const wchar_t*) override;
    void SaveSettings(const wchar_t*) override;
    bool CanTerminate() override;
    void Update(float) override;
    std::wstring settings_folder;
    std::string machine_key;
    char machine_key_buf[128]{};
    uint32_t last_persisted_utc_start = 0;
    bool can_report_failures = false, refresh_permissions = false, stopping = false;
    int latest_known_plugin_version = 0, permission_checks = 0;
    std::unique_ptr<Request> permission_request, version_check_request, publish_request, submit_request;
    void ResetVoteState() {}
    void RequestLatestPluginVersion() { version_check_request = std::make_unique<Request>(); }
    void RequestReportPermission() { ++permission_checks; permission_request = std::make_unique<Request>(); }
    void CaptureParty() { ++updates; }
    void FlushPendingRoleSkills() {}
    void ProcessDungeonRunLifecycle() {}
    void ProcessSync() {}
    void ProcessPermissionCheck() {}
    void ProcessVoteSubmit() {}
    void ProcessVersionCheck() {}
    void ProcessPendingOutdatedNotice() {}
};
struct DhuumCalculator : ToolboxPlugin { DhuumCalculator() : ToolboxPlugin("DhuumCalculator") {} };
struct PitsSoulsWindow : ToolboxPlugin { PitsSoulsWindow() : ToolboxPlugin("PitsSouls") {} };
struct TacticalMinimap : ToolboxPlugin { TacticalMinimap() : ToolboxPlugin("Tactical Minimap") {} };
namespace TrackerAdvanced {
    struct TrackerAdvancedPlugin : ToolboxPlugin { TrackerAdvancedPlugin() : ToolboxPlugin("Tracker Advanced") {} };
}
#include <Utils/ExtendedSettings.h>
#include "Module.inc"

void Check(bool pass, const char* why)
{
    if (!pass) throw std::runtime_error(why);
}

void TestBuiltIns(SettingsDoc& doc)
{
    const auto count = ToolboxPlugin::created.size();
    const auto modules = BuiltInModule::All();
    Check(modules.size() == 5 && ToolboxPlugin::created.size() == count, "optional features constructed before enable");
    auto& tracker = modules.front();
    Check(std::string_view(tracker.SettingsName()) == "Third Party Integrations" && !tracker.LegacyId(), "SCTracker opt-in group");
    tracker.Initialize();
    tracker.LoadSettings(doc, nullptr);
    auto& sc = *static_cast<SCTracker*>(ToolboxPlugin::created.back());
    Check(sc.machine_key == "fixture" && sc.last_persisted_utc_start == 33 && !sc.permission_request, "SCTracker migration");
    tracker.Update(0.f);
    Check(sc.version_check_request && sc.permission_checks == 1, "key activates sync checks");
    sc.last_persisted_utc_start = 45;
    sc.machine_key.clear();
    tracker.SaveSettings(doc);
    tracker.SignalTerminate();
    Check(!tracker.CanTerminate(), "pending game thread barrier");
    GW::GameThread::queued();
    Check(!tracker.CanTerminate(), "outstanding requests");
    sc.permission_request->done = true;
    Check(!tracker.CanTerminate(), "version request still pending");
    sc.version_check_request->done = true;
    Check(tracker.CanTerminate(), "pending requests drained");
    tracker.Terminate();
    tracker.Initialize();
    tracker.LoadSettings(doc, nullptr);
    tracker.Update(0.f);
    const auto& local = *static_cast<SCTracker*>(ToolboxPlugin::created.back());
    Check(local.machine_key.empty() && local.last_persisted_utc_start == 45, "saved SCTracker values replaced by legacy file");
    Check(!local.permission_request && !local.version_check_request, "blank key must keep requests off");
    tracker.SignalTerminate();
    GW::GameThread::queued();
    Check(tracker.CanTerminate(), "local logging shutdown");
    tracker.Terminate();
    for (auto& module : modules.subspan(1)) {
        Check(module.LegacyId() && !module.MenuFeature(), "optional DBBox feature");
        module.Initialize();
        module.LoadSettings(doc, nullptr);
        const auto child = ToolboxPlugin::created.back();
        module.Update(0.f);
        GW::UI::map = true;
        module.Draw(nullptr);
        GW::UI::map = false;
        module.Draw(nullptr);
        module.DrawSettingsInternal();
        Check(child->updates == 1 && child->draws == 1 && child->panels == 1 && module.WndProc(0, 0, 0), "built-in routing");
        module.SaveSettings(doc);
        module.SignalTerminate();
        Check(!module.CanTerminate(), "early destroy");
        GW::GameThread::queued();
        Check(module.CanTerminate(), "game thread drain");
        module.Terminate();
    }
}

int main()
{
    const auto folder = Resources::GetPath(L"plugins");
    Check(std::filesystem::create_directories(folder), "fixture must be fresh");
    std::ofstream(folder / "DBBox.json") << R"({"DBBox":{"enabled_features":["ArmorSwap","PartyReorder"]}})";
    std::ofstream(folder / "PartyReorder.json") << R"({"PartyReorder":{"action_delay":450,"visible":false}})";
    std::ofstream(folder / "Armor Swap.json") << R"({"Armor Swap":{"visible":false,"existing":123}})";
    std::ofstream(folder / "Shadowstep Predictor.ini") << "[Shadowstep Predictor]\nvisible=0\n";
    std::ofstream(folder / "SCTracker.json") << R"({"SCTracker":{"machine_key":"fixture","last_persisted_utc_start":33}})";
    SettingsDoc doc;
    doc.location_on_disk = folder.parent_path() / "configs/default/modules";
    Check(ExtendedSettings::LoadProfile(doc), "migrate plugin settings");
    std::ofstream(folder / "ProjectileIndicator.json") << "broken";
    SCTools module;
    module.Initialize();
    module.LoadSettings(doc, nullptr);
    auto& all = ToolboxPlugin::created;
    Check(all.size() == 7, "feature count");
    auto reorder = all.at(6);
    auto armor = all.at(0);
    auto predictor = all.at(3);
    int value = 0;
    Check(armor->settings.Get(armor->Name(), "existing", value) && value == 123, "legacy JSON path");
    Check(!predictor->legacy_ini.GetBoolValue(predictor->Name(), "visible", true), "legacy INI path");
    module.Update(.1f);
    Check(armor->running && reorder->running && std::ranges::count(all, true, &ToolboxPlugin::running) == 2, "DBBox first load");
    Check(reorder->settings.Get("PartyReorder", "action_delay", value) && value == 450, "legacy reorder import");
    reorder->settings.Set("PartyReorder", "action_delay", 550);
    module.SaveSettings(doc);
    Check(!std::filesystem::exists(folder / "Shadowstep Predictor.json"), "untouched legacy INI migrated prematurely");
    module.DrawSettingsInternal();
    Check(ImGui::boxes.size() == 7 && ImGui::headers.size() == 7 && ImGui::headers[0].contains("(Enabled)") &&
          ImGui::headers[3].contains("(Disabled)") && predictor->panels == 1, "all disabled settings must be accessible");
    predictor->settings.Set(predictor->Name(), "configured", true);
    std::vector<ToolboxPlugin*> menu;
    module.AppendMenuFeatures(menu);
    Check(menu.size() == 1 && menu.front() == armor, "missing Armor menu");
    module.Draw(nullptr);
    GW::UI::map = true;
    module.Draw(nullptr);
    Check(armor->draws == 1 && predictor->draws == 0 && module.WndProc(0, 0, 0), "draw and input gates");
    Check(reorder->draws == 1 && ImGui::headers[6].contains("(Enabled)"), "reorder routing");
    ImGui::click = "Party Reorder";
    module.DrawSettingsInternal();
    module.Update(.1f);
    Check(!reorder->running && reorder->stops == 1, "reorder disabled");
    ImGui::click = "ArmorSwap";
    module.DrawSettingsInternal();
    Check(!module.WndProc(0, 0, 0), "input after disable");
    armor->drained = false;
    module.Update(.1f);
    module.DrawSettingsInternal();
    module.Update(.1f);
    Check(armor->starts == 1 && armor->stops == 1 && armor->finishes == 0, "restart during pending stop");
    armor->drained = true;
    module.Update(.1f);
    Check(armor->starts == 2 && armor->finishes == 1, "restart after drain");
    module.DrawSettingsInternal();
    module.Update(.1f);
    module.SaveSettings(doc);
    module.LoadSettings(doc, nullptr);
    module.Update(.1f);
    Check(!reorder->running && reorder->finishes == 1 && reorder->settings.Get("PartyReorder", "action_delay", value) && value == 550, "reorder persistence");
    SettingsDoc original;
    Check(original.LoadFile(folder / "PartyReorder.json") && original.Get("PartyReorder", "action_delay", value) && value == 450, "legacy file modified");
    bool configured = false;
    Check(!armor->running && predictor->settings.Get(predictor->Name(), "configured", configured) && configured, "empty list or disabled edit lost");
    Check(std::filesystem::file_size(folder / "ProjectileIndicator.json") == 6, "malformed file overwritten");
    ImGui::click = "Shadowstep Predictor";
    module.DrawSettingsInternal();
    module.Update(.1f);
    Check(predictor->running, "enablement label mismatch");
    module.SignalTerminate();
    Check(!module.CanTerminate(), "premature shutdown");
    module.Update(.1f);
    module.Update(.1f);
    AsyncStringDecoder::pending = 1;
    Check(!module.CanTerminate(), "pending decode");
    AsyncStringDecoder::pending = 0;
    Check(module.CanTerminate() && predictor->finishes == 1, "shutdown did not drain");
    module.Terminate();
    TestBuiltIns(doc);
    std::cout << "PASS seven panels, legacy files, toggle persistence, routing, restart, and shutdown\n";
}
