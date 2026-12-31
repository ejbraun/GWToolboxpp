#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MemoryMgr.h>

#include <Modules/ToSSettings.h>
#include <Utils/SettingsDoc.h>

void ToSSettings::Initialize()
{
    ToolboxModule::Initialize();
    // Run before alias expansion as well as GWCA's command dispatch.
    GW::UI::RegisterUIMessageCallback(&chat_entry, GW::UI::UIMessage::kSendChatMessage,
        [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
            if (status->blocked || background_commands.load()) return;
            const auto* packet = static_cast<GW::UI::UIPacket::kSendChatMessage*>(wparam);
            if (!packet || !packet->message || GW::Chat::GetChannel(*packet->message) != GW::Chat::CHANNEL_COMMAND) return;
            const auto window = GW::MemoryMgr::GetGWWindowHandle();
            if (!window || window != GetForegroundWindow()) status->blocked = true;
        }, -0x9000);
}

void ToSSettings::Terminate()
{
    GW::UI::RemoveUIMessageCallback(&chat_entry);
#ifdef GWCA_NATIVE
    GW::Agents::SetAllowHiddenNpcTargeting(false);
#endif
    ToolboxModule::Terminate();
}

void ToSSettings::ApplySettings()
{
    background_commands = settings.enable_tas_functionality && settings.allow_background_commands;
    const auto allow_multiple = settings.enable_tas_functionality && settings.allow_multiple_skills;
    if (multiple_skills.exchange(allow_multiple) && !allow_multiple) reset_skill_queue = true;
    raw_dialogs = settings.enable_tas_functionality && settings.enable_raw_dialogs;
    combat_dialogs = settings.enable_dialogs_in_combat;
    remote_chests = settings.enable_remote_chest_opening;
#ifdef GWCA_NATIVE
    GW::Agents::SetAllowHiddenNpcTargeting(settings.enable_tas_functionality && settings.allow_targeting_hidden_npcs);
#endif
}

void ToSSettings::LoadSettings(SettingsDoc& doc, ToolboxIni* legacy)
{
    ToolboxModule::LoadSettings(doc, legacy);
    settings = {};
    if (!doc.GetStruct(Name(), settings)) settings = {};
    ApplySettings();
}

void ToSSettings::SaveSettings(SettingsDoc& doc)
{
    ToolboxModule::SaveSettings(doc);
    doc.SetStruct(Name(), settings);
}

void ToSSettings::DrawSettingsInternal()
{
    auto changed = ImGui::Checkbox("Enable TAS functionality", &settings.enable_tas_functionality);
    ImGui::BeginDisabled(!settings.enable_tas_functionality);
    changed |= ImGui::Checkbox("Allow chat commands to be used while GW is not in focus", &settings.allow_background_commands);
    changed |= ImGui::Checkbox("Allow multiple skills to be used with /useskill", &settings.allow_multiple_skills);
    changed |= ImGui::Checkbox("Allow targeting of hidden NPCs", &settings.allow_targeting_hidden_npcs);
    changed |= ImGui::Checkbox("Enable raw dialogs", &settings.enable_raw_dialogs);
    changed |= ImGui::Checkbox("Enable dialogs to be sent in combat", &settings.enable_dialogs_in_combat);
    changed |= ImGui::Checkbox("Enable remote chest opening", &settings.enable_remote_chest_opening);
    ImGui::EndDisabled();
    if (changed) ApplySettings();
}
