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
    using FilePersistence::Fail;
    using FilePersistence::PathText;

    enum class Source { Original, Added, Bundle, External };
    struct Feature {
        const char* name;
        const char* category;
        Source source = Source::Original;
    };

    constexpr Feature dbbox{"DBBox", "DBBox"};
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

    bool Read(SettingsDoc& doc, const fs::path& path, std::string* error)
    {
        std::error_code ec;
        const auto size = fs::file_size(path, ec);
        if (ec) return Fail(error, std::format("Unable to check the size of '{}' (Windows error {})", PathText(path), ec.value()));
        if (!size) return Fail(error, std::format("Cannot read empty settings file '{}'", PathText(path)));
        return doc.LoadFile(path, error);
    }

    bool ImportFeature(const fs::path& plugins, const Feature& feature, SettingsDoc& extended, std::string& error)
    {
        const auto stem = plugins / feature.name;
        SettingsDoc::Section values;
        std::string ini;
        // Some older plugins wrote INI to the JSON path. Read each snapshot once, preferring the newer path on duplicate keys.
        for (const auto* suffix : {L".ini", L".json"}) {
            const auto path = fs::path(stem).concat(suffix);
            std::error_code ec;
            if (!fs::exists(path, ec)) {
                if (ec) return Fail(&error, std::format("Unable to inspect '{}' (Windows error {})", PathText(path), ec.value()));
                continue;
            }
            std::string buffer;
            if (!FilePersistence::ReadFileBytes(path, buffer, &error)) return false;
            if (buffer.starts_with("\xef\xbb\xbf")) buffer.erase(0, 3);
            if (buffer.empty()) {
                if (path.extension() == L".ini") continue;
                return Fail(&error, std::format("Cannot read empty settings file '{}'", PathText(path)));
            }

            auto first = buffer.find_first_not_of(" \t\r\n");
            while (first != std::string::npos && (buffer[first] == ';' || buffer[first] == '#')) {
                const auto eol = buffer.find('\n', first);
                first = eol == std::string::npos ? eol : buffer.find_first_not_of(" \t\r\n", eol);
            }
            if (first != std::string::npos && buffer[first] == '[') {
                ToolboxIni parsed;
                parsed.LoadBuffer(buffer);
                if (!parsed.GetSection(feature.name))
                    return Fail(&error, std::format("Missing '{}' section in '{}'", feature.name, PathText(path)));
                if (!ini.empty()) ini += '\n';
                ini += buffer;
                continue;
            }

            SettingsDoc old;
            if (!old.LoadBuffer(path, buffer, &error)) return false;
            if (old.Empty()) continue;
            const auto* section = old.FindSection(feature.name);
            if (!section) return Fail(&error, std::format("Missing '{}' section in '{}'", feature.name, PathText(path)));
            for (const auto& [key, value] : *section) values.insert_or_assign(key, value);
        }
        extended.SetStruct(feature.category, values);
        if (ini.empty()) return true;

        // Disabled features may not run their typed INI reader until a much later session.
        extended.Set(feature.category, ini_key, ini);
        if ((std::string_view(feature.name) == "DBBox" || std::string_view(feature.name) == "SCTools") && !values.contains("enabled_features")) {
            ToolboxIni parsed;
            parsed.LoadBuffer(ini);
            if (const auto* list = parsed.GetValue(feature.name, "enabled_features", nullptr)) {
                std::vector<std::string> enabled;
                if (glz::read<lenient_json_opts>(enabled, std::string_view(list)))
                    return Fail(&error, std::format("Invalid enabled_features in legacy '{}' settings", feature.name));
                extended.Set(feature.category, "enabled_features", enabled);
            }
        }
        return true;
    }

    bool VisitProfile(const SettingsDoc& profile, std::string& error, auto&& store)
    {
        for (const auto section : private_sections) {
            const auto* values = profile.FindSection(section);
            const SettingsDoc::Section empty;
            if (!store(section, values ? *values : empty)) return false;
        }
        for (const auto& [section, field] : profile_keys) {
            if (!profile.Has(section, field)) continue;
            bool value = false;
            if (!profile.Get(section, field, value))
                return Fail(&error, std::format("Invalid boolean in GWTBExtended.json for section '{}' ({}), profile '{}'", section, field, ProfileKey(profile.location_on_disk.parent_path())));
            if (!store(section, SettingsDoc::Section{{field, value ? "true" : "false"}})) return false;
        }
        return true;
    }

    bool StoreProfile(SettingsDoc& extended, const std::string& key, const SettingsDoc& profile, std::string& error)
    {
        return VisitProfile(profile, error, [&](const std::string_view section, const SettingsDoc::Section& values) {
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

    bool ImportMissingFeatures(const fs::path& plugins, SettingsDoc& extended, bool& changed, std::string& error, const SettingsDoc* bundle = nullptr)
    {
        // Keep old global, profile and INI plugin selections intact for rollback.
        if (!extended.Has(external_plugins.category, "enabled_plugins")) {
            extended.Set(external_plugins.category, "enabled_plugins", std::vector<std::string>{});
            changed = true;
        }
        SettingsDoc old;
        std::vector<std::string> enabled;
        if (bundle) bundle->Get("DBBox", "enabled_features", enabled);
        for (const auto& feature : features) {
            if (feature.source == Source::External) continue;
            if (extended.HasSection(feature.category)) continue;
            if (!ImportFeature(plugins, feature, extended, error)) return false;
            changed = true;
            const auto party = std::string_view(feature.category) == party_reorder.category;
            if (!party && feature.source != Source::Bundle) continue;
            if (!bundle) {
                if (!ImportFeature(plugins, dbbox, old, error)) return false;
                bundle = &old;
                bundle->Get("DBBox", "enabled_features", enabled);
            }
            if (party && !ImportPartyReorderEnabled(*bundle, extended))
                return Fail(&error, "Unable to import PartyReorder into the SCTools enabled features in GWTBExtended.json");
            if (feature.source == Source::Bundle) {
                extended.Set(feature.category, "_initially_enabled", std::ranges::contains(enabled, feature.category));
            }
        }
        return true;
    }

    bool Import(const fs::path& root, const SettingsDoc& current, SettingsDoc& extended, std::string& error)
    {
        const auto plugins = root / L"plugins";
        for (const auto& feature : features) {
            if (feature.source != Source::Original) continue;
            if (!ImportFeature(plugins, feature, extended, error)) return false;
        }
        SettingsDoc bundle;
        std::vector<std::string> enabled;
        if (!ImportFeature(plugins, dbbox, bundle, error)) return false;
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
        if (!ImportMissingFeatures(plugins, extended, changed, error, &bundle)) return false;
        const auto active = current.location_on_disk.parent_path();
        if (!StoreProfile(extended, ProfileKey(active), current, error)) return false;
        const auto configs = root / L"configs";
        std::error_code ec;
        if (!fs::exists(configs, ec)) {
            if (ec) return Fail(&error, std::format("Unable to inspect '{}' (Windows error {})", PathText(configs), ec.value()));
            return true;
        }
        for (fs::directory_iterator it(configs, ec), end; !ec && it != end; it.increment(ec)) {
            const auto directory = it->is_directory(ec);
            if (ec) return Fail(&error, std::format("Unable to inspect '{}' (Windows error {})", PathText(it->path()), ec.value()));
            if (!directory || it->path() == active) continue;
            const auto folder = it->path();
            SettingsDoc profile;
            if (!profile.LoadFolder(folder / GWTOOLBOX_MODULES_FOLDERNAME, &error)) return false;
            if (profile.Empty()) {
                auto seed = folder / GWTOOLBOX_JSON_FILENAME;
                if (folder.filename() == L"default" && !fs::exists(seed, ec)) seed = root / GWTOOLBOX_JSON_FILENAME;
                if (ec) return Fail(&error, std::format("Unable to inspect '{}' (Windows error {})", PathText(folder), ec.value()));
                if (!profile.LoadFile(seed, &error)) return false;
            }
            if (!StoreProfile(extended, ProfileKey(folder), profile, error)) return false;
        }
        if (ec) return Fail(&error, std::format("Unable to list '{}' (Windows error {})", PathText(configs), ec.value()));
        return true;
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
        bool changed = false;
    };

    BatchState* previous = active;
    std::optional<FilePersistence::ScopedConfigLock> write_lock;
    SettingsDoc document;
    std::vector<Change> changes;
    std::string error;
    bool dirty = false;

    bool Open(const fs::path& path, const SettingsDoc* seed = nullptr)
    {
        if (!error.empty()) return false;
        if (!document.location_on_disk.empty()) {
            if (path != document.location_on_disk)
                return Fail(&error, std::format("Cannot combine '{}' and '{}' in one settings save", PathText(path), PathText(document.location_on_disk)));
            return true;
        }
        const FilePersistence::ScopedConfigLock lock;
        if (!lock.Acquired()) return Fail(&error, std::format("Cannot lock '{}': {}", PathText(path), lock.Error()));
        // Migration is a load operation. A missing file during save invalidates the loaded baselines.
        if (!seed || write_lock) return Read(document, path, &error);
        std::error_code ec;
        const auto exists = fs::exists(path, ec);
        if (ec) return Fail(&error, std::format("Unable to inspect '{}' (Windows error {})", PathText(path), ec.value()));
        if (!exists) {
            if (!Import(path.parent_path(), *seed, document, error)) return false;
            if (!document.SaveFile(path, true, &error)) return false;
            document.location_on_disk = path;
            return true;
        }
        // Only fill missing categories. Existing installations may have edited the migrated values.
        if (!Read(document, path, &error)) return false;
        bool changed = false;
        if (!ImportMissingFeatures(path.parent_path() / L"plugins", document, changed, error)) return false;
        return !changed || document.SaveFile(path, true, &error);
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
        if (!state->write_lock->Acquired())
            state->error = std::format("Cannot lock GWTBExtended.json for writing: {}", state->write_lock->Error());
    }
    active = state.get();
}

ExtendedSettings::Batch::~Batch()
{
    if (state) active = state->previous;
}

const std::string& ExtendedSettings::Batch::Error() const
{
    return active->error;
}

bool ExtendedSettings::Batch::Commit()
{
    if (!active->write_lock || !active->error.empty()) return false;
    if (!state) return true;
    auto& doc = state->document;
    if (state->dirty && !doc.SaveFile(doc.location_on_disk, true, &state->error)) {
        std::string sections;
        for (const auto& change : state->changes) {
            if (!change.changed) continue;
            if (!sections.empty()) sections += ", ";
            sections += change.section;
        }
        if (!sections.empty()) state->error += std::format(". Pending sections: {}", sections);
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

void ExtendedSettings::CancelSave(const std::string_view reason)
{
    if (active && active->write_lock && active->error.empty())
        active->error = std::format("Cannot save GWTBExtended.json: {}", reason);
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
        if (!extended.Get(section, key, values))
            return Fail(&active->error, std::format("Invalid '{}' section for profile '{}' in '{}'", section, key, PathText(path)));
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
        return VisitProfile(profile, active->error, [&](const std::string_view section, const SettingsDoc::Section& values) {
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
    const auto ok = VisitProfile(profile, active->error, [&](const std::string_view section, const SettingsDoc::Section& local) {
        SettingsDoc::Section disk;
        const auto exists = extended.Has(section, key);
        if (exists && !extended.Get(section, key, disk))
            return Fail(&active->error, std::format("Unable to merge '{}' for profile '{}' in '{}'", section, key, PathText(path)));
        auto& change = active->changes.emplace_back(section, profile.location_on_disk);
        if (active->Merge(change, disk, local) || !exists) {
            extended.Set(section, key, disk);
            change.changed = true;
            active->dirty = true;
        }
        return true;
    });
    if (!ok) CancelSave("invalid profile settings");
    return batch.Commit();
}

bool ExtendedSettings::CopyProfile(const fs::path& source, const fs::path& destination, std::string* error)
{
    const auto path = source.parent_path().parent_path() / filename;
    const FilePersistence::ScopedConfigLock lock;
    if (!lock.Acquired()) return Fail(error, std::format("Cannot lock '{}' for profile copy: {}", PathText(path), lock.Error()));
    SettingsDoc extended;
    if (!Read(extended, path, error)) return false;
    for (const auto section : profile_sections) {
        SettingsDoc::Section values;
        if (extended.Has(section, ProfileKey(source)) && !extended.Get(section, ProfileKey(source), values))
            return Fail(error, std::format("Unable to copy section '{}' for profile '{}' in '{}'", section, ProfileKey(source), PathText(path)));
        extended.Set(section, ProfileKey(destination), values);
    }
    return extended.SaveFile(path, false, error);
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
        const auto reason = feature == std::end(features) ? "unknown feature" : path.filename() != filename ? "invalid settings path" : "missing section";
        CancelSave(std::format("{} ({})", name, reason));
        return false;
    }
    // Reload under the same lock as the atomic write so other features and clients keep their updates.
    if (!active->Open(path)) return false;
    auto& disk = active->document.GetOrCreateSection(feature->category);
    auto& change = active->changes.emplace_back(feature->category, path);
    if (active->Merge(change, disk, *local) || disk.contains(ini_key)) {
        disk.erase(ini_key);
        active->dirty = true;
        change.changed = true;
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
