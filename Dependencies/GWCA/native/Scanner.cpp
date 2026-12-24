#include <GWCA/stdafx.h>

#include <DbgHelp.h>

#include <GWCA/Utilities/FileScanner.h>
#include <GWCA/Utilities/Scanner.h>

namespace {
    FileScanner g_file_scanner;
    GW::ScannerSectionOffset g_live_sections[GW::ScannerSection::Section_Count] = {};
    intptr_t g_disk_bias = 0;
    uintptr_t g_live_image_base = 0;
    DWORD g_tls_index = TLS_OUT_OF_INDEXES;
    bool g_initialized = false;

    uintptr_t FindNthUseOfAddress(uintptr_t live_address, size_t nth, int offset, GW::ScannerSection section)
    {
        if (!live_address || !g_initialized) return 0;
        // A SEC_IMAGE_NO_EXECUTE mapping can have a different relocation base from the live client.
        const auto address = live_address - g_live_image_base + g_file_scanner.GetImageBase();
        char pattern[sizeof(address)] = {};
        memcpy(pattern, &address, sizeof(pattern));

        return GW::Scanner::FindNth(pattern, "xxxx", nth, offset, section);
    }
}

namespace GW::Scanner {
    void Initialize(const char* module_name)
    {
        Initialize(GetModuleHandleA(module_name));
    }

    void Initialize(HMODULE module)
    {
        if (g_initialized) return;
        if (!module) module = GetModuleHandleW(nullptr);
        if (!module) return;

        wchar_t path[MAX_PATH] = {};
        if (!GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)))) return;

        FileScanner file_scanner;
        if (!FileScanner::CreateFromPath(path, &file_scanner)) return;

        const auto nt = ImageNtHeader(module);
        if (!nt || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return;

        ScannerSectionOffset live_sections[ScannerSection::Section_Count] = {};
        auto section_header = IMAGE_FIRST_SECTION(nt);
        for (WORD index = 0; index < nt->FileHeader.NumberOfSections; ++index) {
            ScannerSection section = ScannerSection::Section_Count;
            if (memcmp(section_header[index].Name, ".text", 5) == 0) section = ScannerSection::Section_TEXT;
            else if (memcmp(section_header[index].Name, ".rdata", 6) == 0) section = ScannerSection::Section_RDATA;
            else if (memcmp(section_header[index].Name, ".data", 5) == 0) section = ScannerSection::Section_DATA;
            if (section == ScannerSection::Section_Count) continue;

            auto& range = live_sections[section];
            range.start = reinterpret_cast<uintptr_t>(module) + section_header[index].VirtualAddress;
            range.end = range.start + section_header[index].Misc.VirtualSize;
        }
        if (!live_sections[ScannerSection::Section_TEXT].start
            || !live_sections[ScannerSection::Section_TEXT].end) return;

        uintptr_t disk_text = 0;
        file_scanner.GetSectionAddressRange(ScannerSection::Section_TEXT, &disk_text, nullptr);
        if (!disk_text) return;

        g_file_scanner = std::move(file_scanner);
        memcpy(g_live_sections, live_sections, sizeof(g_live_sections));
        g_live_image_base = reinterpret_cast<uintptr_t>(module);
        g_disk_bias = static_cast<intptr_t>(disk_text) - static_cast<intptr_t>(g_live_sections[ScannerSection::Section_TEXT].start);

        const auto& tls_directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
        if (tls_directory.VirtualAddress && tls_directory.Size >= sizeof(IMAGE_TLS_DIRECTORY32)) {
            const auto tls = reinterpret_cast<const IMAGE_TLS_DIRECTORY32*>(
                g_live_image_base + tls_directory.VirtualAddress);
            if (tls->AddressOfIndex) g_tls_index = *reinterpret_cast<const DWORD*>(tls->AddressOfIndex);
        }
        g_initialized = true;
    }

    DWORD GetGameTlsIndex()
    {
        return g_tls_index;
    }

    uintptr_t FindAssertion(const char* assertion_file, const char* assertion_msg, uint32_t line_number, int offset)
    {
        if (!g_initialized) return 0;
        const auto found = g_file_scanner.FindAssertion(assertion_file, assertion_msg, line_number, offset);
        return found ? static_cast<uintptr_t>(static_cast<intptr_t>(found) - g_disk_bias) : 0;
    }

    uintptr_t FindInRange(const char* pattern, const char* mask, int offset, DWORD start, DWORD end)
    {
        if (!g_initialized || !start || !end) return 0;
        // A pattern copied from the live image can contain relocated absolute operands.
        const auto source = reinterpret_cast<uintptr_t>(pattern);
        if (IsValidPtr(source, ScannerSection::Section_TEXT))
            pattern = reinterpret_cast<const char*>(source + g_disk_bias);
        const auto disk_start = static_cast<uintptr_t>(static_cast<intptr_t>(start) + g_disk_bias);
        const auto disk_end = static_cast<uintptr_t>(static_cast<intptr_t>(end) + g_disk_bias);
        const auto found = g_file_scanner.FindInRange(pattern, mask, offset,
            static_cast<uint32_t>(disk_start), static_cast<uint32_t>(disk_end));
        return found ? static_cast<uintptr_t>(static_cast<intptr_t>(found) - g_disk_bias) : 0;
    }

    uintptr_t Find(const char* pattern, const char* mask, int offset, ScannerSection section)
    {
        return FindNth(pattern, mask, 0, offset, section);
    }

    uintptr_t FindNth(const char* pattern, const char* mask, size_t nth, int offset, ScannerSection section)
    {
        if (section >= ScannerSection::Section_Count) return 0;
        const auto& range = g_live_sections[section];
        auto found = FindInRange(pattern, mask, 0, range.start, range.end);
        for (size_t index = 0; found && index < nth; ++index)
            found = FindInRange(pattern, mask, 0, found + 1, range.end);
        return found ? found + offset : 0;
    }

    void GetSectionAddressRange(ScannerSection section, uintptr_t* start, uintptr_t* end)
    {
        if (section >= ScannerSection::Section_Count) {
            if (start) *start = 0;
            if (end) *end = 0;
            return;
        }
        if (start) *start = g_live_sections[section].start;
        if (end) *end = g_live_sections[section].end;
    }

    bool IsValidPtr(uintptr_t address, ScannerSection section)
    {
        if (!g_initialized || section >= ScannerSection::Section_Count) return false;
        const auto& range = g_live_sections[section];
        return address > range.start && address < range.end;
    }

    uintptr_t FunctionFromNearCall(uintptr_t address, bool check_valid_ptr)
    {
        if (!IsValidPtr(address, ScannerSection::Section_TEXT)) return 0;
        uintptr_t destination = 0;
        switch (*reinterpret_cast<const uint8_t*>(address)) {
        case 0xe8:
        case 0xe9:
            destination = address + 5 + *reinterpret_cast<const int32_t*>(address + 1);
            break;
        case 0xeb:
            destination = address + 2 + *reinterpret_cast<const int8_t*>(address + 1);
            break;
        default:
            return 0;
        }

        if (destination == address) return 0;
        if (!IsValidPtr(destination, ScannerSection::Section_TEXT))
            return check_valid_ptr ? 0 : destination;
        if (const auto nested = FunctionFromNearCall(destination, check_valid_ptr)) return nested;
        return destination;
    }

    uintptr_t ToFunctionStart(uintptr_t address, uint32_t scan_range)
    {
        if (!address || address < scan_range) return 0;
        return FindInRange("\x55\x8b\xec", "xxx", 0,
            static_cast<DWORD>(address), static_cast<DWORD>(address - scan_range));
    }

    uintptr_t FindNthUseOfString(const char* value, size_t nth, int offset, ScannerSection section)
    {
        if (!value) return 0;
        std::string mask(strlen(value) + 1, 'x');
        const auto found = Find(value, mask.c_str(), 0, ScannerSection::Section_RDATA);
        if (!found) return 0;
        const auto beginning = FindInRange("\0", "x", 1,
            static_cast<DWORD>(found), static_cast<DWORD>(found - 0x64));
        return FindNthUseOfAddress(beginning, nth, offset, section);
    }

    uintptr_t FindNthUseOfString(const wchar_t* value, size_t nth, int offset, ScannerSection section)
    {
        if (!value) return 0;
        std::string mask((wcslen(value) + 1) * sizeof(wchar_t), 'x');
        const auto found = Find(reinterpret_cast<const char*>(value), mask.c_str(), 0, ScannerSection::Section_RDATA);
        if (!found) return 0;
        const auto beginning = FindInRange("\0\0", "xx", 2,
            static_cast<DWORD>(found), static_cast<DWORD>(found - 0x128));
        return FindNthUseOfAddress(beginning, nth, offset, section);
    }

    uintptr_t FindUseOfString(const char* value, int offset, ScannerSection section)
    {
        return FindNthUseOfString(value, 0, offset, section);
    }

    uintptr_t FindUseOfString(const wchar_t* value, int offset, ScannerSection section)
    {
        return FindNthUseOfString(value, 0, offset, section);
    }
}
