#include "os.h"
#include "platform.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <limits.h>
#include <utility>

#if XRAY_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace xray::pal
{

namespace
{

clipboard_handler& global_clipboard_handler() noexcept
{
    static clipboard_handler s_handler{};
    return s_handler;
}

void sanitize_clipboard_text(char* buffer) noexcept
{
    if (!buffer)
        return;

    const std::size_t len = std::strlen(buffer);
    for (std::size_t i = 0; i < len; ++i)
    {
        const unsigned char c = static_cast<unsigned char>(buffer[i]);
        if (((std::isprint(c) == 0) && (c != static_cast<unsigned char>(-1))) || c == '\t' || c == '\n')
            buffer[i] = ' ';
    }
}

} // namespace

void set_clipboard_handler(clipboard_handler handler) noexcept
{
    global_clipboard_handler() = handler;
}

void clipboard_copy(const char* text) noexcept
{
    if (!text)
        return;

    if (const auto fn = global_clipboard_handler().copy_text)
    {
        fn(text);
        return;
    }

#if XRAY_PLATFORM_WINDOWS
    if (!OpenClipboard(nullptr))
        return;

    const std::size_t handle_size = std::strlen(text) + 1;
    HGLOBAL handle = GlobalAlloc(GHND, handle_size);
    if (!handle)
    {
        CloseClipboard();
        return;
    }

    char* memory = static_cast<char*>(GlobalLock(handle));
    if (memory)
    {
        std::memcpy(memory, text, handle_size);
        GlobalUnlock(handle);
        EmptyClipboard();
        SetClipboardData(CF_TEXT, handle);
    }
    else
    {
        GlobalFree(handle);
    }
    CloseClipboard();
#endif
}

bool clipboard_paste(char* buffer, std::uint32_t buffer_size) noexcept
{
    if (!buffer || buffer_size == 0)
        return false;

    buffer[0] = '\0';

    if (const auto fn = global_clipboard_handler().paste_text)
    {
        if (!fn(buffer, buffer_size))
            return false;
        buffer[buffer_size - 1] = '\0';
        sanitize_clipboard_text(buffer);
        return true;
    }

#if XRAY_PLATFORM_WINDOWS
    if (!OpenClipboard(nullptr))
        return false;

    HGLOBAL hmem = GetClipboardData(CF_TEXT);
    if (!hmem)
    {
        CloseClipboard();
        return false;
    }

    const char* clipdata = static_cast<const char*>(GlobalLock(hmem));
    if (!clipdata)
    {
        CloseClipboard();
        return false;
    }

    std::strncpy(buffer, clipdata, buffer_size - 1);
    buffer[buffer_size - 1] = '\0';
    sanitize_clipboard_text(buffer);

    GlobalUnlock(hmem);
    CloseClipboard();
    return true;
#else
    return false;
#endif
}

std::uint64_t current_process_id() noexcept
{
#if XRAY_PLATFORM_WINDOWS
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

std::string get_env(const char* name)
{
    std::string out;
    if (!get_environment_variable(name, out))
        return {};
    return out;
}

namespace
{

#if XRAY_PLATFORM_WINDOWS
std::wstring utf8_to_wide_os(const std::string& utf8)
{
    if (utf8.empty())
        return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}

std::string wide_to_utf8_os(const wchar_t* wide, std::size_t len)
{
    if (!wide || len == 0)
        return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
        return {};
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(len), utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

std::string format_win32_error(DWORD code)
{
    LPWSTR msg_buf = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD chars = FormatMessageW(
        flags, nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&msg_buf), 0, nullptr);
    std::string result;
    if (chars > 0 && msg_buf)
    {
        result = wide_to_utf8_os(msg_buf, chars);
        while (!result.empty() && (result.back() == '\r' || result.back() == '\n' || result.back() == ' '))
            result.pop_back();
    }
    if (msg_buf)
        LocalFree(msg_buf);
    if (result.empty())
        result = "Win32 error " + std::to_string(code);
    return result;
}
#endif

} // namespace

bool get_environment_variable(const char* name, std::string& out_value)
{
    out_value.clear();
    if (!name || !name[0])
        return false;
#if XRAY_PLATFORM_WINDOWS
    const std::wstring wname = utf8_to_wide_os(name);
    if (wname.empty())
        return false;
    const DWORD len = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (len == 0)
    {
        return GetLastError() != ERROR_ENVVAR_NOT_FOUND;
    }
    std::wstring buf(static_cast<std::size_t>(len), L'\0');
    const DWORD written = GetEnvironmentVariableW(wname.c_str(), buf.data(), len);
    if (written == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND)
        return false;
    out_value = wide_to_utf8_os(buf.data(), written);
    return true;
#else
    const char* val = std::getenv(name);
    if (!val)
        return false;
    out_value = val;
    return true;
#endif
}

std::filesystem::path executable_path()
{
#if XRAY_PLATFORM_WINDOWS
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size())
        return {};
    buf.resize(len);
    return std::filesystem::path(buf).lexically_normal();
#else
    std::array<char, PATH_MAX> buf = {};
    const ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (len <= 0)
        return {};
    buf[static_cast<std::size_t>(len)] = '\0';
    return std::filesystem::path(buf.data()).lexically_normal();
#endif
}

std::filesystem::path executable_directory()
{
    const auto exe = executable_path();
    return exe.empty() ? std::filesystem::path{} : exe.parent_path();
}

dynamic_library::~dynamic_library() noexcept
{
    close();
}

dynamic_library::dynamic_library(dynamic_library&& other) noexcept
    : m_handle(std::exchange(other.m_handle, nullptr))
    , m_last_error(std::move(other.m_last_error))
{
}

dynamic_library& dynamic_library::operator=(dynamic_library&& other) noexcept
{
    if (this != &other)
    {
        close();
        m_handle = std::exchange(other.m_handle, nullptr);
        m_last_error = std::move(other.m_last_error);
    }
    return *this;
}

bool dynamic_library::open(const std::filesystem::path& path, bool search_library_dir)
{
    close();
    m_last_error.clear();
    if (path.empty())
    {
        m_last_error = "Empty library path";
        return false;
    }

#if XRAY_PLATFORM_WINDOWS
    DWORD flags = 0;
    if (search_library_dir && path.is_absolute())
        flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, flags);
    if (!mod && flags != 0)
        mod = LoadLibraryW(path.c_str());
    if (!mod)
    {
        m_last_error = format_win32_error(GetLastError());
        return false;
    }
    m_handle = static_cast<void*>(mod);
    return true;
#else
    (void)search_library_dir;
    ::dlerror();
    void* handle = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle)
    {
        const char* err = ::dlerror();
        m_last_error = err ? err : "dlopen failed";
        return false;
    }
    m_handle = handle;
    return true;
#endif
}

void dynamic_library::close() noexcept
{
    if (!m_handle)
        return;
#if XRAY_PLATFORM_WINDOWS
    FreeLibrary(static_cast<HMODULE>(m_handle));
#else
    ::dlclose(m_handle);
#endif
    m_handle = nullptr;
}

void* dynamic_library::symbol(const char* name) const noexcept
{
    if (!m_handle || !name || !name[0])
        return nullptr;
#if XRAY_PLATFORM_WINDOWS
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(m_handle), name));
#else
    return ::dlsym(m_handle, name);
#endif
}

#if XRAY_PLATFORM_WINDOWS
namespace
{
std::wstring quote_win32_arg(const std::wstring& arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return arg;

    std::wstring out = L"\"";
    for (std::size_t i = 0; i < arg.size(); ++i)
    {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\')
        {
            ++backslashes;
            ++i;
        }
        if (i == arg.size())
        {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"')
        {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        }
        else
        {
            out.append(backslashes, L'\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back(L'"');
    return out;
}
} // namespace
#endif

process_result run_process(
    const std::filesystem::path& executable,
    const std::vector<std::string>& args)
{
    process_result res;
    if (executable.empty())
    {
        res.launch_error = "Empty executable path";
        return res;
    }

#if XRAY_PLATFORM_WINDOWS
    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0))
    {
        res.launch_error = format_win32_error(GetLastError());
        return res;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmdline = quote_win32_arg(executable.wstring());
    for (const auto& a : args)
    {
        cmdline.push_back(L' ');
        cmdline += quote_win32_arg(utf8_to_wide_os(a));
    }

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi = {};
    const BOOL ok = CreateProcessW(
        executable.c_str(),
        cmdline.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);
    CloseHandle(write_pipe);

    if (!ok)
    {
        res.launch_error = format_win32_error(GetLastError());
        CloseHandle(read_pipe);
        return res;
    }

    res.started = true;
    std::array<char, 4096> buffer = {};
    DWORD bytes_read = 0;
    while (ReadFile(read_pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes_read, nullptr) && bytes_read > 0)
        res.output.append(buffer.data(), bytes_read);
    CloseHandle(read_pipe);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    res.exit_code = static_cast<int>(exit_code);
    return res;
#else
    int pipefd[2] = {-1, -1};
    if (::pipe(pipefd) != 0)
    {
        res.launch_error = std::strerror(errno);
        return res;
    }

    std::vector<std::string> owned_args;
    owned_args.reserve(args.size() + 1);
    owned_args.push_back(executable.string());
    for (const auto& a : args)
        owned_args.push_back(a);

    std::vector<char*> argv;
    argv.reserve(owned_args.size() + 1);
    for (auto& s : owned_args)
        argv.push_back(s.data());
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0)
    {
        res.launch_error = std::strerror(errno);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return res;
    }

    if (pid == 0)
    {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::dup2(pipefd[1], STDERR_FILENO);
        ::close(pipefd[1]);
        ::execvp(executable.c_str(), argv.data());
        ::_exit(127);
    }

    ::close(pipefd[1]);
    res.started = true;
    std::array<char, 4096> buffer = {};
    for (;;)
    {
        const ssize_t n = ::read(pipefd[0], buffer.data(), buffer.size());
        if (n > 0)
        {
            res.output.append(buffer.data(), static_cast<std::size_t>(n));
        }
        else if (n == 0)
        {
            break;
        }
        else if (errno != EINTR)
        {
            break;
        }
    }
    ::close(pipefd[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR)
    {
    }
    if (WIFEXITED(status))
        res.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        res.exit_code = 128 + WTERMSIG(status);
    else
        res.exit_code = -1;
    return res;
#endif
}

std::uint64_t performance_core_affinity_mask() noexcept
{
#if XRAY_PLATFORM_WINDOWS
    static std::uint64_t const s_mask = []() noexcept -> std::uint64_t
    {
        auto popcount_u64 = [](std::uint64_t v) noexcept -> unsigned
        {
            unsigned c = 0;
            for (; v != 0; v &= (v - 1))
                ++c;
            return c;
        };
        DWORD_PTR proc_mask = 0;
        DWORD_PTR sys_mask = 0;
        if (!GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &sys_mask) || proc_mask == 0)
            return 0;

        DWORD len = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
        if (len == 0)
            return 0;

        std::vector<std::uint8_t> buf(len);
        auto* raw = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data());
        if (!GetLogicalProcessorInformationEx(RelationProcessorCore, raw, &len))
            return 0;

        struct core_entry
        {
            std::uint8_t eff = 0;
            std::uint64_t mask = 0;
            unsigned bits = 0;
        };
        std::vector<core_entry> cores;
        std::uint8_t min_eff = 255;
        std::uint8_t max_eff = 0;
        bool has_smt = false;
        bool has_single = false;

        DWORD offset = 0;
        while (offset + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) <= len)
        {
            auto const* entry = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + offset);
            if (entry->Size == 0 || offset + entry->Size > len)
                break;
            if (entry->Relationship == RelationProcessorCore
                && entry->Processor.GroupCount > 0
                && entry->Processor.GroupMask[0].Group == 0)
            {
                std::uint64_t const mask = static_cast<std::uint64_t>(entry->Processor.GroupMask[0].Mask & proc_mask);
                if (mask != 0)
                {
                    unsigned const bits = popcount_u64(mask);
                    std::uint8_t const eff = entry->Processor.EfficiencyClass;
                    cores.push_back({eff, mask, bits});
                    min_eff = std::min(min_eff, eff);
                    max_eff = std::max(max_eff, eff);
                    has_smt = has_smt || (bits >= 2u);
                    has_single = has_single || (bits == 1u);
                }
            }
            offset += entry->Size;
        }

        if (cores.empty())
            return 0;

        std::uint64_t p_mask = 0;
        if (max_eff > min_eff)
        {
            for (auto const& c : cores)
            {
                if (c.eff == max_eff)
                    p_mask |= c.mask;
            }
        }
        else if (has_smt && has_single)
        {
            for (auto const& c : cores)
            {
                if (c.bits >= 2u)
                    p_mask |= c.mask;
            }
        }

        if (p_mask == 0 || p_mask == static_cast<std::uint64_t>(proc_mask) || popcount_u64(p_mask) < 4u)
            return 0;
        return p_mask;
    }();
    return s_mask;
#else
    return 0;
#endif
}

std::uint64_t pin_current_thread_to_performance_cores(bool elevate_priority) noexcept
{
#if XRAY_PLATFORM_WINDOWS
    std::uint64_t const mask = performance_core_affinity_mask();
    if (mask == 0)
        return 0;
    SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(mask));
    if (elevate_priority)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    return mask;
#else
    (void)elevate_priority;
    return 0;
#endif
}

} // namespace xray::pal
