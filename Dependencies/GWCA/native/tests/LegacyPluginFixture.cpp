#include <GWCA/Utilities/Version.h>

extern "C" __declspec(dllexport) bool __cdecl CheckLegacyVersion()
{
    return gwca_abi_version() == 0x04080A00u;
}
