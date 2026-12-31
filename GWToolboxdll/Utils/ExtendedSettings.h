#pragma once

#include <filesystem>
#include <memory>
#include <string_view>

class SettingsDoc;
class ToolboxIni;

namespace ExtendedSettings {
    struct BatchState;
    class Batch {
    public:
        enum class Mode { Load, Save };
        explicit Batch(Mode mode);
        ~Batch();
        // Nested module saves join their caller. Only the outermost commit publishes changes.
        [[nodiscard]] bool Commit();

    private:
        std::unique_ptr<BatchState> state;
    };

    using OnSaved = void (*)(const char* name, const SettingsDoc& saved);
    bool LoadProfile(SettingsDoc& profile);
    bool SaveProfile(const SettingsDoc& profile);
    void StripProfile(SettingsDoc& profile);
    bool CopyProfile(const std::filesystem::path& source, const std::filesystem::path& destination);
    bool Load(const std::filesystem::path& plugins, std::string_view name, SettingsDoc& settings, ToolboxIni& legacy);
    bool Save(std::string_view name, const SettingsDoc& settings, OnSaved on_saved = nullptr);
    void CancelSave();
    bool InitiallyEnabled(const std::filesystem::path& plugins, std::string_view id);
}
