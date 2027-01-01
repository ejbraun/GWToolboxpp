#include "PartyReorder.h"

#include <PluginUtils.h>
#include <Modules/PartyWindowModule.h>
#include <Utils/GuiUtils.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Player.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>

#include <cstring>

PartyReorder* PartyReorder::active_instance_ = nullptr;

namespace {
    constexpr std::string_view StartMessage =
        "Reordering! (Enable Party Settings -> \"Automatically accept party invitations when ticked\" for fast reordering)";
    constexpr std::string_view ReadyMessage = "Party ready! All players ticked.";

    int ResizeString(ImGuiInputTextCallbackData* data)
    {
        if (data->EventFlag != ImGuiInputTextFlags_CallbackResize) {
            return 0;
        }
        const auto value = static_cast<std::string*>(data->UserData);
        value->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = value->data();
        return 0;
    }

    bool InputString(const char* label, std::string& value)
    {
        if (value.capacity() < 64) {
            value.reserve(64);
        }
        const auto changed = ImGui::InputText(
            label,
            value.data(),
            value.capacity() + 1,
            ImGuiInputTextFlags_CallbackResize,
            ResizeString,
            &value);
        value.resize(std::strlen(value.c_str()));
        return changed;
    }

    const char* ProfessionName(const uint8_t profession)
    {
        using GW::Constants::Profession;
        if (profession > static_cast<uint8_t>(Profession::Dervish)) {
            return "?";
        }
        return GW::Constants::GetProfessionAcronym(static_cast<Profession>(profession));
    }

    bool ProfessionCombo(const char* label, uint8_t& profession, const bool allow_any)
    {
        auto changed = false;
        const auto preview = !profession && allow_any ? "*" : ProfessionName(profession);
        if (ImGui::BeginCombo(label, preview)) {
            const auto first = allow_any ? 0 : 1;
            for (auto value = first; value <= 10; ++value) {
                const auto selected = profession == value;
                const auto name = value == 0 && allow_any ? "*" : ProfessionName(static_cast<uint8_t>(value));
                if (ImGui::Selectable(name, selected)) {
                    profession = static_cast<uint8_t>(value);
                    changed = true;
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        return changed;
    }

    PartyReorder::ProfessionSlot Slot(const GW::Constants::Profession primary, const GW::Constants::Profession secondary, const char* label)
    {
        return {static_cast<uint8_t>(primary), static_cast<uint8_t>(secondary), label};
    }

    std::string SlotText(const PartyReorder::ProfessionSlot& slot)
    {
        auto value = std::string(ProfessionName(slot.primary));
        value += '/';
        value += slot.secondary ? ProfessionName(slot.secondary) : "*";
        if (!slot.label.empty()) {
            value += " - " + slot.label;
        }
        return value;
    }

    void LocalMessage(const std::string& message)
    {
        const auto wide = PluginUtils::StringToWString(message);
        GW::Chat::WriteChat(GW::Chat::Channel::CHANNEL_GWCA1, wide.c_str());
    }
}

PartyReorder::PartyReorder()
{
    can_close = true;
    can_show_in_main_window = true;
    sequences_ = DefaultSequences();
}

std::vector<PartyReorder::Sequence> PartyReorder::DefaultSequences()
{
    using P = GW::Constants::Profession;
    return {
        {"BogSC", {0x27e}, {Slot(P::Assassin, P::Warrior, "Tank")}},
        {"DoA", {0x1da}, {
            Slot(P::Assassin, P::Warrior, "Main Tank"),
            Slot(P::Mesmer, P::Paragon, "VoR"),
            Slot(P::Mesmer, P::None, ""),
            Slot(P::Mesmer, P::None, ""),
            Slot(P::Mesmer, P::Ritualist, "MLK"),
            Slot(P::Monk, P::Ranger, "UA"),
            Slot(P::Elementalist, P::Monk, "Emo"),
        }},
        {"DoA IT", {0x1da}, {
            Slot(P::Assassin, P::Warrior, "Main Tank"),
            Slot(P::Mesmer, P::Paragon, "VoR"),
            Slot(P::Mesmer, P::None, ""),
            Slot(P::Mesmer, P::None, ""),
            Slot(P::Mesmer, P::Ritualist, "MLK"),
            Slot(P::Mesmer, P::Monk, "Memo"),
            Slot(P::Elementalist, P::Monk, "Emo"),
        }},
        {"KathSC", {0x288}, {Slot(P::Assassin, P::Necromancer, "Gater")}},
        {"RragarSC", {0x288}, {
            Slot(P::Assassin, P::None, "Gater"),
            Slot(P::Assassin, P::Elementalist, "Tank"),
        }},
        {"SooSC", {0x270}, {
            Slot(P::Assassin, P::Necromancer, "Gater"),
            Slot(P::Assassin, P::Paragon, "Tank"),
        }},
        {"SooSC with Rit", {0x270}, {
            Slot(P::Dervish, P::None, "Derv"),
            Slot(P::Ritualist, P::Ranger, "Rit"),
            Slot(P::Assassin, P::Necromancer, "Gater"),
            Slot(P::Assassin, P::Paragon, "Tank"),
        }},
        {"UWSC", {0x8a, 0x359, 0x189, 0x11c}, {}, true},
    };
}

void PartyReorder::Initialize(
    ImGuiContext* context, const ImGuiAllocFns allocator_fns, const HMODULE toolbox_dll)
{
    ToolboxUIPlugin::Initialize(context, allocator_fns, toolbox_dll);
    terminating_ = false;
    active_instance_ = this;
    GW::Chat::CreateCommand(&chat_command_hook_, L"reorder", ChatCommand);
    ready_notified_ = ticked_notified_ = false;
    last_party_signature_ = 0;
    SetStatus("Idle");
}

void PartyReorder::SignalTerminate()
{
    terminating_ = true;
    GW::Chat::DeleteCommand(&chat_command_hook_, L"reorder");
    if (active_instance_ == this) {
        active_instance_ = nullptr;
    }
    preview_.reset();
    running_ = operation_pending_ = false;
    ToolboxUIPlugin::SignalTerminate();
}

void PartyReorder::Terminate()
{
    ToolboxUIPlugin::Terminate();
}

void PartyReorder::ChatCommand(
    GW::HookStatus* status, const wchar_t*, const int argc, const LPWSTR* argv)
{
    if (!active_instance_ || !active_instance_->enable_chat_command_) {
        status->blocked = false;
        return;
    }
    auto requested_name = std::wstring{};
    for (auto index = 1; index < argc; ++index) {
        if (!argv[index] || !*argv[index]) continue;
        if (!requested_name.empty()) requested_name += L' ';
        requested_name += argv[index];
    }
    active_instance_->StartBestSequence(requested_name);
}

std::vector<PartyReorder::Member> PartyReorder::PartyMembers()
{
    std::vector<Member> result;
    const auto party = GW::PartyMgr::GetPartyInfo();
    if (!party || !party->players.valid() || party->heroes.size() || party->henchmen.size()) return {};
    result.reserve(party->players.size());
    for (const auto& member : party->players) {
        if (!member.connected() || !member.login_number) return {};
        const auto player = GW::PlayerMgr::GetPlayerByID(member.login_number);
        const auto name = GW::Agents::GetPlayerNameByLoginNumber(member.login_number);
        if (!player || !name || !*name) return {};
        result.push_back({
            .login_number = member.login_number,
            .primary = static_cast<uint8_t>(player->primary),
            .secondary = static_cast<uint8_t>(player->secondary),
            .name = name,
        });
    }
    return result;
}

bool PartyReorder::IsSequenceForCurrentMap(const Sequence& sequence) const
{
    const auto map_id = static_cast<uint32_t>(GW::Map::GetMapID());
    return sequence.map_ids.empty() || std::ranges::contains(sequence.map_ids, map_id);
}

void PartyReorder::StartBestSequence(const std::wstring& requested_name)
{
    if (IsReordering()) {
        SetStatus("A party reorder is already running", true);
        return;
    }
    preview_.reset();
    if (!requested_name.empty()) {
        const auto requested = PluginUtils::ToLower(PluginUtils::WStringToString(requested_name));
        auto found = std::ranges::find_if(sequences_, [&](const Sequence& sequence) {
            return PluginUtils::ToLower(sequence.name) == requested;
        });
        if (found == sequences_.end() && requested == "uwsc 6-man") {
            found = std::ranges::find(sequences_, true, &Sequence::underworld);
        }
        if (found != sequences_.end()) {
            PreviewSequence(static_cast<size_t>(found - sequences_.begin()));
            return;
        }
        if (requested == "manual") {
            PreviewSequence(std::nullopt);
            return;
        }
        SetStatus("Unknown reorder sequence: " + PluginUtils::WStringToString(requested_name), true);
        return;
    }
    const auto members = PartyMembers();
    std::vector<size_t> available;
    for (auto index = size_t{0}; index < sequences_.size(); ++index) {
        if (!IsSequenceForCurrentMap(sequences_[index])) continue;
        const auto plan = AssignSlots(sequences_[index], members);
        if (plan && !plan->manual) available.push_back(index);
    }
    if (available.empty()) {
        PreviewSequence(std::nullopt);
    }
    else if (available.size() > 1) {
        SetStatus("Multiple sequences are available. Use /reorder [sequence name] or /reorder manual.", true);
    }
    else {
        PreviewSequence(available.front());
    }
}

void PartyReorder::PreviewSequence(const std::optional<size_t> sequence_index, const bool ignore_map)
{
    if (IsReordering() || active_instance_ != this) return;
    preview_.reset();
    if (sequence_index && *sequence_index >= sequences_.size()) {
        SetStatus("No reorder sequence configured", true);
        return;
    }
    if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost || !GW::Map::GetIsMapLoaded()) {
        SetStatus("Party can only be reordered in an outpost", true);
        return;
    }
    if (!GW::PartyMgr::GetIsLeader()) {
        SetStatus("You must be the party leader", true);
        return;
    }
    const auto* sequence = sequence_index ? &sequences_[*sequence_index] : nullptr;
    if (sequence && !ignore_map && !IsSequenceForCurrentMap(*sequence)) {
        SetStatus("This sequence is not configured for the current outpost", true);
        return;
    }
    const auto party = GW::PartyMgr::GetPartyInfo();
    auto members = PartyMembers();
    if (!party || members.empty() || members.front().login_number != GW::PlayerMgr::GetPlayerNumber()) {
        SetStatus("All players must be connected. Remove heroes and henchmen first.", true);
        return;
    }
    if (members.size() < 2) {
        SetStatus("Invite at least one other player before reordering.", true);
        return;
    }

    auto& preview = preview_.emplace();
    std::string message = "Review the order before starting.";
    size_t missing = 0;
    auto plan = sequence ? AssignSlots(*sequence, members, &missing) : std::nullopt;
    if (sequence) {
        selected_sequence_ = *sequence_index;
        preview.sequence = *sequence;
        if (!plan) {
            if (sequence->SupportsUnderworld()) {
                message = "UWSC role detection requires 4 to 8 players. Choose the order manually.";
            }
            else if (sequence->slots.empty()) {
                message = "No slots configured. Choose the order manually.";
            }
            else if (members.size() <= sequence->slots.size()) {
                message = std::format("This sequence needs at least {} players including the leader.", sequence->slots.size() + 1);
            }
            else {
                message = std::format("No available player for slot {} ({}).", missing + 1, SlotText(sequence->slots[missing]));
            }
        }
        else if (plan->manual) {
            message = "Underworld roles are incomplete or ambiguous. Choose the order manually.";
        }
        else if (!sequence->underworld && plan->used_underworld_roles) {
            message = "Saved slots did not match. Review the Underworld roles before starting.";
        }
    }
    preview.members = std::move(members);
    preview.plan = plan ? std::move(*plan) : PartyOrder::ManualOrder(preview.members.size());
    preview.schedule = PartyOrder::ScheduleMoves(preview.plan);
    preview.map_id = static_cast<uint32_t>(GW::Map::GetMapID());
    preview.party_id = party->party_id;
    *GetVisiblePtr() = true;
    SetStatus(std::move(message));
}

void PartyReorder::CancelReorder(const std::string& reason)
{
    preview_.reset();
    running_ = operation_pending_ = false;
    SetStatus("Reorder cancelled. " + reason, true);
}

void PartyReorder::AdvanceReorder()
{
    using PartyOrder::Action;
    if (!preview_) return;
    const auto& preview = *preview_;
    if (!GW::Map::GetIsMapLoaded() || static_cast<uint32_t>(GW::Map::GetMapID()) != preview.map_id
        || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) {
        CancelReorder("The instance changed.");
        return;
    }
    if (preview.sequence && (!running_ || (!reorder_index_ && !operation_pending_))
        && (selected_sequence_ >= sequences_.size() || sequences_[selected_sequence_] != *preview.sequence)) {
        CancelReorder("Sequence changed. Preview the new order.");
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!running_) {
        if (now < next_action_at_) return;
        next_action_at_ = now + std::chrono::milliseconds(500);
        const auto party = GW::PartyMgr::GetPartyInfo();
        if (!party || party->party_id != preview.party_id || !GW::PartyMgr::GetIsLeader() || PartyMembers() != preview.members) {
            CancelReorder("Party changed. Preview the new order.");
        }
        return;
    }

    const auto& schedule = preview.schedule;
    const auto& step = schedule.steps[reorder_index_];
    const auto& member = preview.members[step.player];
    const auto party = GW::PartyMgr::GetPartyInfo();
    const auto timeout = std::chrono::milliseconds(reorder_timeout_);
    if (!party && operation_pending_ && now - operation_started_ < timeout) return;
    if (!party || party->heroes.size() || party->henchmen.size() || preview.members[0].login_number != GW::PlayerMgr::GetPlayerNumber()) {
        CancelReorder("Party or character changed.");
        return;
    }
    const auto members = PartyMembers();
    const auto is_leader = GW::PartyMgr::GetIsLeader();
    if ((step.action == Action::Kick || step.action == Action::Invite)
        && (party->party_id != preview.party_id || (!members.empty() && !is_leader))) {
        CancelReorder("The party or leader changed.");
        return;
    }
    if (operation_pending_ && PartyOrder::Matches(preview.members, members, step.after)) {
        operation_pending_ = false;
        next_action_at_ = now + std::chrono::milliseconds(action_delay_);
        if (++reorder_index_ < schedule.steps.size()) return;
        if (schedule.NeedsFollowup()) {
            const auto leader = PluginUtils::WStringToString(preview.members[step.player].name);
            SetStatus("Rejoined. " + leader + " now leads and can finish the remaining order.");
        }
        else {
            SetStatus("Party reorder complete!");
        }
        LocalMessage(status_);
        running_ = false;
        preview_.reset();
        return;
    }

    if (operation_pending_ && now - operation_started_ >= timeout) {
        CancelReorder("Timed out waiting for " + PluginUtils::WStringToString(member.name) + ".");
        return;
    }
    if (operation_pending_ && members.empty()) return;
    const auto& before = reorder_index_ ? schedule.steps[reorder_index_ - 1].after : schedule.original;
    if (!is_leader || (step.action != Action::Rejoin && party->party_id != preview.party_id)
        || !PartyOrder::Matches(preview.members, members, before)) {
        CancelReorder("The roster, professions or leadership changed. Check the party before trying again.");
        return;
    }
    if (operation_pending_ || now < next_action_at_) return;

    // SCTools updates on the game thread. Dispatch only after validating the exact preceding roster.
    if (!reorder_index_ && send_chat_message_on_start_) {
        const auto wide = PluginUtils::StringToWString(std::string(StartMessage));
        GW::Chat::SendChat('#', wide.c_str());
    }
    const auto name = PluginUtils::WStringToString(member.name);
    bool sent = false;
    switch (step.action) {
        case Action::Kick:
            SetStatus("Removing " + name + "...");
            sent = GW::PartyMgr::KickPlayer(member.login_number);
            break;
        case Action::Leave:
            SetStatus("Leaving to rejoin at your selected position...");
            sent = GW::PartyMgr::LeaveParty();
            break;
        case Action::Invite:
        case Action::Rejoin: {
            const auto current_name = GW::Agents::GetPlayerNameByLoginNumber(member.login_number);
            if (!current_name || member.name != current_name) {
                CancelReorder(name + " is no longer available.");
                return;
            }
            const auto& aliases = PartyWindowModule::Instance().GetAliasedPlayerNames();
            const auto alias = aliases.find(member.name);
            SetStatus((step.action == Action::Rejoin ? "Requesting to rejoin " : "Inviting ") + name + "...");
            sent = GW::PartyMgr::InvitePlayer(alias == aliases.end() ? member.name.c_str() : alias->second.c_str());
            break;
        }
    }
    if (!sent) {
        CancelReorder("The game could not send the requested party action.");
        return;
    }
    operation_pending_ = true;
    operation_started_ = now;
}

bool PartyReorder::IsPartyReady(std::vector<std::string>* available) const
{
    if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost
        || !GW::Map::GetIsMapLoaded()
        || !GW::PartyMgr::GetIsLeader()) {
        return false;
    }
    const auto party = GW::PartyMgr::GetPartyInfo();
    const auto map = GW::Map::GetMapInfo();
    if (!party || !map || !party->players.valid()) return false;
    const auto members = PartyMembers();
    if (members.empty()) return false;
    auto found = false;
    for (const auto& sequence : sequences_) {
        if ((!sequence.SupportsUnderworld() && members.size() != map->max_party_size) || !IsSequenceForCurrentMap(sequence)) continue;
        const auto plan = AssignSlots(sequence, members);
        if (!plan || plan->manual) continue;
        found = true;
        if (available) {
            available->push_back(sequence.name);
        }
    }
    return found;
}

void PartyReorder::UpdateNotifications()
{
    const auto party = GW::PartyMgr::GetPartyInfo();
    auto signature = size_t{0};
    if (party && party->players.valid()) {
        for (const auto& member : party->players) {
            const auto member_signature = std::hash<uint32_t>{}(
                member.login_number + 0x9e3779b9u + (member.state << 16));
            signature ^= member_signature + 0x9e3779b9u + (signature << 6) + (signature >> 2);
        }
        signature ^= std::hash<size_t>{}(party->players.size())
            + 0x9e3779b9u + (signature << 6) + (signature >> 2);
    }
    if (signature != last_party_signature_) {
        last_party_signature_ = signature;
        ready_notified_ = false;
        ticked_notified_ = false;
    }
    if (send_notification_when_ready_ && !ready_notified_) {
        std::vector<std::string> available;
        if (IsPartyReady(&available)) {
            auto message = std::string("Party ready for reorder. Available: ");
            for (auto index = size_t{0}; index < available.size(); ++index) {
                if (index) message += ", ";
                message += available[index];
            }
            LocalMessage(message);
            ready_notified_ = true;
        }
    }
    const auto all_ticked = party && party->players.size() > 1 && GW::PartyMgr::GetIsPartyTicked();
    if (!all_ticked) {
        ticked_notified_ = false;
        return;
    }
    if (ticked_notified_) {
        return;
    }
    if (send_notification_when_all_ticked_) {
        LocalMessage("Party is fully ticked");
    }
    if (send_ready_message_) {
        const auto wide = PluginUtils::StringToWString(std::string(ReadyMessage));
        GW::Chat::SendChat('#', wide.c_str());
    }
    ticked_notified_ = true;
}

void PartyReorder::Update(float)
{
    if (terminating_) {
        return;
    }
    AdvanceReorder();
    if (preview_ || (!send_notification_when_ready_ && !send_notification_when_all_ticked_ && !send_ready_message_)) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < next_notification_at_) return;
    next_notification_at_ = now + std::chrono::milliseconds(500);
    UpdateNotifications();
}

void PartyReorder::SetStatus(std::string status, const bool error)
{
    status_ = std::move(status);
    status_is_error_ = error;
    if (error) {
        LocalMessage(status_);
    }
}

void PartyReorder::DrawPreview()
{
    auto& preview = *preview_;
    auto& plan = preview.plan;
    auto& schedule = preview.schedule;
    const auto& members = preview.members;
    const auto name = [&](const size_t i) { return PluginUtils::WStringToString(members[i].name); };
    ImGui::SeparatorText(preview.sequence ? preview.sequence->name.c_str() : "Manual order");
    if (!plan.manual && ImGui::SmallButton("Choose manually")) {
        plan = PartyOrder::ManualOrder(members.size());
        schedule = PartyOrder::ScheduleMoves(plan);
        SetStatus("Review the order before starting.");
    }
    if (plan.manual) {
        ImGui::TextUnformatted("Move players to the bottom in the order you pick them.");
        ImGui::TextDisabled("Keep restores a player to the top group. The leader stays first.");
    }
    if (plan.lab_candidates.size() > 1) {
        const auto selected = std::ranges::find(members, plan.lab_login, &Member::login_number);
        const auto title = selected == members.end() ? std::string("Choose a Me/E") : PluginUtils::WStringToString(selected->name);
        if (ImGui::BeginCombo("Lab Tank", title.c_str())) {
            auto login = plan.lab_login;
            for (const auto i : plan.lab_candidates) {
                if (ImGui::Selectable(name(i).c_str(), members[i].login_number == login)) login = members[i].login_number;
            }
            ImGui::EndCombo();
            if (login != plan.lab_login) {
                plan = PartyOrder::Underworld(members, login);
                schedule = PartyOrder::ScheduleMoves(plan);
            }
        }
    }
    if (!plan.NeedsLabTank()) {
        const auto draw_member = [&](const size_t i) {
            const auto& player = members[i];
            const auto& label = plan.labels[i];
            ImGui::Text("%s  %s/%s%s%s%s", name(i).c_str(), ProfessionName(player.primary), ProfessionName(player.secondary),
                        label.empty() ? "" : "  ", label.c_str(), i == 0 ? "  (you)" : "");
        };
        std::optional<size_t> move, keep;
        if (!plan.fixed.empty()) ImGui::TextDisabled("Staying at the top");
        for (size_t i = 0; i < plan.fixed.size(); ++i) {
            ImGui::TextDisabled("%zu.", i + 1);
            ImGui::SameLine();
            if (plan.manual && plan.fixed[i] != 0) {
                ImGui::PushID(static_cast<int>(plan.fixed[i]));
                if (ImGui::SmallButton("Move")) move = plan.fixed[i];
                ImGui::PopID();
                ImGui::SameLine();
            }
            draw_member(plan.fixed[i]);
        }
        if (!plan.movable.empty()) ImGui::TextDisabled("Proposed order · use arrows or drag to change");
        const auto spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        for (size_t i = 0; i < plan.movable.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TextDisabled("%zu.", plan.fixed.size() + i + 1);
            ImGui::SameLine();
            if (plan.manual) {
                if (ImGui::SmallButton("Keep")) keep = plan.movable[i];
                ImGui::SameLine();
            }
            if (GuiUtils::ReorderButtons(plan.movable, i, plan.movable.size(), ImGui::GetFrameHeight(), spacing, "PARTY_REORDER_ROW")) {
                schedule = PartyOrder::ScheduleMoves(plan);
            }
            draw_member(plan.movable[i]);
            ImGui::PopID();
        }

        if (move || keep) {
            plan.SelectMember(move ? *move : *keep, move.has_value());
            schedule = PartyOrder::ScheduleMoves(plan);
        }
        else if (schedule.steps.empty()) {
            ImGui::TextDisabled(plan.manual && plan.movable.empty() ? "Choose players to move." : "The party is already in this order.");
        }
        else {
            const auto count = schedule.steps.size() / 2 - (schedule.Handoff() ? 1 : 0);
            ImGui::Text("Players to remove and re-invite individually: %zu", count);
            if (schedule.Handoff()) {
                const auto& last = schedule.steps.back();
                ImGui::TextColored({1.f, .8f, .3f, 1.f}, "You will leave and request to rejoin %s.", name(last.player).c_str());
                ImGui::TextUnformatted("The new leader must accept the request.");
                if (schedule.NeedsFollowup()) {
                    ImGui::TextUnformatted("The next leader must finish the order. After rejoining:");
                    for (const auto i : last.after) {
                        ImGui::BulletText("%s", name(i).c_str());
                    }
                }
            }
            if (ImGui::Button(schedule.Handoff() ? "Reorder and rejoin" : "Reorder Party")) {
                running_ = true;
                operation_pending_ = false;
                reorder_index_ = 0;
                next_action_at_ = std::chrono::steady_clock::now();
                SetStatus("Checking the party...");
            }
            ImGui::SameLine();
        }
    }
    if (ImGui::Button("Back")) {
        preview_.reset();
        SetStatus("Idle");
    }
}

void PartyReorder::Draw(IDirect3DDevice9*)
{
    const auto flags = GetWinFlags(auto_height_ ? ImGuiWindowFlags_AlwaysAutoResize : ImGuiWindowFlags_None);
    const auto open = show_closebutton ? GetVisiblePtr() : nullptr;
    if (ImGui::Begin(Name(), open, flags)) {
        if (IsReordering()) {
            if (ImGui::Button("Cancel")) CancelReorder("Check for outstanding invitations.");
            ImGui::SameLine();
            ImGui::TextDisabled("Stops future actions only.");
        }
        else if (preview_) {
            DrawPreview();
        }
        else if (sequences_.empty()) {
            ImGui::TextDisabled("No reorder sequence configured");
        }
        else {
            selected_sequence_ = std::min(selected_sequence_, sequences_.size() - 1);
            if (!IsSequenceForCurrentMap(sequences_[selected_sequence_])) {
                const auto applicable = std::ranges::find_if(sequences_, [this](const auto& sequence) { return IsSequenceForCurrentMap(sequence); });
                if (applicable != sequences_.end()) selected_sequence_ = static_cast<size_t>(applicable - sequences_.begin());
            }
            if (ImGui::BeginCombo("Sequence", sequences_[selected_sequence_].name.c_str())) {
                for (size_t index = 0; index < sequences_.size(); ++index) {
                    const auto applicable = IsSequenceForCurrentMap(sequences_[index]);
                    ImGui::BeginDisabled(!applicable);
                    const auto selected = selected_sequence_ == index;
                    if (ImGui::Selectable(sequences_[index].name.c_str(), selected)) selected_sequence_ = index;
                    if (selected) ImGui::SetItemDefaultFocus();
                    ImGui::EndDisabled();
                }
                ImGui::EndCombo();
            }
            const auto& sequence = sequences_[selected_sequence_];
            if (sequence.underworld) {
                ImGui::TextUnformatted("7-8   Spiker > Offdamage > Lab Tank > Emo");
                ImGui::TextUnformatted("4-6   Optional damage > Lab Tank > Emo");
                ImGui::TextDisabled("Terras stay first. Without E/Mo, choose the order manually.");
            }
            else {
                for (const auto& slot : sequence.slots) ImGui::BulletText("%s", SlotText(slot).c_str());
            }
            ImGui::BeginDisabled(!IsSequenceForCurrentMap(sequence));
            if (ImGui::Button("Preview order")) PreviewSequence(selected_sequence_);
            ImGui::EndDisabled();
        }
        if (!IsReordering() && !preview_ && ImGui::Button("Manual order")) PreviewSequence(std::nullopt);
        ImGui::TextColored(
            status_is_error_ ? ImVec4(1.f, .35f, .3f, 1.f) : ImVec4(.35f, 1.f, .45f, 1.f),
            "%s",
            status_.c_str());
        ImGui::TextDisabled("/reorder [sequence name] or /reorder manual opens the preview");
    }
    ImGui::End();
}

void PartyReorder::DrawSettings()
{
    ToolboxUIPlugin::DrawSettings();
    ImGui::TextUnformatted("Review the party order in PartyReorder or with /reorder.");
    ImGui::Checkbox("Automatic window height", &auto_height_);
    ImGui::Checkbox("Enable /reorder chat command", &enable_chat_command_);
    ImGui::Checkbox("Send party chat message when reorder starts", &send_chat_message_on_start_);
    ImGui::Checkbox("Send party chat message when all players are ticked", &send_ready_message_);
    ImGui::Checkbox("Display notification when party is ready to be reordered", &send_notification_when_ready_);
    ImGui::Checkbox("Display notification when all party members are ticked", &send_notification_when_all_ticked_);
    ImGui::Checkbox("Debug mode", &debug_mode_);
    if (debug_mode_ && !sequences_.empty()) {
        ImGui::SeparatorText("Debug Controls");
        selected_sequence_ = std::min(selected_sequence_, sequences_.size() - 1);
        if (ImGui::BeginCombo("Select Reorder Sequence", sequences_[selected_sequence_].name.c_str())) {
            for (auto index = size_t{0}; index < sequences_.size(); ++index) {
                const auto selected = selected_sequence_ == index;
                if (ImGui::Selectable(sequences_[index].name.c_str(), selected)) {
                    selected_sequence_ = index;
                }
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(active_instance_ != this || IsReordering());
        if (ImGui::Button("Preview outside configured outposts")) PreviewSequence(selected_sequence_, true);
        ImGui::EndDisabled();
        ImGui::TextDisabled("Note: /reorder still requires the configured outpost.");
    }
    ImGui::InputScalar("Action delay (ms)", ImGuiDataType_U32, &action_delay_);
    ImGui::InputScalar("Per-action timeout (ms)", ImGuiDataType_U32, &reorder_timeout_);
    action_delay_ = std::clamp(action_delay_, 50u, 10'000u);
    reorder_timeout_ = std::clamp(reorder_timeout_, 1'000u, 120'000u);

    if (!ImGui::CollapsingHeader("Manage Reorder Sequences", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (ImGui::Button("Add Sequence")) {
        sequences_.push_back({"New Sequence", {}, {}});
        selected_sequence_ = sequences_.size() - 1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset Defaults")) {
        sequences_ = DefaultSequences();
        selected_sequence_ = 0;
    }
    for (auto sequence_index = size_t{0}; sequence_index < sequences_.size();) {
        auto& sequence = sequences_[sequence_index];
        ImGui::PushID(static_cast<int>(sequence_index));
        const auto expanded = ImGui::TreeNode(sequence.name.empty() ? "Unnamed sequence" : sequence.name.c_str());
        ImGui::SameLine();
        if (sequence_index && ImGui::SmallButton("Up")) {
            std::swap(sequences_[sequence_index], sequences_[sequence_index - 1]);
            selected_sequence_ = sequence_index - 1;
        }
        ImGui::SameLine();
        if (sequence_index + 1 < sequences_.size() && ImGui::SmallButton("Down")) {
            std::swap(sequences_[sequence_index], sequences_[sequence_index + 1]);
            selected_sequence_ = sequence_index + 1;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Delete")) {
            sequences_.erase(sequences_.begin() + static_cast<ptrdiff_t>(sequence_index));
            selected_sequence_ = 0;
            if (expanded) ImGui::TreePop();
            ImGui::PopID();
            continue;
        }
        if (expanded) {
            InputString("Name", sequence.name);
            ImGui::TextUnformatted("Outposts where this sequence can be used");
            for (auto map_index = size_t{0}; map_index < sequence.map_ids.size();) {
                ImGui::PushID(static_cast<int>(map_index));
                ImGui::SetNextItemWidth(130.f);
                ImGui::InputScalar("##map", ImGuiDataType_U32, &sequence.map_ids[map_index]);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) {
                    sequence.map_ids.erase(sequence.map_ids.begin() + static_cast<ptrdiff_t>(map_index));
                    ImGui::PopID();
                    continue;
                }
                ImGui::PopID();
                ++map_index;
            }
            if (ImGui::SmallButton("Add outpost")) {
                sequence.map_ids.push_back(static_cast<uint32_t>(GW::Map::GetMapID()));
            }
            ImGui::Checkbox("Use Underworld roles", &sequence.underworld);
            if (sequence.underworld) {
                ImGui::TextDisabled("Roles are assigned at preview time. Saved slots are ignored.");
                ImGui::TreePop();
                ImGui::PopID();
                ++sequence_index;
                continue;
            }
            ImGui::TextUnformatted("Required final slots");
            for (auto slot_index = size_t{0}; slot_index < sequence.slots.size();) {
                auto& slot = sequence.slots[slot_index];
                ImGui::PushID(static_cast<int>(slot_index));
                ImGui::SetNextItemWidth(70.f);
                ProfessionCombo("##primary", slot.primary, false);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(70.f);
                ProfessionCombo("##secondary", slot.secondary, true);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(150.f);
                InputString("##label", slot.label);
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete")) {
                    sequence.slots.erase(sequence.slots.begin() + static_cast<ptrdiff_t>(slot_index));
                    ImGui::PopID();
                    continue;
                }
                ImGui::PopID();
                ++slot_index;
            }
            if (ImGui::SmallButton("Add slot")) {
                sequence.slots.push_back({1, 0, {}});
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        ++sequence_index;
    }
}

void PartyReorder::LoadSettings(const wchar_t* folder)
{
    ToolboxUIPlugin::LoadSettings(folder);
    LoadSetting("auto_height", auto_height_);
    LoadSetting("enable_chat_command", enable_chat_command_);
    LoadSetting("send_chat_message_on_start", send_chat_message_on_start_);
    LoadSetting("send_ready_message", send_ready_message_);
    LoadSetting("send_notification_when_ready", send_notification_when_ready_);
    LoadSetting("send_notification_when_all_ticked", send_notification_when_all_ticked_);
    LoadSetting("debug_mode", debug_mode_);
    LoadSetting("action_delay", action_delay_);
    LoadSetting("reorder_timeout", reorder_timeout_);
    LoadSetting("sequences", sequences_);
    LoadSetting("selected_sequence", selected_sequence_);
    if (sequences_.empty()) {
        sequences_ = DefaultSequences();
    }
    // Only upgrade stock slot lists. Players may have edited a preset without changing its name.
    using P = GW::Constants::Profession;
    const ProfessionSlot full[] = {Slot(P::Mesmer, P::Ranger, "Spiker"), Slot(P::Ritualist, P::Ranger, "SoS"),
                                   Slot(P::Mesmer, P::Assassin, "LT"), Slot(P::Elementalist, P::Monk, "Emo")};
    const ProfessionSlot low[] = {Slot(P::Dervish, P::Ranger, "Derv DB"), Slot(P::Mesmer, P::Elementalist, "Solo LT"),
                                  Slot(P::Elementalist, P::Monk, "Emo")};
    for (size_t i = 0; i < sequences_.size();) {
        auto& sequence = sequences_[i];
        if (!sequence.underworld && ((sequence.name == "UWSC" && std::ranges::equal(sequence.slots, full))
            || (sequence.name == "UWSC 6-man" && std::ranges::equal(sequence.slots, low)))) {
            const auto other = std::ranges::find_if(sequences_.begin(), sequences_.begin() + i, [&](const Sequence& entry) {
                return entry.underworld && entry.slots.empty() && entry.map_ids == sequence.map_ids
                    && (entry.name == "UWSC" || entry.name == "UWSC 6-man");
            });
            if (other != sequences_.begin() + i) {
                if (sequence.name == "UWSC") other->name = "UWSC";
                if (selected_sequence_ == i) selected_sequence_ = static_cast<size_t>(other - sequences_.begin());
                else if (selected_sequence_ > i) --selected_sequence_;
                sequences_.erase(sequences_.begin() + i);
                continue;
            }
            sequence.underworld = true;
            if (!std::ranges::contains(sequences_, "UWSC", &Sequence::name)) sequence.name = "UWSC";
            sequence.slots.clear();
        }
        ++i;
    }
    selected_sequence_ = std::min(selected_sequence_, sequences_.size() - 1);
    action_delay_ = std::clamp(action_delay_, 50u, 10'000u);
    reorder_timeout_ = std::clamp(reorder_timeout_, 1'000u, 120'000u);
}

void PartyReorder::SaveSettings(const wchar_t* folder)
{
    SaveSetting("auto_height", auto_height_);
    SaveSetting("enable_chat_command", enable_chat_command_);
    SaveSetting("send_chat_message_on_start", send_chat_message_on_start_);
    SaveSetting("send_ready_message", send_ready_message_);
    SaveSetting("send_notification_when_ready", send_notification_when_ready_);
    SaveSetting("send_notification_when_all_ticked", send_notification_when_all_ticked_);
    SaveSetting("debug_mode", debug_mode_);
    SaveSetting("action_delay", action_delay_);
    SaveSetting("reorder_timeout", reorder_timeout_);
    SaveSetting("sequences", sequences_);
    SaveSetting("selected_sequence", selected_sequence_);
    ToolboxUIPlugin::SaveSettings(folder);
}
