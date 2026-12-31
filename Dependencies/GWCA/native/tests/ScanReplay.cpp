#include <Windows.h>
#include <cstdio>
#include <cstdint>

#include <GWCA/Utilities/Scanner.h>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    const auto client = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!client) return 2;
#ifdef GWCA_SDK_REPLAY
    if (!GW::Runtime::LoadGWCA(GWCA_SDK_REPLAY)) return 3;
    constexpr auto literals = L"replay_literals.dll";
#else
    constexpr auto literals = L"gwca.dll";
#endif
    GW::Scanner::Initialize(client);

    // The recorded calls reference literal strings and masks by RVA in the pinned DLL.
    const auto gwca = reinterpret_cast<uintptr_t>(LoadLibraryExW(literals, nullptr, DONT_RESOLVE_DLL_REFERENCES));
    if (!gwca) return 2;
    const auto safe = [](auto scan) { return scan(); };
    const auto report = [&](const char* site, const char* operation, uintptr_t address) {
        const auto rva = address ? address - reinterpret_cast<uintptr_t>(client) : 0;
        std::printf("%s,%s,%08x\n", site, operation, rva);
    };
    #include "calls.inc"
    #include "toolbox_calls.inc"
    return 0;
}
