#if !defined(_WIN32)

#include "stdafx.h"
#pragma hdrstop

#include "xrDebug.h"
#include "pal/diagnostics.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define XRAY_POSIX_HAS_BACKTRACE 1
#endif

extern bool shared_str_initialized;
extern void printLuaStack();

XRCORE_API xrDebug Debug;
XRCORE_API string_path g_bug_report_file = {};

namespace crash_saving
{
void (*save_impl)() = nullptr;
BOOL enabled = TRUE;

void save()
{
    if (enabled && save_impl != nullptr)
        (*save_impl)();
}
} // namespace crash_saving

void LogStackTrace(LPCSTR header, bool printStack)
{
    if (!shared_str_initialized)
        return;

    Msg("%s", header ? header : "stack trace:");
    if (!printStack)
        return;

    const std::string trace = xray::pal::capture_stack_trace(1, 64);
    if (!trace.empty())
        Msg("%s", trace.c_str());
    FlushLog();
}

void LogStackTrace(LPCSTR header)
{
    LogStackTrace(header, true);
}

void xrDebug::gather_info(const char* expression, const char* description, const char* argument0,
    const char* argument1, const char* file, int line, const char* function, LPSTR assertion_info,
    unsigned int assertion_info_size)
{
    if (!assertion_info || assertion_info_size == 0)
        return;

    std::snprintf(assertion_info, assertion_info_size,
        "\nFATAL ERROR\n\n[error]Expression    : %s\n[error]Function      : %s\n[error]File          : %s\n[error]Line          : %d\n[error]Description   : %s\n[error]Arguments     : %s | %s\n",
        expression ? expression : "<no expression>",
        function ? function : "<unknown>",
        file ? file : "<unknown>",
        line,
        description ? description : "<no description>",
        argument0 ? argument0 : "",
        argument1 ? argument1 : "");
}

void xrDebug::do_exit(const std::string& message)
{
    FlushLog();
    std::fprintf(stderr, "%s\n", message.c_str());
    std::fflush(stderr);
    std::abort();
}

void xrDebug::backend(const char* reason, const char* expression, const char* argument0,
    const char* argument1, const char* file, int line, const char* function, bool& ignore_always)
{
    (void)ignore_always;
    crash_saving::save();

    string4096 assertion_info{};
    gather_info(expression, reason, argument0, argument1, file, line, function, assertion_info, sizeof(assertion_info));

    if (shared_str_initialized)
    {
        Msg("%s", assertion_info);
        LogStackTrace("stack trace:");
        if (handler)
            handler();
    }

    if (m_on_dialog)
        m_on_dialog(true);

    std::fprintf(stderr, "%s\n", assertion_info);
    std::fflush(stderr);

    if (xray::pal::is_debugger_present())
        xray::pal::debug_break();

    if (m_on_dialog)
        m_on_dialog(false);

    std::abort();
}

LPCSTR xrDebug::error2string(long code)
{
    const char* s = std::strerror(static_cast<int>(code));
    return s ? s : "Unknown error";
}

void xrDebug::error(long hr, const char* expr, const char* file, int line, const char* function, bool& ignore_always)
{
    backend(expr, error2string(hr), nullptr, nullptr, file, line, function, ignore_always);
}

void xrDebug::error(long hr, const char* expr, const char* e2, const char* file, int line, const char* function, bool& ignore_always)
{
    backend(expr, error2string(hr), e2, nullptr, file, line, function, ignore_always);
}

void xrDebug::fail(const char* e1, const char* file, int line, const char* function, bool& ignore_always)
{
    backend("assertion failed", e1, nullptr, nullptr, file, line, function, ignore_always);
}

void xrDebug::fail(const char* e1, const std::string& e2, const char* file, int line, const char* function, bool& ignore_always)
{
    backend(e1, e2.c_str(), nullptr, nullptr, file, line, function, ignore_always);
}

void xrDebug::fail(const char* e1, const char* e2, const char* file, int line, const char* function, bool& ignore_always)
{
    backend(e1, e2, nullptr, nullptr, file, line, function, ignore_always);
}

void xrDebug::fail(const char* e1, const char* e2, const char* e3, const char* file, int line, const char* function, bool& ignore_always)
{
    backend(e1, e2, e3, nullptr, file, line, function, ignore_always);
}

void xrDebug::fail(const char* e1, const char* e2, const char* e3, const char* e4, const char* file, int line, const char* function, bool& ignore_always)
{
    backend(e1, e2, e3, e4, file, line, function, ignore_always);
}

void xrDebug::soft_fail(LPCSTR e1, LPCSTR file, int line, LPCSTR function)
{
    Msg("! [SOFT_FAIL] %s (%s:%d %s)", e1 ? e1 : "", file ? file : "", line, function ? function : "");
}

void xrDebug::soft_fail(LPCSTR e1, const std::string& e2, LPCSTR file, int line, LPCSTR function)
{
    Msg("! [SOFT_FAIL] %s %s (%s:%d %s)", e1 ? e1 : "", e2.c_str(), file ? file : "", line, function ? function : "");
}

void xrDebug::soft_fail(LPCSTR e1, LPCSTR e2, LPCSTR file, int line, LPCSTR function)
{
    Msg("! [SOFT_FAIL] %s %s (%s:%d %s)", e1 ? e1 : "", e2 ? e2 : "", file ? file : "", line, function ? function : "");
}

void xrDebug::soft_fail(LPCSTR e1, LPCSTR e2, LPCSTR e3, LPCSTR file, int line, LPCSTR function)
{
    Msg("! [SOFT_FAIL] %s %s %s (%s:%d %s)", e1 ? e1 : "", e2 ? e2 : "", e3 ? e3 : "", file ? file : "", line, function ? function : "");
}

void xrDebug::soft_fail(LPCSTR e1, LPCSTR e2, LPCSTR e3, LPCSTR e4, LPCSTR file, int line, LPCSTR function)
{
    Msg("! [SOFT_FAIL] %s %s %s %s (%s:%d %s)", e1 ? e1 : "", e2 ? e2 : "", e3 ? e3 : "", e4 ? e4 : "", file ? file : "", line, function ? function : "");
}

void xrDebug::soft_fail(LPCSTR e1, LPCSTR e2, LPCSTR e3, LPCSTR e4, LPCSTR e5, LPCSTR file, int line, LPCSTR function)
{
    Msg("! [SOFT_FAIL] %s %s %s %s %s (%s:%d %s)", e1 ? e1 : "", e2 ? e2 : "", e3 ? e3 : "", e4 ? e4 : "", e5 ? e5 : "", file ? file : "", line, function ? function : "");
}

void __cdecl xrDebug::fatal(const char* file, int line, const char* function, const char* F, ...)
{
    string4096 buffer{};
    va_list p;
    va_start(p, F);
    std::vsnprintf(buffer, sizeof(buffer) - 1, F ? F : "", p);
    va_end(p);
    bool ignore_always = false;
    backend("fatal error", buffer, nullptr, nullptr, file, line, function, ignore_always);
}

void debug_on_thread_spawn()
{
}

namespace
{
std::atomic<bool> s_in_crash_handler{false};

char const* posix_signal_name(int sig) noexcept
{
    switch (sig)
    {
    case SIGSEGV: return "SIGSEGV";
    case SIGABRT: return "SIGABRT";
    case SIGFPE:  return "SIGFPE";
    case SIGILL:  return "SIGILL";
    case SIGBUS:  return "SIGBUS";
    default:      return "UNKNOWN";
    }
}

void write_stderr_str(char const* s) noexcept
{
    if (!s)
        return;
    size_t len = 0;
    while (s[len] != '\0')
        ++len;
    ssize_t unused = ::write(STDERR_FILENO, s, len);
    (void)unused;
}

void posix_crash_signal_handler(int sig)
{
    char const* sig_name = posix_signal_name(sig);
    write_stderr_str("\nFATAL: received signal ");
    write_stderr_str(sig_name);
    write_stderr_str("\n");
#if defined(XRAY_POSIX_HAS_BACKTRACE)
    void* frames[64];
    int const count = ::backtrace(frames, 64);
    if (count > 0)
        ::backtrace_symbols_fd(frames, count, STDERR_FILENO);
#endif
    if (!s_in_crash_handler.exchange(true) && shared_str_initialized)
    {
        Msg("! FATAL: signal %d (%s)", sig, sig_name);
        LogStackTrace("crash stack trace:");
        FlushLog();
    }
    std::raise(sig);
}

void posix_terminate_handler()
{
    char const* what = "unknown exception";
    std::exception_ptr ep = std::current_exception();
    if (ep)
    {
        try
        {
            std::rethrow_exception(ep);
        }
        catch (std::exception const& e)
        {
            what = e.what() ? e.what() : "std::exception";
        }
        catch (...)
        {
            what = "non-std exception";
        }
    }
    if (!s_in_crash_handler.exchange(true) && shared_str_initialized)
    {
        Msg("! FATAL: std::terminate: %s", what);
        LogStackTrace("terminate stack trace:");
        FlushLog();
    }
    std::fprintf(stderr, "\nFATAL: std::terminate: %s\n", what);
    std::fflush(stderr);
    std::_Exit(134);
}
} // namespace

void xrDebug::_initialize(const bool& dedicated)
{
    (void)dedicated;
    g_bug_report_file[0] = '\0';

    std::set_terminate(&posix_terminate_handler);

    struct sigaction sa = {};
    sa.sa_handler = &posix_crash_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGABRT, &sa, nullptr);
    sigaction(SIGFPE, &sa, nullptr);
    sigaction(SIGILL, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
}

bool ignore_verify = true;
typedef void (*full_memory_stats_callback_type)();
XRCORE_API full_memory_stats_callback_type g_full_memory_stats_callback = nullptr;

void xrDebug::_destroy()
{
}

#endif // !defined(_WIN32)
