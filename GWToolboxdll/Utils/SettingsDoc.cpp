// No stdafx: this file is also compiled into plugin DLLs (see cmake/gwtoolboxdll_plugins.cmake).
#include <Utils/SettingsDoc.h>

#include <string>
#include <vector>

#include <Utils/FilePersistence.h>

using FilePersistence::Fail;
using FilePersistence::PathText;

namespace {
    // Glaze's fast skip can include indentation in raw booleans, making a reload look like an edit.
    struct DocumentOptions : SizeOptimisedJson {
        bool validate_skipped = true;
        bool validate_trailing_whitespace = true;
    };
    constexpr DocumentOptions document_opts{lenient_json_opts};

    bool ReadDocument(const std::filesystem::path& path, const std::string& buffer, auto& staged, std::string* error)
    {
        if (buffer.empty()) return true;
        const auto result = glz::read<document_opts>(staged, buffer);
        if (!result) return true;
        // Glaze's full diagnostic can include credentials from the source text.
        return Fail(error, std::format("Unable to parse JSON in '{}' near byte {}", PathText(path), result.count));
    }

    // Canonical section key, also its <section>.json filename stem, so forbidden chars are stripped.
    std::string SanitiseSection(const std::string_view section)
    {
        std::string out;
        out.reserve(section.size());
        for (const char c : section) {
            if (std::string_view(R"(<>:"/\|?*)").find(c) == std::string_view::npos && static_cast<unsigned char>(c) >= 0x20) {
                out += c;
            }
        }
        return out;
    }

    std::filesystem::path SectionFilename(const std::string_view section)
    {
        const std::string name = SanitiseSection(section);
        auto filename = std::filesystem::path(std::u8string(name.begin(), name.end()));
        filename += L".json";
        return filename;
    }
}

bool SettingsDoc::LoadFile(const std::filesystem::path& path, std::string* error)
{
    if (error) error->clear();
    std::string buffer;
    {
        const FilePersistence::ScopedConfigLock config_lock;
        if (!config_lock.Acquired()) return Fail(error, std::format("Cannot lock '{}' for reading: {}", PathText(path), config_lock.Error()));
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && !FilePersistence::ReadFileBytes(path, buffer, error)) return false;
        if (ec) return Fail(error, std::format("Unable to inspect '{}' (Windows error {})", PathText(path), ec.value()));
    }

    return LoadBuffer(path, buffer, error);
}

bool SettingsDoc::LoadBuffer(const std::filesystem::path& path, const std::string& buffer, std::string* error)
{
    if (error) error->clear();
    decltype(sections) staged;
    if (!ReadDocument(path, buffer, staged, error)) return false;
    sections = std::move(staged);
    location_on_disk = path;
    return true;
}

bool SettingsDoc::SaveFile(const std::filesystem::path& path, const bool known_changed, std::string* error) const
{
    std::string buffer;
    if (glz::write<pretty_json_opts>(sections, buffer))
        return Fail(error, std::format("Unable to serialize JSON for '{}'", PathText(path)));
    const FilePersistence::ScopedConfigLock config_lock;
    if (!config_lock.Acquired()) return Fail(error, std::format("Cannot lock '{}' for writing: {}", PathText(path), config_lock.Error()));
    std::string unused;
    auto& detail = error ? *error : unused;
    return known_changed ? FilePersistence::AtomicWrite(path, buffer, detail) : FilePersistence::WriteIfChanged(path, buffer, detail);
}

bool SettingsDoc::LoadFolder(const std::filesystem::path& folder, std::string* error)
{
    if (error) error->clear();
    std::vector<std::pair<std::filesystem::path, std::string>> files;
    {
        const FilePersistence::ScopedConfigLock config_lock;
        if (!config_lock.Acquired()) return Fail(error, std::format("Cannot lock '{}' for reading: {}", PathText(folder), config_lock.Error()));
        std::error_code ec;
        const auto folder_exists = std::filesystem::exists(folder, ec);
        if (ec) return Fail(error, std::format("Unable to inspect '{}' (Windows error {})", PathText(folder), ec.value()));
        if (folder_exists) {
            if (!std::filesystem::is_directory(folder, ec)) {
                if (ec) return Fail(error, std::format("Unable to inspect '{}' (Windows error {})", PathText(folder), ec.value()));
                return Fail(error, std::format("Expected a settings directory at '{}'", PathText(folder)));
            }
            for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
                const auto& entry = *it;
                if (!entry.is_regular_file(ec)) {
                    if (ec) return Fail(error, std::format("Unable to inspect '{}' (Windows error {})", PathText(entry.path()), ec.value()));
                    continue;
                }
                if (entry.path().extension() != L".json") continue;
                std::string buffer;
                if (!FilePersistence::ReadFileBytes(entry.path(), buffer, error)) return false;
                files.emplace_back(entry.path(), std::move(buffer));
            }
            if (ec) return Fail(error, std::format("Unable to list '{}' (Windows error {})", PathText(folder), ec.value()));
        }
    }

    decltype(sections) staged;
    for (const auto& [path, buffer] : files) {
        Section section;
        if (!ReadDocument(path, buffer, section, error)) return false;
        staged.insert_or_assign(PathText(path.stem()), std::move(section));
    }
    sections = std::move(staged);
    location_on_disk = folder;
    return true;
}

bool SettingsDoc::SaveFolder(const std::filesystem::path& folder, std::vector<std::string>* errors) const
{
    const auto report = [errors](std::string message) {
        if (errors) errors->push_back(std::move(message));
        return false;
    };
    std::vector<std::pair<std::filesystem::path, std::string>> files;
    files.reserve(sections.size());
    for (const auto& [name, section] : sections) {
        std::string buffer;
        if (glz::write<pretty_json_opts>(section, buffer))
            return report(std::format("Unable to serialize module '{}' to '{}'", name, PathText(folder / SectionFilename(name))));
        files.emplace_back(folder / SectionFilename(name), std::move(buffer));
    }

    const FilePersistence::ScopedConfigLock config_lock;
    if (!config_lock.Acquired()) return report(std::format("Cannot lock '{}' for writing: {}", PathText(folder), config_lock.Error()));
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) return report(std::format("Unable to create settings folder '{}' (Windows error {})", PathText(folder), ec.value()));
    bool ok = true;
    for (const auto& [file, buffer] : files) {
        std::string error;
        if (!FilePersistence::WriteIfChanged(file, buffer, error)) {
            report(std::format("Module '{}': {}", PathText(file.stem()), error));
            ok = false;
        }
    }
    return ok;
}

bool SettingsDoc::GetStruct(const std::string_view section, Section& out) const
{
    const auto* values = FindSection(section);
    if (!values) return false;
    out = *values;
    return true;
}

void SettingsDoc::SetStruct(const std::string_view section, const Section& values)
{
    auto& target = GetOrCreateSection(section);
    for (const auto& [key, raw] : values) target.insert_or_assign(key, raw);
}

bool SettingsDoc::Has(const std::string_view section, const std::string_view key) const
{
    return FindKey(section, key) != nullptr;
}

bool SettingsDoc::HasSection(const std::string_view section) const
{
    return FindSection(section) != nullptr;
}

void SettingsDoc::EraseSection(const std::string_view section)
{
    const auto found = sections.find(SanitiseSection(section));
    if (found != sections.end()) {
        sections.erase(found);
    }
}

void SettingsDoc::EraseKey(const std::string_view section, const std::string_view key)
{
    const auto found = sections.find(SanitiseSection(section));
    if (found == sections.end()) {
        return;
    }
    const auto key_found = found->second.find(key);
    if (key_found != found->second.end()) {
        found->second.erase(key_found);
    }
}

const SettingsDoc::Section* SettingsDoc::FindSection(const std::string_view section) const
{
    const auto found = sections.find(SanitiseSection(section));
    return found != sections.end() ? &found->second : nullptr;
}

const glz::raw_json* SettingsDoc::FindKey(const std::string_view section, const std::string_view key) const
{
    const auto* sec = FindSection(section);
    if (!sec) {
        return nullptr;
    }
    const auto found = sec->find(key);
    return found != sec->end() ? &found->second : nullptr;
}

SettingsDoc::Section& SettingsDoc::GetOrCreateSection(const std::string_view section)
{
    std::string name = SanitiseSection(section);
    const auto found = sections.find(name);
    if (found != sections.end()) {
        return found->second;
    }
    return sections.emplace(std::move(name), Section{}).first->second;
}
