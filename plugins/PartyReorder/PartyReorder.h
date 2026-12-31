#pragma once

#include <ToolboxUIPlugin.h>
#include "PartyOrder.h"

#include <GWCA/Utilities/Hook.h>

class PartyReorder final : public ToolboxUIPlugin {
public:
    struct ProfessionSlot {
        uint8_t primary = 0;
        uint8_t secondary = 0;
        std::string label;
        bool operator==(const ProfessionSlot&) const = default;
    };

    struct Sequence {
        std::string name;
        std::vector<uint32_t> map_ids;
        std::vector<ProfessionSlot> slots;
        bool underworld = false;
        bool operator==(const Sequence&) const = default;
    };

    PartyReorder();
    ~PartyReorder() override = default;

    [[nodiscard]] const char* Name() const override { return "PartyReorder"; }

    void Initialize(ImGuiContext* context, ImGuiAllocFns allocator_fns, HMODULE toolbox_dll) override;
    void SignalTerminate() override;
    void Terminate() override;
    void Update(float delta) override;
    void Draw(IDirect3DDevice9* device) override;
    void DrawSettings() override;
    void LoadSettings(const wchar_t* folder) override;
    void SaveSettings(const wchar_t* folder) override;

private:
    using Member = PartyOrder::Member;

    struct Preview {
        Sequence sequence;
        std::vector<Member> members;
        PartyOrder::Plan plan;
        PartyOrder::Schedule schedule;
        uint32_t map_id = 0;
        uint32_t party_id = 0;
    };

    static void ChatCommand(GW::HookStatus* status, const wchar_t* command, int argc, const LPWSTR* argv);
    static std::vector<Sequence> DefaultSequences();
    void StartBestSequence(const std::wstring& requested_name = {});
    void PreviewSequence(size_t sequence_index, bool ignore_map = false);
    void DrawPreview();
    void CancelReorder(const std::string& reason);
    void AdvanceReorder();
    void UpdateNotifications();
    void SetStatus(std::string status, bool error = false);
    [[nodiscard]] static std::vector<Member> PartyMembers();
    [[nodiscard]] static std::optional<PartyOrder::Plan> AssignSlots(const Sequence& sequence, const std::vector<Member>& members);
    [[nodiscard]] bool IsSequenceForCurrentMap(const Sequence& sequence) const;
    [[nodiscard]] bool IsPartyReady(std::vector<std::string>* available = nullptr) const;
    [[nodiscard]] bool IsReordering() const { return running_; }

    static PartyReorder* active_instance_;

    GW::HookEntry chat_command_hook_;
    std::vector<Sequence> sequences_;
    std::optional<Preview> preview_;
    size_t selected_sequence_ = 0;
    size_t reorder_index_ = 0;
    bool running_ = false;
    bool operation_pending_ = false;
    std::chrono::steady_clock::time_point operation_started_;
    std::chrono::steady_clock::time_point next_action_at_;
    std::chrono::steady_clock::time_point next_notification_at_;
    std::string status_ = "Idle";
    bool status_is_error_ = false;
    bool terminating_ = false;
    bool ready_notified_ = false;
    bool ticked_notified_ = false;
    size_t last_party_signature_ = 0;

    bool auto_height_ = true;
    bool enable_chat_command_ = true;
    bool send_chat_message_on_start_ = true;
    bool send_ready_message_ = false;
    bool send_notification_when_ready_ = true;
    bool send_notification_when_all_ticked_ = true;
    bool debug_mode_ = false;
    uint32_t action_delay_ = 300;
    uint32_t reorder_timeout_ = 30'000;
};
