#include <GWCA/stdafx.h>

#include <cmath>
#include <mutex>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/GameContext.h>
#include <GWCA/Context/TextParser.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MemoryMgr.h>
#include <GWCA/Managers/RenderMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/Scanner.h>

#include "Internal.h"
#include "ResolverData.h"

namespace {
    using namespace GW;

    using SendUIRoutine = void (__cdecl*)(UI::UIMessage, void*, void*);
    using SendFrameRoutine = void (__fastcall*)(void*, void*, UI::UIMessage, void*, void*);
    using GetRootFrameRoutine = UI::Frame* (__cdecl*)();
    using SetFrameStateRoutine = void (__fastcall*)(uint32_t*, void*, uint32_t, uint32_t, uint32_t);
    using TriggerFrameRedrawRoutine = void (__fastcall*)(void*, void*, uint32_t);
    using DrawOnCompassRoutine = void (__cdecl*)(uint32_t, uint32_t, UI::CompassPoint*);
    using DestroyUIComponentRoutine = void (__cdecl*)(uint32_t);
    using DecodeStringRoutine = void (__cdecl*)(const wchar_t*, UI::DecodeStr_Callback, void*);
    using ControllerModeRoutine = int (__cdecl*)();
    using SetFrameTitleRoutine = void (__cdecl*)(uint32_t, const wchar_t*);
    using SetFrameMarginsRoutine = void (__cdecl*)(uint32_t, uint32_t, float*, float*, uint32_t);
    using SetFrameBoundsRoutine = void (__cdecl*)(uint32_t, uint32_t, float*, float*, uint32_t);
    using SetFramePositionRoutine = void (__cdecl*)(uint32_t, uint32_t, float*, uint32_t, uint32_t);
    using AddFrameInteractionRoutine = void (__cdecl*)(uint32_t, UI::UIInteractionCallback, void*);
    using DefaultUICallbackRoutine = void (__cdecl*)(UI::InteractionMessage*, void*, void*);
    using CreateUIComponentRoutine = uint32_t (__cdecl*)(uint32_t, uint32_t, uint32_t,
        UI::UIInteractionCallback, void*, const wchar_t*);
    using PreferenceUIntGetter = uint32_t (__cdecl*)(uint32_t);
    using PreferenceFlagGetter = bool (__cdecl*)(uint32_t);
    using PreferenceStringGetter = wchar_t* (__cdecl*)(uint32_t);
    using PreferenceUIntSetter = void (__cdecl*)(uint32_t, uint32_t);
    using PreferenceFlagSetter = void (__cdecl*)(uint32_t, bool);
    using PreferenceStringSetter = void (__cdecl*)(uint32_t, wchar_t*);
    using SetWindowPositionRoutine = void (__cdecl*)(UI::WindowID, UI::WindowPosition*, uint32_t);

    template <typename Callback>
    struct CallbackEntry {
        int altitude;
        HookEntry* entry;
        Callback callback;
    };

    struct EnumPreferenceInfo {
        const wchar_t* name;
        uint32_t option_count;
        uint32_t* options;
        uint32_t unknown;
        uint32_t type;
    };
    static_assert(sizeof(EnumPreferenceInfo) == 0x14);

    struct NumberPreferenceInfo {
        const wchar_t* name;
        uint32_t flags;
        uint32_t unknown_8;
        uint32_t unknown_c;
        uint32_t (__cdecl* clamp)(uint32_t, uint32_t);
        uint32_t mapping;
    };
    static_assert(sizeof(NumberPreferenceInfo) == 0x18);

    struct CommandLineEntry {
        uint32_t type_flags;
        const wchar_t* name;
        uint32_t index;
    };
    static_assert(sizeof(CommandLineEntry) == 0xc);

    struct AsyncBuffer {
        wchar_t* buffer;
        size_t size;
    };

    std::recursive_mutex g_callback_mutex;
    std::unordered_map<uint32_t, std::vector<CallbackEntry<UI::UIMessageCallback>>> g_ui_callbacks;
    std::unordered_map<uint32_t, std::vector<CallbackEntry<UI::FrameUIMessageCallback>>> g_frame_callbacks;
    std::vector<CallbackEntry<UI::CreateUIComponentCallback>> g_create_callbacks;
    std::unordered_map<HMODULE, std::vector<HookEntry*>> g_module_hook_ownership;
    HookEntry g_module_unload_ui_entry;
    std::unordered_map<uint32_t, uint32_t> g_frame_labels;
    Array<UI::Frame*>* g_frames = nullptr;

    void* g_send_ui_target = nullptr;
    void* g_send_frame_target = nullptr;
    SendUIRoutine g_send_ui_original = nullptr;
    SendFrameRoutine g_send_frame_original = nullptr;
    bool g_send_ui_hook = false;
    bool g_send_frame_hook = false;

    GetRootFrameRoutine g_get_root_frame = nullptr;
    SetFrameStateRoutine g_set_frame_state = nullptr;
    TriggerFrameRedrawRoutine g_redraw_target = nullptr;
    TriggerFrameRedrawRoutine g_redraw_original = nullptr;
    bool g_redraw_hook = false;
    DrawOnCompassRoutine g_draw_target = nullptr;
    DrawOnCompassRoutine g_draw_original = nullptr;
    bool g_draw_hook = false;
    DestroyUIComponentRoutine g_destroy_ui_component = nullptr;
    DecodeStringRoutine g_decode_string = nullptr;
    ControllerModeRoutine g_controller_mode = nullptr;
    SetFrameTitleRoutine g_set_frame_title = nullptr;
    UI::UIInteractionCallback g_multiline_callback = nullptr;
    UI::UIInteractionCallback g_button_callback = nullptr;
    UI::UIInteractionCallback g_text_label_callback = nullptr;
    UI::UIInteractionCallback g_scrollable_callback = nullptr;
    UI::UIInteractionCallback g_default_scrollable_page_callback = nullptr;
    SetFrameMarginsRoutine g_set_frame_margins_target = nullptr;
    SetFrameMarginsRoutine g_set_frame_margins_original = nullptr;
    SetFrameBoundsRoutine g_set_frame_bounds = nullptr;
    SetFramePositionRoutine g_set_frame_position = nullptr;
    AddFrameInteractionRoutine g_add_frame_interaction = nullptr;
    DefaultUICallbackRoutine g_default_ui_callback = nullptr;
    UI::ArrayByte* g_ui_settings = nullptr;
    bool g_frame_helpers_initialized = false;
    bool g_set_frame_margins_hook = false;
    uint32_t* g_ui_draw_counter = nullptr;
    uint32_t* g_shift_screenshot = nullptr;

    CreateUIComponentRoutine g_create_target = nullptr;
    CreateUIComponentRoutine g_create_original = nullptr;
    bool g_create_hook = false;

    uint32_t* g_preferences_initialized = nullptr;
    PreferenceStringGetter g_get_string_preference = nullptr;
    PreferenceStringSetter g_set_string_preference = nullptr;
    PreferenceFlagGetter g_get_flag_preference = nullptr;
    PreferenceFlagSetter g_set_flag_preference = nullptr;
    PreferenceUIntGetter g_get_enum_preference = nullptr;
    PreferenceUIntSetter g_set_enum_preference = nullptr;
    PreferenceUIntGetter g_get_number_preference = nullptr;
    PreferenceUIntSetter g_set_number_preference = nullptr;
    EnumPreferenceInfo* g_enum_preference_info = nullptr;
    NumberPreferenceInfo* g_number_preference_info = nullptr;

    UI::TooltipInfo*** g_current_tooltip = nullptr;
    UI::WindowPosition* g_window_positions = nullptr;
    SetWindowPositionRoutine g_set_window_position = nullptr;

    CommandLineEntry* g_command_line_table = nullptr;
    uint8_t g_command_line_count = 0;
    uint8_t* g_command_line_string_base = nullptr;
    uint32_t* g_command_line_number_base = nullptr;

    bool g_open_links = false;
    HookEntry g_open_links_entry;

    void TrackModuleOwnedUIEntry(HookEntry* entry)
    {
        if (!entry) return;
        HMODULE owner = MemoryMgr::GetModuleForPointer(entry, false);
        if (!owner) owner = MemoryMgr::GetModuleForPointer(entry, true);
        if (!owner) return;

        const std::scoped_lock lock(g_callback_mutex);
        // Do not deduplicate: the frozen tracker appends once per registration.
        g_module_hook_ownership[owner].push_back(entry);
    }

    void OnModuleUnloading(HMODULE module)
    {
        const std::scoped_lock lock(g_callback_mutex);
        const auto found = g_module_hook_ownership.find(module);
        if (found == g_module_hook_ownership.end()) return;

        // Legacy copies the owned-entry vector before removing callbacks. Repeated
        // entries intentionally produce repeated, harmless removal attempts.
        const auto owned_entries = found->second;
        for (HookEntry* entry : owned_entries) {
            UI::RemoveCreateUIComponentCallback(entry);
            UI::RemoveUIMessageCallback(entry, UI::UIMessage::kNone);
            UI::RemoveFrameUIMessageCallback(entry);
        }
        g_module_hook_ownership.erase(found);
    }

    void InitializeUIUnloadTracking()
    {
        MemoryMgr::RegisterFreeLibraryCallback(&g_module_unload_ui_entry, &OnModuleUnloading);
    }

    void ShutdownUIUnloadTracking()
    {
        MemoryMgr::RemoveFreeLibraryCallback(&g_module_unload_ui_entry);
        const std::scoped_lock lock(g_callback_mutex);
        g_module_hook_ownership.clear();
    }

    constexpr wchar_t kTermFinal = 0x0000;
    constexpr wchar_t kTermIntermediate = 0x0001;
    constexpr wchar_t kConcatCoded = 0x0002;
    constexpr wchar_t kConcatLiteral = 0x0003;
    constexpr wchar_t kStringCharFirst = 0x0010;
    constexpr wchar_t kWordValueBase = 0x0100;
    constexpr wchar_t kWordBitMore = 0x8000;
    constexpr uint32_t kWordValueRange = 0x7f00;

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return Scanner::IsValidPtr(address, ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    template <typename T>
    T* ReadPointer(uintptr_t operand, ScannerSection section)
    {
        if (!operand) return nullptr;
        const uintptr_t address = *reinterpret_cast<const uintptr_t*>(operand);
        return Scanner::IsValidPtr(address, section)
            ? reinterpret_cast<T*>(address) : nullptr;
    }

    template <typename T>
    T* ReadDataPointer(uintptr_t operand)
    {
        return ReadPointer<T>(operand, ScannerSection::Section_DATA);
    }

    template <typename T>
    T* ReadRDataPointer(uintptr_t operand)
    {
        return ReadPointer<T>(operand, ScannerSection::Section_RDATA);
    }

    template <typename Entry>
    void InsertStable(std::vector<Entry>& entries, Entry entry)
    {
        const auto insertion = std::find_if(entries.begin(), entries.end(), [&](const Entry& current) {
            return current.altitude > entry.altitude;
        });
        entries.insert(insertion, std::move(entry));
    }

    bool IsValidFrame(const UI::Frame* frame)
    {
        return frame && frame != reinterpret_cast<const UI::Frame*>(UINTPTR_MAX);
    }

    template <typename ValueFrame>
    UI::Frame* ValueFrameBase(ValueFrame* frame)
    {
        return frame ? reinterpret_cast<UI::Frame*>(reinterpret_cast<uint8_t*>(frame) + sizeof(void*)) : nullptr;
    }

    template <typename ValueFrame>
    ValueFrame* ValueFrameObject(UI::Frame* frame)
    {
        return frame ? reinterpret_cast<ValueFrame*>(reinterpret_cast<uint8_t*>(frame) - sizeof(void*)) : nullptr;
    }

    bool PreferencesInitialized()
    {
        return g_preferences_initialized && *g_preferences_initialized == 1;
    }

    uint32_t HashFrameLabel(const wchar_t* label)
    {
        static constexpr uint32_t table[] = {
            0x92b9a528, 0x25d4fc88, 0xedcbefb8, 0x51063a80,
            0x91341c61, 0x0261229d, 0x726f48ed, 0xce1c088c,
            0x76253eb5, 0x31e3a0de, 0xa2aad215, 0xca7d6d27,
            0xa5f98970, 0x0541c365, 0x3c14ff04, 0x5056af4f,
        };
        uint32_t rolling = 0xe2c15c9d;
        uint32_t additive = 0x2170a28a;
        uint32_t result = 0x325d1eae;
        for (; label && *label; ++label) {
            uint32_t character = static_cast<uint16_t>(*label);
            if (character >= 'a' && character <= 'z') character -= 0x20;
            rolling = (rolling << 3) ^ character;
            additive += table[rolling & 0xf];
            result ^= rolling + additive;
        }
        return result;
    }

    bool EncChrIsControlCharacter(wchar_t value)
    {
        return value == kTermFinal || value == kTermIntermediate
            || value == kConcatCoded || value == kConcatLiteral;
    }

    bool EncChrIsParam(wchar_t value) { return value >= 0x101 && value <= 0x10f; }
    bool EncChrIsParamSegment(wchar_t value) { return value >= 0x10a && value <= 0x10c; }
    bool EncChrIsParamLiteral(wchar_t value) { return value >= 0x107 && value <= 0x109; }

    bool ValidateTerminatedLiteral(const wchar_t*& data, const wchar_t* term)
    {
        while (data < term) {
            const wchar_t value = *data++;
            if (value < kStringCharFirst) return value == kTermIntermediate;
        }
        return false;
    }

    bool ValidateSingleWord(const wchar_t*& data, const wchar_t* term)
    {
        wchar_t value;
        do {
            if (data >= term) return false;
            value = *data++;
            if ((value & ~kWordBitMore) < kWordValueBase) return false;
        } while (value & kWordBitMore);
        return data < term;
    }

    bool ValidateWord(const wchar_t*& data, const wchar_t* term)
    {
        if (!ValidateSingleWord(data, term)) return false;
        if (!(*data & kWordBitMore)) return true;
        return ValidateSingleWord(data, term);
    }

    bool ValidateEncodedString(const wchar_t*& data, const wchar_t* term)
    {
        bool first = true;
        while (data < term) {
            wchar_t value = 0;
            if (!first) {
                value = *data++;
                if (value == kTermFinal) return data == term;
                if (value == kTermIntermediate) return data < term;
                if (value == kConcatLiteral) {
                    if (ValidateTerminatedLiteral(data, term)) continue;
                    return false;
                }
            }
            if (!ValidateWord(data, term)) return false;
            while (data < term && !EncChrIsControlCharacter(*data)) {
                value = *data++;
                if (!EncChrIsParam(value)) continue;
                if (EncChrIsParamLiteral(value)) {
                    if (!ValidateTerminatedLiteral(data, term)) return false;
                } else if (EncChrIsParamSegment(value)) {
                    if (!ValidateEncodedString(data, term)) return false;
                } else if (!ValidateSingleWord(data, term)) {
                    return false;
                }
            }
            first = false;
        }
        return false;
    }

    void __cdecl CopyDecodedString(void* param, const wchar_t* value)
    {
        const auto buffer = static_cast<AsyncBuffer*>(param);
        if (buffer && buffer->buffer && buffer->size)
            wcsncpy_s(buffer->buffer, buffer->size, value ? value : L"", _TRUNCATE);
        delete buffer;
    }

    void __cdecl SendUIDetour(UI::UIMessage message, void* wparam, void* lparam)
    {
        Hook::EnterHook();
        UI::SendUIMessage(message, wparam, lparam);
        Hook::LeaveHook();
    }

    void __fastcall SendFrameDetour(void* frame_context, void*, UI::UIMessage message, void* wparam, void* lparam)
    {
        Hook::EnterHook();
        auto* frame = reinterpret_cast<UI::Frame*>(static_cast<uint8_t*>(frame_context) - offsetof(UI::Frame, frame_callbacks));
        UI::SendFrameUIMessage(frame, message, wparam, lparam);
        Hook::LeaveHook();
    }

    void __fastcall RedrawDetour(void* context, void* edx, uint32_t redraw)
    {
        Hook::EnterHook();
        if (g_redraw_original) g_redraw_original(context, edx, redraw);
        Hook::LeaveHook();
    }

    void __cdecl DrawDetour(uint32_t session_id, uint32_t count, UI::CompassPoint* points)
    {
        Hook::EnterHook();
        if (g_draw_original) g_draw_original(session_id, count, points);
        Hook::LeaveHook();
    }

    uint32_t __cdecl CreateDetour(uint32_t parent, uint32_t flags, uint32_t tab,
        UI::UIInteractionCallback callback, void* wparam, const wchar_t* label)
    {
        Hook::EnterHook();
        UI::CreateUIComponentPacket packet{parent, flags, tab, callback, wparam, const_cast<wchar_t*>(label)};
        std::vector<CallbackEntry<UI::CreateUIComponentCallback>> callbacks;
        {
            const std::scoped_lock lock(g_callback_mutex);
            callbacks = g_create_callbacks;
        }
        size_t next = 0;
        while (next < callbacks.size() && callbacks[next].altitude <= 0)
            callbacks[next++].callback(&packet);
        const uint32_t result = g_create_original
            ? g_create_original(packet.frame_id, packet.component_flags, packet.tab_index,
                packet.event_callback, packet.wparam, packet.component_label) : 0;
        if (UI::Frame* frame = UI::GetFrameById(result); frame && frame->relation.frame_hash_id) {
            const std::scoped_lock lock(g_callback_mutex);
            g_frame_labels[frame->relation.frame_hash_id] = frame->frame_id;
        }
        while (next < callbacks.size()) callbacks[next++].callback(&packet);
        Hook::LeaveHook();
        return result;
    }

    void __cdecl SetFrameMarginsDetour(uint32_t frame_id, uint32_t flags,
        float* size, float* input_mask, uint32_t type)
    {
        Hook::EnterHook();
        if (g_set_frame_margins_original)
            g_set_frame_margins_original(frame_id, flags, size, input_mask, type);
        Hook::LeaveHook();
    }

    void EnsureFrameHelpers()
    {
        if (g_frame_helpers_initialized) return;
        g_frame_helpers_initialized = true;

        g_button_callback = TextFunction<UI::UIInteractionCallback>(Scanner::ToFunctionStart(
            Scanner::FindAssertion("UiCtlBtn.cpp", "!s_btnCheckImageList", 0, 0), 0xff));
        g_text_label_callback = TextFunction<UI::UIInteractionCallback>(Scanner::ToFunctionStart(
            Scanner::FindAssertion("CtlText.cpp",
                "FrameTestStyles(hdr.frameId, CTLTEXT_STYLE_MODEL)", 0, 0), 0xfff));

        const uintptr_t scrollable_operand = Scanner::Find(
            "\x81\xe1\x00\x00\xf8\xff", "xxxxxx", -4, ScannerSection::Section_TEXT);
        if (scrollable_operand) {
            const uintptr_t callback = *reinterpret_cast<const uintptr_t*>(scrollable_operand);
            g_scrollable_callback = TextFunction<UI::UIInteractionCallback>(callback);
        }
        g_default_scrollable_page_callback = TextFunction<UI::UIInteractionCallback>(
            Scanner::ToFunctionStart(Scanner::FindAssertion("CtlFrameList.cpp",
                "No valid case for switch variable 'msg.relation'", 0, 0), 0xfff));

        g_set_frame_margins_target = TextFunction<SetFrameMarginsRoutine>(
            Scanner::ToFunctionStart(Scanner::FindAssertion("FrApi.cpp",
                "params->inputMask < FrameMarginsParams::INPUT_ILLEGAL_BIT_FIRST", 0, 0), 0xfff));
        if (g_set_frame_margins_target) {
            void* target = reinterpret_cast<void*>(g_set_frame_margins_target);
            g_set_frame_margins_hook = Hook::CreateHook(&target,
                reinterpret_cast<void*>(&SetFrameMarginsDetour),
                reinterpret_cast<void**>(&g_set_frame_margins_original)) == 0;
            g_set_frame_margins_target = reinterpret_cast<SetFrameMarginsRoutine>(target);
            if (g_set_frame_margins_hook) Hook::EnableHooks(target);
        }
    }

    UI::Frame* CreateTypedFrame(uint32_t parent_frame_id, uint32_t flags,
        uint32_t child_offset_id, UI::UIInteractionCallback callback, void* context,
        const wchar_t* frame_label)
    {
        if (!callback) return nullptr;
        UI::Frame* parent = UI::GetFrameById(parent_frame_id);
        if (!parent) return nullptr;
        while (UI::GetChildFrame(parent, child_offset_id)) ++child_offset_id;
        const uint32_t frame_id = UI::CreateUIComponent(parent_frame_id, flags,
            child_offset_id, callback, context, frame_label);
        return frame_id ? UI::GetFrameById(frame_id) : nullptr;
    }

    template <typename FrameType, typename LabelGetter>
    FrameType* FindEncodedFrame(const wchar_t* encoded_string, bool partial_match,
        UI::UIInteractionCallback frame_callback, LabelGetter&& get_label)
    {
        if (!encoded_string || !*encoded_string || !frame_callback || !g_frames || !g_frames->valid())
            return nullptr;

        std::map<std::wstring, FrameType*> frames;
        for (uint32_t id = 0; id < g_frames->size(); ++id) {
            UI::Frame* frame = UI::GetFrameById(id);
            if (!frame || !frame->frame_callbacks.valid()) continue;
            const bool matching_type = std::any_of(frame->frame_callbacks.begin(),
                frame->frame_callbacks.end(), [frame_callback](const UI::FrameInteractionCallback& entry) {
                    return entry.callback == frame_callback;
                });
            if (!matching_type) continue;
            auto* typed_frame = reinterpret_cast<FrameType*>(frame);
            const wchar_t* label = get_label(typed_frame);
            if (label) frames[label] = typed_frame;
        }

        if (const auto exact = frames.find(encoded_string); exact != frames.end()) return exact->second;
        if (!partial_match) return nullptr;
        const size_t prefix_length = wcslen(encoded_string);
        for (const auto& [label, frame] : frames) {
            if (label.size() >= prefix_length && !label.compare(0, prefix_length, encoded_string))
                return frame;
        }
        return nullptr;
    }

    struct NativeOpenSkillTemplatePacket {
        uint32_t category;
        uint32_t target;
        SkillbarMgr::SkillTemplate skill_template;
    };
    static_assert(sizeof(NativeOpenSkillTemplatePacket) == 0x94);
    static_assert(offsetof(NativeOpenSkillTemplatePacket, skill_template) == 0x08);

    bool IsLegacyChatTemplate(const void* wparam)
    {
        if (!wparam) return false;
        const auto* packet = static_cast<const UI::ChatTemplate*>(wparam);
        const uintptr_t buffer = reinterpret_cast<uintptr_t>(packet->code.m_buffer);
        return buffer >= 0x10000u && !(buffer & 3u)
            && packet->code.valid() && packet->code.m_size > 0
            && packet->code.m_size <= 256;
    }

    bool TranslateLegacySkillTemplate(const UI::ChatTemplate& legacy,
        NativeOpenSkillTemplatePacket& native)
    {
        // Current Gw.exe only accepts category 0 (skill template) or 1
        // (equipment template) in the first dword. The inherited GWCA packet
        // used that dword for agent_id, so only its actively used default
        // skill-template form can be translated without changing semantics.
        if (legacy.agent_id != 0 || legacy.type != 0) return false;

        std::string encoded;
        encoded.reserve(legacy.code.m_size);
        for (uint32_t index = 0; index < legacy.code.m_size; ++index) {
            const wchar_t value = legacy.code.m_buffer[index];
            if (!value) break;
            if (value > 0x7f) return false;
            encoded.push_back(static_cast<char>(value));
        }
        if (encoded.empty()) return false;

        native = {};
        return SkillbarMgr::DecodeSkillTemplate(native.skill_template, encoded.c_str());
    }

    bool DispatchOriginalUIMessage(UI::UIMessage message, void* wparam, void* lparam)
    {
        if (!g_send_ui_original) return false;
        if (message != UI::UIMessage::kOpenTemplate || !IsLegacyChatTemplate(wparam)) {
            g_send_ui_original(message, wparam, lparam);
            return true;
        }

        NativeOpenSkillTemplatePacket native{};
        if (!TranslateLegacySkillTemplate(*static_cast<UI::ChatTemplate*>(wparam), native))
            return false;
        g_send_ui_original(message, &native, lparam);
        return true;
    }

    void OnOpenTemplate(HookStatus* status, UI::UIMessage, void* wparam, void*)
    {
        if (!g_open_links || !status || !IsLegacyChatTemplate(wparam)) return;
        const auto packet = static_cast<UI::ChatTemplate*>(wparam);
        if (!packet->name) return;
        if (wcsncmp(packet->name, L"http://", 7) && wcsncmp(packet->name, L"https://", 8)) return;
        status->blocked = true;
        ShellExecuteW(nullptr, L"open", packet->name, nullptr, nullptr, SW_SHOWNORMAL);
    }

    CommandLineEntry* FindCommandLineEntry(const wchar_t* label)
    {
        if (!g_command_line_table || !label) return nullptr;
        for (uint32_t i = 0; i < g_command_line_count; ++i) {
            if (g_command_line_table[i].name && !wcscmp(g_command_line_table[i].name, label))
                return &g_command_line_table[i];
        }
        return nullptr;
    }

    void* CommandLineValue(CommandLineEntry* entry)
    {
        if (!entry) return nullptr;
        switch (entry->type_flags & 0xff00) {
        case 0:
        case 0x400:
            return g_command_line_number_base ? g_command_line_number_base + entry->index : nullptr;
        case 0x300:
            return g_command_line_string_base
                ? g_command_line_string_base + entry->index * 0x208 - 0x58b0 : nullptr;
        default:
            return nullptr;
        }
    }

    template <typename T>
    void ResolveFunctionByString(T& output, const char* anchor, size_t nth = 0)
    {
        const uintptr_t use = nth ? Scanner::FindNthUseOfString(anchor, nth) : Scanner::FindUseOfString(anchor);
        output = TextFunction<T>(Scanner::ToFunctionStart(use));
    }
}

namespace GW::Internal {
    bool InitializeUI()
    {
        const auto frame_resolver = ResolverData::kAssertions[2];
        const uintptr_t frame_operand = Scanner::FindAssertion(frame_resolver.file, frame_resolver.message,
            frame_resolver.line, frame_resolver.offset);
        if (frame_operand) g_frames = ReadDataPointer<Array<UI::Frame*>>(frame_operand);

        const uintptr_t send_frame_call = Scanner::Find(ResolverData::kSendFramePattern,
            ResolverData::kSendFrameMask, 3, ScannerSection::Section_TEXT);
        const uintptr_t send_frame = Scanner::FunctionFromNearCall(send_frame_call);
        if (send_frame) {
            g_send_frame_target = reinterpret_cast<void*>(send_frame);
            g_send_frame_hook = Hook::CreateHook(&g_send_frame_target, reinterpret_cast<void*>(&SendFrameDetour),
                reinterpret_cast<void**>(&g_send_frame_original)) == 0;
        }

        const uintptr_t send_ui_call = Scanner::Find(ResolverData::kSendUIMessagePattern,
            ResolverData::kSendUIMessageMask, 5, ScannerSection::Section_TEXT);
        const uintptr_t send_ui = Scanner::FunctionFromNearCall(send_ui_call);
        if (send_ui) {
            g_send_ui_target = reinterpret_cast<void*>(send_ui);
            g_send_ui_hook = Hook::CreateHook(&g_send_ui_target, reinterpret_cast<void*>(&SendUIDetour),
                reinterpret_cast<void**>(&g_send_ui_original)) == 0;
        }

        // The following recipes are transcribed from gwca.dll's UI module initializer.
        uintptr_t anchor = Scanner::FindAssertion("FrRelation.cpp", "s_codeTable.Head()", 0, 0);
        if (anchor) {
            g_get_root_frame = TextFunction<GetRootFrameRoutine>(Scanner::FindInRange(
                "\xcc\xcc\xcc\xcc", "xxxx", 4, static_cast<DWORD>(anchor),
                static_cast<DWORD>(anchor - 0xff)));
        }

        uintptr_t operand = Scanner::FindAssertion("\\Code\\Gw\\Ui\\UiRoot.cpp", "!s_count++", 0, -0xd);
        if (operand) {
            const uintptr_t counter = *reinterpret_cast<uintptr_t*>(operand) - 0x10;
            if (Scanner::IsValidPtr(counter, ScannerSection::Section_DATA))
                g_ui_draw_counter = reinterpret_cast<uint32_t*>(counter);
        }

        operand = Scanner::Find(
            "\x75\x19\x6a\x00\xc7\x05\x00\x00\x00\x00\x01\x00",
            "xxxxxx????xx", 6, ScannerSection::Section_TEXT);
        g_shift_screenshot = ReadDataPointer<uint32_t>(operand);

        g_redraw_target = TextFunction<TriggerFrameRedrawRoutine>(Scanner::ToFunctionStart(
            Scanner::Find("\x6a\x00\x6a\x00\x68\x00\x20\x00\x00", "xxxxxxxxx")));
        if (g_redraw_target) {
            void* target = reinterpret_cast<void*>(g_redraw_target);
            g_redraw_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&RedrawDetour),
                reinterpret_cast<void**>(&g_redraw_original)) == 0;
            g_redraw_target = reinterpret_cast<TriggerFrameRedrawRoutine>(target);
        }

        anchor = Scanner::FindAssertion("\\Code\\Gw\\Pref\\PrApi.cpp",
            "location < arrsize(s_flushDelay)", 0, 0);
        operand = anchor ? Scanner::FindInRange(
            "\xc7\x05\x00\x00\x00\x00\x01\x00\x00\x00", "xx????xxxx", 2,
            static_cast<DWORD>(anchor), static_cast<DWORD>(anchor - 0xff)) : 0;
        g_preferences_initialized = ReadDataPointer<uint32_t>(operand);

        ResolveFunctionByString(g_get_string_preference, "pref < PREF_STRINGS");
        ResolveFunctionByString(g_set_string_preference, "pref < PREF_STRINGS", 1);
        ResolveFunctionByString(g_get_flag_preference, "pref < PREF_FLAGS");
        ResolveFunctionByString(g_set_flag_preference, "pref < PREF_FLAGS", 1);
        ResolveFunctionByString(g_get_enum_preference, "pref < PREF_ENUMS");
        ResolveFunctionByString(g_set_enum_preference, "tableCount");
        ResolveFunctionByString(g_get_number_preference, "pref < PREF_VALUES");
        ResolveFunctionByString(g_set_number_preference, "pref < PREF_VALUES", 1);

        operand = Scanner::FindAssertion("\\Code\\Gw\\Pref\\PrConst.cpp",
            "pref < arrsize(s_enumInfo)", 0, 0x15);
        if (operand) g_enum_preference_info = ReadRDataPointer<EnumPreferenceInfo>(operand);
        operand = Scanner::FindAssertion("\\Code\\Gw\\Pref\\PrConst.cpp",
            "pref < arrsize(s_valueInfo)", 0, 0x15);
        if (operand) g_number_preference_info = ReadRDataPointer<NumberPreferenceInfo>(operand);

        anchor = Scanner::FindAssertion("Param.cpp", "parser", 0, 0);
        operand = anchor ? Scanner::FindInRange("\x6a\x00\x68", "x?x", 0,
            static_cast<DWORD>(anchor), static_cast<DWORD>(anchor - 0x30)) : 0;
        if (operand) {
            g_command_line_count = *reinterpret_cast<uint8_t*>(operand + 1);
            g_command_line_table = ReadRDataPointer<CommandLineEntry>(operand + 3);
        }
        anchor = Scanner::ToFunctionStart(Scanner::FindAssertion("Param.cpp",
            "flag - PARAM_FLAG_FIRST < (sizeof(s_flags) / sizeof((s_flags)[0]))", 0, 0));
        operand = anchor ? Scanner::FindInRange("\x8b\x04", "xx", 3,
            static_cast<DWORD>(anchor), static_cast<DWORD>(anchor + 0x40)) : 0;
        if (operand) g_command_line_string_base = ReadDataPointer<uint8_t>(operand);
        anchor = Scanner::ToFunctionStart(Scanner::FindAssertion("Param.cpp",
            "value - PARAM_VALUE_FIRST < (sizeof(s_values) / sizeof((s_values)[0]))", 0, 0));
        operand = anchor ? Scanner::FindInRange("\x8b\x04", "xx", 3,
            static_cast<DWORD>(anchor), static_cast<DWORD>(anchor + 0x40)) : 0;
        if (operand) g_command_line_number_base = ReadDataPointer<uint32_t>(operand);

        anchor = Scanner::ToFunctionStart(Scanner::FindAssertion("\\Code\\Engine\\Frame\\FrTip.cpp",
            "CMsg::Validate(id)", 0, 0));
        if (anchor) g_current_tooltip = ReadDataPointer<UI::TooltipInfo**>(anchor + 9);

        ResolveFunctionByString(g_set_window_position, "pref < arrsize(s_windows)");
        anchor = Scanner::FindNthUseOfString("pref < PREF_WINDOWS", 0);
        operand = anchor ? Scanner::FindInRange("\x8d\x14\xbf", "xxx", 6,
            static_cast<DWORD>(anchor), static_cast<DWORD>(anchor + 0xff)) : 0;
        if (operand) g_window_positions = ReadDataPointer<UI::WindowPosition>(operand);

        ResolveFunctionByString(g_decode_string,
            "(codedString[0] & ~WORD_BIT_MORE) >= WORD_VALUE_BASE");

        g_draw_target = TextFunction<DrawOnCompassRoutine>(Scanner::ToFunctionStart(Scanner::FindAssertion(
            "\\Code\\Gw\\Char\\CharMsg.cpp", "knotCount <= arrsize(message.knotData)", 0, 0)));
        if (g_draw_target) {
            void* target = reinterpret_cast<void*>(g_draw_target);
            g_draw_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&DrawDetour),
                reinterpret_cast<void**>(&g_draw_original)) == 0;
            g_draw_target = reinterpret_cast<DrawOnCompassRoutine>(target);
        }

        g_create_target = TextFunction<CreateUIComponentRoutine>(Scanner::ToFunctionStart(
            Scanner::Find("\x33\xd2\x89\x45\x08\xb9\xc8\x01\x00\x00", "xxxxxxxxxx")));
        if (g_create_target) {
            void* target = reinterpret_cast<void*>(g_create_target);
            g_create_hook = Hook::CreateHook(&target, reinterpret_cast<void*>(&CreateDetour),
                reinterpret_cast<void**>(&g_create_original)) == 0;
            g_create_target = reinterpret_cast<CreateUIComponentRoutine>(target);
        }

        // Legacy GWCA used the ten bytes at the assertion site as a build-local signature,
        // then selected the next occurrence. Replaying that recipe avoids mistaking the
        // assertion-bearing caller for FrApi's actual destroy routine.
        anchor = Scanner::FindAssertion("FrApi.cpp", "frame->state.Test(FRAME_STATE_CREATED)", 0, 0);
        const uintptr_t destroy_match = anchor ? Scanner::FindInRange(
            reinterpret_cast<const char*>(anchor), "xxxxxxxxxx", 0,
            static_cast<DWORD>(anchor + 1), static_cast<DWORD>(anchor + 0xffff)) : 0;
        g_destroy_ui_component = TextFunction<DestroyUIComponentRoutine>(
            Scanner::ToFunctionStart(destroy_match));
        g_default_ui_callback = TextFunction<DefaultUICallbackRoutine>(Scanner::ToFunctionStart(
            Scanner::FindAssertion("FrMsg.cpp",
                "hdr.reserved < frame->msg.m_classes.Count()", 0, 0), 0xff));
        g_set_frame_title = TextFunction<SetFrameTitleRoutine>(Scanner::ToFunctionStart(
            Scanner::FindAssertion("FrApi.cpp", "encodedTitle", 0, 0)));
        g_set_frame_bounds = TextFunction<SetFrameBoundsRoutine>(
            Scanner::ToFunctionStart(Scanner::FindUseOfString("occupiedDims"), 0xfff));
        g_set_frame_position = TextFunction<SetFramePositionRoutine>(Scanner::ToFunctionStart(
            Scanner::FindUseOfString("params->inputMask < FrameMarginsParams::INPUT_ILLEGAL_BIT_FIRST"), 0xfff));

        operand = Scanner::Find("\x8d\x4b\x28\x89\x73\x24\x8b", "xxxxxxx", 0x10);
        if (operand) g_ui_settings = ReadDataPointer<UI::ArrayByte>(operand);

        const uintptr_t cd_key_use = Scanner::FindUseOfString(L"ActCdKey");
        const uintptr_t add_callback_call = cd_key_use ? Scanner::FindInRange(
            "\xe8", "x", 0, static_cast<DWORD>(cd_key_use - 1),
            static_cast<DWORD>(cd_key_use - 0xff)) : 0;
        g_add_frame_interaction = TextFunction<AddFrameInteractionRoutine>(
            Scanner::FunctionFromNearCall(add_callback_call));
        g_set_frame_state = TextFunction<SetFrameStateRoutine>(Scanner::ToFunctionStart(
            Scanner::Find("\x0b\x45\x08\x33\x45\x10", "xxxxxx")));
        g_controller_mode = TextFunction<ControllerModeRoutine>(Scanner::FunctionFromNearCall(
            Scanner::Find("\x6a\x0e\xe8\x00\x00\x00\x00\x83\xc4\x0c\xe8", "xxx??xxxxxx", 10)));
        g_multiline_callback = TextFunction<UI::UIInteractionCallback>(Scanner::ToFunctionStart(
            Scanner::Find("\x83\xc0\xf8\x83\xf8\x5b", "xxxxxx")));

        g_frame_labels.clear();
        if (g_frames && g_frames->valid()) {
            for (size_t id = 0; id < g_frames->size(); ++id) {
                UI::Frame* frame = UI::GetFrameById(static_cast<uint32_t>(id));
                if (frame && frame->relation.frame_hash_id)
                    g_frame_labels[frame->relation.frame_hash_id] = frame->frame_id;
            }
        }

        InitializeUIUnloadTracking();
        return g_frames && g_send_frame_hook && g_send_ui_hook;
    }

    void ExitUI()
    {
        DisableUIHooks();
        ShutdownUIUnloadTracking();
        if (g_create_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_create_target));
        if (g_set_frame_margins_hook) {
            Hook::DisableHooks(reinterpret_cast<void*>(g_set_frame_margins_target));
            Hook::RemoveHook(reinterpret_cast<void*>(g_set_frame_margins_target));
        }
        if (g_draw_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_draw_target));
        if (g_redraw_hook) Hook::RemoveHook(reinterpret_cast<void*>(g_redraw_target));
        if (g_send_frame_hook) Hook::RemoveHook(g_send_frame_target);
        if (g_send_ui_hook) Hook::RemoveHook(g_send_ui_target);
        const std::scoped_lock lock(g_callback_mutex);
        g_ui_callbacks.clear();
        g_frame_callbacks.clear();
        g_create_callbacks.clear();
        g_frame_labels.clear();
        g_frames = nullptr;
        g_send_ui_target = g_send_frame_target = nullptr;
        g_send_ui_original = nullptr;
        g_send_frame_original = nullptr;
        g_get_root_frame = nullptr;
        g_set_frame_state = nullptr;
        g_redraw_target = g_redraw_original = nullptr;
        g_draw_target = g_draw_original = nullptr;
        g_create_target = g_create_original = nullptr;
        g_destroy_ui_component = nullptr;
        g_decode_string = nullptr;
        g_controller_mode = nullptr;
        g_set_frame_title = nullptr;
        g_multiline_callback = nullptr;
        g_button_callback = nullptr;
        g_text_label_callback = nullptr;
        g_scrollable_callback = nullptr;
        g_default_scrollable_page_callback = nullptr;
        g_set_frame_margins_target = nullptr;
        g_set_frame_margins_original = nullptr;
        g_set_frame_bounds = nullptr;
        g_set_frame_position = nullptr;
        g_add_frame_interaction = nullptr;
        g_default_ui_callback = nullptr;
        g_ui_settings = nullptr;
        g_frame_helpers_initialized = false;
        g_set_frame_margins_hook = false;
        g_ui_draw_counter = nullptr;
        g_shift_screenshot = nullptr;
        g_preferences_initialized = nullptr;
        g_get_string_preference = nullptr;
        g_set_string_preference = nullptr;
        g_get_flag_preference = nullptr;
        g_set_flag_preference = nullptr;
        g_get_enum_preference = nullptr;
        g_set_enum_preference = nullptr;
        g_get_number_preference = nullptr;
        g_set_number_preference = nullptr;
        g_enum_preference_info = nullptr;
        g_number_preference_info = nullptr;
        g_current_tooltip = nullptr;
        g_window_positions = nullptr;
        g_set_window_position = nullptr;
        g_command_line_table = nullptr;
        g_command_line_count = 0;
        g_command_line_string_base = nullptr;
        g_command_line_number_base = nullptr;
        g_send_ui_hook = g_send_frame_hook = g_redraw_hook = g_draw_hook = g_create_hook = false;
    }

    void EnableUIHooks()
    {
        if (g_send_frame_hook) Hook::EnableHooks(g_send_frame_target);
        if (g_send_ui_hook) Hook::EnableHooks(g_send_ui_target);
        if (g_redraw_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_redraw_target));
        if (g_draw_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_draw_target));
        if (g_create_hook) Hook::EnableHooks(reinterpret_cast<void*>(g_create_target));
        UI::RegisterUIMessageCallback(&g_open_links_entry, UI::UIMessage::kOpenTemplate, &OnOpenTemplate);
    }

    void DisableUIHooks()
    {
        UI::RemoveUIMessageCallback(&g_open_links_entry);
        if (g_create_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_create_target));
        if (g_draw_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_draw_target));
        if (g_redraw_hook) Hook::DisableHooks(reinterpret_cast<void*>(g_redraw_target));
        if (g_send_frame_hook) Hook::DisableHooks(g_send_frame_target);
        if (g_send_ui_hook) Hook::DisableHooks(g_send_ui_target);
    }
}

namespace GW::UI {
    Frame* FrameRelation::GetFrame()
    {
        return reinterpret_cast<Frame*>(reinterpret_cast<uint8_t*>(this) - offsetof(Frame, relation));
    }

    Frame* FrameRelation::GetParent() const
    {
        return parent
            ? reinterpret_cast<Frame*>(reinterpret_cast<uint8_t*>(parent) - offsetof(Frame, relation))
            : nullptr;
    }

    Frame* GetFrameById(uint32_t frame_id)
    {
        if (!g_frames || !g_frames->valid()) return nullptr;
        const auto slot = g_frames->get(frame_id);
        const auto frame = slot ? *slot : nullptr;
        return IsValidFrame(frame) ? frame : nullptr;
    }

    Frame* GetRootFrame()
    {
        return g_get_root_frame ? g_get_root_frame() : nullptr;
    }

    Frame* GetParentFrame(Frame* frame)
    {
        return frame ? frame->relation.GetParent() : nullptr;
    }

    Frame* GetChildFrame(Frame* parent, uint32_t child_offset)
    {
        if (!parent) return nullptr;
        for (auto& relation : parent->relation.children) {
            if (relation.child_offset_id == child_offset) return relation.GetFrame();
        }
        return nullptr;
    }

    Frame* GetFrameByLabel(const wchar_t* frame_label)
    {
        if (!frame_label || !*frame_label) return nullptr;
        const uint32_t hash = HashFrameLabel(frame_label);
        if (!hash) return nullptr;
        const std::scoped_lock lock(g_callback_mutex);
        const auto found = g_frame_labels.find(hash);
        if (found == g_frame_labels.end()) return nullptr;
        Frame* frame = GetFrameById(found->second);
        if (frame && frame->relation.frame_hash_id == hash) return frame;
        // Legacy GWCA invalidates a stale cache entry and does not fall back to an
        // older frame that happened to share the hash.
        g_frame_labels.erase(found);
        return nullptr;
    }

    void* GetFrameContext(Frame* frame)
    {
        if (!frame || !frame->frame_callbacks.valid()) return nullptr;
        for (const auto& callback : frame->frame_callbacks) {
            if (callback.callback && callback.uictl_context
                && static_cast<int32_t>(callback.callback_state) < 0)
                return callback.uictl_context;
        }
        return nullptr;
    }

    void* GetLastFrameContext(Frame* frame)
    {
        if (!frame || !frame->frame_callbacks.valid()) return nullptr;
        for (size_t i = frame->frame_callbacks.size(); i; --i) {
            const auto& callback = frame->frame_callbacks[i - 1];
            if (callback.callback && callback.uictl_context
                && static_cast<int32_t>(callback.callback_state) < 0)
                return callback.uictl_context;
        }
        return nullptr;
    }

    bool SendUIMessage(UIMessage message, void* wparam, void* lparam)
    {
        std::vector<CallbackEntry<UIMessageCallback>> callbacks;
        {
            const std::scoped_lock lock(g_callback_mutex);
            const auto found = g_ui_callbacks.find(static_cast<uint32_t>(message));
            if (found != g_ui_callbacks.end()) callbacks = found->second;
        }

        const bool suppressed = (static_cast<uint32_t>(message) & 0x30000000u) == 0x30000000u;
        if (callbacks.empty()) {
            if (!suppressed) {
                if (!DispatchOriginalUIMessage(message, wparam, lparam)) return false;
            }
            return true;
        }

        HookStatus status;
        size_t next = 0;
        while (next < callbacks.size() && callbacks[next].altitude <= 0) {
            callbacks[next++].callback(&status, message, wparam, lparam);
            ++status.altitude;
        }

        bool result = !status.blocked;
        if (result) {
            if (!suppressed) {
                result = DispatchOriginalUIMessage(message, wparam, lparam);
            }

            // This legacy side path is deliberately callback-bucket-only. In an
            // explorable area with the 0x40000 map flag, GWCA forwards the message
            // class bit as a second client UI message after the primary dispatch.
            const AreaInfo* map_info = nullptr;
            if (result && Map::GetInstanceType() == Constants::InstanceType::Explorable)
                map_info = Map::GetMapInfo(static_cast<Constants::MapID>(0));
            if (map_info && (map_info->flags & 0x40000) && g_send_ui_original) {
                const auto class_message = static_cast<UIMessage>(
                    (static_cast<uint32_t>(message) >> 28) & 1u);
                g_send_ui_original(class_message, nullptr, reinterpret_cast<void*>(1));
            }
        }

        if (static_cast<uint32_t>(message) == 0x1000008c)
            (void)Map::GetMapInfo(static_cast<Constants::MapID>(0));

        while (next < callbacks.size()) {
            callbacks[next++].callback(&status, message, wparam, lparam);
            ++status.altitude;
        }
        // Positive-altitude observers cannot retroactively change dispatch success.
        return result;
    }

    bool SendFrameUIMessage(Frame* frame, UIMessage message, void* wparam, void* lparam)
    {
        if (!frame || !g_send_frame_original) return false;
        std::vector<CallbackEntry<FrameUIMessageCallback>> callbacks;
        {
            const std::scoped_lock lock(g_callback_mutex);
            const auto found = g_frame_callbacks.find(static_cast<uint32_t>(message));
            if (found != g_frame_callbacks.end()) callbacks = found->second;
        }

        HookStatus status;
        size_t next = 0;
        while (next < callbacks.size() && callbacks[next].altitude <= 0) {
            callbacks[next++].callback(&status, frame, message, wparam, lparam);
            ++status.altitude;
        }
        if (!status.blocked) {
            Hook::EnterHook();
            g_send_frame_original(reinterpret_cast<uint8_t*>(frame) + offsetof(Frame, frame_callbacks),
                nullptr, message, wparam, lparam);
            Hook::LeaveHook();
        }
        const bool result = !status.blocked;
        while (next < callbacks.size()) {
            callbacks[next++].callback(&status, frame, message, wparam, lparam);
            ++status.altitude;
        }
        // Positive-altitude observers cannot retroactively change dispatch success.
        return result;
    }

    void RegisterUIMessageCallback(HookEntry* entry, UIMessage message,
        const UIMessageCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        auto& callbacks = g_ui_callbacks[static_cast<uint32_t>(message)];
        std::erase_if(callbacks, [entry](const auto& current) { return current.entry == entry; });
        InsertStable(callbacks, CallbackEntry<UIMessageCallback>{altitude, entry, callback});
        TrackModuleOwnedUIEntry(entry);
    }

    void RemoveUIMessageCallback(HookEntry* entry, UIMessage message)
    {
        if (!entry) return;
        const std::scoped_lock lock(g_callback_mutex);
        if (message == UIMessage::kNone) {
            for (auto& [id, callbacks] : g_ui_callbacks)
                std::erase_if(callbacks, [entry](const auto& current) { return current.entry == entry; });
            return;
        }
        const auto found = g_ui_callbacks.find(static_cast<uint32_t>(message));
        if (found != g_ui_callbacks.end())
            std::erase_if(found->second, [entry](const auto& current) { return current.entry == entry; });
    }

    void RegisterFrameUIMessageCallback(HookEntry* entry, UIMessage message,
        const FrameUIMessageCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        // Legacy GWCA intentionally permits one entry to listen to several frame messages.
        InsertStable(g_frame_callbacks[static_cast<uint32_t>(message)],
            CallbackEntry<FrameUIMessageCallback>{altitude, entry, callback});
        TrackModuleOwnedUIEntry(entry);
    }

    bool TryRemoveFrameUIMessageCallback(HookEntry* entry)
    {
        if (!entry) return false;
        const std::scoped_lock lock(g_callback_mutex);
        auto removed = false;
        for (auto& [id, callbacks] : g_frame_callbacks) {
            if (std::erase_if(callbacks, [entry](const auto& current) { return current.entry == entry; }))
                removed = true;
        }
        return removed;
    }

    void RemoveFrameUIMessageCallback(HookEntry* entry)
    {
        TryRemoveFrameUIMessageCallback(entry);
    }

    void RegisterCreateUIComponentCallback(HookEntry* entry,
        const CreateUIComponentCallback& callback, int altitude)
    {
        if (!entry || !callback) return;
        const std::scoped_lock lock(g_callback_mutex);
        std::erase_if(g_create_callbacks, [entry](const auto& current) { return current.entry == entry; });
        InsertStable(g_create_callbacks, CallbackEntry<CreateUIComponentCallback>{altitude, entry, callback});
        TrackModuleOwnedUIEntry(entry);
    }

    bool TryRemoveCreateUIComponentCallback(HookEntry* entry)
    {
        if (!entry) return false;
        const std::scoped_lock lock(g_callback_mutex);
        return std::erase_if(g_create_callbacks, [entry](const auto& current) { return current.entry == entry; }) != 0;
    }

    void RemoveCreateUIComponentCallback(HookEntry* entry)
    {
        TryRemoveCreateUIComponentCallback(entry);
    }

    Vec2f FramePosition::GetViewportScale(const Frame* frame) const
    {
        const float width = static_cast<float>(Render::GetViewportWidth());
        const float height = static_cast<float>(Render::GetViewportHeight());
        const float source_width = frame ? frame->position.viewport_width : viewport_width;
        const float source_height = frame ? frame->position.viewport_height : viewport_height;
        return {source_width ? width / source_width : 0.f, source_height ? height / source_height : 0.f};
    }

    Vec2f FramePosition::GetTopLeftOnScreen(const Frame* frame) const
    {
        const Vec2f scale = GetViewportScale(frame);
        const float height = frame ? frame->position.viewport_height : viewport_height;
        return {screen_left * scale.x, (height - screen_top) * scale.y};
    }

    Vec2f FramePosition::GetBottomRightOnScreen(const Frame* frame) const
    {
        const Vec2f scale = GetViewportScale(frame);
        const float height = frame ? frame->position.viewport_height : viewport_height;
        return {screen_right * scale.x, (height - screen_bottom) * scale.y};
    }

    Vec2f FramePosition::GetContentTopLeft(const Frame* frame) const
    {
        const Vec2f scale = GetViewportScale(frame);
        const float height = frame ? frame->position.viewport_height : viewport_height;
        return {content_left * scale.x, (height - content_top) * scale.y};
    }

    Vec2f FramePosition::GetContentBottomRight(const Frame* frame) const
    {
        const Vec2f scale = GetViewportScale(frame);
        const float height = frame ? frame->position.viewport_height : viewport_height;
        return {content_right * scale.x, (height - content_bottom) * scale.y};
    }

    Vec2f FramePosition::GetSizeOnScreen(const Frame* frame) const
    {
        const Vec2f scale = GetViewportScale(frame);
        return {(screen_right - screen_left) * scale.x, (screen_top - screen_bottom) * scale.y};
    }

    Vec2f WindowPosition::xAxis(float multiplier, bool clamp_position) const
    {
        const float extent = static_cast<float>(Render::GetViewportWidth());
        Vec2f result;
        switch (state ^ 1u) {
        case 0: case 8: case 0x20:
            result = {std::round(extent * .5f - multiplier * p1.x),
                std::round(extent * .5f + multiplier * p2.x)};
            break;
        case 0x10: case 0x18: case 0x30:
            result = {std::round(extent - multiplier * p1.x),
                std::round(extent - multiplier * p2.x)};
            break;
        default:
            result = {std::round(multiplier * p1.x), std::round(multiplier * p2.x)};
            break;
        }
        if (clamp_position) {
            const Vec2f unclamped = xAxis(multiplier, false);
            const float width = unclamped.y - unclamped.x;
            result.x = (std::min)((std::max)(0.f, result.x), extent - width);
            result.y = (std::max)((std::min)(extent, result.y), width);
        }
        return result;
    }

    Vec2f WindowPosition::yAxis(float multiplier, bool clamp_position) const
    {
        const float extent = static_cast<float>(Render::GetViewportHeight());
        Vec2f result;
        switch (state ^ 1u) {
        case 0: case 4: case 0x10:
            result = {extent * .5f - multiplier * p1.y, extent * .5f + multiplier * p2.y};
            break;
        case 0x20: case 0x24: case 0x30:
            result = {extent - multiplier * p1.y, extent - multiplier * p2.y};
            break;
        default:
            result = {multiplier * p1.y, multiplier * p2.y};
            break;
        }
        if (clamp_position) {
            const Vec2f unclamped = yAxis(multiplier, false);
            const float height = unclamped.y - unclamped.x;
            result.x = (std::min)((std::max)(0.f, result.x), extent - height);
            result.y = (std::max)((std::min)(extent, result.y), height);
        }
        return result;
    }

    bool GetIsUIDrawn()
    {
        return !g_ui_draw_counter || *g_ui_draw_counter == 0;
    }

    bool GetIsShiftScreenShot()
    {
        return g_shift_screenshot && *g_shift_screenshot != 0;
    }

    bool GetIsWorldMapShowing()
    {
        return Map::GetWorldMapContext() != nullptr;
    }

    bool IsInControllerMode()
    {
        return g_controller_mode && g_controller_mode() != -1;
    }

    bool IsInControllerCursorMode()
    {
        if (!IsInControllerMode()) return false;
        const Frame* cursor = GetChildFrame(GetRootFrame(), 0);
        return cursor && !cursor->IsHidden();
    }

    bool IsInMobileMode()
    {
        return GetPreference(static_cast<FlagPreference>(0x71));
    }

    bool Keydown(ControlAction key, Frame* target)
    {
        UIPacket::kKeyAction packet{static_cast<uint32_t>(key), 0, 0};
        if (!target) target = GetChildFrame(GetFrameByLabel(L"Game"), 6);
        return SendFrameUIMessage(target, UIMessage::kKeyDown, &packet, nullptr);
    }

    bool Keyup(ControlAction key, Frame* target)
    {
        UIPacket::kKeyAction packet{static_cast<uint32_t>(key), 0, 0};
        if (!target) target = GetChildFrame(GetFrameByLabel(L"Game"), 6);
        return SendFrameUIMessage(target, UIMessage::kKeyUp, &packet, nullptr);
    }

    bool Keypress(ControlAction key, Frame* target)
    {
        if (!Keydown(key, target)) return false;
        GameThread::Enqueue([key, target] { Keyup(key, target); }, true);
        return true;
    }

    void RegisterKeydownCallback(HookEntry* entry, const KeyCallback& callback)
    {
        RegisterFrameUIMessageCallback(entry, UIMessage::kKeyDown,
            [callback](HookStatus* status, const Frame*, UIMessage, void* wparam, void*) {
                if (wparam) callback(status, *static_cast<uint32_t*>(wparam));
            });
    }

    void RemoveKeydownCallback(HookEntry* entry) { RemoveFrameUIMessageCallback(entry); }

    void RegisterKeyupCallback(HookEntry* entry, const KeyCallback& callback)
    {
        RegisterFrameUIMessageCallback(entry, UIMessage::kKeyUp,
            [callback](HookStatus* status, const Frame*, UIMessage, void* wparam, void*) {
                if (wparam) callback(status, *static_cast<uint32_t*>(wparam));
            });
    }

    void RemoveKeyupCallback(HookEntry* entry) { RemoveFrameUIMessageCallback(entry); }

    bool ButtonClick(Frame* frame)
    {
        return frame && reinterpret_cast<ButtonFrame*>(frame)->Click();
    }

    bool SelectDropdownOption(Frame* frame, uint32_t value)
    {
        return frame && ValueFrameObject<DropdownFrame>(frame)->SetValue(value);
    }

    bool SetFrameTitle(Frame* frame, const wchar_t* title)
    {
        if (!frame || !g_set_frame_title || !title || !*title) return false;
        g_set_frame_title(frame->frame_id, title);
        return true;
    }

    uint32_t CreateUIComponent(uint32_t parent, uint32_t flags, uint32_t tab,
        UIInteractionCallback callback, void* wparam, const wchar_t* label)
    {
        return g_create_target ? g_create_target(parent, flags, tab, callback, wparam, label) : 0;
    }

    void SetFrameBounds(Frame* frame, FrameLayoutMode mode, float* rect, float* size_out)
    {
        if (IsValidFrame(frame) && GetFrameById(frame->frame_id) == frame && g_set_frame_bounds)
            g_set_frame_bounds(frame->frame_id, static_cast<uint32_t>(mode), rect, size_out, 0);
    }

    void SetFramePosition(Frame* frame, FrameLayoutMode mode, float* rect)
    {
        if (IsValidFrame(frame) && GetFrameById(frame->frame_id) == frame && g_set_frame_position)
            g_set_frame_position(frame->frame_id, static_cast<uint32_t>(mode), rect, 0, 1);
    }

    bool SetFrameMargins(Frame* frame, uint32_t flags, float size[4],
        float input_mask[4], uint32_t type)
    {
        EnsureFrameHelpers();
        if (!frame || !g_set_frame_margins_target) return false;
        g_set_frame_margins_target(frame->frame_id, flags, size, input_mask, type);
        return true;
    }

    bool DestroyUIComponent(Frame* frame)
    {
        if (!g_destroy_ui_component || !frame || !frame->IsCreated() || frame->IsBeingDestroyed()) return false;
        g_destroy_ui_component(frame->frame_id);
        return true;
    }

    bool DrawOnCompass(unsigned session_id, unsigned point_count, CompassPoint* points)
    {
        if (!g_draw_target) return false;
        g_draw_target(session_id, point_count, points);
        return true;
    }

    bool SetFrameVisible(Frame* frame, bool visible)
    {
        if (!frame || !g_set_frame_state) return false;
        if (frame->IsVisible() == visible) return true;
        g_set_frame_state(&frame->frame_state, nullptr, 0, 0, 0x200);
        return true;
    }

    bool SetFrameDisabled(Frame* frame, bool disabled)
    {
        if (!frame || !g_set_frame_state) return false;
        if (frame->IsDisabled() == disabled) return true;
        g_set_frame_state(&frame->frame_state, nullptr, 0, 0, 0x10);
        return true;
    }

    bool TriggerFrameRedraw(Frame* frame)
    {
        if (!frame || !g_redraw_target) return false;
        g_redraw_target(reinterpret_cast<uint8_t*>(frame) + offsetof(Frame, field44_0xd0), nullptr, 1);
        return true;
    }

    bool AddFrameCallback(Frame* frame, UIInteractionCallback callback, void* context)
    {
        if (!callback || !IsValidFrame(frame) || GetFrameById(frame->frame_id) != frame) return false;
        auto& callbacks = frame->frame_callbacks;
        const auto index = callbacks.size();
        if (index >= UINT32_MAX / sizeof(FrameInteractionCallback) || !callbacks.resize(index + 1)) return false;
        callbacks[index] = {callback, context, 0};
        return true;
    }

    bool AddFrameUIInteractionCallback(Frame* frame, UIInteractionCallback callback, void* wparam)
    {
        if (!frame || !callback || !g_add_frame_interaction) return false;
        g_add_frame_interaction(frame->frame_id, callback, wparam);
        return true;
    }

    bool Default_UICallback(InteractionMessage* interaction, void* wparam, void* lparam)
    {
        if (!g_default_ui_callback) return false;
        g_default_ui_callback(interaction, wparam, lparam);
        return true;
    }

    void SetOpenLinks(bool toggle) { g_open_links = toggle; }

    TooltipInfo* GetCurrentTooltip()
    {
        if (!g_current_tooltip || !*g_current_tooltip || !**g_current_tooltip) return nullptr;
        TooltipInfo* tooltip = **g_current_tooltip;
        return tooltip->payload ? tooltip : nullptr;
    }

    ArrayByte* GetSettings()
    {
        return g_ui_settings;
    }

    Constants::Language GetTextLanguage()
    {
        return static_cast<Constants::Language>(GetPreference(NumberPreference::Language));
    }

    WindowPosition* GetWindowPosition(WindowID id)
    {
        const uint32_t index = static_cast<uint32_t>(id);
        return g_window_positions && index < WindowID_Count ? g_window_positions + index : nullptr;
    }

    bool SetWindowPosition(WindowID id, WindowPosition* position)
    {
        if (!g_set_window_position || !position || static_cast<uint32_t>(id) >= WindowID_Count) return false;
        g_set_window_position(id, position, 0);
        return true;
    }

    bool SetWindowVisible(WindowID id, bool visible)
    {
        const WindowPosition* current = GetWindowPosition(id);
        if (!current) return false;
        WindowPosition updated = *current;
        if (visible) updated.state |= 1;
        else updated.state &= ~1u;
        return SetWindowPosition(id, &updated);
    }
}

namespace {
    constexpr wchar_t kGeneralOptionsTab[] = {0x8101, 0x1929, 0};
    constexpr wchar_t kGraphicsOptionsTab[] = {0x8101, 0x192c, 0};
    constexpr wchar_t kAudioOptionsTab[] = {0x8101, 0x192d, 0};

    GW::TabsFrame* SelectOptionsTab(const wchar_t* encoded_tab, GW::UI::Frame** created_options)
    {
        using namespace GW;
        if (created_options) *created_options = nullptr;
        UI::Frame* options = UI::GetFrameByLabel(L"Options");
        if (!options) {
            UI::Frame* key_frame = UI::GetChildFrame(UI::GetFrameByLabel(L"Game"), 6);
            if (!UI::Keypress(UI::ControlAction_OpenOptions, UI::GetParentFrame(key_frame))) return nullptr;
            options = UI::GetFrameByLabel(L"Options");
            if (!options) return nullptr;
            if (created_options) *created_options = options;
        }
        auto* tabs = reinterpret_cast<TabsFrame*>(UI::GetChildFrame(options, 1));
        if (!tabs) return nullptr;
        UI::Frame* tab = tabs->GetTabByLabel(encoded_tab);
        return tab && tabs->ChooseTab(tab) ? tabs : nullptr;
    }

    bool SetCheckboxPreference(const wchar_t* tab, const wchar_t* label, bool value)
    {
        GW::UI::Frame* created = nullptr;
        GW::TabsFrame* tabs = SelectOptionsTab(tab, &created);
        bool result = false;
        if (tabs) {
            auto* frame = GW::UI::GetFrameByLabel(label);
            if (frame) result = ValueFrameObject<GW::CheckboxFrame>(frame)->SetChecked(value);
        }
        GW::UI::DestroyUIComponent(created);
        return result;
    }

    bool SetDropdownPreference(const wchar_t* tab, const wchar_t* label, uint32_t value, bool force_index)
    {
        GW::UI::Frame* created = nullptr;
        GW::TabsFrame* tabs = SelectOptionsTab(tab, &created);
        bool result = false;
        if (tabs) {
            auto* frame = GW::UI::GetFrameByLabel(label);
            if (frame) {
                auto* dropdown = ValueFrameObject<GW::DropdownFrame>(frame);
                result = dropdown->HasValueMapping() && !force_index
                    ? dropdown->SelectOption(value) : dropdown->SelectIndex(value);
            }
        }
        GW::UI::DestroyUIComponent(created);
        return result;
    }

    bool SetNamedSliderPreference(const wchar_t* tab, const wchar_t* label, uint32_t value)
    {
        GW::UI::Frame* created = nullptr;
        GW::TabsFrame* tabs = SelectOptionsTab(tab, &created);
        bool result = false;
        if (tabs) {
            auto* frame = GW::UI::GetFrameByLabel(label);
            if (frame) result = ValueFrameObject<GW::SliderFrame>(frame)->SetValue(value);
        }
        GW::UI::DestroyUIComponent(created);
        return result;
    }

    bool SetChildSliderPreference(const wchar_t* tab, uint32_t child_offset, uint32_t value)
    {
        GW::UI::Frame* created = nullptr;
        GW::TabsFrame* tabs = SelectOptionsTab(tab, &created);
        bool result = false;
        if (tabs) {
            GW::UI::Frame* tab_frame = tabs->GetTabByLabel(tab);
            GW::UI::Frame* slider_frame = GW::UI::GetChildFrame(tab_frame, child_offset);
            if (slider_frame) result = ValueFrameObject<GW::SliderFrame>(slider_frame)->SetValue(value);
        }
        GW::UI::DestroyUIComponent(created);
        return result;
    }

    const wchar_t* EnumPreferenceControl(uint32_t preference)
    {
        switch (preference) {
        case 1: return L"DropMultiSample";
        case 2: return L"CboReflectQlty";
        case 3: return L"CboShaderQlty";
        case 4: return L"CboShadowQlty";
        case 5: return L"CboTerrainQlty";
        case 6: return L"DropScale";
        case 7: return L"CboFpsLimit";
        default: return nullptr;
        }
    }

    const wchar_t* NumberPreferenceControl(uint32_t preference, const wchar_t** tab)
    {
        switch (preference) {
        case 10: *tab = kGeneralOptionsTab; return L"LanguagesDropList";
        case 11: *tab = kGeneralOptionsTab; return L"LanguagesAudioDropList";
        case 13: *tab = kGraphicsOptionsTab; return L"DropRefresh";
        case 21: *tab = kGraphicsOptionsTab; return L"CboTextureQlty";
        case 37: *tab = kGraphicsOptionsTab; return L"DropResolution";
        case 39: *tab = kGeneralOptionsTab; return L"ClockDropList";
        default: return nullptr;
        }
    }

    const wchar_t* FlagPreferenceControl(uint32_t preference)
    {
        switch (preference) {
        case 0x41: return L"ChkVsync";
        case 0x52: return L"ChkPlayerResolution";
        case 0x54: return L"ChkNoLod";
        case 0x5e: return L"ChkDpiScaling";
        case 0x61: return L"ChkHdUi";
        case 0x62: return L"ChkBloomHD";
        case 0x64: return L"ChkSsao";
        default: return nullptr;
        }
    }

    bool AudioSliderOffset(uint32_t preference, uint32_t* offset)
    {
        switch (preference) {
        case 19: *offset = 0x11; return true;
        case 23: *offset = 6; return true;
        case 24: *offset = 10; return true;
        case 25: *offset = 8; return true;
        case 26: *offset = 4; return true;
        case 27: *offset = 0xc; return true;
        case 38: *offset = 2; return true;
        default: return false;
        }
    }

    void ApplyRendererPreference(GW::UI::NumberPreference preference)
    {
        using namespace GW;
        const uint32_t id = static_cast<uint32_t>(preference);
        const uint32_t value = UI::GetPreference(preference);
        switch (id) {
        case 8:
            Render::SetGraphicsRendererValue(static_cast<Render::Metric>(4), value, 2);
            Render::SetGraphicsRendererValue(static_cast<Render::Metric>(4), value, 0);
            break;
        case 14: Render::SetGraphicsRendererValue(static_cast<Render::Metric>(10), value, 0); break;
        case 15: Render::SetGraphicsRendererValue(static_cast<Render::Metric>(11), value, 0); break;
        case 22:
            Render::SetGraphicsRendererValue(static_cast<Render::Metric>(12), value, 2);
            Render::SetGraphicsRendererValue(static_cast<Render::Metric>(12), value, 0);
            break;
        case 29: Render::SetGraphicsRendererValue(static_cast<Render::Metric>(6), value, 2); break;
        case 30: Render::SetGraphicsRendererValue(static_cast<Render::Metric>(7), value, 2); break;
        case 31: Render::SetGraphicsRendererValue(static_cast<Render::Metric>(10), value, 2); break;
        case 32: Render::SetGraphicsRendererValue(static_cast<Render::Metric>(11), value, 2); break;
        }
    }
}

namespace GW::UI {
    void AsyncDecodeStr(const wchar_t* encoded, wchar_t* buffer, size_t size)
    {
        if (!buffer || !size) return;
        AsyncDecodeStr(encoded, &CopyDecodedString, new AsyncBuffer{buffer, size});
    }

    void AsyncDecodeStr(const wchar_t* encoded, DecodeStr_Callback callback,
        void* callback_param, Constants::Language language)
    {
        if (!callback) return;
        if (!g_decode_string || !encoded) {
            callback(callback_param, L"");
            return;
        }
        if (!IsValidEncStr(encoded)) {
            callback(callback_param, L"!!!");
            return;
        }
        const auto game = GetGameContext();
        TextParser* parser = game ? game->text_parser : nullptr;
        if (!parser) {
            callback(callback_param, L"");
            return;
        }
        const Constants::Language previous = parser->language_id;
        if (language != static_cast<Constants::Language>(0xff)) parser->language_id = language;
        g_decode_string(encoded, callback, callback_param);
        parser->language_id = previous;
    }

    bool IsValidEncStr(const wchar_t* encoded)
    {
        if (!encoded) return false;
        const wchar_t* term = encoded;
        while (*term) ++term;
        ++term;
        const wchar_t* data = encoded;
        return ValidateEncodedString(data, term) && data == term;
    }

    bool UInt32ToEncStr(uint32_t value, wchar_t* buffer, size_t count)
    {
        if (!buffer || !count) return false;
        uint32_t divisor = 1;
        size_t additional_digits = 0;
        for (uint32_t remaining = value; remaining > 0x7eff; remaining = value / divisor) {
            divisor *= kWordValueRange;
            ++additional_digits;
        }
        if (additional_digits + 2 > count) return false;
        size_t out = 0;
        while (divisor > 1) {
            buffer[out++] = static_cast<wchar_t>(kWordBitMore + kWordValueBase + (value / divisor));
            value %= divisor;
            divisor /= kWordValueRange;
        }
        buffer[out++] = static_cast<wchar_t>(kWordValueBase + value);
        buffer[out] = 0;
        return true;
    }

    uint32_t EncStrToUInt32(const wchar_t* encoded)
    {
        if (!encoded || !*encoded) return 0;
        uint32_t value = 0;
        wchar_t character;
        do {
            character = *encoded++;
            if ((character & ~kWordBitMore) < kWordValueBase) return 0;
            value = value * kWordValueRange + ((character & ~kWordBitMore) - kWordValueBase);
        } while (character & kWordBitMore);
        return value;
    }

    MultiLineTextLabelFrame* GetMultilineTextFrameByEncodedString(
        const wchar_t* encoded_string, const bool partial_match)
    {
        return FindEncodedFrame<MultiLineTextLabelFrame>(encoded_string, partial_match,
            g_multiline_callback, [](MultiLineTextLabelFrame* frame) {
                return frame->GetEncodedLabel();
            });
    }

    ButtonFrame* GetButtonFrameByEncodedString(const wchar_t* encoded_string,
        const bool partial_match)
    {
        EnsureFrameHelpers();
        return FindEncodedFrame<ButtonFrame>(encoded_string, partial_match,
            g_button_callback, [](ButtonFrame* frame) {
                const wchar_t* label = nullptr;
                return frame->GetLabel(&label) ? label : nullptr;
            });
    }

    TextLabelFrame* GetTextFrameByEncodedString(const wchar_t* encoded_string,
        const bool partial_match)
    {
        EnsureFrameHelpers();
        return FindEncodedFrame<TextLabelFrame>(encoded_string, partial_match,
            g_text_label_callback, [](TextLabelFrame* frame) {
                return frame->GetEncodedLabel();
            });
    }

    uint32_t GetPreference(EnumPreference preference)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        return g_get_enum_preference && PreferencesInitialized() && id < 8
            ? g_get_enum_preference(id) : 0;
    }

    uint32_t GetPreferenceOptions(EnumPreference preference, uint32_t** options_out)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        if (!g_enum_preference_info || id >= 8) return 0;
        if (options_out) *options_out = g_enum_preference_info[id].options;
        return g_enum_preference_info[id].option_count;
    }

    uint32_t GetPreference(NumberPreference preference)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        return g_get_number_preference && PreferencesInitialized() && id < 0x2b
            ? g_get_number_preference(id) : 0;
    }

    bool GetPreference(FlagPreference preference)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        return g_get_flag_preference && PreferencesInitialized() && id < 0x72
            ? g_get_flag_preference(id) : false;
    }

    wchar_t* GetPreference(StringPreference preference)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        return g_get_string_preference && PreferencesInitialized() && id < 3
            ? g_get_string_preference(id) : nullptr;
    }

    bool SetPreference(EnumPreference preference, uint32_t value)
    {
        if (!GameThread::IsInGameThread()) {
            GameThread::Enqueue([preference, value] { SetPreference(preference, value); });
            return true;
        }
        const uint32_t id = static_cast<uint32_t>(preference);
        if (const wchar_t* control = EnumPreferenceControl(id))
            return SetDropdownPreference(kGraphicsOptionsTab, control, value, true);
        if (!g_set_enum_preference || !g_get_enum_preference || !PreferencesInitialized() || id >= 8)
            return false;
        uint32_t* options = nullptr;
        const uint32_t count = GetPreferenceOptions(preference, &options);
        if (!options || std::find(options, options + count, value) == options + count) return false;
        g_set_enum_preference(id, value);
        return true;
    }

    bool SetPreference(NumberPreference preference, uint32_t value)
    {
        if (!PreferencesInitialized()) return false;
        if (!GameThread::IsInGameThread()) {
            GameThread::Enqueue([preference, value] { SetPreference(preference, value); });
            return true;
        }
        const uint32_t id = static_cast<uint32_t>(preference);
        const wchar_t* tab = nullptr;
        if (const wchar_t* control = NumberPreferenceControl(id, &tab))
            return SetDropdownPreference(tab, control, value, false);
        if (id == 8) return SetNamedSliderPreference(kGraphicsOptionsTab, L"SliderGamma", value);
        uint32_t child_offset = 0;
        if (AudioSliderOffset(id, &child_offset))
            return SetChildSliderPreference(kAudioOptionsTab, child_offset, value);
        if (!g_set_number_preference || id >= 0x2b) return false;
        if (g_number_preference_info && (g_number_preference_info[id].flags & 1)
            && g_number_preference_info[id].clamp)
            value = g_number_preference_info[id].clamp(id, value);
        g_set_number_preference(id, value);
        GameThread::Enqueue([preference] { ApplyRendererPreference(preference); });
        return true;
    }

    bool SetPreference(FlagPreference preference, bool value)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        if (!g_set_flag_preference || !PreferencesInitialized() || id >= 0x72) return false;
        if (!GameThread::IsInGameThread()) {
            GameThread::Enqueue([preference, value] { SetPreference(preference, value); });
            return true;
        }
        if (const wchar_t* control = FlagPreferenceControl(id))
            return SetCheckboxPreference(kGraphicsOptionsTab, control, value);
        g_set_flag_preference(id, value);
        return true;
    }

    bool SetPreference(StringPreference preference, wchar_t* value)
    {
        const uint32_t id = static_cast<uint32_t>(preference);
        if (!g_set_string_preference || !PreferencesInitialized() || id >= 3) return false;
        if (!GameThread::IsInGameThread()) {
            GameThread::Enqueue([preference, value] { SetPreference(preference, value); });
            return true;
        }
        g_set_string_preference(id, value);
        return true;
    }

    bool GetCommandLinePref(const wchar_t* label, wchar_t** out)
    {
        CommandLineEntry* entry = FindCommandLineEntry(label);
        if (!entry || !out || (entry->type_flags & 0xff00) != 0x300) return false;
        *out = static_cast<wchar_t*>(CommandLineValue(entry));
        return true;
    }

    bool GetCommandLinePref(const wchar_t* label, uint32_t* out)
    {
        CommandLineEntry* entry = FindCommandLineEntry(label);
        if (!entry || !out || (entry->type_flags & 0xff00) != 0x400) return false;
        const auto value = static_cast<uint32_t*>(CommandLineValue(entry));
        if (!value) return false;
        *out = *value;
        return true;
    }

    bool SetCommandLinePref(const wchar_t* label, wchar_t* value)
    {
        wchar_t* output = nullptr;
        if (!value || !GetCommandLinePref(label, &output) || !output) return false;
        wcsncpy_s(output, 0x104, value, _TRUNCATE);
        return true;
    }

    bool SetCommandLinePref(const wchar_t* label, uint32_t value)
    {
        CommandLineEntry* entry = FindCommandLineEntry(label);
        if (!entry || (entry->type_flags & 0xff00) != 0x400) return false;
        auto output = static_cast<uint32_t*>(CommandLineValue(entry));
        if (!output) return false;
        *output = value;
        return true;
    }
}

namespace {
    template <typename T>
    bool SendValueChanged(GW::UI::Frame* frame, uint32_t kind, const T& value)
    {
        if (!frame) return false;
        struct Packet {
            uint32_t frame_id;
            uint32_t child_offset_id;
            uint32_t kind;
            T value;
            uint32_t trailing;
        } packet{frame->frame_id, frame->child_offset_id, kind, value, 0};
        return GW::UI::SendFrameUIMessage(GW::UI::GetParentFrame(frame),
            static_cast<GW::UI::UIMessage>(0x31), &packet, nullptr);
    }
}

namespace GW {
    ButtonFrame* ButtonFrame::Create(uint32_t parent_frame_id, uint32_t flags,
        uint32_t child_offset_id, const wchar_t* button_label, const wchar_t* frame_label)
    {
        EnsureFrameHelpers();
        return reinterpret_cast<ButtonFrame*>(CreateTypedFrame(parent_frame_id, flags,
            child_offset_id, g_button_callback, const_cast<wchar_t*>(button_label), frame_label));
    }

    bool ButtonFrame::GetLabel(const wchar_t** encoded)
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(this));
        if (!context || !*reinterpret_cast<uint32_t*>(context + 0xc)) return false;
        if (encoded) *encoded = *reinterpret_cast<const wchar_t**>(context + 4);
        return true;
    }

    bool ButtonFrame::SetLabel(const wchar_t* encoded)
    {
        return encoded && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5c),
            const_cast<wchar_t*>(encoded), nullptr);
    }

    bool ButtonFrame::MouseAction(UI::UIPacket::ActionState action)
    {
        if ((frame_state & 0x214) != 4) return false;
        UI::Frame* parent = UI::GetParentFrame(this);
        if (!parent || !parent->IsCreated()) return false;
        struct Packet {
            uint32_t frame_id;
            uint32_t child_offset_id;
            UI::UIPacket::ActionState action;
            uint32_t* wparam;
            uint32_t field_10;
            uint32_t field_14;
            uint32_t field_18;
            uint32_t field_1c;
        } packet{};
        packet.frame_id = frame_id;
        packet.child_offset_id = child_offset_id;
        packet.action = action;
        packet.wparam = &packet.field_14;
        packet.field_18 = field105_0x1c4;
        return UI::SendFrameUIMessage(parent, static_cast<UI::UIMessage>(0x31), &packet, nullptr);
    }

    bool ButtonFrame::Click()
    {
        return MouseAction(UI::UIPacket::MouseDown) && MouseAction(UI::UIPacket::MouseUp);
    }

    bool ButtonFrame::DoubleClick()
    {
        return MouseAction(UI::UIPacket::MouseDoubleClick);
    }

    bool ItemListFrame::GetSelectedValue(uint32_t* selected_value)
    {
        const auto context = static_cast<uint8_t*>(UI::GetLastFrameContext(this));
        if (!context || !selected_value || !*reinterpret_cast<uint32_t*>(context + 8)) return false;
        *selected_value = *reinterpret_cast<uint32_t*>(context + 8);
        return true;
    }

    SortHandler_pt ItemListFrame::GetSortHandler()
    {
        const auto context = static_cast<uint8_t*>(UI::GetLastFrameContext(this));
        return context ? *reinterpret_cast<SortHandler_pt*>(context + 0x1c) : nullptr;
    }

    bool ItemListFrame::SetSortHandler(SortHandler_pt handler)
    {
        const bool sent = UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x66),
            reinterpret_cast<void*>(handler), nullptr);
        const bool applied = sent && GetSortHandler() == handler;
        GWCA_ASSERT(applied);
        return applied;
    }

    ScrollableFrame* ScrollableFrame::Create(uint32_t parent_frame_id, uint32_t flags,
        uint32_t child_offset_id, ScrollablePageContext* context, const wchar_t* frame_label)
    {
        EnsureFrameHelpers();
        ScrollablePageContext default_context{0, g_default_scrollable_page_callback, 0};
        if (!context) context = &default_context;
        if (!context->page_callback) return nullptr;
        return reinterpret_cast<ScrollableFrame*>(CreateTypedFrame(parent_frame_id,
            flags | 0x20000, child_offset_id, g_scrollable_callback, context, frame_label));
    }

    bool ScrollableFrame::ClearItems()
    {
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x56), nullptr, nullptr);
    }

    bool ScrollableFrame::RemoveItem(uint32_t requested_child_offset)
    {
        // This is deliberately the same client message body as TabsFrame::EnableTab;
        // gwca.dll exports both names at the same RVA.
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x58),
            reinterpret_cast<void*>(requested_child_offset), nullptr);
    }

    uint32_t ScrollableFrame::AddItem(uint32_t flags, uint32_t requested_child_offset,
        UI::UIInteractionCallback callback)
    {
        uint32_t result = 0;
        struct Packet {
            uint32_t flags;
            uint32_t child_offset_id;
            UI::UIInteractionCallback callback;
            uint32_t* result;
        } packet{flags, requested_child_offset, callback, &result};
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x57), &packet, &result) ? result : 0;
    }

    ItemListFrame* ScrollableFrame::GetPage()
    {
        uint32_t page_frame_id = 0;
        UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x7ffffffc), nullptr, &page_frame_id);
        return reinterpret_cast<ItemListFrame*>(UI::GetFrameById(page_frame_id));
    }

    ItemListFrame* ScrollableFrame::SetPage(ScrollablePageContext* context)
    {
        UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x7ffffff5), context, nullptr);
        return GetPage();
    }

    bool ScrollableFrame::SetSortHandler(SortHandler_pt handler)
    {
        ItemListFrame* page = GetPage();
        return page && page->SetSortHandler(handler);
    }

    SortHandler_pt ScrollableFrame::GetSortHandler()
    {
        ItemListFrame* page = GetPage();
        return page ? page->GetSortHandler() : nullptr;
    }

    uint32_t ScrollableFrame::GetItemFrameId(uint32_t item_child_offset)
    {
        UI::Frame* item = UI::GetChildFrame(GetPage(), item_child_offset);
        return item ? item->frame_id : 0;
    }

    bool ScrollableFrame::GetSelectedValue(uint32_t* selected_value)
    {
        ItemListFrame* page = GetPage();
        return page && page->GetSelectedValue(selected_value);
    }

    bool ScrollableFrame::GetCount(uint32_t* size)
    {
        if (!size) return false;
        *size = GetItems(nullptr, 0);
        return true;
    }

    uint32_t ScrollableFrame::GetItems(uint32_t* child_frame_id_buffer, uint32_t buffer_len)
    {
        ItemListFrame* page = GetPage();
        if (!page) return 0;
        uint32_t copied = 0;
        for (auto& child_relation : page->relation.children) {
            if (!child_frame_id_buffer || copied >= buffer_len) continue;
            UI::Frame* item = child_relation.GetFrame();
            if (item) child_frame_id_buffer[copied++] = item->frame_id;
        }
        return copied;
    }

    bool EditableTextFrame::SetValue(const wchar_t* value)
    {
        if (!value || !UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5e),
            const_cast<wchar_t*>(value), nullptr)) return false;
        return SendValueChanged(this, 7, value);
    }

    const wchar_t* EditableTextFrame::GetValue()
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(this));
        return context ? *reinterpret_cast<const wchar_t**>(context + 0x48) : nullptr;
    }

    bool EditableTextFrame::SetMaxLength(uint32_t max_length)
    {
        return max_length && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5a),
            reinterpret_cast<void*>(max_length), nullptr);
    }

    bool EditableTextFrame::IsReadOnly()
    {
        bool read_only = false;
        UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x56), &read_only, nullptr);
        return read_only;
    }

    bool EditableTextFrame::SetReadOnly(bool read_only)
    {
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5b),
            reinterpret_cast<void*>(static_cast<uintptr_t>(read_only)), nullptr);
    }

    uint32_t ProgressBar::GetValue()
    {
        uint32_t value = 0;
        UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x56), nullptr, &value);
        return value;
    }

    bool ProgressBar::SetValue(uint32_t value)
    {
        return UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x58),
            reinterpret_cast<void*>(value), nullptr);
    }

    bool ProgressBar::SetMax(uint32_t value)
    {
        return UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x5a),
            reinterpret_cast<void*>(value), nullptr);
    }

    bool ProgressBar::SetColorId(uint32_t color_id)
    {
        return color_id < 9 && UI::SendFrameUIMessage(ValueFrameBase(this),
            static_cast<UI::UIMessage>(0x67), reinterpret_cast<void*>(color_id), nullptr);
    }

    bool ProgressBar::SetStyle(ProgressBarStyle style)
    {
        const auto value = static_cast<uint32_t>(style);
        GWCA_ASSERT(value < static_cast<uint32_t>(ProgressBarStyle::kUnk));
        return value < static_cast<uint32_t>(ProgressBarStyle::kUnk)
            && UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x66),
                reinterpret_cast<void*>(value), nullptr);
    }

    TextLabelFrame* TextLabelFrame::Create(uint32_t parent_frame_id, uint32_t flags,
        uint32_t child_offset_id, const wchar_t* text_label, const wchar_t* frame_label)
    {
        EnsureFrameHelpers();
        return reinterpret_cast<TextLabelFrame*>(CreateTypedFrame(parent_frame_id, flags,
            child_offset_id, g_text_label_callback, const_cast<wchar_t*>(text_label), frame_label));
    }

    const wchar_t* TextLabelFrame::GetEncodedLabel()
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(this));
        return context && *reinterpret_cast<uint32_t*>(context + 0xc)
            ? *reinterpret_cast<const wchar_t**>(context + 4) : nullptr;
    }

    const wchar_t* TextLabelFrame::GetDecodedLabel()
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(this));
        if (!context || !*reinterpret_cast<uint32_t*>(context + 0xc)) return nullptr;
        const wchar_t* encoded = *reinterpret_cast<const wchar_t**>(context + 4);
        if (!encoded) return nullptr;
        const size_t decoded_offset = wcslen(encoded) + 1;
        return decoded_offset < *reinterpret_cast<uint32_t*>(context + 0xc)
            ? encoded + decoded_offset : nullptr;
    }

    bool TextLabelFrame::SetLabel(const wchar_t* encoded)
    {
        return encoded && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5c),
            const_cast<wchar_t*>(encoded), nullptr);
    }

    bool TextLabelFrame::SetFont(uint32_t font)
    {
        if (field93_0x194 == font) return true;
        if (font >= 0xf) return false;
        field93_0x194 = font;
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x39), nullptr, nullptr);
    }

    const wchar_t* MultiLineTextLabelFrame::GetEncodedLabel()
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(this));
        return context && *reinterpret_cast<uint32_t*>(context + 8)
            ? *reinterpret_cast<const wchar_t**>(context) : nullptr;
    }

    const wchar_t* MultiLineTextLabelFrame::GetDecodedLabel()
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(this));
        if (!context || !*reinterpret_cast<uint32_t*>(context + 8)) return nullptr;
        const wchar_t* encoded = *reinterpret_cast<const wchar_t**>(context);
        if (!encoded) return nullptr;
        const size_t decoded_offset = wcslen(encoded) + 1;
        return decoded_offset < *reinterpret_cast<uint32_t*>(context + 8)
            ? encoded + decoded_offset : nullptr;
    }

    bool MultiLineTextLabelFrame::SetLabel(const wchar_t* encoded)
    {
        return encoded && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x62),
            const_cast<wchar_t*>(encoded), nullptr);
    }

    bool CheckboxFrame::IsChecked()
    {
        int checked = 0;
        UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x58), nullptr, &checked);
        return checked == 1;
    }

    bool CheckboxFrame::SetChecked(bool checked)
    {
        if (IsChecked() == checked) return true;
        return UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x57),
            reinterpret_cast<void*>(static_cast<uintptr_t>(checked)), nullptr);
    }

    CheckboxFrame* CheckboxFrame::Create(uint32_t parent_frame_id, uint32_t flags,
        uint32_t child_offset_id, const wchar_t* text_label, const wchar_t* frame_label)
    {
        ButtonFrame* button = ButtonFrame::Create(parent_frame_id, flags | 0x8000,
            child_offset_id, text_label, frame_label);
        return button ? reinterpret_cast<CheckboxFrame*>(
            reinterpret_cast<uint8_t*>(button) - sizeof(void*)) : nullptr;
    }

    uint32_t CheckboxFrame::GetValue() { return IsChecked() ? 1u : 0u; }
    bool CheckboxFrame::SetValue(uint32_t value) { return SetChecked(value != 0); }

    std::vector<uint32_t> DropdownFrame::GetOptions()
    {
        std::vector<uint32_t> values;
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(ValueFrameBase(this)));
        if (!context) return values;
        const uintptr_t entries = *reinterpret_cast<uintptr_t*>(context);
        const uint32_t count = *reinterpret_cast<uint32_t*>(context + 8);
        const bool mapped = HasValueMapping();
        values.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
            values.push_back(mapped ? *reinterpret_cast<uint32_t*>(entries + i * 0x20 + 8) : i);
        return values;
    }

    bool DropdownFrame::GetCount(uint32_t* count)
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(ValueFrameBase(this)));
        if (!context || !count) return false;
        *count = *reinterpret_cast<uint32_t*>(context + 8);
        return true;
    }

    bool DropdownFrame::AddOption(const wchar_t* label, uint32_t value)
    {
        if (!label) return false;
        struct Packet {
            const wchar_t* label;
            uint32_t value;
        } packet{label, value};
        return UI::SendFrameUIMessage(ValueFrameBase(this), static_cast<UI::UIMessage>(0x57),
            &packet, nullptr);
    }

    bool DropdownFrame::HasValueMapping()
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(ValueFrameBase(this)));
        if (!context) return false;
        const uintptr_t entries = *reinterpret_cast<uintptr_t*>(context);
        const uint32_t count = *reinterpret_cast<uint32_t*>(context + 8);
        for (uint32_t i = 0; i < count; ++i) {
            if (*reinterpret_cast<uint32_t*>(entries + i * 0x20 + 8)) return true;
        }
        return false;
    }

    bool DropdownFrame::GetOptionIndex(uint32_t value, uint32_t* index)
    {
        if (!index) return false;
        const auto options = GetOptions();
        if (!HasValueMapping()) {
            if (value >= options.size()) return false;
            *index = value;
            return true;
        }
        const auto found = std::find(options.begin(), options.end(), value);
        if (found == options.end()) return false;
        *index = static_cast<uint32_t>(found - options.begin());
        return true;
    }

    bool DropdownFrame::GetOptionValue(uint32_t index, uint32_t* value)
    {
        if (!value) return false;
        const auto options = GetOptions();
        if (index >= options.size()) return false;
        *value = HasValueMapping() ? options[index] : index;
        return true;
    }

    bool DropdownFrame::GetSelectedIndex(uint32_t* index)
    {
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(ValueFrameBase(this)));
        if (!context || !index) return false;
        *index = *reinterpret_cast<uint32_t*>(context + 0x58);
        return true;
    }

    bool DropdownFrame::SelectIndex(uint32_t index)
    {
        uint32_t count = 0;
        UI::Frame* frame = ValueFrameBase(this);
        if (!GetCount(&count) || index >= count
            || !UI::SendFrameUIMessage(frame, static_cast<UI::UIMessage>(0x61),
                reinterpret_cast<void*>(index), nullptr)) return false;
        return SendValueChanged(frame, 7, index);
    }

    bool DropdownFrame::SelectOption(uint32_t value)
    {
        uint32_t index = value;
        if (HasValueMapping() && !GetOptionIndex(value, &index)) return false;
        return SelectIndex(index);
    }

    bool DropdownFrame::SetValue(uint32_t value) { return SelectOption(value); }

    uint32_t DropdownFrame::GetValue()
    {
        uint32_t index = 0;
        uint32_t value = 0;
        return GetSelectedIndex(&index) && GetOptionValue(index, &value) ? value : 0;
    }

    bool SliderFrame::GetValue(uint32_t* value)
    {
        return value && UI::SendFrameUIMessage(ValueFrameBase(this),
            static_cast<UI::UIMessage>(0x58), value, nullptr);
    }

    uint32_t SliderFrame::GetValue()
    {
        uint32_t value = 0;
        return GetValue(&value) ? value : 0;
    }

    bool SliderFrame::SetValue(uint32_t value)
    {
        UI::Frame* frame = ValueFrameBase(this);
        const auto context = static_cast<uint8_t*>(UI::GetFrameContext(frame));
        if (!context || value < *reinterpret_cast<uint32_t*>(context + 0xc)
            || value > *reinterpret_cast<uint32_t*>(context + 0x10)) return false;
        UI::SendFrameUIMessage(frame, static_cast<UI::UIMessage>(0x57),
            reinterpret_cast<void*>(value), nullptr);
        return GetValue() == value && SendValueChanged(frame, 8, value);
    }

    bool TabsFrame::GetCurrentTabIndex(uint32_t* tab)
    {
        return tab && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x59), nullptr, tab);
    }

    UI::Frame* TabsFrame::AddTab(const wchar_t* tab_name, uint32_t flags,
        uint32_t requested_child_offset, UI::UIInteractionCallback callback, void* context)
    {
        uint32_t created_frame_id = 0;
        struct Packet {
            const wchar_t* tab_name;
            uint32_t flags;
            uint32_t child_offset_id;
            UI::UIInteractionCallback callback;
            void* context;
        } packet{tab_name, flags, requested_child_offset, callback, context};
        UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x56), &packet, &created_frame_id);
        return UI::GetFrameById(created_frame_id);
    }

    bool TabsFrame::DisableTab(uint32_t tab)
    {
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x57),
            reinterpret_cast<void*>(tab), nullptr);
    }

    bool TabsFrame::EnableTab(uint32_t tab)
    {
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x58),
            reinterpret_cast<void*>(tab), nullptr);
    }

    bool TabsFrame::RemoveTab(uint32_t tab)
    {
        UI::Frame* tab_frame = UI::GetChildFrame(this, tab);
        ButtonFrame* button = GetTabButton(tab_frame);
        return UI::DestroyUIComponent(tab_frame) && UI::DestroyUIComponent(button);
    }

    bool TabsFrame::GetIsTabEnabled(uint32_t tab, uint32_t* enabled)
    {
        return UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5c),
            reinterpret_cast<void*>(tab), enabled);
    }

    bool TabsFrame::GetTabFrameId(uint32_t tab, uint32_t* out_frame_id)
    {
        return out_frame_id && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5a),
            reinterpret_cast<void*>(tab), out_frame_id);
    }

    UI::Frame* TabsFrame::GetCurrentTab()
    {
        uint32_t tab = 0, current_frame_id = 0;
        return GetCurrentTabIndex(&tab) && GetTabFrameId(tab, &current_frame_id)
            ? UI::GetFrameById(current_frame_id) : nullptr;
    }

    ButtonFrame* TabsFrame::GetTabButton(UI::Frame* tab_frame)
    {
        if (!tab_frame || UI::GetChildFrame(this, tab_frame->child_offset_id) != tab_frame) return nullptr;
        return reinterpret_cast<ButtonFrame*>(UI::GetChildFrame(this, ~tab_frame->child_offset_id));
    }

    UI::Frame* TabsFrame::GetTabByLabel(const wchar_t* label)
    {
        if (!label || !*label) return nullptr;
        for (uint32_t index = 0; index < 10; ++index) {
            uint32_t tab_frame_id = 0;
            if (!GetTabFrameId(index, &tab_frame_id)) continue;
            UI::Frame* tab = UI::GetFrameById(tab_frame_id);
            ButtonFrame* button = GetTabButton(tab);
            const wchar_t* candidate = nullptr;
            if (button && button->GetLabel(&candidate) && candidate && !wcscmp(candidate, label)) return tab;
        }
        return nullptr;
    }

    bool TabsFrame::ChooseTab(UI::Frame* tab_frame)
    {
        return tab_frame && ChooseTab(tab_frame->child_offset_id);
    }

    bool TabsFrame::ChooseTab(uint32_t tab)
    {
        uint32_t tab_frame_id = 0;
        return GetTabFrameId(tab, &tab_frame_id)
            && UI::SendFrameUIMessage(this, static_cast<UI::UIMessage>(0x5d),
                reinterpret_cast<void*>(tab), nullptr);
    }
}

namespace GW::Internal::Test {
    void InitializeUIUnloadTrackingForTest()
    {
        InitializeUIUnloadTracking();
    }

    void ShutdownUIUnloadTrackingForTest()
    {
        ShutdownUIUnloadTracking();
    }

    size_t CountUICallbacksForEntryForTest(HookEntry* entry)
    {
        const std::scoped_lock lock(g_callback_mutex);
        size_t count = static_cast<size_t>(std::count_if(g_create_callbacks.begin(), g_create_callbacks.end(),
            [entry](const auto& registered) { return registered.entry == entry; }));
        for (const auto& [message, callbacks] : g_ui_callbacks) {
            count += static_cast<size_t>(std::count_if(callbacks.begin(), callbacks.end(),
                [entry](const auto& registered) { return registered.entry == entry; }));
        }
        for (const auto& [message, callbacks] : g_frame_callbacks) {
            count += static_cast<size_t>(std::count_if(callbacks.begin(), callbacks.end(),
                [entry](const auto& registered) { return registered.entry == entry; }));
        }
        return count;
    }

    size_t CountOwnedUIEntriesForTest(HMODULE module)
    {
        const std::scoped_lock lock(g_callback_mutex);
        const auto found = g_module_hook_ownership.find(module);
        return found == g_module_hook_ownership.end() ? 0 : found->second.size();
    }
}

extern "C" {
    uint32_t GetTextLanguage() { return static_cast<uint32_t>(GW::UI::GetTextLanguage()); }
    bool ButtonClick(void* frame) { return GW::UI::ButtonClick(static_cast<GW::UI::Frame*>(frame)); }
    bool SelectDropdownOption(void* frame, uint32_t value) {
        return GW::UI::SelectDropdownOption(static_cast<GW::UI::Frame*>(frame), value);
    }
    void* GetFrameContext(void* frame) {
        return GW::UI::GetFrameContext(static_cast<GW::UI::Frame*>(frame));
    }
    void* GetRootFrame() { return GW::UI::GetRootFrame(); }
    void* GetChildFrame(void* parent, uint32_t child_offset) {
        return GW::UI::GetChildFrame(static_cast<GW::UI::Frame*>(parent), child_offset);
    }
    bool SetFrameTitle(void* frame, const wchar_t* title) {
        return GW::UI::SetFrameTitle(static_cast<GW::UI::Frame*>(frame), title);
    }
    void* GetParentFrame(void* frame) {
        return GW::UI::GetParentFrame(static_cast<GW::UI::Frame*>(frame));
    }
    void* GetFrameById(uint32_t frame_id) { return GW::UI::GetFrameById(frame_id); }
    void* GetFrameByLabel(const wchar_t* label) { return GW::UI::GetFrameByLabel(label); }
    bool SendUIMessage(uint32_t message, void* wparam, void* lparam) {
        return GW::UI::SendUIMessage(static_cast<GW::UI::UIMessage>(message), wparam, lparam);
    }
    void* GetWindowPosition(uint32_t id) {
        return GW::UI::GetWindowPosition(static_cast<GW::UI::WindowID>(id));
    }
    bool SetWindowVisible(uint32_t id, bool visible) {
        return GW::UI::SetWindowVisible(static_cast<GW::UI::WindowID>(id), visible);
    }
    bool SetWindowPosition(uint32_t id, void* position) {
        return GW::UI::SetWindowPosition(static_cast<GW::UI::WindowID>(id),
            static_cast<GW::UI::WindowPosition*>(position));
    }
    bool GetIsUIDrawn() { return GW::UI::GetIsUIDrawn(); }
    bool GetIsShiftScreenShot() { return GW::UI::GetIsShiftScreenShot(); }
    bool GetIsWorldMapShowing() { return GW::UI::GetIsWorldMapShowing(); }
    bool IsValidEncStr(const wchar_t* encoded) { return GW::UI::IsValidEncStr(encoded); }
    bool UInt32ToEncStr(uint32_t value, wchar_t* buffer, size_t count) {
        return GW::UI::UInt32ToEncStr(value, buffer, count);
    }
    uint32_t EncStrToUInt32(const wchar_t* encoded) { return GW::UI::EncStrToUInt32(encoded); }
    uint32_t GetPreference_Enum(uint32_t preference) {
        return GW::UI::GetPreference(static_cast<GW::UI::EnumPreference>(preference));
    }
    uint32_t GetPreference_Number(uint32_t preference) {
        return GW::UI::GetPreference(static_cast<GW::UI::NumberPreference>(preference));
    }
    bool GetPreference_Flag(uint32_t preference) {
        return GW::UI::GetPreference(static_cast<GW::UI::FlagPreference>(preference));
    }
    wchar_t* GetPreference_String(uint32_t preference) {
        return GW::UI::GetPreference(static_cast<GW::UI::StringPreference>(preference));
    }
    bool SetPreference_Enum(uint32_t preference, uint32_t value) {
        return GW::UI::SetPreference(static_cast<GW::UI::EnumPreference>(preference), value);
    }
    bool SetPreference_Number(uint32_t preference, uint32_t value) {
        return GW::UI::SetPreference(static_cast<GW::UI::NumberPreference>(preference), value);
    }
    bool SetPreference_Flag(uint32_t preference, bool value) {
        return GW::UI::SetPreference(static_cast<GW::UI::FlagPreference>(preference), value);
    }
    bool SetPreference_String(uint32_t preference, wchar_t* value) {
        return GW::UI::SetPreference(static_cast<GW::UI::StringPreference>(preference), value);
    }
    bool GetCommandLinePref_String(const wchar_t* label, wchar_t** out) {
        return GW::UI::GetCommandLinePref(label, out);
    }
    bool GetCommandLinePref_UInt(const wchar_t* label, uint32_t* out) {
        return GW::UI::GetCommandLinePref(label, out);
    }
    bool SetCommandLinePref_String(const wchar_t* label, wchar_t* value) {
        return GW::UI::SetCommandLinePref(label, value);
    }
    bool SetCommandLinePref_UInt(const wchar_t* label, uint32_t value) {
        return GW::UI::SetCommandLinePref(label, value);
    }
    bool SetFrameVisible(void* frame, bool visible) {
        return GW::UI::SetFrameVisible(static_cast<GW::UI::Frame*>(frame), visible);
    }
    bool SetFrameDisabled(void* frame, bool disabled) {
        return GW::UI::SetFrameDisabled(static_cast<GW::UI::Frame*>(frame), disabled);
    }
    bool IsInControllerMode() { return GW::UI::IsInControllerMode(); }
    bool IsInControllerCursorMode() { return GW::UI::IsInControllerCursorMode(); }
}
