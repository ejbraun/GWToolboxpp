#pragma once

#include <atomic>
#include <ToolboxModule.h>

class ToSSettings final : public ToolboxModule {
    ToSSettings() = default;

    struct Settings {
        bool enable_tas_functionality = false;
        bool allow_background_commands = false;
        bool allow_multiple_skills = false;
        bool allow_targeting_hidden_npcs = false;
        bool enable_raw_dialogs = false;
        bool enable_dialogs_in_combat = false;
        bool enable_remote_chest_opening = false;
    } settings;

    GW::HookEntry chat_entry;
    std::atomic_bool background_commands{false};
    std::atomic_bool multiple_skills{false};
    std::atomic_bool reset_skill_queue{false};
    std::atomic_bool raw_dialogs{false};
    std::atomic_bool combat_dialogs{false};
    std::atomic_bool remote_chests{false};
    void ApplySettings();

public:
    static ToSSettings& Instance()
    {
        static ToSSettings instance;
        return instance;
    }

    [[nodiscard]] const char* Name() const override { return "ToS"; }
    [[nodiscard]] const char* Icon() const override { return ICON_FA_LOCK; }
    [[nodiscard]] bool AllowsMultipleSkills() const { return multiple_skills.load(); }

    bool ConsumeSkillQueueReset() { return reset_skill_queue.exchange(false); }
    [[nodiscard]] bool AllowsRawDialogs() const { return raw_dialogs.load(); }
    [[nodiscard]] bool AllowsDialogsInCombat() const { return AllowsRawDialogs() && combat_dialogs.load(); }
    [[nodiscard]] bool AllowsRemoteChests() const { return AllowsDialogsInCombat() && remote_chests.load(); }

    void Initialize() override;
    void Terminate() override;
    void LoadSettings(SettingsDoc& doc, ToolboxIni* legacy) override;
    void SaveSettings(SettingsDoc& doc) override;
    void DrawSettingsInternal() override;
};
