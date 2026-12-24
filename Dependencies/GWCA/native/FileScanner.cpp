#include <GWCA/stdafx.h>

#include <cctype>

#include <GWCA/Utilities/FileScanner.h>

namespace {
    std::string Lowercase(const char* value)
    {
        std::string result = value ? value : "";
        std::transform(result.begin(), result.end(), result.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        return result;
    }

    std::string TitlecaseWords(const char* value)
    {
        std::string result = value ? value : "";
        bool word_start = true;
        for (char& ch : result) {
            const auto uch = static_cast<unsigned char>(ch);
            if (std::isalpha(uch)) {
                if (word_start) ch = static_cast<char>(std::toupper(uch));
                word_start = false;
            } else {
                word_start = true;
            }
        }
        return result;
    }
}

bool FileScanner::CreateFromPath(const wchar_t* path, FileScanner* result)
{
    if (!path || !result) return false;

    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE, 0, 0, nullptr);
    CloseHandle(file);
    if (!mapping) return false;

    const auto view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (!view) return false;

    const auto dos = static_cast<const IMAGE_DOS_HEADER*>(view);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) {
        UnmapViewOfFile(view);
        return false;
    }

    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        static_cast<const uint8_t*>(view) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE
        || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386
        || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        UnmapViewOfFile(view);
        return false;
    }

    auto sections = IMAGE_FIRST_SECTION(const_cast<PIMAGE_NT_HEADERS32>(nt));
    FileScanner scanner(view, nt->OptionalHeader.ImageBase, sections, nt->FileHeader.NumberOfSections);
    *result = std::move(scanner);
    return true;
}

FileScanner::FileScanner() = default;

FileScanner::FileScanner(const void* file_mapping, uintptr_t image_base, PIMAGE_SECTION_HEADER section_headers, size_t count)
    : FileMapping(file_mapping)
    , ImageBase(image_base)
{
    for (size_t index = 0; index < count; ++index) {
        const auto& header = section_headers[index];
        GW::ScannerSection section = GW::ScannerSection::Section_Count;
        if (memcmp(header.Name, ".text", 5) == 0) section = GW::ScannerSection::Section_TEXT;
        else if (memcmp(header.Name, ".rdata", 6) == 0) section = GW::ScannerSection::Section_RDATA;
        else if (memcmp(header.Name, ".data", 5) == 0) section = GW::ScannerSection::Section_DATA;
        if (section == GW::ScannerSection::Section_Count) continue;

        auto& range = sections[section];
        range.start = reinterpret_cast<uintptr_t>(file_mapping) + header.VirtualAddress;
        range.end = range.start + header.Misc.VirtualSize;
    }
}

FileScanner& FileScanner::operator=(FileScanner&& other) noexcept
{
    if (this == &other) return *this;
    if (FileMapping) UnmapViewOfFile(FileMapping);
    memcpy(sections, other.sections, sizeof(sections));
    FileMapping = other.FileMapping;
    ImageBase = other.ImageBase;
    memset(other.sections, 0, sizeof(other.sections));
    other.FileMapping = nullptr;
    other.ImageBase = 0;
    return *this;
}

FileScanner& FileScanner::operator=(const FileScanner& other) noexcept
{
    // The legacy ABI exposes this overload but its implementation transfers the mapped view.
    return operator=(std::move(const_cast<FileScanner&>(other)));
}

FileScanner::~FileScanner()
{
    if (FileMapping) UnmapViewOfFile(FileMapping);
}

void FileScanner::GetSectionAddressRange(GW::ScannerSection section, uintptr_t* start, uintptr_t* end) const
{
    if (section >= GW::ScannerSection::Section_Count) {
        if (start) *start = 0;
        if (end) *end = 0;
        return;
    }
    if (start) *start = sections[section].start;
    if (end) *end = sections[section].end;
}

uintptr_t FileScanner::FindInRange(const char* pattern, const char* mask, int offset, uint32_t start, uint32_t end)
{
    if (!pattern || !start || !end) return 0;
    const size_t length = mask ? strlen(mask) : strlen(pattern);
    if (!length) return 0;

    const auto matches = [&](uintptr_t address) {
        // Preserve gwca.dll's quick first-byte rejection, including a wildcard at mask[0].
        if (*reinterpret_cast<const char*>(address) != pattern[0]) return false;
        for (size_t index = 0; index < length; ++index) {
            if ((!mask || mask[index] == 'x')
                && *reinterpret_cast<const char*>(address + index) != pattern[index]) return false;
        }
        return true;
    };

    if (start > end) {
        // Reverse ranges name candidate addresses directly; both endpoints are inclusive.
        for (uintptr_t address = start;; --address) {
            if (matches(address)) return address + offset;
            if (address == end) break;
        }
    } else {
        // Forward ranges are half-open byte ranges: [start, end). A pattern that
        // ends exactly at end is valid, including an exact-sized range.
        const uintptr_t available = static_cast<uintptr_t>(end) - start;
        if (length > available) return 0;
        const uintptr_t last = static_cast<uintptr_t>(end) - length;
        for (uintptr_t address = start;; ++address) {
            if (matches(address)) return address + offset;
            if (address == last) break;
        }
    }
    return 0;
}

uintptr_t FileScanner::Find(const char* pattern, const char* mask, int offset, GW::ScannerSection section)
{
    if (section >= GW::ScannerSection::Section_Count) return 0;
    const auto& range = sections[section];
    return FindInRange(pattern, mask, offset, static_cast<uint32_t>(range.start), static_cast<uint32_t>(range.end));
}

uintptr_t FileScanner::FindAssertion(const char* assertion_file, const char* assertion_msg, uint32_t line_number, int offset)
{
    if (!assertion_file || !assertion_msg || !FileMapping) return 0;

    std::string message_mask(strlen(assertion_msg) + 1, 'x');
    std::string file_mask(strlen(assertion_file) + 1, 'x');
    uintptr_t rdata_start = 0;
    uintptr_t rdata_end = 0;
    GetSectionAddressRange(GW::ScannerSection::Section_RDATA, &rdata_start, &rdata_end);

    // 4.8.5.0 prefers a full-width line push over a short push, then tries both register orders.
    constexpr const char* layouts[] = {"lfm", "flm", "fml", "lmf", "mlf", "mfl", "fm", "mf"};
    uintptr_t message_cursor = rdata_start;

    while (const auto message = FindInRange(assertion_msg, message_mask.c_str(), 0,
        static_cast<uint32_t>(message_cursor), static_cast<uint32_t>(rdata_end))) {
        message_cursor = message + 1;
        const uint32_t message_va = static_cast<uint32_t>(message - reinterpret_cast<uintptr_t>(FileMapping) + ImageBase);

        for (const auto& candidate : {std::string(assertion_file), Lowercase(assertion_file), TitlecaseWords(assertion_file)}) {
            uintptr_t file_cursor = rdata_start;
            while (const auto raw_file = FindInRange(candidate.c_str(), file_mask.c_str(), 0,
                static_cast<uint32_t>(file_cursor), static_cast<uint32_t>(rdata_end))) {
                file_cursor = raw_file + 1;
                auto file = raw_file;
                if (*reinterpret_cast<const char*>(file + 1) != ':') {
                    file = FindInRange(":", "x", -1, static_cast<uint32_t>(file), static_cast<uint32_t>(file - 128));
                    if (!file) continue;
                }

                const uint32_t file_va = static_cast<uint32_t>(file - reinterpret_cast<uintptr_t>(FileMapping) + ImageBase);
                for (const auto* layout : layouts) {
                    for (const auto width : {4u, 1u}) {
                        if (width == 1 && (!layout[2] || line_number > 0xff)) continue;
                        char pattern[16]{};
                        char mask[17]{};
                        size_t pos = 0;
                        int file_offset = 0;
                        for (auto* op = layout; *op; ++op) {
                            if (*op == 'f') file_offset = static_cast<int>(pos);
                            const auto line = *op == 'l';
                            const auto bytes = line ? width : 4u;
                            const auto value = line ? line_number : *op == 'f' ? file_va : message_va;
                            mask[pos] = 'x';
                            pattern[pos++] = static_cast<char>(line ? (width == 1 ? 0x6a : 0x68) : *op == 'f' ? 0xba : 0xb9);
                            memcpy(pattern + pos, &value, bytes);
                            memset(mask + pos, line && !line_number ? '?' : 'x', bytes);
                            pos += bytes;
                        }
                        pattern[pos] = static_cast<char>(0xe8);
                        mask[pos] = 'x';
                        if (const auto found = Find(pattern, mask, offset + file_offset)) return found;
                    }
                }
            }
        }
    }
    return 0;
}
