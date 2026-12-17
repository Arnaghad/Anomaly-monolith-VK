#include "diagnostics.h"
#include "os.h"
#include "platform.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#if XRAY_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <unistd.h>
#endif

namespace xray::pal
{

bool is_debugger_present() noexcept
{
#if XRAY_PLATFORM_WINDOWS
    return IsDebuggerPresent() != FALSE;
#elif XRAY_PLATFORM_LINUX
    std::ifstream status("/proc/self/status");
    if (!status.is_open())
        return false;

    std::string line;
    while (std::getline(status, line))
    {
        if (line.rfind("TracerPid:", 0) == 0)
        {
            const char* p = line.c_str() + 10;
            const long pid = std::strtol(p, nullptr, 10);
            return pid > 0;
        }
    }
    return false;
#else
    return false;
#endif
}

void debug_break() noexcept
{
#if defined(_MSC_VER)
    __debugbreak();
#else
    __builtin_trap();
#endif
}

void output_debug_string(const char* text) noexcept
{
    if (!text)
        return;

#if XRAY_PLATFORM_WINDOWS
    OutputDebugStringA(text);
#else
    const char* disabled = std::getenv("XRAY_DISABLE_DEBUG_OUTPUT");
    if (disabled && std::strcmp(disabled, "1") == 0)
        return;

    const std::size_t len = std::strlen(text);
    if (len > 0)
        (void)::write(STDERR_FILENO, text, len);
#endif
}

std::string capture_stack_trace(std::size_t skip_frames, std::size_t max_frames)
{
    if (max_frames == 0)
        return {};

    if (max_frames > 128)
        max_frames = 128;

    std::ostringstream oss;

#if XRAY_PLATFORM_WINDOWS
    std::vector<void*> frames(max_frames);
    const USHORT captured = CaptureStackBackTrace(
        static_cast<DWORD>(skip_frames),
        static_cast<DWORD>(max_frames),
        frames.data(),
        nullptr
    );
    for (USHORT i = 0; i < captured; ++i)
    {
        char buf[64]{};
        std::snprintf(buf, sizeof(buf), "  #%u 0x%p\n", static_cast<unsigned>(i), frames[i]);
        oss << buf;
    }
#else
    std::vector<void*> frames(max_frames + skip_frames);
    const int captured = ::backtrace(frames.data(), static_cast<int>(frames.size()));
    if (captured <= static_cast<int>(skip_frames))
        return {};

    for (int i = static_cast<int>(skip_frames); i < captured; ++i)
    {
        Dl_info info{};
        char addr_buf[64]{};
        std::snprintf(addr_buf, sizeof(addr_buf), "0x%p", frames[i]);
        oss << "  #" << (i - static_cast<int>(skip_frames)) << " " << addr_buf;

        if (::dladdr(frames[i], &info) != 0)
        {
            if (info.dli_fname)
                oss << " [" << info.dli_fname << "]";
            if (info.dli_sname)
            {
                int status = -1;
                char* demangled = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
                oss << " " << (status == 0 && demangled ? demangled : info.dli_sname);
                if (demangled)
                    std::free(demangled);
            }
        }
        oss << "\n";
    }
#endif

    return oss.str();
}

bool write_crash_report(const char* report_path, const char* reason)
{
    if (!report_path || !report_path[0])
        return false;

    std::ofstream out(report_path, std::ios::out | std::ios::trunc);
    if (!out.is_open())
        return false;

    out << "MONOLITH_CRASH_REPORT v1\n";
    out << "PID: " << current_process_id() << "\n";
    out << "Reason: " << (reason ? reason : "<none>") << "\n\n";
    out << "[CALL_STACK]\n";
    const std::string trace = capture_stack_trace(1, 64);
    out << (trace.empty() ? "  <unavailable>\n" : trace);

#if XRAY_PLATFORM_LINUX
    std::ifstream maps("/proc/self/maps");
    if (maps.is_open())
    {
        out << "\n[MEMORY_MAPS_HEAD]\n";
        std::string line;
        for (int i = 0; i < 64 && std::getline(maps, line); ++i)
            out << line << "\n";
    }
#endif

    out.flush();
    return out.good();
}

} // namespace xray::pal
