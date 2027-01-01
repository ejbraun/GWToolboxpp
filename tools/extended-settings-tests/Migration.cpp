#include <Utils/ExtendedSettings.h>
#include <Utils/SettingsDoc.h>
#include <Utils/PluginSetting.h>
#include <ToolboxIni.h>
#include <Utils/BackupManager.h>

#include <Windows.h>
#include <cassert>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
void TestBatches(const fs::path& root);

void TestDeferredSettings(const fs::path& root)
{
    const auto plugins = root / "plugins";
    const auto modules = root / "configs/default/modules";
    fs::create_directories(plugins);
    fs::create_directories(modules);
    const char* names[] = {
        "Armor Swap", "ProjectileIndicator", "Slowload", "Shadowstep Predictor", "SpeedrunScriptingTools",
        "TargetDetector", "PartyReorder", "SkinChanger", "Dialogs", "LootNotifier", "AgentPopTimer",
        "DeathPenaltyTimer", "Heartbeat Timer", "DhuumCalculator", "PitsSouls", "Tactical Minimap",
        "Tracker Advanced", "SCTracker"
    };
    for (const auto* name : names) {
        SettingsDoc legacy;
        legacy.Set(name, "saved_by", std::string(name));
        legacy.Set(name, "priority", 42);
        assert(legacy.SaveFile(plugins / (std::string(name) + ".json")));
        std::ofstream(plugins / (std::string(name) + ".ini")) << "[" << name << "]\npriority=7\nvisible=1\n";
    }
    std::ofstream(plugins / "DBBox.json") << R"({"DBBox":{"enabled_features":[]}})";
    std::ofstream(plugins / "Custom.json") << "third party format";
    SettingsDoc profile;
    assert(profile.LoadFolder(modules) && ExtendedSettings::LoadProfile(profile));
    fs::rename(plugins, root / "rollback");
    fs::create_directories(plugins);
    assert(ExtendedSettings::LoadProfile(profile));
    for (const auto* name : names) {
        SettingsDoc migrated;
        ToolboxIni ini;
        assert(ExtendedSettings::Load(plugins, name, migrated, ini));
        std::string saved_by;
        bool visible = false;
        int priority = 0;
        ReadPluginSetting(migrated, ini, name, "saved_by", saved_by);
        ReadPluginSetting(migrated, ini, name, "visible", visible);
        ReadPluginSetting(migrated, ini, name, "priority", priority);
        assert(saved_by == name && visible && priority == 42);
        migrated.Set(name, "visible", false);
        assert(ExtendedSettings::Save(name, migrated));
    }
    assert(ExtendedSettings::LoadProfile(profile));
    for (const auto* name : names) {
        SettingsDoc migrated;
        ToolboxIni ini;
        bool visible = true;
        assert(ExtendedSettings::Load(plugins, name, migrated, ini));
        assert(migrated.Get(name, "visible", visible) && !visible && !ini.GetSection(name));
    }
}

void TestMixedFormats(const fs::path& root)
{
    const auto plugins = root / "plugins";
    const auto modules = root / "configs/default/modules";
    const auto file = root / "GWTBExtended.json";
    fs::create_directories(plugins);
    fs::create_directories(modules);
    const std::string original = "\xef\xbb\xbf \r\n ; old plugin\r\n# user\r\n [Armor Swap]\r\npriority=9\r\nvisible=1";
    std::ofstream(plugins / "Armor Swap.json", std::ios::binary) << original;
    std::ofstream(plugins / "Armor Swap.ini") << "[Armor Swap]\npriority=4\nfallback=12";
    std::ofstream(plugins / "SCTools.json") << "[SCTools]\nenabled_features=[\"ArmorSwap\"]\n";
    std::ofstream(plugins / "DBBox.json") << "[DBBox]\nenabled_features=[\"PartyReorder\",\"PitsSoulsWindow\"]\n";
    std::ofstream(plugins / "SpeedrunScriptingTools.json") << "[SpeedrunScriptingTools]\nversion=11\nscripts=a#b_123\n";
    std::ofstream(plugins / "Slowload.ini") << "\xef\xbb\xbf  {\"Slowload\":{\"priority\":42,\"data\":[4,7]}}";
    std::ofstream(plugins / "Slowload.json") << "[Slowload]\npriority=7\nvisible=1";
    std::ofstream(plugins / "SCTracker.json") << "[Other]\nprivate_test_value=1";
    SettingsDoc profile, settings, disk;
    ToolboxIni ini;
    assert(profile.LoadFolder(modules));
    assert(!ExtendedSettings::LoadProfile(profile) && !fs::exists(file));
    std::ofstream(plugins / "SCTracker.json") << "{bad\n[SCTracker]\nprivate_test_value=1";
    assert(!ExtendedSettings::LoadProfile(profile) && !fs::exists(file));
    std::ofstream(plugins / "SCTracker.json") << "  [SCTracker]\nlast_persisted_utc_start=4321";
    assert(ExtendedSettings::LoadProfile(profile));
    assert(disk.LoadFile(file));
    std::vector<std::string> enabled;
    assert(disk.Get("SCTools", "enabled_features", enabled));
    assert((enabled == std::vector<std::string>{"ArmorSwap", "PartyReorder"}));
    assert(ExtendedSettings::InitiallyEnabled(plugins, "PitsSoulsWindow"));
    assert(ExtendedSettings::Load(plugins, "Armor Swap", settings, ini));
    int priority = 0;
    bool visible = false;
    ReadPluginSetting(settings, ini, "Armor Swap", "priority", priority);
    ReadPluginSetting(settings, ini, "Armor Swap", "visible", visible);
    assert(priority == 9 && visible && ini.GetLongValue("Armor Swap", "fallback") == 12);
    settings.Set("Armor Swap", "priority", 18);
    assert(ExtendedSettings::Save("Armor Swap", settings) && ExtendedSettings::SaveProfile(profile));
    std::ifstream source(plugins / "Armor Swap.json", std::ios::binary);
    assert(std::string(std::istreambuf_iterator<char>(source), {}) == original);
    assert(ExtendedSettings::LoadProfile(profile));
    assert(ExtendedSettings::Load(plugins, "Armor Swap", settings, ini));
    assert(settings.Get("Armor Swap", "priority", priority) && priority == 18 && ini.IsEmpty());
    assert(ExtendedSettings::Load(plugins, "Slowload", settings, ini));
    ReadPluginSetting(settings, ini, "Slowload", "priority", priority);
    assert(priority == 42 && settings.Has("Slowload", "data") && ini.GetBoolValue("Slowload", "visible"));
    assert(ExtendedSettings::Load(plugins, "SpeedrunScriptingTools", settings, ini));
    assert(ini.GetLongValue("SpeedrunScriptingTools", "version") == 11);
    assert(std::string_view(ini.GetValue("SpeedrunScriptingTools", "scripts")) == "a#b_123");
    assert(ExtendedSettings::Load(plugins, "SCTracker", settings, ini));
    assert(ini.GetLongValue("SCTracker", "last_persisted_utc_start") == 4321);
    assert(disk.LoadFile(file));
    disk.EraseSection("Slowload");
    assert(disk.SaveFile(file));
    assert(ExtendedSettings::LoadProfile(profile));
    assert(disk.LoadFile(file) && disk.Get("Slowload", "priority", priority) && priority == 42);
    assert(disk.Get("ArmorSwap", "priority", priority) && priority == 18);
    std::ofstream(file) << "[SST]\nversion=11";
    assert(!ExtendedSettings::LoadProfile(profile) && !ExtendedSettings::SaveProfile(profile));
}

int main()
{
    const auto root = fs::current_path() / std::to_wstring(GetTickCount64());
    const auto plugins = root / "plugins";
    const auto base = root / "configs/default";
    const auto alt = root / "configs/alt";
    const auto path = root / "GWTBExtended.json";
    fs::create_directories(plugins);
    fs::create_directories(root / "global");
    std::ofstream(root / "global/plugins.json") << R"({"Plugins":{"enabled_plugins":["DBBox.dll","SCTracker.dll","Example.dll"]}})";
    std::ofstream(plugins / "SCTracker.json") << R"({"SCTracker":{"machine_key":"local-test-key","last_persisted_utc_start":876}})";
    std::ofstream(plugins / "DhuumCalculator.json") << R"({"DhuumCalculator":{"visible":true}})";
    std::ofstream(plugins / "Tracker Advanced.json") << R"({"Tracker Advanced":{"selected_profile_file":"custom.json","hotkeys":[]}})";
    std::ofstream(plugins / "Tactical Minimap.ini") << "[Tactical Minimap]\nvisible=1\n";
    std::ofstream(plugins / "PitsSouls.json") << R"({"PitsSouls":{"show_title":true}})";
    fs::create_directories(base / "modules");
    fs::create_directories(alt / "modules");
    std::ofstream(plugins / "DBBox.json") << R"({"DBBox":{"enabled_features":["ArmorSwap","HeartbeatPlugin","LootNotifier","PitsSoulsWindow","TrackerAdvanced","Unrelated"]}})";
    std::ofstream(plugins / "Armor Swap.json") << R"({"Armor Swap":{"retry_interval_ms":103,"nested":[1,2]}})";
    std::ofstream(plugins / "Armor Swap.ini") << "[Armor Swap]\nretry_interval_ms=5\n";
    std::ofstream(plugins / "Shadowstep Predictor.ini") << "\xef\xbb\xbf[Shadowstep Predictor]\nvisible=1\n";
    std::ofstream(plugins / "SpeedrunScriptingTools.json") << R"({"SpeedrunScriptingTools":{"version":"v1","scripts":"example"}})";
    std::ofstream(plugins / "TargetDetector.json") << "{bad";
    std::ofstream(base / "modules/ToS.json") << R"({"enable_tas_functionality":true})";
    std::ofstream(base / "modules/Game Settings.json") << R"({"recolor_name_tags":true,"ordinary":8})";
    std::ofstream(alt / "modules/ToS.json") << R"({"enable_tas_functionality":false})";
    SettingsDoc profile, other, readback, armor, predictor, sst;
    ToolboxIni legacy;
    assert(profile.LoadFolder(base / "modules"));
    assert(!ExtendedSettings::LoadProfile(profile));
    assert(!fs::exists(path));
    std::ofstream(plugins / "TargetDetector.json") << R"({"TargetDetector":{"mode":3}})";
    assert(ExtendedSettings::LoadProfile(profile));
    assert(ExtendedSettings::InitiallyEnabled(plugins, "HeartbeatPlugin"));
    assert(ExtendedSettings::InitiallyEnabled(plugins, "LootNotifier"));
    assert(readback.LoadFile(path));
    for (const auto* key : {"ArmorSwap", "ShadowstepPredictor", "TargetDetector", "SST", "SkinChanger", "Dialogs", "LootNotifier", "SCTools", "PartyReorder"}) {
        assert(readback.HasSection(key));
    }
    std::vector<std::string> enabled;
    assert(readback.Get("SCTools", "enabled_features", enabled) && enabled == std::vector<std::string>{"ArmorSwap"});
    assert(readback.Get("Plugins", "enabled_plugins", enabled) && enabled.empty());
    assert(ExtendedSettings::InitiallyEnabled(plugins, "PitsSoulsWindow"));
    assert(ExtendedSettings::InitiallyEnabled(plugins, "TrackerAdvanced"));
    assert(!ExtendedSettings::InitiallyEnabled(plugins, "DhuumCalculator"));
    assert(!ExtendedSettings::InitiallyEnabled(plugins, "TacticalMinimap"));
    assert(!ExtendedSettings::InitiallyEnabled(plugins, "SCTracker"));
    SettingsDoc tracker, external, old_plugins;
    std::string token;
    int watermark = 0;
    assert(ExtendedSettings::Load(plugins, "SCTracker", tracker, legacy));
    assert(tracker.Get("SCTracker", "machine_key", token) && token == "local-test-key");
    assert(tracker.Get("SCTracker", "last_persisted_utc_start", watermark) && watermark == 876);
    assert(ExtendedSettings::Load(plugins, "Tracker Advanced", tracker, legacy));
    assert(tracker.Get("Tracker Advanced", "selected_profile_file", token) && token == "custom.json");
    assert(ExtendedSettings::Load(plugins, "Tactical Minimap", tracker, legacy));
    assert(legacy.GetBoolValue("Tactical Minimap", "visible", false));
    assert(ExtendedSettings::Load(plugins, "PitsSouls", tracker, legacy) && tracker.Has("PitsSouls", "show_title"));
    assert(ExtendedSettings::Load(plugins, "DhuumCalculator", tracker, legacy) && tracker.Has("DhuumCalculator", "visible"));
    assert(ExtendedSettings::Load(plugins, "Plugins", external, legacy));
    external.Set("Plugins", "enabled_plugins", std::vector<std::string>{"Custom.dll"});
    assert(ExtendedSettings::Save("Plugins", external));
    assert(ExtendedSettings::LoadProfile(profile) && ExtendedSettings::Load(plugins, "Plugins", external, legacy));
    assert(external.Get("Plugins", "enabled_plugins", enabled) && enabled == std::vector<std::string>{"Custom.dll"});
    assert(old_plugins.LoadFile(root / "global/plugins.json") && old_plugins.Get("Plugins", "enabled_plugins", enabled));
    assert((enabled == std::vector<std::string>{"DBBox.dll", "SCTracker.dll", "Example.dll"}));
    assert(ExtendedSettings::Load(plugins, "Armor Swap", armor, legacy));
    int value = 0;
    assert(armor.Get("Armor Swap", "retry_interval_ms", value) && value == 103);
    assert(ExtendedSettings::Load(plugins, "SpeedrunScriptingTools", sst, legacy));
    std::ofstream(plugins / "Shadowstep Predictor.ini") << "[Shadowstep Predictor]\nvisible=0\n";
    std::ofstream(plugins / "TargetDetector.json") << "{bad";
    assert(other.LoadFolder(alt / "modules") && ExtendedSettings::LoadProfile(other));
    bool flag = false;
    assert(profile.Get("ToS", "enable_tas_functionality", flag) && flag);
    assert(other.Get("ToS", "enable_tas_functionality", flag) && !flag);
    assert(profile.Get("Game Settings", "recolor_name_tags", flag) && flag);
    assert(ExtendedSettings::Load(plugins, "Shadowstep Predictor", predictor, legacy));
    assert(legacy.GetBoolValue("Shadowstep Predictor", "visible", false));
    armor.Set("Armor Swap", "retry_interval_ms", 200);
    assert(ExtendedSettings::Save("Armor Swap", armor));
    sst.Set("SpeedrunScriptingTools", "scripts", std::string("new"));
    assert(ExtendedSettings::Save("SpeedrunScriptingTools", sst));
    profile.Set("Game Settings", "recolor_name_tags", false);
    profile.Set("Agent Appearance", "rules", std::vector<int>{1, 2});
    profile.Set("Minimap", "spirit_extended_range_migrated", true);
    profile.Set("Environment and Lighting", "high_resolution_shadows", false);
    profile.Set("Environment and Lighting", "low_resolution_shadows", true);
    assert(ExtendedSettings::SaveProfile(profile));
    ExtendedSettings::StripProfile(profile);
    assert(!profile.HasSection("ToS") && !profile.Has("Game Settings", "recolor_name_tags"));
    assert(!profile.HasSection("Agent Appearance") && !profile.Has("Minimap", "spirit_extended_range_migrated"));
    assert(!profile.Has("Environment and Lighting", "low_resolution_shadows"));
    assert(profile.Get("Environment and Lighting", "high_resolution_shadows", flag) && !flag);
    assert(profile.Get("Game Settings", "ordinary", value) && value == 8);
    assert(ExtendedSettings::CopyProfile(base, alt));
    assert(ExtendedSettings::LoadProfile(other));
    assert(other.Get("ToS", "enable_tas_functionality", flag) && flag);
    assert(other.Get("Game Settings", "recolor_name_tags", flag) && !flag);
    std::vector<int> rules;
    assert(other.Get("Agent Appearance", "rules", rules) && (rules == std::vector<int>{1, 2}));
    assert(other.Get("Minimap", "spirit_extended_range_migrated", flag) && flag);
    assert(other.Get("Environment and Lighting", "low_resolution_shadows", flag) && flag);
    assert(readback.LoadFile(path));
    assert(readback.Get("ArmorSwap", "retry_interval_ms", value) && value == 200);
    assert(readback.Get("TargetDetector", "mode", value) && value == 3);
    assert(readback.Has("ArmorSwap", "nested"));
    std::string scripts;
    assert(readback.Get("SST", "scripts", scripts) && scripts == "new");
    assert(readback.LoadFile(plugins / "Armor Swap.json"));
    assert(readback.Get("Armor Swap", "retry_interval_ms", value) && value == 103);
    auto& backups = BackupManager::getInstance();
    backups.initialize(plugins.wstring());
    backups.save(L"SpeedrunScriptingTools", sst);
    const auto saved = backups.list(L"SpeedrunScriptingTools");
    assert(saved.size() == 1 && readback.LoadFile(saved.front()));
    assert(!readback.HasSection("ArmorSwap") && readback.Get("SpeedrunScriptingTools", "scripts", scripts) && scripts == "new");
    SettingsDoc upgraded, reorder;
    assert(upgraded.LoadFile(path));
    upgraded.EraseSection("PartyReorder");
    for (const auto* key : {"SCTracker", "TrackerAdvanced", "Plugins", "DhuumCalculator", "PitsSoulsWindow", "TacticalMinimap"}) {
        upgraded.EraseSection(key);
    }
    upgraded.Set("SCTools", "enabled_features", std::vector<std::string>{"ArmorSwap", "TargetDetector"});
    assert(upgraded.SaveFile(path));
    std::ofstream(plugins / "DBBox.json") << R"({"DBBox":{"enabled_features":["PartyReorder","Slowload"]}})";
    std::ofstream(plugins / "PartyReorder.json") << "{bad";
    assert(!ExtendedSettings::LoadProfile(profile));
    assert(upgraded.LoadFile(path) && !upgraded.HasSection("PartyReorder"));
    std::ofstream(plugins / "PartyReorder.json") << R"({"PartyReorder":{"action_delay":425}})";
    std::ofstream(plugins / "PartyReorder.ini") << "[PartyReorder]\nvisible=1\n";
    assert(ExtendedSettings::LoadProfile(profile));
    assert(upgraded.LoadFile(path) && upgraded.Get("SCTools", "enabled_features", enabled));
    assert((enabled == std::vector<std::string>{"ArmorSwap", "TargetDetector", "PartyReorder"}));
    assert(upgraded.Get("Plugins", "enabled_plugins", enabled) && enabled.empty());
    assert(upgraded.Get("SCTracker", "last_persisted_utc_start", watermark) && watermark == 876);
    assert(upgraded.Get("SCTracker", "machine_key", token) && token == "local-test-key");
    assert(upgraded.Get("TrackerAdvanced", "selected_profile_file", token) && token == "custom.json");
    assert(!ExtendedSettings::InitiallyEnabled(plugins, "TrackerAdvanced"));
    assert(upgraded.Get("ArmorSwap", "retry_interval_ms", value) && value == 200);
    assert(upgraded.Get("SST", "scripts", scripts) && scripts == "new");
    assert(ExtendedSettings::Load(plugins, "PartyReorder", reorder, legacy));
    assert(reorder.Get("PartyReorder", "action_delay", value) && value == 425);
    assert(legacy.GetBoolValue("PartyReorder", "visible", false));
    upgraded.Set("SCTools", "enabled_features", std::vector<std::string>{"ArmorSwap"});
    upgraded.Set("Plugins", "enabled_plugins", std::vector<std::string>{"MySCTracker.dll"});
    upgraded.Set("SCTracker", "last_persisted_utc_start", 950);
    assert(upgraded.SaveFile(path));
    std::ofstream(plugins / "PartyReorder.json") << "{bad";
    assert(ExtendedSettings::LoadProfile(profile));
    assert(upgraded.LoadFile(path) && upgraded.Get("SCTools", "enabled_features", enabled));
    assert(enabled == std::vector<std::string>{"ArmorSwap"});
    assert(upgraded.Get("PartyReorder", "action_delay", value) && value == 425);
    assert(upgraded.Get("Plugins", "enabled_plugins", enabled) && enabled == std::vector<std::string>{"MySCTracker.dll"});
    assert(upgraded.Get("SCTracker", "last_persisted_utc_start", watermark) && watermark == 950);
    assert(old_plugins.LoadFile(plugins / "SCTracker.json"));
    assert(old_plugins.Get("SCTracker", "last_persisted_utc_start", watermark) && watermark == 876);
    std::ofstream(path) << "{broken";
    assert(!ExtendedSettings::LoadProfile(profile));
    assert(!ExtendedSettings::Save("Armor Swap", armor) && fs::file_size(path) == 7);
    std::ofstream(path).close();
    assert(!ExtendedSettings::LoadProfile(profile) && !ExtendedSettings::SaveProfile(profile) && !fs::file_size(path));
    TestDeferredSettings(root / "disabled");
    TestMixedFormats(root / "mixed");
    TestBatches(root / "batches");
    std::cout << "Extended migration, profile isolation, backups, and read failure checks passed\n";
}
