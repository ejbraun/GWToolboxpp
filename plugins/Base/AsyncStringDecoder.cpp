#include "AsyncStringDecoder.h"
#ifdef GWToolboxdll_EXPORTS
#include <Utils/TextUtils.h>
#else
#include "PluginUtils.h"
#endif

#include <GWCA/Managers/UIMgr.h>

#include <atomic>
#include <utility>

namespace {
    struct DecodeContext {
        std::wstring encoded;
        AsyncStringDecoder::Completion completion;
    };

    std::atomic_size_t pendingDecodes = 0;

    void OnDecoded(void* rawContext, const wchar_t* decoded)
    {
        const auto context = static_cast<DecodeContext*>(rawContext);
        try {
#ifdef GWToolboxdll_EXPORTS
            const auto text = TextUtils::StripTags(decoded ? decoded : L"");
#else
            const auto text = PluginUtils::StripTags(decoded ? decoded : L"");
#endif
            context->completion(decoded ? text.c_str() : nullptr);
        }
        catch (...) {
            // Completion failures must not strand plugin shutdown.
        }
        delete context;
        --pendingDecodes;
    }
}

void AsyncStringDecoder::Decode(const std::wstring_view encoded, Completion completion, const GW::Constants::Language language)
{
    const auto context = new DecodeContext{std::wstring(encoded), std::move(completion)};
    ++pendingDecodes;
    GW::UI::AsyncDecodeStr(context->encoded.c_str(), &OnDecoded, context, language);
}

size_t AsyncStringDecoder::PendingCount()
{
    return pendingDecodes.load();
}
