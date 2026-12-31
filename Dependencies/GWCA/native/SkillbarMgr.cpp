#include <GWCA/stdafx.h>

#include <mutex>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/AccountContext.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Debug.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    using namespace GW;

    static_assert(sizeof(SkillbarMgr::SkillTemplate) == 0x8c);
    static_assert(offsetof(SkillbarMgr::SkillTemplate, primary) == 0x00);
    static_assert(offsetof(SkillbarMgr::SkillTemplate, secondary) == 0x04);
    static_assert(offsetof(SkillbarMgr::SkillTemplate, attributes_count) == 0x08);
    static_assert(offsetof(SkillbarMgr::SkillTemplate, attribute_ids) == 0x0c);
    static_assert(offsetof(SkillbarMgr::SkillTemplate, attribute_values) == 0x3c);
    static_assert(offsetof(SkillbarMgr::SkillTemplate, skills) == 0x6c);

    using DecodeTemplateHeaderRoutine = uint8_t (__cdecl*)(SkillbarMgr::SkillTemplate*, void*);
    using GetAccountTemplateDataRoutine = int (__cdecl*)(uint32_t, SkillbarMgr::SkillTemplate*, int*);
    using DecodeTemplateStringRoutine = uint8_t (__cdecl*)(const wchar_t*, SkillbarMgr::SkillTemplate*, int*);
    using UpdateTemplateDisplayRoutine = void (__fastcall*)(uint32_t*, void*);
    using LoadSkillTemplateRoutine = void (__cdecl*)(uint32_t, SkillbarMgr::SkillTemplate*);

    template <typename Callback>
    struct CallbackEntry {
        int altitude;
        HookEntry* entry;
        Callback callback;
    };

    std::recursive_mutex g_callback_mutex;
    std::vector<CallbackEntry<SkillbarMgr::DecodeTemplateHeaderCallback>> g_decode_header_callbacks;
    std::vector<CallbackEntry<SkillbarMgr::GetAccountTemplateDataCallback>> g_account_data_callbacks;
    std::vector<CallbackEntry<SkillbarMgr::UpdateTemplateDisplayCallback>> g_update_display_callbacks;
    std::vector<CallbackEntry<SkillbarMgr::DecodeTemplateStringCallback>> g_decode_string_callbacks;
    std::vector<CallbackEntry<SkillbarMgr::LoadSkillTemplateCallback>> g_load_template_callbacks;

    Skill* g_skill_data = nullptr;
    uint32_t g_skill_count = 0;
    AttributeInfo* g_attribute_data = nullptr;

    DecodeTemplateHeaderRoutine g_decode_header_target = nullptr;
    DecodeTemplateHeaderRoutine g_decode_header_original = nullptr;
    GetAccountTemplateDataRoutine g_account_data_target = nullptr;
    GetAccountTemplateDataRoutine g_account_data_original = nullptr;
    DecodeTemplateStringRoutine g_decode_string_target = nullptr;
    DecodeTemplateStringRoutine g_decode_string_original = nullptr;
    UpdateTemplateDisplayRoutine g_update_display_target = nullptr;
    UpdateTemplateDisplayRoutine g_update_display_original = nullptr;
    LoadSkillTemplateRoutine g_load_template_target = nullptr;
    LoadSkillTemplateRoutine g_load_template_original = nullptr;

    bool g_decode_header_hook = false;
    bool g_account_data_hook = false;
    bool g_decode_string_hook = false;
    bool g_update_display_hook = false;
    bool g_load_template_hook = false;

    // Exact byte recipes used by the legacy Skillbar module initializer.
    constexpr char kAttributeDataPattern[] =
        "\xba\x33\x00\x00\x00\x89\x08\x8d\x40\x04";
    constexpr char kAttributeDataMask[] = "x?xxxxxxxx";

    constexpr char kDecodeHeaderPattern[] =
        "\x55\x8b\xec\x56\x8b\x75\x0c\x8b\xce\x6a\x04\xe8\x00\x00\x00\x00"
        "\x8b\xc8\x83\xe1\x0e\x80\xf9\x0e\x75\x00\xa9\xf1\xff\xff\xff\x74";
    constexpr char kDecodeHeaderMask[] = "xxxxxxxxxxxx????xxxxxxxxx?xxxxxx";

    constexpr char kAccountDataPattern[] =
        "\xe8\x00\x00\x00\x00\x83\xc4\x0c\x85\xc0\x74\x00\x8d\x85\x94\xfe\xff\xff"
        "\x50\x8d\x85\xa8\xfe\xff\xff\x50\xff\x77\x08";
    constexpr char kAccountDataMask[] = "x????xxxxxx?xxxxxxxxxxxxxxxxx";

    constexpr char kUpdateDisplayPattern[] =
        "\x55\x8b\xec\x83\xec\x08\x53\x56\x8b\xf1\x33\xdb\x57\x89\x5d\xfc";
    constexpr char kUpdateDisplayMask[] = "xxxxxxxxxxxxxxxx";

    constexpr char kDecodeStringPattern[] =
        "\x55\x8b\xec\x83\xec\x30\x56\x57\x8b\x7d\x08\x85\xff\x75\x00\x68\xff\x01\x00\x00";
    constexpr char kDecodeStringMask[] = "xxxxxxxxxxxxxx?xxxxx";

    constexpr char kBase64Alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    template <typename Entry>
    void InsertStable(std::vector<Entry>& callbacks, Entry callback)
    {
        const auto insertion = std::find_if(callbacks.begin(), callbacks.end(),
            [&callback](const Entry& current) { return current.altitude > callback.altitude; });
        callbacks.insert(insertion, std::move(callback));
    }

    template <typename Entry>
    void RemoveCallbacks(std::vector<Entry>& callbacks, HookEntry* entry)
    {
        std::erase_if(callbacks, [entry](const Entry& current) { return current.entry == entry; });
    }

    struct HookScope {
        HookScope() { Hook::EnterHook(); }
        ~HookScope() { Hook::LeaveHook(); }
    };

    uint8_t __cdecl DecodeHeaderDetour(SkillbarMgr::SkillTemplate* output, void* reader)
    {
        HookScope hook_scope;
        const std::scoped_lock lock(g_callback_mutex);
        HookStatus status;
        uint8_t result = 0;
        size_t callback_index = 0;
        while (callback_index < g_decode_header_callbacks.size()
            && g_decode_header_callbacks[callback_index].altitude <= 0) {
            const auto callback = g_decode_header_callbacks[callback_index++].callback;
            callback(&status, output, reader, &result);
            ++status.altitude;
        }
        if (!status.blocked && g_decode_header_original)
            result = g_decode_header_original(output, reader);
        while (callback_index < g_decode_header_callbacks.size()) {
            const auto callback = g_decode_header_callbacks[callback_index++].callback;
            callback(&status, output, reader, &result);
            ++status.altitude;
        }
        return result;
    }

    int __cdecl AccountDataDetour(uint32_t template_id, SkillbarMgr::SkillTemplate* output, int* error)
    {
        HookScope hook_scope;
        const std::scoped_lock lock(g_callback_mutex);
        HookStatus status;
        int result = 0;
        size_t callback_index = 0;
        while (callback_index < g_account_data_callbacks.size()
            && g_account_data_callbacks[callback_index].altitude <= 0) {
            const auto callback = g_account_data_callbacks[callback_index++].callback;
            callback(&status, template_id, output, error, &result);
            ++status.altitude;
        }
        if (!status.blocked && g_account_data_original)
            result = g_account_data_original(template_id, output, error);
        while (callback_index < g_account_data_callbacks.size()) {
            const auto callback = g_account_data_callbacks[callback_index++].callback;
            callback(&status, template_id, output, error, &result);
            ++status.altitude;
        }
        return result;
    }

    uint8_t __cdecl DecodeStringDetour(const wchar_t* text, SkillbarMgr::SkillTemplate* output, int* error)
    {
        HookScope hook_scope;
        const std::scoped_lock lock(g_callback_mutex);
        HookStatus status;
        uint8_t result = 0;
        size_t callback_index = 0;
        while (callback_index < g_decode_string_callbacks.size()
            && g_decode_string_callbacks[callback_index].altitude <= 0) {
            const auto callback = g_decode_string_callbacks[callback_index++].callback;
            callback(&status, text, output, error, &result);
            ++status.altitude;
        }
        if (!status.blocked && g_decode_string_original)
            result = g_decode_string_original(text, output, error);
        while (callback_index < g_decode_string_callbacks.size()) {
            const auto callback = g_decode_string_callbacks[callback_index++].callback;
            callback(&status, text, output, error, &result);
            ++status.altitude;
        }
        return result;
    }

    void __fastcall UpdateDisplayDetour(uint32_t* frame_data, void*)
    {
        HookScope hook_scope;
        const std::scoped_lock lock(g_callback_mutex);
        HookStatus status;
        size_t callback_index = 0;
        while (callback_index < g_update_display_callbacks.size()
            && g_update_display_callbacks[callback_index].altitude <= 0) {
            const auto callback = g_update_display_callbacks[callback_index++].callback;
            callback(&status, frame_data);
            ++status.altitude;
        }
        if (!status.blocked && g_update_display_original)
            g_update_display_original(frame_data, nullptr);
        while (callback_index < g_update_display_callbacks.size()) {
            const auto callback = g_update_display_callbacks[callback_index++].callback;
            callback(&status, frame_data);
            ++status.altitude;
        }
    }

    void __cdecl LoadTemplateDetour(uint32_t agent_id, SkillbarMgr::SkillTemplate* skill_template)
    {
        HookScope hook_scope;
        const std::scoped_lock lock(g_callback_mutex);
        HookStatus status;
        size_t callback_index = 0;
        while (callback_index < g_load_template_callbacks.size()
            && g_load_template_callbacks[callback_index].altitude <= 0) {
            const auto callback = g_load_template_callbacks[callback_index++].callback;
            callback(&status, agent_id, skill_template);
            ++status.altitude;
        }
        if (!status.blocked && g_load_template_original) {
            struct LoadTemplatePacket {
                uint32_t agent_id;
                SkillbarMgr::SkillTemplate* skill_template;
            } packet{agent_id, skill_template};
            if (UI::SendUIMessage(static_cast<UI::UIMessage>(0x30000003), &packet))
                g_load_template_original(agent_id, skill_template);
        }
        while (callback_index < g_load_template_callbacks.size()) {
            const auto callback = g_load_template_callbacks[callback_index++].callback;
            callback(&status, agent_id, skill_template);
            ++status.altitude;
        }
    }

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return Scanner::IsValidPtr(address, ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    template <typename T>
    T* ReadRDataPointer(uintptr_t operand)
    {
        if (!operand) return nullptr;
        const uintptr_t address = *reinterpret_cast<const uintptr_t*>(operand);
        return Scanner::IsValidPtr(address, ScannerSection::Section_RDATA)
            ? reinterpret_cast<T*>(address) : nullptr;
    }

    ProfessionState* GetProfessionState(uint32_t agent_id)
    {
        WorldContext* world = GetWorldContext();
        if (!world || !world->party_profession_states.valid()) return nullptr;
        for (ProfessionState& state : world->party_profession_states) {
            if (state.agent_id == agent_id) return &state;
        }
        return nullptr;
    }

    Constants::Profession GetSkillProfession(Constants::SkillID skill_id)
    {
        const Skill* skill = SkillbarMgr::GetSkillConstantData(skill_id);
        return skill
            ? static_cast<Constants::Profession>(skill->profession)
            : Constants::Profession::None;
    }

    Constants::Profession GetAttributeProfession(Constants::Attribute attribute, bool* is_primary = nullptr)
    {
        const AttributeInfo* info = SkillbarMgr::GetAttributeConstantData(attribute);
        if (!info) return Constants::Profession::None;
        if (is_primary) {
            switch (attribute) {
            case Constants::Attribute::FastCasting:
            case Constants::Attribute::SoulReaping:
            case Constants::Attribute::EnergyStorage:
            case Constants::Attribute::DivineFavor:
            case Constants::Attribute::Strength:
            case Constants::Attribute::Expertise:
            case Constants::Attribute::CriticalStrikes:
            case Constants::Attribute::SpawningPower:
            case Constants::Attribute::Leadership:
            case Constants::Attribute::Mysticism:
                *is_primary = true;
                break;
            default:
                *is_primary = false;
                break;
            }
        }
        return info->profession_id;
    }

    bool RequiresPrimaryAttribute(const SkillbarMgr::SkillTemplate& skill_template,
        Constants::Profession profession)
    {
        if (profession == Constants::Profession::None) return false;
        for (size_t index = 0; index < _countof(skill_template.attribute_ids); ++index) {
            bool is_primary = false;
            if (GetAttributeProfession(skill_template.attribute_ids[index], &is_primary) == profession
                && is_primary)
                return true;
        }
        return false;
    }

    bool RequiresProfession(const SkillbarMgr::SkillTemplate& skill_template,
        Constants::Profession profession)
    {
        if (profession == Constants::Profession::None) return false;
        for (Constants::SkillID skill_id : skill_template.skills) {
            if (GetSkillProfession(skill_id) == profession) return true;
        }
        for (Constants::Attribute attribute_id : skill_template.attribute_ids) {
            if (GetAttributeProfession(attribute_id) == profession) return true;
        }
        return false;
    }

    Skill* GetSkillInPlayerSlot(uint32_t slot)
    {
        if (slot >= 8) return nullptr;
        Skillbar* skillbar = SkillbarMgr::GetPlayerSkillbar();
        if (!skillbar || skillbar->skills[slot].skill_id == static_cast<Constants::SkillID>(0))
            return nullptr;
        return SkillbarMgr::GetSkillConstantData(skillbar->skills[slot].skill_id);
    }

    size_t WriteBits(uint32_t value, uint8_t* output, size_t count)
    {
        for (size_t bit = 0; bit < count; ++bit)
            output[bit] = static_cast<uint8_t>((value >> (bit & 31u)) & 1u);
        return count;
    }

    uint32_t ReadBits(const uint8_t*& input, size_t count)
    {
        uint32_t value = 0;
        for (size_t bit = 0; bit < count; ++bit)
            value |= static_cast<uint32_t>(static_cast<int8_t>(*input++)) << (bit & 31u);
        return value;
    }

    uint32_t BitsRequired(uint32_t value)
    {
        uint32_t bits = 0;
        while (value) {
            ++bits;
            value >>= 1;
        }
        return bits;
    }

    int Base64Value(unsigned char value)
    {
        if (value >= 'A' && value <= 'Z') return value - 'A';
        if (value >= 'a' && value <= 'z') return value - 'a' + 26;
        if (value >= '0' && value <= '9') return value - '0' + 52;
        if (value == '+') return 62;
        if (value == '/') return 63;
        return -1;
    }
}

namespace GW::Internal {
    bool InitializeSkillbar()
    {
        g_skill_data = nullptr;
        g_skill_count = 0;
        g_attribute_data = nullptr;

        const uintptr_t skill_operand = Scanner::FindUseOfString(
            "index < arrsize(s_skill)", 0x11, ScannerSection::Section_TEXT);
        if (skill_operand) g_skill_data = ReadRDataPointer<Skill>(skill_operand);
        if (g_skill_data && reinterpret_cast<const uint8_t*>(g_skill_data)[0xcd] != 0x15)
            g_skill_data = nullptr;
        if (g_skill_data && skill_operand
            && *reinterpret_cast<const int16_t*>(skill_operand - 0x24) == static_cast<int16_t>(-0x17f)) {
            const uint32_t count = *reinterpret_cast<const uint32_t*>(skill_operand - 0x22);
            if (count - 0xd6cu < 0x3294u
                && g_skill_data[count - 1].skill_id == static_cast<Constants::SkillID>(count - 1))
                g_skill_count = count;
        }

        const uintptr_t attribute_operand = Scanner::Find(kAttributeDataPattern,
            kAttributeDataMask, -4, ScannerSection::Section_TEXT);
        g_attribute_data = ReadRDataPointer<AttributeInfo>(attribute_operand);
        if (g_attribute_data
            && g_attribute_data[1].profession_id != Constants::Profession::Mesmer)
            g_attribute_data = nullptr;

        const uintptr_t load_assertion = Scanner::FindAssertion("TemplatesHelpers.cpp",
            "targetPrimaryProf == templateData.profPrimary", 0, 0);
        g_load_template_target = TextFunction<LoadSkillTemplateRoutine>(
            Scanner::ToFunctionStart(load_assertion, 0x200));
        g_decode_header_target = TextFunction<DecodeTemplateHeaderRoutine>(Scanner::Find(
            kDecodeHeaderPattern, kDecodeHeaderMask, 0, ScannerSection::Section_TEXT));
        const uintptr_t account_call = Scanner::Find(kAccountDataPattern,
            kAccountDataMask, 0, ScannerSection::Section_TEXT);
        g_account_data_target = TextFunction<GetAccountTemplateDataRoutine>(
            Scanner::FunctionFromNearCall(account_call));
        g_update_display_target = TextFunction<UpdateTemplateDisplayRoutine>(Scanner::Find(
            kUpdateDisplayPattern, kUpdateDisplayMask, 0, ScannerSection::Section_TEXT));
        g_decode_string_target = TextFunction<DecodeTemplateStringRoutine>(Scanner::Find(
            kDecodeStringPattern, kDecodeStringMask, 0, ScannerSection::Section_TEXT));

        if (g_load_template_target) {
            void* target = reinterpret_cast<void*>(g_load_template_target);
            g_load_template_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&LoadTemplateDetour),
                reinterpret_cast<void**>(&g_load_template_original)) == 0;
            g_load_template_target = reinterpret_cast<LoadSkillTemplateRoutine>(target);
        }
        if (g_decode_header_target) {
            void* target = reinterpret_cast<void*>(g_decode_header_target);
            g_decode_header_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&DecodeHeaderDetour),
                reinterpret_cast<void**>(&g_decode_header_original)) == 0;
            g_decode_header_target = reinterpret_cast<DecodeTemplateHeaderRoutine>(target);
        }
        if (g_account_data_target) {
            void* target = reinterpret_cast<void*>(g_account_data_target);
            g_account_data_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&AccountDataDetour),
                reinterpret_cast<void**>(&g_account_data_original)) == 0;
            g_account_data_target = reinterpret_cast<GetAccountTemplateDataRoutine>(target);
        }
        if (g_update_display_target) {
            void* target = reinterpret_cast<void*>(g_update_display_target);
            g_update_display_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&UpdateDisplayDetour),
                reinterpret_cast<void**>(&g_update_display_original)) == 0;
            g_update_display_target = reinterpret_cast<UpdateTemplateDisplayRoutine>(target);
        }
        if (g_decode_string_target) {
            void* target = reinterpret_cast<void*>(g_decode_string_target);
            g_decode_string_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&DecodeStringDetour),
                reinterpret_cast<void**>(&g_decode_string_original)) == 0;
            g_decode_string_target = reinterpret_cast<DecodeTemplateStringRoutine>(target);
        }

        return g_skill_data && g_skill_count && g_attribute_data && g_load_template_hook;
    }

    void EnableSkillbarHooks()
    {
        if (g_load_template_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_load_template_target));
        if (g_decode_header_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_decode_header_target));
        if (g_account_data_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_account_data_target));
        if (g_update_display_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_update_display_target));
        if (g_decode_string_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_decode_string_target));
    }

    void DisableSkillbarHooks()
    {
        if (g_load_template_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_load_template_target));
        if (g_decode_header_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_decode_header_target));
        if (g_account_data_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_account_data_target));
        if (g_update_display_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_update_display_target));
        if (g_decode_string_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_decode_string_target));
    }

    void ExitSkillbar()
    {
        DisableSkillbarHooks();
        if (g_load_template_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_load_template_target));
        if (g_decode_header_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_decode_header_target));
        if (g_account_data_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_account_data_target));
        if (g_update_display_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_update_display_target));
        if (g_decode_string_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_decode_string_target));

        const std::scoped_lock lock(g_callback_mutex);
        g_decode_header_callbacks.clear();
        g_account_data_callbacks.clear();
        g_update_display_callbacks.clear();
        g_decode_string_callbacks.clear();
        g_load_template_callbacks.clear();
        g_skill_data = nullptr;
        g_skill_count = 0;
        g_attribute_data = nullptr;
        g_decode_header_target = g_decode_header_original = nullptr;
        g_account_data_target = g_account_data_original = nullptr;
        g_decode_string_target = g_decode_string_original = nullptr;
        g_update_display_target = g_update_display_original = nullptr;
        g_load_template_target = g_load_template_original = nullptr;
        g_decode_header_hook = g_account_data_hook = g_decode_string_hook = false;
        g_update_display_hook = g_load_template_hook = false;
    }
}

namespace GW::SkillbarMgr {
    void RegisterDecodeTemplateHeaderCallback(HookEntry* entry,
        const DecodeTemplateHeaderCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        InsertStable(g_decode_header_callbacks,
            CallbackEntry<DecodeTemplateHeaderCallback>{altitude, entry, callback});
    }

    void RegisterGetAccountTemplateDataCallback(HookEntry* entry,
        const GetAccountTemplateDataCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        InsertStable(g_account_data_callbacks,
            CallbackEntry<GetAccountTemplateDataCallback>{altitude, entry, callback});
    }

    void RegisterUpdateTemplateDisplayCallback(HookEntry* entry,
        const UpdateTemplateDisplayCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        InsertStable(g_update_display_callbacks,
            CallbackEntry<UpdateTemplateDisplayCallback>{altitude, entry, callback});
    }

    void RegisterDecodeTemplateStringCallback(HookEntry* entry,
        const DecodeTemplateStringCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        InsertStable(g_decode_string_callbacks,
            CallbackEntry<DecodeTemplateStringCallback>{altitude, entry, callback});
    }

    void RegisterLoadSkillTemplateCallback(HookEntry* entry,
        const LoadSkillTemplateCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        InsertStable(g_load_template_callbacks,
            CallbackEntry<LoadSkillTemplateCallback>{altitude, entry, callback});
    }

    void RemoveTemplateCallback(HookEntry* entry)
    {
        if (!entry) return;
        const std::scoped_lock lock(g_callback_mutex);
        RemoveCallbacks(g_load_template_callbacks, entry);
        RemoveCallbacks(g_decode_string_callbacks, entry);
        RemoveCallbacks(g_update_display_callbacks, entry);
        RemoveCallbacks(g_account_data_callbacks, entry);
        RemoveCallbacks(g_decode_header_callbacks, entry);
    }

    Skill* GetSkillConstantData(Constants::SkillID skill_id)
    {
        const uint32_t index = static_cast<uint32_t>(skill_id);
        return g_skill_data && index < g_skill_count ? &g_skill_data[index] : nullptr;
    }

    uint32_t GetSkillCount()
    {
        return g_skill_data ? g_skill_count : 0;
    }

    AttributeInfo* GetAttributeConstantData(Constants::Attribute attribute_id)
    {
        const uint32_t index = static_cast<uint32_t>(attribute_id);
        return g_attribute_data && index < 0x33 ? &g_attribute_data[index] : nullptr;
    }

    bool EncodeSkillTemplate(const SkillTemplate& skill_template, char* result, size_t result_len)
    {
        if (!result || !result_len) return false;
        uint8_t bits[1024]{};
        size_t offset = 0;
        offset += WriteBits(0xe, bits + offset, 4);
        offset += WriteBits(0, bits + offset, 4);
        offset += WriteBits(0, bits + offset, 2);
        offset += WriteBits(static_cast<uint32_t>(skill_template.primary), bits + offset, 4);
        offset += WriteBits(static_cast<uint32_t>(skill_template.secondary), bits + offset, 4);

        uint32_t attribute_bits = 4;
        uint32_t attribute_count = 0;
        for (size_t index = 0; index < _countof(skill_template.attribute_ids); ++index) {
            if (skill_template.attribute_ids[index] == Constants::Attribute::None
                || !skill_template.attribute_values[index])
                continue;
            attribute_bits = (std::max)(attribute_bits,
                BitsRequired(static_cast<uint32_t>(skill_template.attribute_ids[index])));
            ++attribute_count;
        }
        offset += WriteBits(attribute_count, bits + offset, 4);
        offset += WriteBits(attribute_bits - 4, bits + offset, 4);
        for (size_t index = 0; index < _countof(skill_template.attribute_ids); ++index) {
            if (skill_template.attribute_ids[index] == Constants::Attribute::None
                || !skill_template.attribute_values[index])
                continue;
            offset += WriteBits(static_cast<uint32_t>(skill_template.attribute_ids[index]),
                bits + offset, attribute_bits);
            offset += WriteBits(skill_template.attribute_values[index], bits + offset, 4);
        }

        uint32_t skill_bits = 8;
        for (Constants::SkillID skill_id : skill_template.skills)
            skill_bits = (std::max)(skill_bits, BitsRequired(static_cast<uint32_t>(skill_id)));
        offset += WriteBits(skill_bits - 8, bits + offset, 4);
        for (Constants::SkillID skill_id : skill_template.skills)
            offset += WriteBits(static_cast<uint32_t>(skill_id), bits + offset, skill_bits);
        offset += WriteBits(0, bits + offset, 1);

        if (offset < 0xa2) offset = 0xa2;
        const size_t remainder = offset % 6;
        offset += remainder; // Intentional: this is the legacy encoder's padding rule.
        const size_t encoded_length = offset / 6;
        if (result_len - 1 < encoded_length) return false;

        const uint8_t* reader = bits;
        for (size_t index = 0; index < encoded_length; ++index)
            result[index] = kBase64Alphabet[ReadBits(reader, 6)];
        result[encoded_length] = '\0';
        return true;
    }

    bool DecodeSkillTemplate(SkillTemplate& skill_template, const char* encoded)
    {
        std::memset(&skill_template, 0, sizeof(skill_template));
        if (!encoded) return false;
        const size_t encoded_length = std::strlen(encoded);
        const size_t bit_count = encoded_length * 6;
        if (bit_count >= 1024) {
            FatalAssert("", "", 2, "");
        }

        uint8_t bits[1024]{};
        size_t write_offset = 0;
        for (size_t index = 0; index < encoded_length; ++index) {
            const int value = Base64Value(static_cast<unsigned char>(encoded[index]));
            if (value < 0) return false;
            write_offset += WriteBits(static_cast<uint32_t>(value), bits + write_offset, 6);
        }

        const uint8_t* reader = bits;
        const uint8_t* const end = bits + bit_count;
        const uint32_t header = ReadBits(reader, 4);
        if (header) {
            if (header != 0xe) return false;
            (void)ReadBits(reader, 4);
        }
        const uint32_t profession_bits = ReadBits(reader, 2) * 2 + 4;
        const uint8_t primary = static_cast<uint8_t>(ReadBits(reader, profession_bits));
        const uint8_t secondary = static_cast<uint8_t>(ReadBits(reader, profession_bits));
        if (!primary || primary >= 0xb || secondary >= 0xb) return false;

        const uint32_t attribute_count = ReadBits(reader, 4);
        if (attribute_count >= 0xc) return false;
        skill_template.attributes_count = attribute_count;
        const uint32_t attribute_bits = ReadBits(reader, 4) + 4;
        for (uint32_t index = 0; index < attribute_count; ++index) {
            const auto attribute_id = static_cast<Constants::Attribute>(ReadBits(reader, attribute_bits));
            const uint32_t attribute_value = ReadBits(reader, 4);
            if (static_cast<uint32_t>(attribute_id) >= 0x33 || attribute_value > 0xc) return false;
            if (!attribute_value) continue;

            bool is_primary = false;
            const auto profession = GetAttributeProfession(attribute_id, &is_primary);
            if (profession != static_cast<Constants::Profession>(primary)
                && profession != static_cast<Constants::Profession>(secondary))
                return false;
            if (is_primary && profession != static_cast<Constants::Profession>(primary)) return false;
            skill_template.attribute_ids[index] = attribute_id;
            skill_template.attribute_values[index] = attribute_value;
        }

        const uint32_t skill_bits = ReadBits(reader, 4) + 8;
        for (size_t index = 0; index < _countof(skill_template.skills); ++index) {
            if (reader + skill_bits + 8 > end) break;
            const auto skill_id = static_cast<Constants::SkillID>(ReadBits(reader, skill_bits));
            const Skill* skill = GetSkillConstantData(skill_id);
            if (!skill) return false;
            const auto profession = static_cast<Constants::Profession>(skill->profession);
            if (profession != Constants::Profession::None
                && profession != static_cast<Constants::Profession>(primary)
                && profession != static_cast<Constants::Profession>(secondary))
                return false;
            skill_template.skills[index] = skill_id;
        }
        skill_template.primary = static_cast<Constants::Profession>(primary);
        skill_template.secondary = static_cast<Constants::Profession>(secondary);
        return true;
    }

    bool ChangeSecondProfession(uint32_t agent_id, Constants::Profession profession)
    {
        UI::Frame* original_frame = UI::GetFrameByLabel(L"DeckBuilder");
        UI::Frame* deck_builder = original_frame;
        if (!deck_builder) {
            UI::Keydown(UI::ControlAction_OpenSkillsAndAttributes);
            deck_builder = UI::GetFrameByLabel(L"DeckBuilder");
            UI::SetFrameVisible(deck_builder, false);
        }
        auto* context = static_cast<uint32_t*>(UI::GetFrameContext(deck_builder));
        if (!context) return false;

        const uint32_t previous_agent_id = context[1];
        context[1] = agent_id;
        const bool result = UI::SelectDropdownOption(UI::GetChildFrame(deck_builder, 1),
            static_cast<uint32_t>(profession));
        context[1] = previous_agent_id;
        if (!original_frame && UI::GetFrameByLabel(L"DeckBuilder"))
            UI::Keydown(UI::ControlAction_OpenSkillsAndAttributes);
        return result;
    }

    bool LoadSkillTemplate(uint32_t agent_id, SkillTemplate& skill_template)
    {
        if (!g_load_template_target
            || Map::GetInstanceType() != Constants::InstanceType::Outpost
            || !PartyMgr::GetIsPartyLoaded())
            return false;

        const uint32_t controlled_agent_id = Agents::GetControlledCharacterId();
        ProfessionState* profession_state = GetProfessionState(agent_id);
        if (!profession_state) return false;

        if (skill_template.primary != Constants::Profession::None
            && profession_state->primary != skill_template.primary) {
            if (RequiresPrimaryAttribute(skill_template, skill_template.primary)) return false;
            if (RequiresProfession(skill_template, skill_template.primary)) {
                if (RequiresProfession(skill_template, skill_template.secondary)) return false;
                skill_template.secondary = skill_template.primary;
            }
            skill_template.primary = profession_state->primary;
        }
        if (skill_template.secondary != Constants::Profession::None
            && controlled_agent_id == agent_id
            && !profession_state->IsProfessionUnlocked(skill_template.secondary)) {
            if (RequiresProfession(skill_template, skill_template.secondary)) return false;
            skill_template.secondary = Constants::Profession::None;
        }

        struct QueuedTemplate {
            uint32_t agent_id;
            SkillTemplate skill_template;
        } queued{agent_id, skill_template};
        GameThread::Enqueue([queued]() mutable {
            if (g_load_template_target)
                g_load_template_target(queued.agent_id, &queued.skill_template);
        });
        return true;
    }

    bool LoadSkillTemplate(SkillTemplate& skill_template)
    {
        return LoadSkillTemplate(Agents::GetControlledCharacterId(), skill_template);
    }

    bool LoadSkillTemplate(uint32_t agent_id, const char* encoded)
    {
        SkillTemplate skill_template{};
        if (!DecodeSkillTemplate(skill_template, encoded)) return false;
        return LoadSkillTemplate(agent_id, skill_template);
    }

    bool LoadSkillTemplate(const char* encoded)
    {
        return LoadSkillTemplate(Agents::GetControlledCharacterId(), encoded);
    }

    bool UseSkill(uint32_t slot, uint32_t target)
    {
        if (target && target != Agents::GetTargetId()) (void)Agents::ChangeTarget(target);
        const Skill* skill = GetSkillInPlayerSlot(slot);
        if (!skill) return false;
        if (skill->IsPvP()) return true;
        return UI::Keypress(static_cast<UI::ControlAction>(
            static_cast<uint32_t>(UI::ControlAction_UseSkill1) + slot));
    }

    bool UseSkillByID(uint32_t skill_id, uint32_t target)
    {
        const int slot = GetSkillSlot(static_cast<Constants::SkillID>(skill_id));
        return slot != -1 && UseSkill(static_cast<uint32_t>(slot), target);
    }

    int GetSkillSlot(Constants::SkillID skill_id)
    {
        Skillbar* skillbar = GetPlayerSkillbar();
        if (!skillbar || !skillbar->agent_id) return -1;
        for (size_t slot = 0; slot < _countof(skillbar->skills); ++slot) {
            if (skillbar->skills[slot].skill_id == skill_id) return static_cast<int>(slot);
        }
        return -1;
    }

    SkillbarArray* GetSkillbarArray()
    {
        WorldContext* world = GetWorldContext();
        return world && world->skillbar.valid() ? &world->skillbar : nullptr;
    }

    Skillbar* GetPlayerSkillbar()
    {
        SkillbarArray* skillbars = GetSkillbarArray();
        if (!skillbars) return nullptr;
        const uint32_t agent_id = Agents::GetControlledCharacterId();
        if (!agent_id) return nullptr;
        for (Skillbar& skillbar : *skillbars) {
            if (skillbar.agent_id == agent_id) return &skillbar;
        }
        return nullptr;
    }

    Skillbar* GetSkillbar(uint32_t agent_id)
    {
        SkillbarArray* skillbars = GetSkillbarArray();
        if (!skillbars) return nullptr;
        for (Skillbar& skillbar : *skillbars) {
            if (skillbar.agent_id == agent_id) return &skillbar;
        }
        return nullptr;
    }

    Skillbar* GetHeroSkillbar(uint32_t hero_index)
    {
        return GetSkillbar(Agents::GetHeroAgentID(hero_index));
    }

    Skill* GetHoveredSkill()
    {
        const UI::TooltipInfo* tooltip = UI::GetCurrentTooltip();
        if (!tooltip || tooltip->payload_len != 0x14 || !tooltip->payload) return nullptr;
        return GetSkillConstantData(*reinterpret_cast<const Constants::SkillID*>(tooltip->payload));
    }

    bool GetSkillTemplate(uint32_t agent_id, SkillTemplate& skill_template)
    {
        std::memset(&skill_template, 0, sizeof(skill_template));
        Skillbar* skillbar = GetSkillbar(agent_id);
        if (!skillbar) return false;

        for (size_t index = 0; index < _countof(skill_template.skills); ++index) {
            Constants::SkillID skill_id = skillbar->skills[index].skill_id;
            const Skill* skill = GetSkillConstantData(skill_id);
            if (skill && skill->IsPvP()) skill_id = skill->skill_id_pvp;
            skill_template.skills[index] = skill_id;
        }
        if (const ProfessionState* state = GetProfessionState(agent_id)) {
            skill_template.primary = state->primary;
            skill_template.secondary = state->secondary;
        }

        const GameContext* game_context = GetGameContext();
        if (!game_context || !game_context->world || !game_context->world->attributes.valid()) return false;
        for (const PartyAttribute& party_attributes : game_context->world->attributes) {
            if (party_attributes.agent_id != agent_id) continue;
            for (size_t attribute_id = 0; attribute_id < _countof(party_attributes.attribute); ++attribute_id) {
                if (attribute_id >= 0x2d || !party_attributes.attribute[attribute_id].level_base) continue;
                if (skill_template.attributes_count == _countof(skill_template.attribute_ids)) return false;
                const size_t output_index = skill_template.attributes_count++;
                skill_template.attribute_ids[output_index] = static_cast<Constants::Attribute>(attribute_id);
                skill_template.attribute_values[output_index] = party_attributes.attribute[attribute_id].level_base;
            }
        }
        return true;
    }

    bool GetSkillTemplate(SkillTemplate& skill_template)
    {
        return GetSkillTemplate(Agents::GetControlledCharacterId(), skill_template);
    }

    bool GetIsSkillUnlocked(Constants::SkillID skill_id)
    {
        const AccountContext* account = GetAccountContext();
        if (!account || !account->unlocked_account_skills.m_buffer) return false;
        const uint32_t index = static_cast<uint32_t>(skill_id);
        const uint32_t word = index >> 5;
        return word < account->unlocked_account_skills.size()
            && (account->unlocked_account_skills.m_buffer[word] & (1u << (index & 31u))) != 0;
    }

    bool GetIsSkillLearnt(Constants::SkillID skill_id)
    {
        const WorldContext* world = GetWorldContext();
        if (!world || !world->unlocked_character_skills.m_buffer) return false;
        const uint32_t index = static_cast<uint32_t>(skill_id);
        const uint32_t word = index >> 5;
        return word < world->unlocked_character_skills.size()
            && (world->unlocked_character_skills.m_buffer[word] & (1u << (index & 31u))) != 0;
    }
}

extern "C" {
    int GetSkillSlot(uint32_t skill_id)
    {
        return GW::SkillbarMgr::GetSkillSlot(static_cast<GW::Constants::SkillID>(skill_id));
    }

    bool UseSkill(uint32_t slot, uint32_t target)
    {
        return GW::SkillbarMgr::UseSkill(slot, target);
    }

    bool UseSkillByID(uint32_t skill_id, uint32_t target)
    {
        return GW::SkillbarMgr::UseSkillByID(skill_id, target);
    }

    void* GetSkillConstantData(uint32_t skill_id)
    {
        return GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(skill_id));
    }

    void* GetAttributeConstantData(uint32_t attribute_id)
    {
        return GW::SkillbarMgr::GetAttributeConstantData(
            static_cast<GW::Constants::Attribute>(attribute_id));
    }

    void* GetPlayerSkillbar()
    {
        return GW::SkillbarMgr::GetPlayerSkillbar();
    }

    void* GetSkillbar(uint32_t agent_id)
    {
        return GW::SkillbarMgr::GetSkillbar(agent_id);
    }

    void* GetHeroSkillbar(uint32_t hero_index)
    {
        return GW::SkillbarMgr::GetHeroSkillbar(hero_index);
    }

    void* GetHoveredSkill()
    {
        return GW::SkillbarMgr::GetHoveredSkill();
    }

    bool GetIsSkillUnlocked(uint32_t skill_id)
    {
        return GW::SkillbarMgr::GetIsSkillUnlocked(static_cast<GW::Constants::SkillID>(skill_id));
    }

    bool GetIsSkillLearnt(uint32_t skill_id)
    {
        return GW::SkillbarMgr::GetIsSkillLearnt(static_cast<GW::Constants::SkillID>(skill_id));
    }

    bool LoadSkillTemplateForAgent(uint32_t agent_id, const char* skill_template)
    {
        return GW::SkillbarMgr::LoadSkillTemplate(agent_id, skill_template);
    }

    bool LoadSkillTemplateString(const char* skill_template)
    {
        return GW::SkillbarMgr::LoadSkillTemplate(skill_template);
    }
}
