#include "HeartbeatPlugin.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/Managers/MapMgr.h>

#include <atomic>

namespace {
    struct Heartbeat {
        static constexpr uint32_t interval = 3000;
        uint32_t offset = 1000;
        int frozen = -1;

        int Remaining(const uint32_t now) const
        {
            if (frozen >= 0) return frozen;
            return static_cast<int>((offset + interval - now % interval) % interval);
        }
    };

    std::atomic<Heartbeat> heartbeat{};
}

void HeartbeatPlugin::Initialize()
{
    Parent::Initialize();
    heartbeat.store({});
    // Capture the tick before auto-return can start loading the outpost.
    GW::UI::RegisterUIMessageCallback(&defeat_entry, GW::UI::UIMessage::kPartyDefeated,
        [](GW::HookStatus* status, GW::UI::UIMessage, void*, void*) {
            auto state = heartbeat.load();
            if (status->blocked || state.frozen < 0 || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable) return;
            const auto tick = GW::Map::GetInstanceTime() % Heartbeat::interval;
            heartbeat.compare_exchange_strong(state, Heartbeat{tick});
        }, -0x9000);
}

void HeartbeatPlugin::SignalTerminate()
{
    GW::UI::RemoveUIMessageCallback(&defeat_entry);
    Parent::SignalTerminate();
}

void HeartbeatPlugin::LoadSettings(SettingsDoc& doc, ToolboxIni* legacy)
{
    Parent::LoadSettings(doc, legacy);
    LoadSetting("green_min", green_min);
    LoadSetting("green_max", green_max);
    LoadSetting("show_sync_button", show_sync);
    LoadSetting("show_reset_button", show_reset);
    green_min = std::clamp(green_min, 0.f, 3.f);
    green_max = std::clamp(green_max, green_min, 3.f);
}

void HeartbeatPlugin::SaveSettings(SettingsDoc& doc)
{
    SaveSetting("green_min", green_min);
    SaveSetting("green_max", green_max);
    SaveSetting("show_sync_button", show_sync);
    SaveSetting("show_reset_button", show_reset);
    Parent::SaveSettings(doc);
}

void HeartbeatPlugin::DrawSettingsInternal()
{
    ImGui::DragFloatRange2("Green range (seconds)", &green_min, &green_max, 0.01f, 0.f, 3.f, "%.2f", "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::TextDisabled("The timer is red outside this range.");
    ImGui::Checkbox("Show Sync Button", &show_sync);
    ImGui::Checkbox("Show Reset Button", &show_reset);
    ImGui::TextWrapped("Sync pauses the countdown until your party is defeated. The next three-second cycle starts at that moment.");
}

void HeartbeatPlugin::Draw(IDirect3DDevice9*)
{
    if (!visible || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable || !GW::Map::GetIsMapLoaded()) return;
    const auto now = GW::Map::GetInstanceTime();
    if (now < 1000u) return;

    auto state = heartbeat.load();
    const auto remaining = state.Remaining(now);
    const auto seconds = remaining / 1000.f;
    const auto green = seconds >= green_min && seconds <= green_max;
    const auto color = green ? ImVec4(0.f, 1.f, 0.f, 1.f) : ImVec4(1.f, 0.f, 0.f, 1.f);
    ImGui::SetNextWindowSize(ImVec2(144.f, 118.f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({116.f, 94.f}, {FLT_MAX, FLT_MAX});
    if (ImGui::Begin(Name(), GetVisiblePtr(), GetWinFlags(ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar))) {
        ImGui::PushFont(nullptr, 20.f);
        ImGui::TextUnformatted(state.frozen >= 0 ? "Syncing..." : "Heartbeat");
        ImGui::PopFont();
        const auto pos = ImGui::GetCursorPos();
        const auto has_buttons = show_sync || show_reset;
        const auto available = ImGui::GetContentRegionAvail();
        const auto height = std::clamp(std::min(available.y, available.x / (has_buttons ? 2.15f : 1.5f)), 32.f, 128.f);
        ImGui::PushFont(nullptr, height);
        const auto width = ImGui::CalcTextSize("0.0").x;
        ImGui::SetCursorPos({pos.x + 2.f, pos.y + 2.f});
        ImGui::TextColored({0.f, 0.f, 0.f, 1.f}, "%.1f", seconds);
        ImGui::SetCursorPos(pos);
        ImGui::TextColored(color, "%.1f", seconds);
        ImGui::PopFont();
        if (has_buttons) {
            const auto side = std::clamp((height - 2.f) * 0.5f, 16.f, 32.f);
            const auto x = pos.x + width + ImGui::GetStyle().ItemInnerSpacing.x;
            const auto count = show_sync && show_reset ? 2.f : 1.f;
            auto y = pos.y + (height - count * side - (count - 1.f) * 2.f) * 0.5f;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.f, 0.f));
            if (show_sync) {
                ImGui::SetCursorPos({x, y});
                if (ImGui::Button(ICON_FA_SYNC, {side, side})) {
                    const auto frozen = state.frozen >= 0 ? -1 : remaining;
                    heartbeat.compare_exchange_strong(state, Heartbeat{state.offset, frozen});
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sync Drift");
                y += side + 2.f;
            }
            if (show_reset) {
                ImGui::SetCursorPos({x, y});
                if (ImGui::Button(ICON_FA_HISTORY, {side, side})) heartbeat.store({});
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reset to default interval");
            }
            ImGui::PopStyleVar();
        }
    }
    ImGui::End();
}
