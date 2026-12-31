#include <GWCA/stdafx.h>

#include <cstdarg>
#include <cwctype>

#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Utilities/Hooker.h>
#include <GWCA/Utilities/MemoryPatcher.h>
#include <GWCA/Utilities/Scanner.h>

#ifdef _MSC_VER
#pragma comment(lib, "Shell32.lib")
#endif

namespace {
    using namespace GW;

    using GetChannelColorRoutine = Chat::Color* (__cdecl*)(Chat::Color*, Chat::Channel);
    using SendChatRoutine = void (__cdecl*)(wchar_t*, uint32_t);
    using ReceiveWhisperRoutine = void (__cdecl*)(uint32_t, wchar_t*, wchar_t*);
    using StartWhisperRoutine = void (__fastcall*)(UI::Frame*, void*, wchar_t*);
    using AddChatLogRoutine = void (__cdecl*)(wchar_t*, uint32_t);
    using PrintChatRoutine = void (__fastcall*)(void*, void*, Chat::Channel, wchar_t*, FILETIME, uint32_t);
    using InternalChatRoutine = void (__cdecl*)(void*);

    struct PatternRecipe {
        const char* pattern;
        const char* mask;
        int offset;
        uint32_t function_scan_range;
    };

    struct ChatLogLinePacket {
        wchar_t* message;
        Chat::Channel channel;
        FILETIME timestamp;
    };
    static_assert(sizeof(ChatLogLinePacket) == 0x10);

    // This is GW's native entry stored in the chat-line frame context. Both strings
    // use the client allocator through Array::resize, just as gwca.dll did.
    struct CustomChatLink {
        uint32_t id;
        Array<wchar_t> url;
        Array<wchar_t> label;
        uint32_t active;
    };
    static_assert(sizeof(CustomChatLink) == 0x28);

    struct ChatLogLineContext {
        uint32_t unknown_0;
        uint32_t frame_id;
        uint8_t unknown_8[0x18];
        Chat::Channel channel;
        uint8_t unknown_24[8];
        BaseArray<CustomChatLink> custom_links;
    };
    static_assert(offsetof(ChatLogLineContext, custom_links) == 0x2c);

    struct ChatCommandEntry {
        HookEntry* owner;
        std::wstring command;
        Chat::ChatCommandCallback callback;
    };

    constexpr PatternRecipe kGetSenderColorRecipe{
        "\xc7\x00\x60\xc0\xff\xff\x5d\xc3", "xxxxxxxx", 0, 0xff};
    constexpr PatternRecipe kGetMessageColorRecipe{
        "\xc7\x00\xb0\xb0\xb0\xff\x5d\xc3", "xxxxxxxx", 0, 0xff};
    constexpr PatternRecipe kSendChatRecipe{
        "\x8d\x85\xe0\xfe\xff\xff\x50\x68\x1c", "xxxxxxxxx", 0, 0xff};
    constexpr PatternRecipe kStartWhisperRecipe{
        "\x83\xff\x05\x75\x10\x6a\x00", "xxxxxxx", 9, 0};
    constexpr PatternRecipe kAddChatLogRecipe{
        "\x40\x25\xff\x01\x00\x00", "xxxxxx", 0, 0xff};
    constexpr PatternRecipe kChatBufferRecipe{
        "\x8b\x45\x08\x83\x7d\x0c\x07\x74", "xxxxxxxx", -4, 0};
    constexpr PatternRecipe kReceiveWhisperRecipe{
        "\x83\xc4\x04\x8d\x58\x2e\x8b\xc3", "xxxxxxxx", 0, 0xff};
    constexpr PatternRecipe kChatLogLineRecipe{
        "\x6a\x07\x68\xae\x87\x01\x00", "xxxxxxx", 0, 0xfff};
    constexpr PatternRecipe kTimestampPatchRecipe{
        "\x83\xc4\x0c\x85\xc0\x75\x0c\x6a\x01", "xxxxxxxxx", 5, 0};

    void* g_get_sender_color_target = nullptr;
    GetChannelColorRoutine g_get_sender_color_original = nullptr;
    void* g_get_message_color_target = nullptr;
    GetChannelColorRoutine g_get_message_color_original = nullptr;
    void* g_send_chat_target = nullptr;
    SendChatRoutine g_send_chat_original = nullptr;
    void* g_receive_whisper_target = nullptr;
    ReceiveWhisperRoutine g_receive_whisper_original = nullptr;
    void* g_start_whisper_target = nullptr;
    StartWhisperRoutine g_start_whisper_original = nullptr;
    void* g_add_chat_log_target = nullptr;
    AddChatLogRoutine g_add_chat_log_original = nullptr;
    void* g_print_chat_target = nullptr;
    PrintChatRoutine g_print_chat_original = nullptr;
    void* g_assign_editable_text_target = nullptr;
    UI::UIInteractionCallback g_assign_editable_text_original = nullptr;
    void* g_chat_log_line_target = nullptr;
    UI::UIInteractionCallback g_chat_log_line_original = nullptr;
    void* g_internal_chat_target = nullptr;
    InternalChatRoutine g_internal_chat_original = nullptr;

    Chat::ChatBuffer** g_chat_buffer_location = nullptr;
    uint32_t* g_is_typing_location = nullptr;
    void* g_chat_window_context = nullptr;
    void* g_legacy_chat_scratch = nullptr;
    const wchar_t* g_transient_chat_message = nullptr;

    MemoryPatcher g_timestamp_patch;
    bool g_timestamp_enabled = false;
    bool g_timestamp_24_hour = false;
    bool g_timestamp_show_seconds = false;
    Chat::Color g_timestamp_color = 0xffffffffu;
    constexpr std::array<bool, Chat::CHANNEL_COUNT> kChannelParsesColorTags{
        true, true, true, true, true, true, true, false,
        true, true, true, true, true, false, true};

    std::map<Chat::Channel, Chat::Color> g_sender_colors;
    std::map<Chat::Channel, Chat::Color> g_message_colors;
    std::vector<ChatCommandEntry> g_chat_commands;
    HookEntry g_ui_message_entry;
    constexpr std::array<UI::UIMessage, 5> kChatUIMessages{
        UI::UIMessage::kSendChatMessage,
        UI::UIMessage::kStartWhisper,
        UI::UIMessage::kLogChatMessage,
        UI::UIMessage::kPrintChatMessage,
        UI::UIMessage::kRecvWhisper};

    bool g_chat_log_line_hook = false;
    bool g_start_whisper_hook = false;
    bool g_get_sender_color_hook = false;
    bool g_get_message_color_hook = false;
    bool g_send_chat_hook = false;
    bool g_receive_whisper_hook = false;
    bool g_add_chat_log_hook = false;
    bool g_assign_editable_text_hook = false;
    bool g_internal_chat_hook = false;
    bool g_print_chat_hook = false;

    template <typename Function>
    Function TextFunction(uintptr_t address)
    {
        return Scanner::IsValidPtr(address, ScannerSection::Section_TEXT)
            ? reinterpret_cast<Function>(address) : nullptr;
    }

    uintptr_t ResolveFunction(const PatternRecipe& recipe)
    {
        const auto found = Scanner::Find(
            recipe.pattern, recipe.mask, recipe.offset, ScannerSection::Section_TEXT);
        return recipe.function_scan_range
            ? Scanner::ToFunctionStart(found, recipe.function_scan_range) : found;
    }

    template <typename T>
    T* ReadDataPointer(uintptr_t operand)
    {
        if (!operand) return nullptr;
        const auto address = *reinterpret_cast<const uintptr_t*>(operand);
        return Scanner::IsValidPtr(address, ScannerSection::Section_DATA)
            ? reinterpret_cast<T*>(address) : nullptr;
    }

    bool CreateHook(void*& target, void* detour, void** original)
    {
        return target && Hook::CreateHook(&target, detour, original) == 0;
    }

    char ChannelOpcode(Chat::Channel channel)
    {
        switch (channel) {
        case Chat::CHANNEL_ALLIANCE: return '%';
        case Chat::CHANNEL_ALL: return '!';
        case Chat::CHANNEL_GUILD: return '@';
        case Chat::CHANNEL_GROUP: return '#';
        case Chat::CHANNEL_TRADE: return '$';
        case Chat::CHANNEL_WHISPER: return '"';
        case Chat::CHANNEL_COMMAND: return '/';
        default: return 0;
        }
    }

    void Lowercase(wchar_t* text)
    {
        for (; text && *text; ++text)
            *text = static_cast<wchar_t>(std::towlower(*text));
    }

    wchar_t* ChatMessageWithTimestamp(
        const wchar_t* message, Chat::Channel channel, const FILETIME& timestamp)
    {
        if (!message) return nullptr;
        FILETIME local_file_time{};
        SYSTEMTIME local_time{};
        if (!FileTimeToLocalFileTime(&timestamp, &local_file_time)
            || !FileTimeToSystemTime(&local_file_time, &local_time)
            || !local_time.wYear)
            return nullptr;

        WORD hour = local_time.wHour;
        if (!g_timestamp_24_hour) hour %= 12;

        wchar_t time_buffer[29]{};
        const int written = g_timestamp_show_seconds
            ? std::swprintf(time_buffer, std::size(time_buffer),
                L"[lbracket]%02u:%02u:%02u[rbracket]",
                hour, local_time.wMinute, local_time.wSecond)
            : std::swprintf(time_buffer, std::size(time_buffer),
                L"[lbracket]%02u:%02u[rbracket]", hour, local_time.wMinute);
        if (written < 1) return nullptr;

        const size_t capacity = std::wcslen(message) + std::size(time_buffer) + 21;
        auto* result = new wchar_t[capacity];
        const auto index = static_cast<int>(channel);
        const bool parses_color = index >= 0 && index < Chat::CHANNEL_COUNT
            && kChannelParsesColorTags[static_cast<size_t>(index)];
        const int result_length = parses_color
            ? std::swprintf(result, capacity, L"\x108\x107<c=#%06x>%ls </c>\x01\x02%ls",
                g_timestamp_color & 0x00ffffffu, time_buffer, message)
            : std::swprintf(result, capacity, L"\x108\x107%ls \x01\x02%ls", time_buffer, message);
        if (result_length < 1) {
            delete[] result;
            return nullptr;
        }
        return result;
    }

    ChatLogLineContext* GetChatLineContext(UI::InteractionMessage* interaction)
    {
        return interaction && interaction->wParam && *interaction->wParam
            ? static_cast<ChatLogLineContext*>(*interaction->wParam) : nullptr;
    }

    void CopyFixed(wchar_t* destination, size_t capacity, const wchar_t* source, size_t length)
    {
        if (!destination || !capacity) return;
        const size_t copied = (std::min)(capacity - 1, length);
        if (source && copied) std::wmemcpy(destination, source, copied);
        destination[copied] = 0;
    }

    void ExtractSender(const wchar_t* message, wchar_t (&sender)[32])
    {
        const auto anchor = message ? std::wcsstr(message, L"<a=1>") : nullptr;
        if (!anchor) return;
        const auto begin = anchor + 5;
        const auto end = std::wcsstr(begin, L"</a>");
        if (end) CopyFixed(sender, std::size(sender), begin, static_cast<size_t>(end - begin));
    }

    void AppendQuoted(std::wstring& output, const wchar_t* text, size_t length)
    {
        if (!length) return;
        wchar_t prefix[64]{};
        const int prefix_length = std::swprintf(prefix, std::size(prefix), L"<quote=%u>",
            static_cast<unsigned>(length));
        if (prefix_length > 0) output.append(prefix, static_cast<size_t>(prefix_length));
        output.append(text, length);
    }

    bool StoreCustomLink(ChatLogLineContext* context, uint32_t id,
        const wchar_t* label, const wchar_t* url)
    {
        if (!context || !label || !url) return false;
        const uint32_t index = context->custom_links.m_size;
        if (!context->custom_links.resize(index + 1)) return false;
        auto* entry = context->custom_links.get(index);
        if (!entry) return false;
        std::memset(entry, 0, sizeof(*entry));
        entry->id = id;
        entry->active = 1;

        const size_t url_length = std::wcslen(url);
        const size_t label_length = std::wcslen(label);
        if (!entry->url.resize(static_cast<uint32_t>(url_length + 1))
            || !entry->label.resize(static_cast<uint32_t>(label_length + 1)))
            return false;
        std::wmemcpy(entry->url.m_buffer, url, url_length + 1);
        std::wmemcpy(entry->label.m_buffer, label, label_length + 1);
        return true;
    }

    bool AppendCustomLink(std::wstring& output, ChatLogLineContext* context,
        uint32_t link_id, UI::UIPacket::kAddCustomChatLink& packet,
        const wchar_t* label, size_t label_length, const wchar_t* url, size_t url_length)
    {
        CopyFixed(packet.label, std::size(packet.label), label, label_length);
        CopyFixed(packet.url, std::size(packet.url), url, url_length);
        UI::SendUIMessage(UI::UIMessage::kAddCustomChatLink, &packet);

        Chat::Color message_color = 0;
        Chat::GetChannelColors(context->channel, nullptr, &message_color);
        wchar_t formatted[1024]{};
        const int written = packet.link_prefix[0]
            ? std::swprintf(formatted, std::size(formatted),
                L"<a=%u color=@Quest>[%ls</a><a=%u color=%u>%ls</a><a=%u color=@Quest>]</a>",
                link_id, packet.link_prefix, link_id, message_color, packet.label, link_id)
            : std::swprintf(formatted, std::size(formatted),
                L"<a=%u color=%u>%ls</a>", link_id, message_color, packet.label);
        if (written < 1) return false;
        output.append(formatted, static_cast<size_t>(written));
        return StoreCustomLink(context, link_id, packet.label, packet.url);
    }

    void ParseCustomLinks(ChatLogLineContext* context, BaseArray<wchar_t>* text)
    {
        if (!context || !text || !text->m_buffer || !text->m_size) return;
        const wchar_t* const input = text->m_buffer;
        const wchar_t* cursor = input;
        std::wstring output;
        bool changed = false;
        uint32_t link_id = context->custom_links.m_size + 2;

        UI::UIPacket::kAddCustomChatLink packet{};
        packet.channel = context->channel;
        ExtractSender(input, packet.sender);

        while (*cursor) {
            const wchar_t* quote = std::wcsstr(cursor, L"<quote=");
            if (!quote) {
                output.append(cursor);
                break;
            }
            output.append(cursor, static_cast<size_t>(quote - cursor));

            wchar_t* length_end = nullptr;
            const unsigned long quoted_length = std::wcstoul(quote + 7, &length_end, 10);
            if (!length_end || *length_end != L'>') {
                output.push_back(*quote);
                cursor = quote + 1;
                continue;
            }
            const wchar_t* quoted_begin = length_end + 1;
            const size_t available = std::wcslen(quoted_begin);
            if (quoted_length > available) {
                output.append(quote);
                break;
            }
            const wchar_t* quoted_end = quoted_begin + quoted_length;

            struct Candidate {
                const wchar_t* open;
                const wchar_t* separator;
                const wchar_t* close;
            };
            std::vector<Candidate> candidates;
            const wchar_t* search = quoted_begin;
            while (search < quoted_end) {
                const auto open = std::find(search, quoted_end, L'[');
                if (open == quoted_end) break;
                const auto separator = std::find(open + 1, quoted_end, L';');
                if (separator == quoted_end) break;
                const auto close = std::find(separator + 1, quoted_end, L']');
                if (close == quoted_end) break;
                if (open + 1 != separator && separator + 1 != close)
                    candidates.push_back({open, separator, close});
                search = close + 1;
            }

            if (candidates.empty()) {
                output.append(quote, static_cast<size_t>(quoted_end - quote));
                cursor = quoted_end;
                continue;
            }

            const wchar_t* segment = quoted_begin;
            for (const auto& candidate : candidates) {
                AppendQuoted(output, segment, static_cast<size_t>(candidate.open - segment));
                const bool stored = AppendCustomLink(output, context, link_id, packet,
                    candidate.open + 1,
                    static_cast<size_t>(candidate.separator - candidate.open - 1),
                    candidate.separator + 1,
                    static_cast<size_t>(candidate.close - candidate.separator - 1));
                if (stored) {
                    ++link_id;
                    changed = true;
                } else {
                    AppendQuoted(output, candidate.open,
                        static_cast<size_t>(candidate.close - candidate.open + 1));
                }
                segment = candidate.close + 1;
            }
            AppendQuoted(output, segment, static_cast<size_t>(quoted_end - segment));
            cursor = quoted_end;
        }

        if (!changed || !text->resize(static_cast<uint32_t>(output.size() + 1))) return;
        std::wmemcpy(text->m_buffer, output.c_str(), output.size() + 1);
    }

    Chat::Color* __cdecl GetSenderColorDetour(Chat::Color* color, Chat::Channel channel)
    {
        Hook::EnterHook();
        UI::UIPacket::kGetColor packet{color, channel};
        if (packet.color) *packet.color = g_sender_colors[channel];
        UI::SendUIMessage(UI::UIMessage::kGetSenderColor, &packet);
        Hook::LeaveHook();
        return packet.color;
    }

    Chat::Color* __cdecl GetMessageColorDetour(Chat::Color* color, Chat::Channel channel)
    {
        Hook::EnterHook();
        UI::UIPacket::kGetColor packet{color, channel};
        if (packet.color) *packet.color = g_message_colors[channel];
        UI::SendUIMessage(UI::UIMessage::kGetMessageColor, &packet);
        Hook::LeaveHook();
        return packet.color;
    }

    void __cdecl SendChatDetour(wchar_t* message, uint32_t agent_id)
    {
        Hook::EnterHook();
        UI::UIPacket::kSendChatMessage packet{message, agent_id};
        UI::SendUIMessage(UI::UIMessage::kSendChatMessage, &packet);
        Hook::LeaveHook();
    }

    void __cdecl ReceiveWhisperDetour(uint32_t transaction_id, wchar_t* from, wchar_t* message)
    {
        Hook::EnterHook();
        UI::UIPacket::kRecvWhisper packet{transaction_id, from, message};
        UI::SendUIMessage(UI::UIMessage::kRecvWhisper, &packet);
        Hook::LeaveHook();
    }

    void __fastcall StartWhisperDetour(UI::Frame* frame, void*, wchar_t* player_name)
    {
        Hook::EnterHook();
        UI::UIPacket::kStartWhisper packet{player_name};
        UI::SendUIMessage(UI::UIMessage::kStartWhisper, &packet, frame);
        Hook::LeaveHook();
    }

    void __cdecl AddChatLogDetour(wchar_t* message, uint32_t channel)
    {
        Hook::EnterHook();
        UI::UIPacket::kLogChatMessage packet{message, static_cast<Chat::Channel>(channel)};
        UI::SendUIMessage(UI::UIMessage::kLogChatMessage, &packet);
        Hook::LeaveHook();
    }

    void __fastcall PrintChatDetour(void* context, void*, Chat::Channel channel,
        wchar_t* message, FILETIME timestamp, uint32_t is_reprint)
    {
        Hook::EnterHook();
        g_chat_window_context = context;
        UI::UIPacket::kPrintChatMessage packet{channel, message, timestamp, is_reprint};
        UI::SendUIMessage(UI::UIMessage::kPrintChatMessage, &packet);
        Hook::LeaveHook();
    }

    void __cdecl AssignEditableTextDetour(
        UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        Hook::EnterHook();
        if (interaction && interaction->message_id == UI::UIMessage::kDestroyFrame
            && g_is_typing_location && *g_is_typing_location == interaction->frame_id)
            *g_is_typing_location = 0;
        if (g_assign_editable_text_original)
            g_assign_editable_text_original(interaction, wparam, lparam);
        Hook::LeaveHook();
    }

    void __cdecl InternalChatDetour(void* argument)
    {
        Hook::EnterHook();
        if (g_internal_chat_original) g_internal_chat_original(argument);
        g_legacy_chat_scratch = nullptr;
        Hook::LeaveHook();
    }

    void __cdecl ChatLogLineDetour(
        UI::InteractionMessage* interaction, void* wparam, void* lparam)
    {
        Hook::EnterHook();
        const auto raw_message = interaction
            ? static_cast<uint32_t>(interaction->message_id) : 0u;
        auto* action = static_cast<UI::UIPacket::kMouseAction*>(wparam);
        auto* context = GetChatLineContext(interaction);

        if (raw_message == 0x31u && action
            && action->current_state == UI::UIPacket::ActionState::MouseClick
            && context && action->wparam) {
            const uint32_t link_id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(action->wparam));
            for (auto& link : context->custom_links) {
                if (link.id != link_id && link.id != (link_id & 0xffffu)) continue;
                wchar_t sender[32]{};
                const auto frame = UI::GetFrameById(context->frame_id);
                const auto label = reinterpret_cast<MultiLineTextLabelFrame*>(UI::GetChildFrame(frame, 0));
                if (label) {
                    const auto decoded = label->GetDecodedLabel();
                    if (decoded) CopyFixed(sender, std::size(sender), decoded, std::wcslen(decoded));
                }
                UI::UIPacket::kChatLinkClicked packet{
                    sender, link.label.m_buffer, link.url.m_buffer};
                if (UI::SendUIMessage(UI::UIMessage::kChatLinkClicked, &packet)
                    && g_chat_log_line_original)
                    g_chat_log_line_original(interaction, wparam, lparam);
                Hook::LeaveHook();
                return;
            }
        } else if (raw_message == 0x59u && wparam) {
            auto* packet = static_cast<ChatLogLinePacket*>(wparam);
            g_timestamp_enabled = UI::GetPreference(UI::FlagPreference::ShowChatTimestamps);
            if (g_timestamp_patch.IsValid()
                && g_timestamp_enabled != g_timestamp_patch.GetIsActive())
                g_timestamp_patch.TogglePatch(g_timestamp_enabled);

            wchar_t* replacement = g_timestamp_enabled
                ? ChatMessageWithTimestamp(packet->message, packet->channel, packet->timestamp)
                : nullptr;
            wchar_t* original_message = packet->message;
            if (replacement) packet->message = replacement;
            if (g_chat_log_line_original)
                g_chat_log_line_original(interaction, wparam, lparam);
            packet->message = original_message;
            delete[] replacement;
            Hook::LeaveHook();
            return;
        }

        if (g_chat_log_line_original)
            g_chat_log_line_original(interaction, wparam, lparam);
        if (raw_message == 0x31u && action
            && action->current_state == UI::UIPacket::ActionState::MouseDoubleClick)
            ParseCustomLinks(context, static_cast<BaseArray<wchar_t>*>(action->lparam));
        Hook::LeaveHook();
    }

    void OnUIMessage(HookStatus* status, UI::UIMessage message_id, void* wparam, void* lparam)
    {
        if (!status || status->blocked) return;
        switch (message_id) {
        case UI::UIMessage::kSendChatMessage: {
            const auto packet = static_cast<UI::UIPacket::kSendChatMessage*>(wparam);
            if (!packet || !packet->message) break;
            if (Chat::GetChannel(*packet->message) == Chat::CHANNEL_COMMAND) {
                int argc = 0;
                LPWSTR* argv = CommandLineToArgvW(packet->message + 1, &argc);
                if (argv && argc) {
                    Lowercase(argv[0]);
                    for (const auto& command : g_chat_commands) {
                        if (command.command != argv[0]) continue;
                        status->blocked = true;
                        command.callback(status, packet->message, argc, argv);
                    }
                }
                if (argv) LocalFree(argv);
            }
            if (!status->blocked && g_send_chat_original) {
                g_send_chat_original(packet->message, packet->agent_id);
                return;
            }
            break;
        }
        case UI::UIMessage::kStartWhisper: {
            const auto packet = static_cast<UI::UIPacket::kStartWhisper*>(wparam);
            auto* frame = lparam ? static_cast<UI::Frame*>(lparam) : UI::GetFrameByLabel(L"Chat");
            if (packet && frame && g_start_whisper_original) {
                g_start_whisper_original(frame, nullptr, packet->player_name);
                return;
            }
            break;
        }
        case UI::UIMessage::kLogChatMessage: {
            const auto packet = static_cast<UI::UIPacket::kLogChatMessage*>(wparam);
            if (!packet || !packet->message) break;
            if (g_transient_chat_message
                && std::wcscmp(packet->message, g_transient_chat_message) == 0) {
                status->blocked = true;
                return;
            }
            if (g_add_chat_log_original) {
                g_add_chat_log_original(packet->message, static_cast<uint32_t>(packet->channel));
                return;
            }
            break;
        }
        case UI::UIMessage::kPrintChatMessage: {
            const auto packet = static_cast<UI::UIPacket::kPrintChatMessage*>(wparam);
            if (packet && g_print_chat_original) {
                g_print_chat_original(g_chat_window_context, nullptr, packet->channel,
                    packet->message, packet->timestamp, packet->is_reprint);
                return;
            }
            break;
        }
        case UI::UIMessage::kRecvWhisper: {
            const auto packet = static_cast<UI::UIPacket::kRecvWhisper*>(wparam);
            if (packet && g_receive_whisper_original) {
                g_receive_whisper_original(packet->transaction_id, packet->from, packet->message);
                return;
            }
            break;
        }
        default: return;
        }
        status->blocked = true;
    }

    void ForceRedrawChatLog()
    {
        GameThread::Enqueue([] {
            const auto log = UI::GetFrameByLabel(L"Log");
            if (!log || !log->IsCreated() || !log->IsVisible()) return;
            UI::UIPacket::kPreferenceFlagChanged packet{
                UI::FlagPreference::ShowChatTimestamps,
                static_cast<uint32_t>(UI::GetPreference(UI::FlagPreference::ShowChatTimestamps))};
            UI::SendUIMessage(UI::UIMessage::kPreferenceFlagChanged, &packet);
        });
    }
}

namespace GW::Internal {
    bool InitializeChat()
    {
        // Pinned raw -> function VAs (RVA = VA - 0x00400000): sender
        // 0x0051B65C -> 0x0051B640; message 0x0051B5B7 -> 0x0051B590;
        // send 0x0082D1AE -> 0x0082D170.
        g_get_sender_color_target = reinterpret_cast<void*>(ResolveFunction(kGetSenderColorRecipe));
        g_get_message_color_target = reinterpret_cast<void*>(ResolveFunction(kGetMessageColorRecipe));
        g_send_chat_target = reinterpret_cast<void*>(ResolveFunction(kSendChatRecipe));

        // Start call 0x0051DDAC -> 0x0051DE00; log raw 0x008253F7 -> 0x00825360.
        const auto start_whisper_call = Scanner::Find(kStartWhisperRecipe.pattern,
            kStartWhisperRecipe.mask, kStartWhisperRecipe.offset, ScannerSection::Section_TEXT);
        g_start_whisper_target = reinterpret_cast<void*>(
            Scanner::FunctionFromNearCall(start_whisper_call));
        g_add_chat_log_target = reinterpret_cast<void*>(ResolveFunction(kAddChatLogRecipe));

        // CtChatEdit assertion use 0x00826A9A -> function 0x00826A40.
        g_internal_chat_target = reinterpret_cast<void*>(Scanner::ToFunctionStart(
            Scanner::FindAssertion("CtChatEdit.cpp", "length", 0, 0), 0xff));

        // Buffer operand 0x0082538F (raw 0x00825393) -> data 0x010876D8.
        g_chat_buffer_location = ReadDataPointer<Chat::ChatBuffer*>(Scanner::Find(
            kChatBufferRecipe.pattern, kChatBufferRecipe.mask, kChatBufferRecipe.offset,
            ScannerSection::Section_TEXT));
        // Receive raw 0x0048D678 -> function 0x0048D660.
        g_receive_whisper_target = reinterpret_cast<void*>(ResolveFunction(kReceiveWhisperRecipe));

        // Typing assertion 0x00608B39; operand 0x00608B6E (raw 0x00608B69)
        // -> data 0x00C10CF0.
        const auto typing_anchor = Scanner::FindAssertion(
            "\\Code\\Engine\\Controls\\CtlEdit.cpp", "charCount >= 1", 0, 0);
        const auto typing_operand = typing_anchor ? Scanner::FindInRange(
            "\x89\x7e\x50", "xxx", 5, static_cast<DWORD>(typing_anchor),
            static_cast<DWORD>(typing_anchor + 0x40)) : 0;
        g_is_typing_location = ReadDataPointer<uint32_t>(typing_operand);

        // readOnly use 0x006089BE -> function 0x00608970.
        g_assign_editable_text_target = reinterpret_cast<void*>(Scanner::ToFunctionStart(
            Scanner::FindUseOfString("readOnly"), 0xff));
        // Chat-line raw 0x0053F9CB -> function 0x0053F610.
        g_chat_log_line_target = reinterpret_cast<void*>(ResolveFunction(kChatLogLineRecipe));

        // Timestamp raw 0x0053F987 plus offset 5 -> patch 0x0053F98C.
        const auto timestamp_patch = Scanner::Find(kTimestampPatchRecipe.pattern,
            kTimestampPatchRecipe.mask, kTimestampPatchRecipe.offset,
            ScannerSection::Section_TEXT);
        if (g_chat_log_line_target && timestamp_patch)
            g_timestamp_patch.SetPatch(timestamp_patch, "\x90\x90", 2);

        // Print assertion use 0x0053E6E8 -> function 0x0053E6D0.
        g_print_chat_target = reinterpret_cast<void*>(Scanner::ToFunctionStart(
            Scanner::FindAssertion("\\Code\\Gw\\Ui\\Game\\GmChatLog.cpp",
                "m_itemCount <= CHAT_LOG_SIZE", 0, 0), 0xff));

        g_chat_log_line_hook = CreateHook(g_chat_log_line_target,
            reinterpret_cast<void*>(&ChatLogLineDetour),
            reinterpret_cast<void**>(&g_chat_log_line_original));
        g_start_whisper_hook = CreateHook(g_start_whisper_target,
            reinterpret_cast<void*>(&StartWhisperDetour),
            reinterpret_cast<void**>(&g_start_whisper_original));
        g_get_sender_color_hook = CreateHook(g_get_sender_color_target,
            reinterpret_cast<void*>(&GetSenderColorDetour),
            reinterpret_cast<void**>(&g_get_sender_color_original));
        g_get_message_color_hook = CreateHook(g_get_message_color_target,
            reinterpret_cast<void*>(&GetMessageColorDetour),
            reinterpret_cast<void**>(&g_get_message_color_original));
        g_send_chat_hook = CreateHook(g_send_chat_target,
            reinterpret_cast<void*>(&SendChatDetour),
            reinterpret_cast<void**>(&g_send_chat_original));
        g_receive_whisper_hook = CreateHook(g_receive_whisper_target,
            reinterpret_cast<void*>(&ReceiveWhisperDetour),
            reinterpret_cast<void**>(&g_receive_whisper_original));
        g_add_chat_log_hook = CreateHook(g_add_chat_log_target,
            reinterpret_cast<void*>(&AddChatLogDetour),
            reinterpret_cast<void**>(&g_add_chat_log_original));
        g_assign_editable_text_hook = CreateHook(g_assign_editable_text_target,
            reinterpret_cast<void*>(&AssignEditableTextDetour),
            reinterpret_cast<void**>(&g_assign_editable_text_original));
        g_print_chat_hook = CreateHook(g_print_chat_target,
            reinterpret_cast<void*>(&PrintChatDetour),
            reinterpret_cast<void**>(&g_print_chat_original));
        g_internal_chat_hook = CreateHook(g_internal_chat_target,
            reinterpret_cast<void*>(&InternalChatDetour),
            reinterpret_cast<void**>(&g_internal_chat_original));

        if (g_get_sender_color_original && g_get_message_color_original) {
            for (int value = 0; value < Chat::CHANNEL_COUNT; ++value) {
                const auto channel = static_cast<Chat::Channel>(value);
                g_sender_colors[channel] = 0;
                g_get_sender_color_original(&g_sender_colors[channel], channel);
                g_message_colors[channel] = 0;
                g_get_message_color_original(&g_message_colors[channel], channel);
            }
        }

        return g_chat_log_line_hook && g_start_whisper_hook
            && g_get_sender_color_hook && g_get_message_color_hook
            && g_send_chat_hook && g_receive_whisper_hook
            && g_add_chat_log_hook && g_assign_editable_text_hook
            && g_internal_chat_hook && g_print_chat_hook;
    }

    void EnableChatHooks()
    {
        if (g_chat_log_line_hook) Hook::EnableHooks(g_chat_log_line_target);
        if (g_start_whisper_hook) Hook::EnableHooks(g_start_whisper_target);
        if (g_get_sender_color_hook) Hook::EnableHooks(g_get_sender_color_target);
        if (g_get_message_color_hook) Hook::EnableHooks(g_get_message_color_target);
        if (g_send_chat_hook) Hook::EnableHooks(g_send_chat_target);
        if (g_receive_whisper_hook) Hook::EnableHooks(g_receive_whisper_target);
        if (g_add_chat_log_hook) Hook::EnableHooks(g_add_chat_log_target);
        if (g_assign_editable_text_hook) Hook::EnableHooks(g_assign_editable_text_target);
        if (g_internal_chat_hook) Hook::EnableHooks(g_internal_chat_target);
        // gwca.dll 4.7.2.3 creates the print hook but omits it from all three
        // lifecycle lists. Preserve that observable quirk for drop-in parity.
        for (const auto message : kChatUIMessages)
            UI::RegisterUIMessageCallback(&g_ui_message_entry, message, &OnUIMessage, 1);
    }

    void DisableChatHooks()
    {
        if (g_chat_log_line_hook) Hook::DisableHooks(g_chat_log_line_target);
        if (g_start_whisper_hook) Hook::DisableHooks(g_start_whisper_target);
        if (g_get_sender_color_hook) Hook::DisableHooks(g_get_sender_color_target);
        if (g_get_message_color_hook) Hook::DisableHooks(g_get_message_color_target);
        if (g_send_chat_hook) Hook::DisableHooks(g_send_chat_target);
        if (g_receive_whisper_hook) Hook::DisableHooks(g_receive_whisper_target);
        if (g_add_chat_log_hook) Hook::DisableHooks(g_add_chat_log_target);
        if (g_assign_editable_text_hook) Hook::DisableHooks(g_assign_editable_text_target);
        if (g_internal_chat_hook) Hook::DisableHooks(g_internal_chat_target);
        UI::RemoveUIMessageCallback(&g_ui_message_entry);
    }

    void ExitChat()
    {
        DisableChatHooks();
        if (g_chat_log_line_hook) Hook::RemoveHook(g_chat_log_line_target);
        if (g_start_whisper_hook) Hook::RemoveHook(g_start_whisper_target);
        if (g_get_sender_color_hook) Hook::RemoveHook(g_get_sender_color_target);
        if (g_get_message_color_hook) Hook::RemoveHook(g_get_message_color_target);
        if (g_send_chat_hook) Hook::RemoveHook(g_send_chat_target);
        if (g_receive_whisper_hook) Hook::RemoveHook(g_receive_whisper_target);
        if (g_add_chat_log_hook) Hook::RemoveHook(g_add_chat_log_target);
        if (g_assign_editable_text_hook) Hook::RemoveHook(g_assign_editable_text_target);
        if (g_internal_chat_hook) Hook::RemoveHook(g_internal_chat_target);
        // The legacy print hook is intentionally left for Hook::Deinitialize().
        if (g_timestamp_patch.IsValid()) g_timestamp_patch.Reset();

        g_chat_commands.clear();
        g_sender_colors.clear();
        g_message_colors.clear();
        g_get_sender_color_target = nullptr;
        g_get_sender_color_original = nullptr;
        g_get_message_color_target = nullptr;
        g_get_message_color_original = nullptr;
        g_send_chat_target = nullptr;
        g_send_chat_original = nullptr;
        g_receive_whisper_target = nullptr;
        g_receive_whisper_original = nullptr;
        g_start_whisper_target = nullptr;
        g_start_whisper_original = nullptr;
        g_add_chat_log_target = nullptr;
        g_add_chat_log_original = nullptr;
        g_print_chat_target = nullptr;
        g_print_chat_original = nullptr;
        g_assign_editable_text_target = nullptr;
        g_assign_editable_text_original = nullptr;
        g_chat_log_line_target = nullptr;
        g_chat_log_line_original = nullptr;
        g_internal_chat_target = nullptr;
        g_internal_chat_original = nullptr;
        g_chat_buffer_location = nullptr;
        g_is_typing_location = nullptr;
        g_chat_window_context = nullptr;
        g_legacy_chat_scratch = nullptr;
        g_transient_chat_message = nullptr;
        g_timestamp_enabled = false;
        g_chat_log_line_hook = false;
        g_start_whisper_hook = false;
        g_get_sender_color_hook = false;
        g_get_message_color_hook = false;
        g_send_chat_hook = false;
        g_receive_whisper_hook = false;
        g_add_chat_log_hook = false;
        g_assign_editable_text_hook = false;
        g_internal_chat_hook = false;
        g_print_chat_hook = false;
    }
}

namespace GW::Chat {
    Channel GetChannel(char opcode)
    {
        switch (opcode) {
        case '!': return CHANNEL_ALL;
        case '"': return CHANNEL_WHISPER;
        case '#': return CHANNEL_GROUP;
        case '$': return CHANNEL_TRADE;
        case '%': return CHANNEL_ALLIANCE;
        case '/': return CHANNEL_COMMAND;
        case '@': return CHANNEL_GUILD;
        default: return CHANNEL_UNKNOW;
        }
    }

    Channel GetChannel(wchar_t opcode)
    {
        return GetChannel(static_cast<char>(opcode));
    }

    Channel GetCurrentChatChannel()
    {
        const auto tabs = reinterpret_cast<TabsFrame*>(UI::GetFrameByLabel(L"Tabs"));
        const wchar_t* label = L"";
        if (tabs) {
            const auto button = tabs->GetTabButton(tabs->GetCurrentTab());
            if (button) button->GetLabel(&label);
        }
        switch (label && *label ? *label : 0) {
        case 0x03d2: return CHANNEL_ALL;
        case 0x03d3: return CHANNEL_GUILD;
        case 0x03d5: return CHANNEL_GROUP;
        case 0x03d6: return CHANNEL_TRADE;
        case 0x03d7: return CHANNEL_WHISPER;
        case 0x4042: return CHANNEL_ALLIANCE;
        default: return CHANNEL_UNKNOW;
        }
    }

    ChatBuffer* GetChatLog()
    {
        return g_chat_buffer_location ? *g_chat_buffer_location : nullptr;
    }

    bool AddToChatLog(wchar_t* message, uint32_t channel)
    {
        if (!g_add_chat_log_target || !message || !*message) return false;
        UI::UIPacket::kLogChatMessage packet{message, static_cast<Channel>(channel)};
        return UI::SendUIMessage(UI::UIMessage::kLogChatMessage, &packet);
    }

    bool GetIsTyping()
    {
        return g_is_typing_location && *g_is_typing_location != 0;
    }

    bool SendChat(const wchar_t* message)
    {
        return SendChat(ChannelOpcode(GetCurrentChatChannel()), message);
    }

    bool SendChat(const char* message)
    {
        return SendChat(ChannelOpcode(GetCurrentChatChannel()), message);
    }

    bool SendChat(char channel, const wchar_t* message)
    {
        if (!g_send_chat_target || !message || !*message || GetChannel(channel) == CHANNEL_UNKNOW)
            return false;
        wchar_t buffer[140]{};
        const size_t length = (std::min)(std::wcslen(message), size_t{120});
        buffer[0] = static_cast<wchar_t>(channel);
        std::wmemcpy(buffer + 1, message, length);
        buffer[length + 1] = 0;
        reinterpret_cast<SendChatRoutine>(g_send_chat_target)(buffer, 0);
        return true;
    }

    bool SendChat(char channel, const char* message)
    {
        if (!message) return false;
        wchar_t buffer[140]{};
        const int written = std::swprintf(buffer, std::size(buffer), L"%S", message);
        return written > 0 && written < static_cast<int>(std::size(buffer))
            ? SendChat(channel, buffer) : false;
    }

    bool SendChat(const wchar_t* to, const wchar_t* message)
    {
        if (!g_send_chat_target || !to || !*to || !message || !*message) return false;
        wchar_t buffer[140]{};
        const int written = std::swprintf(
            buffer, std::size(buffer), L"\"%ls,%ls", to, message);
        if (written < 1 || written >= static_cast<int>(std::size(buffer))) return false;
        reinterpret_cast<SendChatRoutine>(g_send_chat_target)(buffer, 0);
        return true;
    }

    void WriteChatV(Channel channel, const wchar_t* format, va_list arguments)
    {
        if (!format) return;
        va_list measure;
        va_copy(measure, arguments);
#ifdef _MSC_VER
        const int length = _vscwprintf(format, measure);
#else
        const int length = std::vswprintf(nullptr, 0, format, measure);
#endif
        va_end(measure);
        if (length < 0) return;

        std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
#ifdef _MSC_VER
        const int written = _vsnwprintf_s(
            buffer.data(), buffer.size(), _TRUNCATE, format, arguments);
#else
        const int written = std::vswprintf(buffer.data(), buffer.size(), format, arguments);
#endif
        if (written >= 0) WriteChat(channel, buffer.data());
    }

    void WriteChatF(Channel channel, const wchar_t* format, ...)
    {
        va_list arguments;
        va_start(arguments, format);
        WriteChatV(channel, format, arguments);
        va_end(arguments);
    }

    void WriteChat(Channel channel, const wchar_t* message,
        const wchar_t* sender, bool transient)
    {
        if (!message) return;
        const size_t message_capacity = std::wcslen(message) + 4;
        auto* encoded_message = new wchar_t[message_capacity];
        if (std::swprintf(encoded_message, message_capacity, L"\x108\x107%ls\x1", message) < 0) {
            delete[] encoded_message;
            return;
        }

        wchar_t* encoded_sender = nullptr;
        if (sender) {
            const size_t sender_capacity = std::wcslen(sender) + 4;
            encoded_sender = new wchar_t[sender_capacity];
            if (std::swprintf(encoded_sender, sender_capacity, L"\x108\x107%ls\x1", sender) < 0) {
                delete[] encoded_message;
                delete[] encoded_sender;
                return;
            }
        }
        WriteChatEnc(channel, encoded_message, encoded_sender, transient);
        delete[] encoded_message;
        delete[] encoded_sender;
    }

    void WriteChatEnc(Channel channel, const wchar_t* message,
        const wchar_t* sender, bool transient)
    {
        if (!message) return;
        UI::UIChatMessage packet{
            static_cast<uint32_t>(channel), const_cast<wchar_t*>(message),
            static_cast<uint32_t>(channel)};
        bool owns_message = false;
        if (sender) {
            const wchar_t* format = L"\x76b\x10a%ls\x1\x10b%ls\x1";
            size_t capacity = std::wcslen(message) + std::wcslen(sender) + 6;
            const bool has_link = std::wcsstr(message, L"<a=1>") != nullptr;
            const bool has_markup = has_link || std::wcsstr(message, L"<c=") != nullptr;
            if (has_markup) {
                format = has_link
                    ? L"\x108\x107<a=2>\x1\x2%ls\x2\x108\x107</a>\x1\x2\x108\x107: \x1\x2%ls"
                    : L"\x108\x107<a=1>\x1\x2%ls\x2\x108\x107</a>\x1\x2\x108\x107: \x1\x2%ls";
                capacity += 19;
            }
            packet.message = new wchar_t[capacity];
            if (std::swprintf(packet.message, capacity, format, sender, message) < 0) {
                delete[] packet.message;
                return;
            }
            owns_message = true;
        }

        g_transient_chat_message = transient ? packet.message : nullptr;
        UI::SendUIMessage(UI::UIMessage::kWriteToChatLog, &packet);
        g_transient_chat_message = nullptr;
        if (owns_message) delete[] packet.message;
    }

    void CreateCommand(HookEntry* entry, const wchar_t* command, ChatCommandCallback callback)
    {
        if (!entry || !command || !callback) return;
        DeleteCommand(entry, command);
        g_chat_commands.push_back({entry, command, callback});
    }

    void DeleteCommand(HookEntry* entry, const wchar_t* command)
    {
        if (!entry) return;
        std::erase_if(g_chat_commands, [&](const ChatCommandEntry& current) {
            return current.owner == entry && (!command || current.command == command);
        });
    }

    void ToggleTimestamps(bool enable)
    {
        UI::SetPreference(UI::FlagPreference::ShowChatTimestamps, enable);
    }

    void SetTimestampsFormat(bool use_24_hour, bool show_seconds)
    {
        g_timestamp_24_hour = use_24_hour;
        g_timestamp_show_seconds = show_seconds;
        ForceRedrawChatLog();
    }

    void SetTimestampsColor(Color color)
    {
        g_timestamp_color = color;
        ForceRedrawChatLog();
    }

    Color SetSenderColor(Channel channel, Color color)
    {
        Color previous = 0;
        GetChannelColors(channel, &previous, nullptr);
        g_sender_colors[channel] = color;
        return previous;
    }

    Color SetMessageColor(Channel channel, Color color)
    {
        Color previous = 0;
        GetChannelColors(channel, nullptr, &previous);
        g_message_colors[channel] = color;
        return previous;
    }

    void GetChannelColors(Channel channel, Color* sender, Color* message)
    {
        if (sender && g_get_sender_color_target)
            reinterpret_cast<GetChannelColorRoutine>(g_get_sender_color_target)(sender, channel);
        if (message && g_get_message_color_target)
            reinterpret_cast<GetChannelColorRoutine>(g_get_message_color_target)(message, channel);
    }

    void GetDefaultColors(Channel channel, Color* sender, Color* message)
    {
        if (sender && g_get_sender_color_original)
            g_get_sender_color_original(sender, channel);
        if (message && g_get_message_color_original)
            g_get_message_color_original(message, channel);
    }
}

extern "C" {
    void* GetChatLog()
    {
        return GW::Chat::GetChatLog();
    }

    bool AddToChatLog(wchar_t* message, uint32_t channel)
    {
        return GW::Chat::AddToChatLog(message, channel);
    }

    bool GetIsTyping()
    {
        return GW::Chat::GetIsTyping();
    }

    bool SendChat(char channel, const wchar_t* message)
    {
        return GW::Chat::SendChat(channel, message);
    }

    bool SendWhisper(const wchar_t* to, const wchar_t* message)
    {
        return GW::Chat::SendChat(to, message);
    }

    void WriteChat(int channel, const wchar_t* message,
        const wchar_t* sender, bool transient)
    {
        GW::Chat::WriteChat(
            static_cast<GW::Chat::Channel>(channel), message, sender, transient);
    }

    void WriteChatEnc(int channel, const wchar_t* message,
        const wchar_t* sender, bool transient)
    {
        GW::Chat::WriteChatEnc(
            static_cast<GW::Chat::Channel>(channel), message, sender, transient);
    }

    void ToggleTimestamps(bool enable)
    {
        GW::Chat::ToggleTimestamps(enable);
    }

    void SetTimestampsFormat(bool use_24_hour, bool show_seconds)
    {
        GW::Chat::SetTimestampsFormat(use_24_hour, show_seconds);
    }

    void SetTimestampsColor(uint32_t color)
    {
        GW::Chat::SetTimestampsColor(color);
    }

    uint32_t SetSenderColor(int channel, uint32_t color)
    {
        return GW::Chat::SetSenderColor(static_cast<GW::Chat::Channel>(channel), color);
    }

    uint32_t SetMessageColor(int channel, uint32_t color)
    {
        return GW::Chat::SetMessageColor(static_cast<GW::Chat::Channel>(channel), color);
    }

    void GetChannelColors(int channel, uint32_t* sender, uint32_t* message)
    {
        GW::Chat::GetChannelColors(
            static_cast<GW::Chat::Channel>(channel), sender, message);
    }

    void GetDefaultColors(int channel, uint32_t* sender, uint32_t* message)
    {
        GW::Chat::GetDefaultColors(
            static_cast<GW::Chat::Channel>(channel), sender, message);
    }

    int GetChannelFromWChar(wchar_t opcode)
    {
        return static_cast<int>(GW::Chat::GetChannel(opcode));
    }

    int GetChannelFromChar(char opcode)
    {
        return static_cast<int>(GW::Chat::GetChannel(opcode));
    }
}
