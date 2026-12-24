#include <GWCA/stdafx.h>

#include <cstdarg>
#include <cstdlib>
#include <mutex>

#include <GWCA/Utilities/Debug.h>

namespace {
    std::mutex g_handler_mutex;
    GW::PanicHandler g_panic_handler = nullptr;
    void* g_panic_context = nullptr;
}

namespace GW {
    void RegisterLogHandler(LogHandler handler, void* context)
    {
        // The authoritative release DLL aliases this and LogMessage to a three-byte no-op body.
        (void)handler;
        (void)context;
    }

    void RegisterPanicHandler(PanicHandler handler, void* context)
    {
        const std::scoped_lock lock(g_handler_mutex);
        g_panic_handler = handler;
        g_panic_context = context;
    }

    void FatalAssert(const char* expression, const char* file, unsigned int line, const char* function)
    {
        PanicHandler handler = nullptr;
        void* context = nullptr;
        {
            const std::scoped_lock lock(g_handler_mutex);
            handler = g_panic_handler;
            context = g_panic_context;
        }
        if (handler) handler(context, expression, file, line, function);
        std::abort();
    }

    void __cdecl LogMessageV(LogLevel level, const char* file, unsigned int line,
        const char* function, const char* format, va_list args)
    {
        (void)level; (void)file; (void)line; (void)function; (void)format; (void)args;
    }

    void __cdecl LogMessage(LogLevel level, const char* file, unsigned int line,
        const char* function, const char* format, ...)
    {
        va_list args;
        va_start(args, format);
        LogMessageV(level, file, line, function, format, args);
        va_end(args);
    }
}
