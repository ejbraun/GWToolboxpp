#include <io.h>

#include <commonIncludes.h>
#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ChatMgr.h>

#include <algorithm>

namespace {
    const std::string endOfStringSignifier{"<"};
    constexpr std::array<char, 4> separatorTokens = {0x7F, 0x4, 0x5, 0x6};

    constexpr bool isInvalidDecodedCharacter(char c)
    {
        if ('a' <= c && c <= 'z')
            return false;
        else if ('A' <= c && c <= 'Z')
            return false;
        else if ('0' <= c && c <= '9')
            return false;
        return c != '_' && c != '#';
    }
} // namespace

int InputStream::peek()
{
    stream >> std::ws;
    return stream.peek();
}
int InputStream::get()
{
    stream >> std::ws;
    return stream.get();
}
InputStream::operator bool() const
{
    return stream.good();
}
void InputStream::proceedPastSeparator(int lvl)
{
    if (lvl < 1) lvl = 1;
    if (lvl > 4) lvl = 4;
    while (stream.good() && get() != separatorTokens[lvl-1]) {}
    stream >> std::ws;
}
bool InputStream::isAtSeparator()
{
    stream >> std::ws;
    return std::ranges::any_of(separatorTokens, [&](auto separatorToken) { return peek() == separatorToken; });
}
void OutputStream::writeSeparator(int lvl)
{
    if (lvl < 1) lvl = 1;
    if (lvl > 4) lvl = 4;
    stream << separatorTokens[lvl-1];
}
std::string OutputStream::str()
{
    return stream.str();
}
OutputStream::operator bool() const
{
    return stream.good();
}
std::string readStringWithSpaces(InputStream& stream)
{
    if (stream.isAtSeparator()) return "";
    std::string result;
    std::string word;
    while (!stream.isAtSeparator() && stream >> word) {
        if (word == endOfStringSignifier) break;
        result += word + " ";
    }
    if (!result.empty()) {
        result.erase(result.size() - 1, 1); // last character is space
    }

    return result;
}

void writeStringWithSpaces(OutputStream& stream, const std::string& word)
{
    stream << word << endOfStringSignifier;
}

std::vector<GW::Vec2f> readPositions(InputStream& stream)
{
    int size;
    stream >> size;

    std::vector<GW::Vec2f> result;

    for (int i = 0; i < size; ++i) {
        GW::Vec2f pos;
        stream >> pos.x;
        stream >> pos.y;
        result.push_back(std::move(pos));
    }

    return result;
}
void writePositions(OutputStream& stream, const std::vector<GW::Vec2f>& positions)
{
    stream << positions.size();
    for (const auto& pos : positions) {
        stream << pos.x << pos.y;
    }
}

enum FrequentChar { B = 26 + 23, Exclamation, Quote, Underscore, Hashtag, Plus, Minus, Equals, Star, Apostroph, Ampersand, Slash, EndOfAC, EndOfString, EndOfList };
constexpr uint8_t frequentCharValue(char c)
{
    if ('a' <= c && c <= 'z') return c - 'a';
    if ('D' <= c && c <= 'Z') return c - 'D' + 26;
    switch (c) {
        case 'B':
            return FrequentChar::B;
        case '!':
            return FrequentChar::Exclamation;
        case '"':
            return FrequentChar::Quote;
        case '_':
            return FrequentChar::Underscore;
        case '#':
            return FrequentChar::Hashtag;
        case '+':
            return FrequentChar::Plus;
        case '-':
            return FrequentChar::Minus;
        case '=':
            return FrequentChar::Equals;
        case '*':
            return FrequentChar::Star;
        case '\'':
            return FrequentChar::Apostroph;
        case '&':
            return FrequentChar::Ampersand;
        case '/':
            return FrequentChar::Slash;
        case 0x7F:
            return FrequentChar::EndOfAC;
        case '<':
            return FrequentChar::EndOfString;
        case '>':
            return FrequentChar::EndOfList;
        default:
            return 0xFF; // No result
    }
}

constexpr char valueToFrequentChar(uint8_t i)
{
    if (i < 26) return 'a' + i;
    if (i < 26 + 23) return 'D' + (i - 26);
    switch (i) {
        case FrequentChar::B:
            return 'B';
        case FrequentChar::Exclamation:
            return '!';
        case FrequentChar::Quote:
            return '"';
        case FrequentChar::Underscore:
            return '_';
        case FrequentChar::Hashtag:
            return '#';
        case FrequentChar::Plus:
            return '+';
        case FrequentChar::Minus:
            return '-';
        case FrequentChar::Equals:
            return '=';
        case FrequentChar::Star:
            return '*';
        case FrequentChar::Apostroph:
            return '\'';
        case FrequentChar::EndOfAC:
            return 0x7F;
        case FrequentChar::Slash:
            return '/';
        case FrequentChar::Ampersand:
            return '&';
        case FrequentChar::EndOfString:
            return '<';
        case FrequentChar::EndOfList:
            return '>';
        default:
            throw std::runtime_error("invalid value");
    }
}

std::optional<std::string> encodeString(const std::string& str)
{
    try {
        constexpr std::string_view alphabet = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_#";
        std::string result;
        result.reserve(str.size());
        uint32_t bits = 0;
        unsigned available = 0;
        const auto append = [&](const unsigned value, const unsigned count) {
            bits = (bits << count) | value;
            available += count;
            while (available >= 6) {
                available -= 6;
                result += alphabet[(bits >> available) & 63u];
            }
        };
        for (const auto c : str) {
            // Most common characters, give a short encoding
            if (c == ' ') append(0, 2);
            else if (c == '0' || c == '1') append(4 + c - '0', 4);
            else if ('2' <= c && c <= '9') append(24 + c - '2', 6);
            else if (c == 'A') append(8, 4);
            else if (c == 'C') append(9, 4);
            else if (c == '.') append(10, 4);
            // Reasonably frequent characters should at least not bloat length
            else if (const auto f = frequentCharValue(c); f < 64) append(0xc0u | f, 8);
            // Write raw bit representation of least common characters
            else append(0xb00u | static_cast<uint8_t>(c), 12); // Raw bits
        }
        // Pad with spaces to a multiple of 12 bits as required by the legacy format.
        if (available) append(0, 6 - available);
        if (result.size() % 2) result += alphabet[0];
        return result;
    }
    catch (...) {
        return std::nullopt;
    }
}

std::optional<std::string> decodeString(std::string&& str)
{
    std::erase_if(str, isInvalidDecodedCharacter);
    try {
        std::string result;
        result.reserve(str.size());
        size_t index = 0;
        uint32_t bits = 0;
        unsigned available = 0;
        const auto read = [&](const unsigned count) -> uint8_t {
            while (available < count) {
                if (index == str.size()) throw std::runtime_error("Incomplete SST encoding");
                const auto c = str[index++];
                const auto value = 'a' <= c && c <= 'z' ? c - 'a'
                    : 'A' <= c && c <= 'Z' ? c - 'A' + 26
                    : '0' <= c && c <= '9' ? c - '0' + 52
                    : c == '_' ? 62 : 63;
                bits = (bits << 6) | value;
                available += 6;
            }
            available -= count;
            return static_cast<uint8_t>((bits >> available) & ((1u << count) - 1));
        };
        while (index < str.size() || available) {
            switch (read(2)) {
                case 0: result += ' '; break;
                case 1:
                    if (!read(1)) result += static_cast<char>('0' + read(1));
                    else result += static_cast<char>('2' + read(3)); // Read 3 bit number starting at 2
                    break;
                case 2: {
                    const auto code = read(2);
                    if (code < 3) result += "AC."[code];
                    else result += static_cast<char>(read(8)); // Read raw 8 bit character
                    break;
                }
                case 3: result += valueToFrequentChar(read(6)); break;
            }
        }
        return result;
    }
    catch (...) {
        return std::nullopt;
    }
}

void logMessage(std::string_view message, std::string_view pluginName)
{
    const auto wMessage = std::wstring{message.begin(), message.end()};
    const auto wName = std::wstring{pluginName.begin(), pluginName.end()};
    const size_t len = 27 + wcslen(wMessage.c_str()) + wcslen(wName.c_str());
    auto to_send = new wchar_t[len];
    swprintf(to_send, len - 1, L"<a=1>%s</a><c=#%6X>: %s</c>", wName.c_str(), 0xFFFFFF, wMessage.c_str());
    GW::GameThread::Enqueue([to_send] {
        GW::Chat::WriteChat(GW::Chat::Channel::CHANNEL_GWCA2, to_send, nullptr);
        delete[] to_send;
    });
}
