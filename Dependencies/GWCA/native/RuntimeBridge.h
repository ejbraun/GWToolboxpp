#pragma once

#include <GWCA/Runtime.h>
#include <GWCA/Managers/ChatMgr.h>

extern "C" GWCA_API GW::Runtime::Status __cdecl GWCA_ValidateApi(const GW::Runtime::Request* request)
{
    using namespace GW::Runtime;
    if (!request || request->size != sizeof(Request) || request->reserved) return Status::InvalidArgument;
    if (request->abi != AbiVersion || request->schema != Schema) return Status::IncompatibleApi;
    if (request->pointer_size != sizeof(void*)) return Status::IncompatibleArchitecture;
    return Status::Success;
}

namespace GW::Chat {
    void WriteChatV(Channel channel, const wchar_t* format, va_list args);
}

namespace GW::GameThread {
    bool TryEnqueue(std::function<void()> function, bool force_enqueue);
    bool TryRegisterGameThreadCallback(HookEntry* entry, const GameThreadCallback& callback, int altitude);
    bool TryRemoveGameThreadCallback(HookEntry* entry);
}
namespace GW::Items {
    bool TryRegisterItemClickCallback(HookEntry* entry, const ItemClickCallback& callback);
    bool TryRemoveItemClickCallback(HookEntry* entry);
}
namespace GW::UI {
    bool TryRemoveFrameUIMessageCallback(HookEntry* entry);
    bool TryRemoveCreateUIComponentCallback(HookEntry* entry);
}
