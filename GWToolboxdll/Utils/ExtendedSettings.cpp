#include <Utils/ExtendedSettings.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include <Defines.h>
#include <ToolboxIni.h>
#include <Utils/FilePersistence.h>
#include <Utils/SettingsDoc.h>

namespace {
    namespace fs = std::filesystem;

    struct Feature {
        const char* name;
        const char* category;
    };

    constexpr Feature features[] = {
        {"SCTools", "SCTools"}, {"Armor Swap", "ArmorSwap"}, {"ProjectileIndicator", "ProjectileIndicator"},
        {"Slowload", "Slowload"}, {"Shadowstep Predictor", "ShadowstepPredictor"}, {"SpeedrunScriptingTools", "SST"},
        {"TargetDetector", "TargetDetector"}, {"SkinChanger", "SkinChanger"}, {"Dialogs", "Dialogs"},
        {"LootNotifier", "LootNotifier"}, {"AgentPopTimer", "AgentPopTimer"}, {"DeathPenaltyTimer", "DeathPenaltyTimer"},
        {"Heartbeat Timer", "HeartbeatPlugin"}
    };

    constexpr std::string_view private_sections[] = {"ToS", "Agent Appearance"};
    constexpr Feature profile_keys[] = {
        {"Game Settings", "recolor_name_tags"}, {"Minimap", "spirit_extended_range_migrated"}
    };

    constexpr auto filename = L"GWTBExtended.json";
    constexpr auto ini_key = "_legacy_ini";

    std::string ProfileKey(const fs::path& folder)
    {
        const auto name = folder.filename().u8string();
        return {name.begin(), name.end()};
    }

    bool ImportFeature(const fs::path& plugins, const Feature& feature, SettingsDoc& extended)
    {
        const auto stem = plugins / feature.name;
        const auto json = fs::path(stem).concat(L".json");
        const auto ini = fs::path(stem).concat(L".ini");
        std::error_code ec;
        SettingsDoc old;
        if (fs::exists(json, ec)) {
            if (fs::file_size(json, ec) == 0 || ec || !old.LoadFile(json)) return false;
            if (!old.Empty() && !old.HasSection(feature.name)) return false;
        }
        if (ec) return false;
        SettingsDoc::Section values;
        if (old.HasSection(feature.name) && !old.GetStruct(feature.name, values)) return false;
        extended.SetStruct(feature.category, values);

        // Disabled features may not run their typed INI reader until a much later session.
        if (!fs::exists(ini, ec)) return !ec;
        std::ifstream input(ini, std::ios::binary);
        if (!input) return false;
        auto buffer = std::string(std::istreambuf_iterator(input), {});
        if (input.bad()) return false;
        if (buffer.starts_with("\xef\xbb\xbf")) buffer.erase(0, 3);
        if (buffer.empty()) return true;
        ToolboxIni parsed;
        parsed.LoadBuffer(buffer);
        if (!parsed.GetSection(feature.name)) return false;
        extended.Set(feature.category, ini_key, buffer);
        return true;
    }

    bool StoreProfile(SettingsDoc& extended, const std::string& key, const SettingsDoc& profile)
    {
        for (const auto section : private_sections) {
            SettingsDoc::Section values;
            if (profile.HasSection(section) && !profile.GetStruct(section, values)) return false;
            extended.Set(section, key, values);
        }
        for (const auto& [section, field] : profile_keys) {
            if (!profile.Has(section, field)) continue;
            bool value = false;
            if (!profile.Get(section, field, value)) return false;
            extended.Set(section, key, std::map<std::string, bool>{{field, value}});
        }
        return true;
    }

    bool Import(const fs::path& root, const SettingsDoc& current, SettingsDoc& extended)
    {
        const auto plugins = root / L"plugins";
        for (const auto& feature : features) {
            if (!ImportFeature(plugins, feature, extended)) return false;
        }
        SettingsDoc bundle;
        std::vector<std::string> enabled;
        if (!bundle.LoadFile(plugins / L"DBBox.json")) return false;
        bundle.Get("DBBox", "enabled_features", enabled);
        for (const auto id : {"Dialogs", "SkinChanger", "AgentPopTimer", "DeathPenaltyTimer", "HeartbeatPlugin"}) {
            extended.Set(id, "_initially_enabled", std::ranges::contains(enabled, id));
        }
        if (!extended.Has("SCTools", "enabled_features")) {
            std::erase_if(enabled, [](const auto& id) {
                return id != "ArmorSwap" && id != "ProjectileIndicator" && id != "Slowload" && id != "ShadowstepPredictor"
                    && id != "SpeedrunScriptingTools" && id != "TargetDetector";
            });
            extended.Set("SCTools", "enabled_features", enabled);
        }

        const auto active = current.location_on_disk.parent_path();
        if (!StoreProfile(extended, ProfileKey(active), current)) return false;
        const auto configs = root / L"configs";
        std::error_code ec;
        if (!fs::exists(configs, ec)) return !ec;
        for (fs::directory_iterator it(configs, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec) || it->path() == active) continue;
            const auto folder = it->path();
            SettingsDoc profile;
            if (!profile.LoadFolder(folder / GWTOOLBOX_MODULES_FOLDERNAME)) return false;
            if (profile.Empty()) {
                auto seed = folder / GWTOOLBOX_JSON_FILENAME;
                if (folder.filename() == L"default" && !fs::exists(seed, ec)) seed = root / GWTOOLBOX_JSON_FILENAME;
                if (ec || !profile.LoadFile(seed)) return false;
            }
            if (!StoreProfile(extended, ProfileKey(folder), profile)) return false;
        }
        return !ec;
    }

    bool Read(SettingsDoc& doc, const fs::path& path)
    {
        std::error_code ec;
        return fs::file_size(path, ec) > 0 && !ec && doc.LoadFile(path);
    }
}

void ExtendedSettings::StripProfile(SettingsDoc& profile)
{
    for (const auto section : private_sections) profile.EraseSection(section);
    for (const auto& [section, field] : profile_keys) profile.EraseKey(section, field);
}

bool ExtendedSettings::LoadProfile(SettingsDoc& profile)
{
    const FilePersistence::ScopedConfigLock lock;
    if (!lock.Acquired()) return false;
    const auto folder = profile.location_on_disk.parent_path();
    const auto root = folder.parent_path().parent_path();
    const auto path = root / filename;
    SettingsDoc extended;
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        if (ec || !Import(root, profile, extended) || !extended.SaveFile(path)) return false;
    }
    else if (!Read(extended, path)) return false;
    StripProfile(profile);
    const auto key = ProfileKey(folder);
    for (const auto section : {"ToS", "Agent Appearance", "Game Settings", "Minimap"}) {
        SettingsDoc::Section values;
        if (!extended.Has(section, key)) continue;
        if (!extended.Get(section, key, values)) return false;
        if (std::ranges::contains(private_sections, std::string_view(section))) profile.SetStruct(section, values);
        else {
            for (const auto& [name, field] : profile_keys) {
                if (name == std::string_view(section) && values.contains(field)) profile.Set(section, field, values.at(field));
            }
        }
    }
    return true;
}

bool ExtendedSettings::SaveProfile(const SettingsDoc& profile)
{
    const FilePersistence::ScopedConfigLock lock;
    if (!lock.Acquired()) return false;
    const auto folder = profile.location_on_disk.parent_path();
    const auto path = folder.parent_path().parent_path() / filename;
    SettingsDoc extended;
    return Read(extended, path) && StoreProfile(extended, ProfileKey(folder), profile) && extended.SaveFile(path);
}

bool ExtendedSettings::CopyProfile(const fs::path& source, const fs::path& destination)
{
    const FilePersistence::ScopedConfigLock lock;
    if (!lock.Acquired()) return false;
    const auto path = source.parent_path().parent_path() / filename;
    SettingsDoc extended;
    if (!Read(extended, path)) return false;
    for (const auto section : {"ToS", "Agent Appearance", "Game Settings", "Minimap"}) {
        SettingsDoc::Section values;
        if (extended.Has(section, ProfileKey(source)) && !extended.Get(section, ProfileKey(source), values)) return false;
        extended.Set(section, ProfileKey(destination), values);
    }
    return extended.SaveFile(path);
}

bool ExtendedSettings::Load(const fs::path& plugins, const std::string_view name, SettingsDoc& settings, ToolboxIni& legacy)
{
    const auto feature = std::ranges::find(features, name, &Feature::name);
    const auto path = plugins.parent_path() / filename;
    SettingsDoc extended;
    settings = {};
    legacy.Reset();
    if (feature == std::end(features) || !Read(extended, path)) return false;
    SettingsDoc::Section values;
    if (extended.HasSection(feature->category) && !extended.GetStruct(feature->category, values)) return false;
    if (values.erase(ini_key)) {
        std::string buffer;
        if (!extended.Get(feature->category, ini_key, buffer)) return false;
        legacy.LoadBuffer(buffer);
        if (!legacy.GetSection(feature->name)) return false;
    }
    values.erase("_initially_enabled");
    settings.SetStruct(name, values);
    settings.location_on_disk = path;
    return true;
}

bool ExtendedSettings::Save(const std::string_view name, const SettingsDoc& settings)
{
    const auto feature = std::ranges::find(features, name, &Feature::name);
    const auto& path = settings.location_on_disk;
    if (feature == std::end(features) || path.filename() != filename) return false;
    // Reload under the same lock as the atomic write so other features and clients keep their updates.
    const FilePersistence::ScopedConfigLock lock;
    SettingsDoc extended;
    SettingsDoc::Section values;
    if (!lock.Acquired() || !Read(extended, path) || !settings.GetStruct(name, values)) return false;
    extended.SetStruct(feature->category, values);
    extended.EraseKey(feature->category, ini_key);
    return extended.SaveFile(path);
}

bool ExtendedSettings::InitiallyEnabled(const fs::path& plugins, const std::string_view id)
{
    SettingsDoc extended;
    auto enabled = false;
    return Read(extended, plugins.parent_path() / filename) && extended.Get(id, "_initially_enabled", enabled) && enabled;
}
