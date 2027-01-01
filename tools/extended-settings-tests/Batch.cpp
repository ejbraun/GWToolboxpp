#include <Utils/ExtendedSettings.h>
#include <Utils/SettingsDoc.h>
#include <ToolboxIni.h>

#include <Windows.h>
#include <cassert>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using ExtendedSettings::Batch;

void TestBatches(const fs::path& root)
{
    const auto plugins = root / "plugins";
    const auto modules = root / "configs/default/modules";
    const auto path = root / "GWTBExtended.json";
    fs::create_directories(plugins);
    fs::create_directories(modules);
    SettingsDoc profile, sst, skin, disk;
    ToolboxIni legacy;
    profile.location_on_disk = modules;
    disk.Set("SST", "scripts", 1);
    disk.Set("SST", "other", 10);
    disk.Set("SST", "visible", true);
    disk.Set("SkinChanger", "_initially_enabled", true);
    disk.Set("TargetDetector", "_legacy_ini", std::string("[TargetDetector]\nkey=value\n"));
    disk.Set("ToS", "default", SettingsDoc::Section{{"other", "10"}});
    assert(disk.SaveFile(path));
    {
        const Batch load(Batch::Mode::Load);
        assert(ExtendedSettings::LoadProfile(profile));
        const auto handle = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        assert(handle != INVALID_HANDLE_VALUE);
        assert(ExtendedSettings::Load(plugins, "SpeedrunScriptingTools", sst, legacy));
        assert(ExtendedSettings::Load(plugins, "SkinChanger", skin, legacy));
        assert(ExtendedSettings::InitiallyEnabled(plugins, "SkinChanger"));
        CloseHandle(handle);
    }
    disk.Set("SST", "other", 11);
    disk.Set("SST", "future_key", true);
    disk.Set("SST", "visible", false);
    disk.Set("ToS", "default", SettingsDoc::Section{{"other", "11"}});
    assert(disk.SaveFile(path));
    sst.Set("SpeedrunScriptingTools", "scripts", 2);
    sst.Set("SpeedrunScriptingTools", "visible", true);
    skin.Set("SkinChanger", "models", 3);
    profile.Set("ToS", "local", true);
    static int backups = 0;
    const auto backup = [](const char* name, const SettingsDoc& saved) {
        assert(!saved.Has(name, "_initially_enabled") && !saved.HasSection("TargetDetector"));
        int other = 0;
        if (std::string_view(name) == "SpeedrunScriptingTools")
            assert(saved.Get(name, "other", other) && other == 11 && saved.Has(name, "future_key"));
        ++backups;
    };
    const auto stage = [&] {
        Batch nested(Batch::Mode::Save);
        assert(ExtendedSettings::Save("SpeedrunScriptingTools", sst, backup));
        assert(ExtendedSettings::Save("SkinChanger", skin, backup));
        assert(ExtendedSettings::SaveProfile(profile));
        assert(nested.Commit());
    };
    {
        Batch save(Batch::Mode::Save);
        stage();
        ExtendedSettings::CancelSave("SST could not encode scripts or groups");
        ExtendedSettings::CancelSave("later failure");
        assert(!save.Commit());
        assert(save.Error().contains("SST") && !save.Error().contains("later failure"));
    }
    {
        Batch save(Batch::Mode::Save);
        stage();
        const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        assert(handle != INVALID_HANDLE_VALUE);
        assert(!save.Commit());
        assert(save.Error().contains("replace") && save.Error().contains("GWTBExtended.json"));
        assert(save.Error().contains("Windows error ") && save.Error().contains("SST"));
        assert(save.Error().contains("SkinChanger") && save.Error().contains("ToS"));
        std::cout << "Held target: " << save.Error() << '\n';
        CloseHandle(handle);
    }
    int value = 0;
    {
        Batch save(Batch::Mode::Save);
        stage();
        assert(!backups && disk.LoadFile(path));
        assert(disk.Get("SST", "scripts", value) && value == 1 && !disk.Has("SkinChanger", "models"));
        assert(save.Commit() && backups == 2 && save.Error().empty());
    }
    assert(disk.LoadFile(path));
    assert(disk.Get("SST", "scripts", value) && value == 2);
    assert(disk.Get("SST", "other", value) && value == 11);
    auto visible = true;
    assert(disk.Get("SST", "visible", visible) && !visible);
    assert(disk.Get("SkinChanger", "models", value) && value == 3);
    assert(disk.Has("SkinChanger", "_initially_enabled") && disk.Has("TargetDetector", "_legacy_ini"));
    SettingsDoc::Section tos;
    assert(disk.Get("ToS", "default", tos) && tos.at("other").str == "11" && tos.at("local").str == "true");
    {
        const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        assert(handle != INVALID_HANDLE_VALUE);
        Batch save(Batch::Mode::Save);
        stage();
        assert(save.Commit() && backups == 2);
        CloseHandle(handle);
    }
    assert(ExtendedSettings::Load(plugins, "SpeedrunScriptingTools", sst, legacy));
    assert(sst.Get("SpeedrunScriptingTools", "other", value) && value == 11);
    sst.Set("SpeedrunScriptingTools", "scripts", 4);
    assert(ExtendedSettings::Save("SpeedrunScriptingTools", sst, backup) && backups == 3);
    assert(disk.LoadFile(path) && disk.Get("SST", "scripts", value) && value == 4);
    {
        const auto missing = root / "missing/GWTBExtended.json";
        SettingsDoc fresh;
        fresh.location_on_disk = missing.parent_path() / "configs/default/modules";
        Batch save(Batch::Mode::Save);
        assert(!ExtendedSettings::LoadProfile(fresh) && !save.Commit() && !fs::exists(missing));
        assert(save.Error().contains("GWTBExtended.json") && save.Error().contains("Windows error"));
    }
    {
        const auto held_read = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        assert(held_read != INVALID_HANDLE_VALUE);
        Batch save(Batch::Mode::Save);
        assert(!ExtendedSettings::LoadProfile(profile) && !save.Commit());
        assert(save.Error().contains("open") && save.Error().contains("Windows error 32"));
        std::cout << "Held source: " << save.Error() << '\n';
        CloseHandle(held_read);
    }
    {
        SettingsDoc other;
        assert(other.LoadFile(path));
        other.Set("ToS", "default", std::string("private_test_value"));
        assert(other.SaveFile(path));
        Batch save(Batch::Mode::Save);
        assert(!ExtendedSettings::LoadProfile(profile) && !save.Commit());
        assert(save.Error().contains("ToS") && save.Error().contains("default"));
        assert(!save.Error().contains("private_test_value"));
    }
    {
        std::ofstream(path) << R"({"SCTracker":{"machine_key":"private_test_value"},broken})";
        const auto bytes = fs::file_size(path);
        Batch save(Batch::Mode::Save);
        assert(!ExtendedSettings::LoadProfile(profile) && !save.Commit());
        assert(save.Error().contains("GWTBExtended.json") && save.Error().contains("byte"));
        assert(!save.Error().contains("private_test_value") && !save.Error().contains("machine_key"));
        assert(fs::file_size(path) == bytes);
        std::cout << "Malformed: " << save.Error() << '\n';
    }
    {
        std::ofstream(path).close();
        Batch save(Batch::Mode::Save);
        assert(!ExtendedSettings::LoadProfile(profile) && !save.Commit());
        assert(save.Error().contains("empty") && save.Error().contains("GWTBExtended.json"));
        assert(fs::file_size(path) == 0);
    }

    SettingsDoc ordinary;
    auto data = std::string(10000, 'a');
    ordinary.Set("Section", "data", data);
    ordinary.Set("Section", "flag", true);
    assert(ordinary.SaveFolder(modules));
    const auto file = modules / "Section.json";
    const auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(handle != INVALID_HANDLE_VALUE && ordinary.SaveFolder(modules));
    assert(disk.LoadFolder(modules) && disk.SaveFolder(modules));
    data.back() = 'b';
    ordinary.Set("Section", "data", data);
    std::vector<std::string> warnings;
    assert(!ordinary.SaveFolder(modules, &warnings));
    assert(warnings.size() == 1 && warnings[0].contains("Module 'Section'") && warnings[0].contains("Section.json"));
    assert(warnings[0].contains("Windows error ") && !warnings[0].contains(data));
    std::cout << "Module: " << warnings[0] << '\n';
    CloseHandle(handle);
    assert(ordinary.SaveFolder(modules) && disk.LoadFolder(modules));
    std::string saved;
    assert(disk.Get("Section", "data", saved) && saved == data);
    const auto round_trip = root / "round_trip.json";
    assert(ordinary.SaveFile(round_trip) && disk.LoadFile(round_trip));
    const auto held = CreateFileW(round_trip.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(held != INVALID_HANDLE_VALUE && disk.SaveFile(round_trip));
    CloseHandle(held);
    std::ofstream(round_trip) << R"({"Section":{"flag":tru}})";
    std::string error;
    assert(!disk.LoadFile(round_trip, &error) && disk.Has("Section", "data"));
    assert(error.contains("round_trip.json") && error.contains("byte"));
    const auto malformed = modules / L"\u6e2c\u8a66.json";
    std::ofstream(malformed) << R"({"password":"private_test_value",})garbage)";
    assert(!disk.LoadFolder(modules, &error));
    assert(error.contains("\xe6\xb8\xac\xe8\xa9\xa6.json") && !error.contains("private_test_value"));
    assert(ordinary.SaveFile(malformed, false, &error) && error.empty());
    assert(disk.LoadFolder(modules, &error) && error.empty());
    std::cout << "Snapshot reuse, nested save, conflict merge, rollback, backup timing and unchanged files passed\n";
}
