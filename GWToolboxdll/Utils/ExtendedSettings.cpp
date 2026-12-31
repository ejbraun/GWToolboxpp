#include <Utils/ExtendedSettings.h>

#include <algorithm>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <Defines.h>
#include <ToolboxIni.h>
#include <Utils/FilePersistence.h>
#include <Utils/SettingsDoc.h>

namespace {
    namespace fs = std::filesystem;

    enum class Source { Original, Added, Bundle, External };
    struct Feature {
        const char* name;
        const char* category;
        Source source = Source::Original;
    };

    constexpr Feature party_reorder{"PartyReorder", "PartyReorder", Source::Added};
    constexpr Feature external_plugins{"Plugins", "Plugins", Source::External};
    constexpr Feature features[] = {
        {"SCTools", "SCTools"}, {"Armor Swap", "ArmorSwap"}, {"ProjectileIndicator", "ProjectileIndicator"},
        {"Slowload", "Slowload"}, {"Shadowstep Predictor", "ShadowstepPredictor"}, {"SpeedrunScriptingTools", "SST"},
        {"TargetDetector", "TargetDetector"}, {"SkinChanger", "SkinChanger"}, {"Dialogs", "Dialogs"},
        {"LootNotifier", "LootNotifier"}, {"AgentPopTimer", "AgentPopTimer"}, {"DeathPenaltyTimer", "DeathPenaltyTimer"},
        {"Heartbeat Timer", "HeartbeatPlugin"}, party_reorder, {"SCTracker", "SCTracker", Source::Added},
        {"DhuumCalculator", "DhuumCalculator", Source::Bundle}, {"PitsSouls", "PitsSoulsWindow", Source::Bundle},
        {"Tactical Minimap", "TacticalMinimap", Source::Bundle}, {"Tracker Advanced", "TrackerAdvanced", Source::Bundle},
        external_plugins
    };

    constexpr std::string_view private_sections[] = {"ToS", "Agent Appearance"};
    constexpr std::string_view profile_sections[] = {"ToS", "Agent Appearance", "Game Settings", "Minimap", "Environment and Lighting"};
    constexpr std::pair<const char*, const char*> profile_keys[] = {
        {"Game Settings", "recolor_name_tags"}, {"Minimap", "spirit_extended_range_migrated"},
        {"Environment and Lighting", "low_resolution_shadows"}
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
        std::string buffer;
        if (!FilePersistence::ReadFileBytes(ini, buffer)) return false;
        if (buffer.starts_with("\xef\xbb\xbf")) buffer.erase(0, 3);
        if (buffer.empty()) return true;
        ToolboxIni parsed;
        parsed.LoadBuffer(buffer);
        if (!parsed.GetSection(feature.name)) return false;
        extended.Set(feature.category, ini_key, buffer);
        return true;
    }

    bool VisitProfile(const SettingsDoc& profile, auto&& store)
    {
        for (const auto section : private_sections) {
            const auto* values = profile.FindSection(section);
            const SettingsDoc::Section empty;
            if (!store(section, values ? *values : empty)) return false;
        }
        for (const auto& [section, field] : profile_keys) {
            if (!profile.Has(section, field)) continue;
            bool value = false;
            if (!profile.Get(section, field, value)) return false;
            if (!store(section, SettingsDoc::Section{{field, value ? "true" : "false"}})) return false;
        }
        return true;
    }

    bool StoreProfile(SettingsDoc& extended, const std::string& key, const SettingsDoc& profile)
    {
        return VisitProfile(profile, [&](const std::string_view section, const SettingsDoc::Section& values) {
            extended.Set(section, key, values);
            return true;
        });
    }

    bool ImportPartyReorderEnabled(const SettingsDoc& bundle, SettingsDoc& extended)
    {
        std::vector<std::string> legacy;
        if (!bundle.Get("DBBox", "enabled_features", legacy) || !std::ranges::contains(legacy, party_reorder.name)) return true;
        std::vector<std::string> enabled;
        if (extended.Has("SCTools", "enabled_features") && !extended.Get("SCTools", "enabled_features", enabled)) return false;
        if (!std::ranges::contains(enabled, party_reorder.name)) {
            enabled.emplace_back(party_reorder.name);
            extended.Set("SCTools", "enabled_features", enabled);
        }
        return true;
    }

    bool ImportNewFeatures(const fs::path& plugins, SettingsDoc& extended, bool& changed)
    {
        // Keep old global, profile and INI plugin selections intact for rollback.
        if (!extended.Has(external_plugins.category, "enabled_plugins")) {
            extended.Set(external_plugins.category, "enabled_plugins", std::vector<std::string>{});
            changed = true;
        }
        std::optional<SettingsDoc> bundle;
        std::vector<std::string> enabled;
        for (const auto& feature : features) {
            if (feature.source == Source::Original || feature.source == Source::External) continue;
            if (extended.HasSection(feature.category)) continue;
            if (!ImportFeature(plugins, feature, extended)) return false;
            changed = true;
            const auto party = std::string_view(feature.category) == party_reorder.category;
            if (!party && feature.source != Source::Bundle) continue;
            if (!bundle) {
                if (!bundle.emplace().LoadFile(plugins / L"DBBox.json")) return false;
                bundle->Get("DBBox", "enabled_features", enabled);
            }
            if (party && !ImportPartyReorderEnabled(*bundle, extended)) return false;
            if (feature.source == Source::Bundle) {
                extended.Set(feature.category, "_initially_enabled", std::ranges::contains(enabled, feature.category));
            }
        }
        return true;
    }

    bool Import(const fs::path& root, const SettingsDoc& current, SettingsDoc& extended)
    {
        const auto plugins = root / L"plugins";
        for (const auto& feature : features) {
            if (feature.source != Source::Original) continue;
            if (!ImportFeature(plugins, feature, extended)) return false;
        }
        SettingsDoc bundle;
        std::vector<std::string> enabled;
        if (!bundle.LoadFile(plugins / L"DBBox.json")) return false;
        bundle.Get("DBBox", "enabled_features", enabled);
        for (const auto id : {"Dialogs", "SkinChanger", "LootNotifier", "AgentPopTimer", "DeathPenaltyTimer", "HeartbeatPlugin"}) {
            extended.Set(id, "_initially_enabled", std::ranges::contains(enabled, id));
        }
        if (!extended.Has("SCTools", "enabled_features")) {
            std::erase_if(enabled, [](const auto& id) {
                return id != "ArmorSwap" && id != "ProjectileIndicator" && id != "Slowload" && id != "ShadowstepPredictor"
                    && id != "SpeedrunScriptingTools" && id != "TargetDetector";
            });
            extended.Set("SCTools", "enabled_features", enabled);
        }

        bool changed = false;
        if (!ImportNewFeatures(plugins, extended, changed)) return false;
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

    // The plugin ABI has no transaction parameter. Only synchronous callbacks on this thread join.
    thread_local ExtendedSettings::BatchState* active = nullptr;

    struct Baseline {
        fs::path path;
        SettingsDoc::Section values;
    };
    std::mutex baseline_mutex;
    std::map<std::string_view, Baseline> baselines;
}

struct ExtendedSettings::BatchState {
    struct Change {
        std::string_view section;
        fs::path path;
        SettingsDoc::Section edits;
        const char* name = nullptr;
        OnSaved on_saved = nullptr;
    };

    BatchState* previous = active;
    std::optional<FilePersistence::ScopedConfigLock> write_lock;
    SettingsDoc document;
    std::vector<Change> changes;
    bool failed = false;
    bool dirty = false;

    bool Open(const fs::path& path, const SettingsDoc* seed = nullptr)
    {
        if (failed) return false;
        if (!document.location_on_disk.empty()) {
            if (path != document.location_on_disk) failed = true;
            return !failed;
        }
        const FilePersistence::ScopedConfigLock lock;
        std::error_code ec;
        // Migration is a load operation. A missing file during save invalidates the loaded baselines.
        if (lock.Acquired() && seed && !write_lock && !fs::exists(path, ec) && !ec) {
            failed = !Import(path.parent_path(), *seed, document) || !document.SaveFile(path, true);
            if (!failed) document.location_on_disk = path;
        }
        else {
            failed = !lock.Acquired() || ec || !Read(document, path);
            // Existing installations have already migrated the other features and may have edited them since.
            if (!failed && seed && !write_lock) {
                bool changed = false;
                failed = !ImportNewFeatures(path.parent_path() / L"plugins", document, changed)
                      || (changed && !document.SaveFile(path, true));
            }
        }
        return !failed;
    }

    // Only local edits supersede the fresh disk snapshot. Another client may have saved other keys.
    bool Merge(Change& change, SettingsDoc::Section& disk, const SettingsDoc::Section& local)
    {
        const auto lock = std::scoped_lock(baseline_mutex);
        const auto& baseline = baselines[change.section];
        bool changed = false;
        for (const auto& [key, raw] : local) {
            if (baseline.path == change.path) {
                const auto previous_value = baseline.values.find(key);
                if (previous_value != baseline.values.end() && previous_value->second.str == raw.str) continue;
            }
            change.edits.emplace(key, raw);
            const auto existing = disk.find(key);
            if (existing != disk.end() && existing->second.str == raw.str) continue;
            disk.insert_or_assign(key, raw);
            changed = true;
        }
        dirty |= changed;
        return changed;
    }
};

ExtendedSettings::Batch::Batch(const Mode mode)
{
    if (active && (mode == Mode::Load || active->write_lock)) return;
    state = std::make_unique<BatchState>();
    if (mode == Mode::Save) {
        state->write_lock.emplace();
        state->failed = !state->write_lock->Acquired();
    }
    active = state.get();
}

ExtendedSettings::Batch::~Batch()
{
    if (state) active = state->previous;
}

bool ExtendedSettings::Batch::Commit()
{
    if (!active->write_lock || active->failed) return false;
    if (!state) return true;
    auto& doc = state->document;
    if (state->dirty && !doc.SaveFile(doc.location_on_disk, true)) {
        state->failed = true;
        return false;
    }
    {
        const auto lock = std::scoped_lock(baseline_mutex);
        for (auto& change : state->changes) {
            auto& baseline = baselines[change.section];
            if (baseline.path != change.path) continue;
            for (auto& [key, raw] : change.edits) baseline.values.insert_or_assign(key, std::move(raw));
        }
    }
    for (const auto& change : state->changes) {
        if (!change.on_saved) continue;
        SettingsDoc backup;
        backup.SetStruct(change.name, *doc.FindSection(change.section));
        backup.EraseKey(change.name, "_initially_enabled");
        change.on_saved(change.name, backup);
    }
    state->changes.clear();
    state->dirty = false;
    return true;
}

void ExtendedSettings::CancelSave()
{
    if (active && active->write_lock) active->failed = true;
}

void ExtendedSettings::StripProfile(SettingsDoc& profile)
{
    for (const auto section : private_sections) profile.EraseSection(section);
    for (const auto& [section, field] : profile_keys) profile.EraseKey(section, field);
}

bool ExtendedSettings::LoadProfile(SettingsDoc& profile)
{
    const Batch batch(Batch::Mode::Load);
    const auto folder = profile.location_on_disk.parent_path();
    const auto root = folder.parent_path().parent_path();
    const auto path = root / filename;
    if (!active->Open(path, &profile)) return false;
    const auto& extended = active->document;
    StripProfile(profile);
    const auto key = ProfileKey(folder);
    for (const auto section : profile_sections) {
        SettingsDoc::Section values;
        if (!extended.Has(section, key)) continue;
        if (!extended.Get(section, key, values)) {
            active->failed = true;
            return false;
        }
        if (std::ranges::contains(private_sections, section)) profile.SetStruct(section, values);
        else {
            for (const auto& [name, field] : profile_keys) {
                if (name == section && values.contains(field)) profile.Set(section, field, values.at(field));
            }
        }
    }
    if (!active->write_lock) {
        const auto lock = std::scoped_lock(baseline_mutex);
        for (const auto section : profile_sections) baselines[section] = {profile.location_on_disk, {}};
        return VisitProfile(profile, [&](const std::string_view section, const SettingsDoc::Section& values) {
            baselines[section].values = values;
            return true;
        });
    }
    return true;
}

bool ExtendedSettings::SaveProfile(const SettingsDoc& profile)
{
    Batch batch(Batch::Mode::Save);
    const auto folder = profile.location_on_disk.parent_path();
    const auto path = folder.parent_path().parent_path() / filename;
    if (!active->Open(path)) return false;
    auto& extended = active->document;
    const auto key = ProfileKey(folder);
    const auto ok = VisitProfile(profile, [&](const std::string_view section, const SettingsDoc::Section& local) {
        SettingsDoc::Section disk;
        const auto exists = extended.Has(section, key);
        if (exists && !extended.Get(section, key, disk)) return false;
        auto& change = active->changes.emplace_back(section, profile.location_on_disk);
        if (active->Merge(change, disk, local) || !exists) {
            extended.Set(section, key, disk);
            active->dirty = true;
        }
        return true;
    });
    if (!ok) CancelSave();
    return batch.Commit();
}

bool ExtendedSettings::CopyProfile(const fs::path& source, const fs::path& destination)
{
    const FilePersistence::ScopedConfigLock lock;
    if (!lock.Acquired()) return false;
    const auto path = source.parent_path().parent_path() / filename;
    SettingsDoc extended;
    if (!Read(extended, path)) return false;
    for (const auto section : profile_sections) {
        SettingsDoc::Section values;
        if (extended.Has(section, ProfileKey(source)) && !extended.Get(section, ProfileKey(source), values)) return false;
        extended.Set(section, ProfileKey(destination), values);
    }
    return extended.SaveFile(path);
}

bool ExtendedSettings::Load(const fs::path& plugins, const std::string_view name, SettingsDoc& settings, ToolboxIni& legacy)
{
    const Batch batch(Batch::Mode::Load);
    const auto feature = std::ranges::find(features, name, &Feature::name);
    const auto path = plugins.parent_path() / filename;
    settings = {};
    legacy.Reset();
    if (feature == std::end(features) || !active->Open(path)) return false;
    const auto& extended = active->document;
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
    const auto lock = std::scoped_lock(baseline_mutex);
    baselines[feature->category] = {path, std::move(values)};
    return true;
}

bool ExtendedSettings::Save(const std::string_view name, const SettingsDoc& settings, const OnSaved on_saved)
{
    Batch batch(Batch::Mode::Save);
    const auto feature = std::ranges::find(features, name, &Feature::name);
    const auto& path = settings.location_on_disk;
    const auto* local = settings.FindSection(name);
    if (feature == std::end(features) || path.filename() != filename || !local) {
        CancelSave();
        return false;
    }
    // Reload under the same lock as the atomic write so other features and clients keep their updates.
    if (!active->Open(path)) return false;
    auto& disk = active->document.GetOrCreateSection(feature->category);
    auto& change = active->changes.emplace_back(feature->category, path);
    if (active->Merge(change, disk, *local) || disk.contains(ini_key)) {
        disk.erase(ini_key);
        active->dirty = true;
        change.name = feature->name;
        change.on_saved = on_saved;
    }
    return batch.Commit();
}

bool ExtendedSettings::InitiallyEnabled(const fs::path& plugins, const std::string_view id)
{
    const Batch batch(Batch::Mode::Load);
    auto enabled = false;
    return active->Open(plugins.parent_path() / filename) && active->document.Get(id, "_initially_enabled", enabled) && enabled;
}
