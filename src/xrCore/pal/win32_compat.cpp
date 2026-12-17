#if !defined(_WIN32)

#include "win32_compat.h"
#include "case_insensitive_path.h"
#include "clock.h"
#include "diagnostics.h"
#include "file_mapping.h"
#include "os.h"
#include "sync.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <pwd.h>
#include <string_view>
#include <sys/mman.h>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{

thread_local DWORD t_last_error = 0;

std::mutex& handle_registry_mutex()
{
    static std::mutex s_mtx;
    return s_mtx;
}

std::string normalize_slashes(const char* raw)
{
    if (!raw)
        return {};
    std::string out;
    out.reserve(std::strlen(raw));
    char prev = '\0';
    for (const char* p = raw; *p; ++p)
    {
        char c = (*p == '\\') ? '/' : *p;
        if (c == '/' && prev == '/')
            continue;
        out.push_back(c);
        prev = c;
    }
    return out;
}

bool wildcard_match_ci(const char* pattern, const char* text) noexcept
{
    if (!pattern || !text)
        return false;
    if (std::strcmp(pattern, "*.*") == 0 || std::strcmp(pattern, "*") == 0)
        return true;

    const char* p = pattern;
    const char* t = text;
    const char* star_p = nullptr;
    const char* star_t = nullptr;

    while (*t)
    {
        if (*p == '*')
        {
            star_p = p++;
            star_t = t;
        }
        else if (*p == '?' || std::tolower(static_cast<unsigned char>(*p)) == std::tolower(static_cast<unsigned char>(*t)))
        {
            ++p;
            ++t;
        }
        else if (star_p)
        {
            p = star_p + 1;
            t = ++star_t;
        }
        else
        {
            return false;
        }
    }

    while (*p == '*')
        ++p;
    return *p == '\0';
}

struct posix_find_state
{
    DIR* dir = nullptr;
    std::string dir_path;
    std::string pattern;
};

enum class handle_kind : std::uint8_t
{
    file,
    mapping,
    event,
    thread
};

struct posix_handle
{
    handle_kind kind = handle_kind::file;

    // file & mapping
    int fd = -1;
    std::uint64_t size = 0;
    bool writable = false;
    std::string path;

    // event & thread synchronization
    std::mutex mtx;
    std::condition_variable cv;
    bool manual_reset = true;
    bool signaled = false;
    std::thread thread_obj;
};

std::mutex& map_views_mutex()
{
    static std::mutex s_mtx;
    return s_mtx;
}

std::unordered_map<const void*, std::size_t>& mapped_views()
{
    static std::unordered_map<const void*, std::size_t> s_views;
    return s_views;
}

posix_handle* as_handle(HANDLE h) noexcept
{
    if (!h || h == INVALID_HANDLE_VALUE)
        return nullptr;
    return static_cast<posix_handle*>(h);
}

std::string& cached_cmdline()
{
    static std::string s_cmdline;
    return s_cmdline;
}

std::mutex& cmdline_mutex()
{
    static std::mutex s_mtx;
    return s_mtx;
}

void init_cmdline_from_proc_locked()
{
    if (!cached_cmdline().empty())
        return;

    std::ifstream f("/proc/self/cmdline", std::ios::binary);
    if (!f.is_open())
        return;

    std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::string joined;
    std::size_t i = 0;
    while (i < raw.size())
    {
        std::size_t nul = raw.find('\0', i);
        if (nul == std::string::npos)
            nul = raw.size();
        if (nul > i)
        {
            if (!joined.empty())
                joined.push_back(' ');
            std::string_view arg(raw.data() + i, nul - i);
            if (arg.find(' ') != std::string_view::npos)
            {
                joined.push_back('"');
                joined.append(arg);
                joined.push_back('"');
            }
            else
            {
                joined.append(arg);
            }
        }
        i = nul + 1;
    }
    cached_cmdline() = std::move(joined);
}

void time_t_to_systemtime(std::time_t t, bool utc, LPSYSTEMTIME out) noexcept
{
    if (!out)
        return;
    std::tm tm_val{};
    if (utc)
        ::gmtime_r(&t, &tm_val);
    else
        ::localtime_r(&t, &tm_val);
    out->wYear = static_cast<WORD>(tm_val.tm_year + 1900);
    out->wMonth = static_cast<WORD>(tm_val.tm_mon + 1);
    out->wDayOfWeek = static_cast<WORD>(tm_val.tm_wday);
    out->wDay = static_cast<WORD>(tm_val.tm_mday);
    out->wHour = static_cast<WORD>(tm_val.tm_hour);
    out->wMinute = static_cast<WORD>(tm_val.tm_min);
    out->wSecond = static_cast<WORD>(tm_val.tm_sec);
    out->wMilliseconds = 0;
}

} // namespace

std::string xr_posix_resolve_existing_path(const char* raw)
{
    std::string norm = normalize_slashes(raw);
    if (norm.empty())
        return {};

    bool had_trailing_slash = norm.size() > 1 && norm.back() == '/';
    std::string probe_str = had_trailing_slash ? norm.substr(0, norm.size() - 1) : norm;

    std::filesystem::path resolved;
    if (xray::pal::resolve_path_case_insensitive(probe_str, resolved))
    {
        std::string out = resolved.string();
        if (had_trailing_slash && !out.empty() && out.back() != '/')
            out.push_back('/');
        return out;
    }
    return norm;
}

std::string xr_posix_resolve_create_path(const char* raw)
{
    std::string norm = normalize_slashes(raw);
    if (norm.empty())
        return {};

    std::filesystem::path p(norm);
    std::filesystem::path resolved;
    if (xray::pal::resolve_path_case_insensitive(p, resolved))
        return resolved.string();

    std::vector<std::string> suffix;
    std::filesystem::path cur = p;
    while (!cur.empty())
    {
        if (xray::pal::resolve_path_case_insensitive(cur, resolved))
        {
            for (auto it = suffix.rbegin(); it != suffix.rend(); ++it)
                resolved /= *it;
            return resolved.string();
        }
        std::string leaf = cur.filename().string();
        if (!leaf.empty() && leaf != ".")
            suffix.push_back(std::move(leaf));
        auto parent = cur.parent_path();
        if (parent == cur)
            break;
        cur = parent;
    }
    return norm;
}

FILE* xr_posix_fopen(const char* path, const char* mode)
{
    if (!path || !mode)
        return nullptr;
    const bool is_write = (std::strchr(mode, 'w') != nullptr) || (std::strchr(mode, 'a') != nullptr) || (std::strchr(mode, '+') != nullptr);
    std::string resolved = is_write ? xr_posix_resolve_create_path(path) : xr_posix_resolve_existing_path(path);
    std::string clean_mode;
    for (const char* m = mode; *m; ++m)
    {
        if (*m != 'b' && *m != 't')
            clean_mode.push_back(*m);
    }
    if (clean_mode.empty())
        clean_mode = "r";
    return ::fopen(resolved.c_str(), clean_mode.c_str());
}

int xr_posix_remove(const char* path)
{
    if (!path || !path[0])
        return -1;
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::remove(resolved.c_str());
}

int xr_posix_rename(const char* oldpath, const char* newpath)
{
    if (!oldpath || !oldpath[0] || !newpath || !newpath[0])
        return -1;
    std::string resolved_old = xr_posix_resolve_existing_path(oldpath);
    std::string resolved_new = xr_posix_resolve_create_path(newpath);
    return ::rename(resolved_old.c_str(), resolved_new.c_str());
}

int xr_posix_resolve_path_buf(const char* raw, int for_create, char* out, std::size_t out_size)
{
    if (!raw || !out || out_size == 0)
        return 0;
    std::string resolved = for_create ? xr_posix_resolve_create_path(raw) : xr_posix_resolve_existing_path(raw);
    if (resolved.size() + 1 > out_size)
        return 0;
    std::memcpy(out, resolved.c_str(), resolved.size() + 1);
    return 1;
}

int _open(const char* path, int oflag, ...)
{
    int mode = 0644;
    if (oflag & O_CREAT)
    {
        va_list ap;
        va_start(ap, oflag);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    const bool is_create = (oflag & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
    std::string resolved = is_create ? xr_posix_resolve_create_path(path) : xr_posix_resolve_existing_path(path);
    return ::open(resolved.c_str(), oflag, mode);
}

int _sopen(const char* path, int oflag, int, ...)
{
    int mode = 0644;
    if (oflag & O_CREAT)
    {
        va_list ap;
        va_start(ap, oflag);
        // After shflag comes pmode
        mode = va_arg(ap, int);
        va_end(ap);
    }
    const bool is_create = (oflag & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
    std::string resolved = is_create ? xr_posix_resolve_create_path(path) : xr_posix_resolve_existing_path(path);
    return ::open(resolved.c_str(), oflag, mode);
}

errno_t _sopen_s(int* pfh, const char* path, int oflag, int, int pmode)
{
    if (!pfh || !path)
        return EINVAL;
    *pfh = -1;
    const bool is_create = (oflag & (O_WRONLY | O_RDWR | O_CREAT | O_TRUNC | O_APPEND)) != 0;
    std::string resolved = is_create ? xr_posix_resolve_create_path(path) : xr_posix_resolve_existing_path(path);
    int fd = ::open(resolved.c_str(), oflag, (pmode != 0) ? pmode : 0644);
    if (fd < 0)
        return errno ? errno : EIO;
    *pfh = fd;
    return 0;
}

long _filelength(int fd)
{
    if (fd < 0)
        return -1;
    struct stat st{};
    if (::fstat(fd, &st) != 0)
        return -1;
    return static_cast<long>(st.st_size);
}

int _mkdir(const char* path)
{
    if (!path || !path[0])
        return -1;
    std::string resolved = xr_posix_resolve_create_path(path);
    return ::mkdir(resolved.c_str(), 0755);
}

int _rmdir(const char* path)
{
    if (!path || !path[0])
        return -1;
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::rmdir(resolved.c_str());
}

int _unlink(const char* path)
{
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::unlink(resolved.c_str());
}

int _chmod(const char* path, int pmode)
{
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::chmod(resolved.c_str(), static_cast<mode_t>(pmode));
}

int _access(const char* path, int mode)
{
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::access(resolved.c_str(), mode);
}

int _utime(const char* path, struct utimbuf* times)
{
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::utime(resolved.c_str(), times);
}

int xr_posix_stat(const char* path, struct stat* st)
{
    if (!path || !st)
        return -1;
    std::string resolved = xr_posix_resolve_existing_path(path);
    return ::stat(resolved.c_str(), st);
}

void _splitpath(const char* path, char* drive, char* dir, char* fname, char* ext)
{
    if (drive)
        drive[0] = '\0';
    if (dir)
        dir[0] = '\0';
    if (fname)
        fname[0] = '\0';
    if (ext)
        ext[0] = '\0';
    if (!path || !path[0])
        return;

    const char* p = path;
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':')
    {
        if (drive)
        {
            drive[0] = p[0];
            drive[1] = ':';
            drive[2] = '\0';
        }
        p += 2;
    }

    const char* last_sep = nullptr;
    for (const char* s = p; *s; ++s)
    {
        if (*s == '/' || *s == '\\')
            last_sep = s;
    }

    const char* name_start = p;
    if (last_sep)
    {
        std::size_t dir_len = static_cast<std::size_t>(last_sep - p + 1);
        if (dir && dir_len > 0)
        {
            std::memcpy(dir, p, dir_len);
            dir[dir_len] = '\0';
        }
        name_start = last_sep + 1;
    }

    const char* dot = std::strrchr(name_start, '.');
    if (dot)
    {
        std::size_t fn_len = static_cast<std::size_t>(dot - name_start);
        if (fname)
        {
            std::memcpy(fname, name_start, fn_len);
            fname[fn_len] = '\0';
        }
        if (ext)
            std::strcpy(ext, dot);
    }
    else
    {
        if (fname)
            std::strcpy(fname, name_start);
    }
}

errno_t _splitpath_s(const char* path, char* drive, std::size_t driveCount, char* dir, std::size_t dirCount,
    char* fname, std::size_t fnameCount, char* ext, std::size_t extCount)
{
    char d[_MAX_DRIVE + 1]{};
    char dr[_MAX_DIR * 2]{};
    char fn[_MAX_FNAME * 2]{};
    char ex[_MAX_EXT * 2]{};
    _splitpath(path, d, dr, fn, ex);
    if (drive && driveCount > 0)
        strcpy_s(drive, driveCount, d);
    if (dir && dirCount > 0)
        strcpy_s(dir, dirCount, dr);
    if (fname && fnameCount > 0)
        strcpy_s(fname, fnameCount, fn);
    if (ext && extCount > 0)
        strcpy_s(ext, extCount, ex);
    return 0;
}

void _makepath(char* path, const char* drive, const char* dir, const char* fname, const char* ext)
{
    if (!path)
        return;
    path[0] = '\0';
    if (drive && drive[0])
    {
        std::strcat(path, drive);
        if (drive[std::strlen(drive) - 1] != ':')
            std::strcat(path, ":");
    }
    if (dir && dir[0])
    {
        std::strcat(path, dir);
        char last = dir[std::strlen(dir) - 1];
        if (last != '/' && last != '\\')
            std::strcat(path, "/");
    }
    if (fname && fname[0])
        std::strcat(path, fname);
    if (ext && ext[0])
    {
        if (ext[0] != '.')
            std::strcat(path, ".");
        std::strcat(path, ext);
    }
}

errno_t _makepath_s(char* path, std::size_t sizeInBytes, const char* drive, const char* dir, const char* fname, const char* ext)
{
    if (!path || sizeInBytes == 0)
        return EINVAL;
    char tmp[MAX_PATH * 4]{};
    _makepath(tmp, drive, dir, fname, ext);
    return strcpy_s(path, sizeInBytes, tmp);
}

static bool fill_finddata(posix_find_state& state, struct _finddata64i32_t* fileinfo)
{
    for (;;)
    {
        struct dirent* ent = ::readdir(state.dir);
        if (!ent)
            return false;
        if (!wildcard_match_ci(state.pattern.c_str(), ent->d_name))
            continue;

        std::string full = state.dir_path;
        if (!full.empty() && full.back() != '/')
            full.push_back('/');
        full += ent->d_name;

        struct stat st{};
        if (::stat(full.c_str(), &st) != 0)
            continue;

        *fileinfo = {};
        if (S_ISDIR(st.st_mode))
        {
            fileinfo->attrib = _A_SUBDIR;
            fileinfo->size = 0;
        }
        else
        {
            fileinfo->attrib = _A_NORMAL;
            fileinfo->size = (st.st_size > 0) ? static_cast<DWORD>(st.st_size) : 0u;
        }
        if ((st.st_mode & S_IWUSR) == 0)
            fileinfo->attrib |= _A_RDONLY;
        fileinfo->time_create = static_cast<__time64_t>(st.st_ctime);
        fileinfo->time_access = static_cast<__time64_t>(st.st_atime);
        fileinfo->time_write = static_cast<__time64_t>(st.st_mtime);
        strcpy_s(fileinfo->name, sizeof(fileinfo->name), ent->d_name);
        return true;
    }
}

std::intptr_t _findfirst(const char* filespec, struct _finddata64i32_t* fileinfo)
{
    if (!filespec || !fileinfo)
        return -1;

    std::string norm = normalize_slashes(filespec);
    std::string dir_raw = ".";
    std::string pat = norm;
    std::size_t slash = norm.find_last_of('/');
    if (slash != std::string::npos)
    {
        dir_raw = (slash == 0) ? "/" : norm.substr(0, slash);
        pat = norm.substr(slash + 1);
    }
    if (pat.empty())
        pat = "*";

    std::string dir_resolved = xr_posix_resolve_existing_path(dir_raw.c_str());
    DIR* d = ::opendir(dir_resolved.c_str());
    if (!d)
        return -1;

    auto state = std::make_unique<posix_find_state>();
    state->dir = d;
    state->dir_path = std::move(dir_resolved);
    state->pattern = std::move(pat);
    if (!fill_finddata(*state, fileinfo))
    {
        ::closedir(d);
        return -1;
    }
    return reinterpret_cast<std::intptr_t>(state.release());
}

int _findnext(std::intptr_t handle, struct _finddata64i32_t* fileinfo)
{
    if (handle == -1 || !fileinfo)
        return -1;
    auto* state = reinterpret_cast<posix_find_state*>(handle);
    return fill_finddata(*state, fileinfo) ? 0 : -1;
}

int _findclose(std::intptr_t handle)
{
    if (handle == -1)
        return -1;
    auto* state = reinterpret_cast<posix_find_state*>(handle);
    int rc = state->dir ? ::closedir(state->dir) : 0;
    delete state;
    return rc;
}

HANDLE CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD, LPSECURITY_ATTRIBUTES,
    DWORD dwCreationDisposition, DWORD, HANDLE)
{
    if (!lpFileName || !lpFileName[0])
    {
        t_last_error = static_cast<DWORD>(EINVAL);
        return INVALID_HANDLE_VALUE;
    }

    const bool want_write = (dwDesiredAccess & GENERIC_WRITE) != 0;
    const bool want_create = want_write || dwCreationDisposition == CREATE_NEW || dwCreationDisposition == CREATE_ALWAYS ||
                             dwCreationDisposition == OPEN_ALWAYS || dwCreationDisposition == TRUNCATE_EXISTING;
    std::string resolved = want_create ? xr_posix_resolve_create_path(lpFileName) : xr_posix_resolve_existing_path(lpFileName);

    int flags = O_RDONLY;
    if ((dwDesiredAccess & (GENERIC_READ | GENERIC_WRITE)) == (GENERIC_READ | GENERIC_WRITE))
        flags = O_RDWR;
    else if (want_write)
        flags = O_WRONLY;

    switch (dwCreationDisposition)
    {
    case CREATE_NEW:
        flags |= O_CREAT | O_EXCL;
        break;
    case CREATE_ALWAYS:
        flags |= O_CREAT | O_TRUNC;
        break;
    case OPEN_ALWAYS:
        flags |= O_CREAT;
        break;
    case TRUNCATE_EXISTING:
        flags |= O_TRUNC;
        break;
    case OPEN_EXISTING:
    default:
        break;
    }

    int fd = ::open(resolved.c_str(), flags, 0644);
    if (fd < 0)
    {
        t_last_error = static_cast<DWORD>(errno);
        return INVALID_HANDLE_VALUE;
    }

    struct stat st{};
    std::uint64_t fsz = 0;
    if (::fstat(fd, &st) == 0 && st.st_size > 0)
        fsz = static_cast<std::uint64_t>(st.st_size);

    auto h = std::make_unique<posix_handle>();
    h->kind = handle_kind::file;
    h->fd = fd;
    h->size = fsz;
    h->writable = want_write;
    h->path = std::move(resolved);
    t_last_error = 0;
    return h.release();
}

BOOL ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead, LPDWORD lpNumberOfBytesRead, LPVOID)
{
    if (lpNumberOfBytesRead)
        *lpNumberOfBytesRead = 0;
    posix_handle* h = as_handle(hFile);
    if (!h || h->kind != handle_kind::file || h->fd < 0 || (!lpBuffer && nNumberOfBytesToRead > 0))
    {
        t_last_error = static_cast<DWORD>(EBADF);
        return FALSE;
    }
    if (nNumberOfBytesToRead == 0)
        return TRUE;

    ssize_t n = ::read(h->fd, lpBuffer, nNumberOfBytesToRead);
    if (n < 0)
    {
        t_last_error = static_cast<DWORD>(errno);
        return FALSE;
    }
    if (lpNumberOfBytesRead)
        *lpNumberOfBytesRead = static_cast<DWORD>(n);
    return TRUE;
}

BOOL WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite, LPDWORD lpNumberOfBytesWritten, LPVOID)
{
    if (lpNumberOfBytesWritten)
        *lpNumberOfBytesWritten = 0;
    posix_handle* h = as_handle(hFile);
    if (!h || h->kind != handle_kind::file || h->fd < 0 || (!lpBuffer && nNumberOfBytesToWrite > 0))
    {
        t_last_error = static_cast<DWORD>(EBADF);
        return FALSE;
    }
    ssize_t n = ::write(h->fd, lpBuffer, nNumberOfBytesToWrite);
    if (n < 0)
    {
        t_last_error = static_cast<DWORD>(errno);
        return FALSE;
    }
    if (lpNumberOfBytesWritten)
        *lpNumberOfBytesWritten = static_cast<DWORD>(n);
    return TRUE;
}

DWORD SetFilePointer(HANDLE hFile, LONG lDistanceToMove, PLONG lpDistanceToMoveHigh, DWORD dwMoveMethod)
{
    posix_handle* h = as_handle(hFile);
    if (!h || h->kind != handle_kind::file || h->fd < 0)
    {
        t_last_error = static_cast<DWORD>(EBADF);
        return INVALID_SET_FILE_POINTER;
    }

    int whence = SEEK_SET;
    if (dwMoveMethod == FILE_CURRENT)
        whence = SEEK_CUR;
    else if (dwMoveMethod == FILE_END)
        whence = SEEK_END;

    std::int64_t dist = static_cast<std::int64_t>(lDistanceToMove);
    if (lpDistanceToMoveHigh)
        dist = (static_cast<std::int64_t>(*lpDistanceToMoveHigh) << 32) | static_cast<DWORD>(lDistanceToMove);

    off_t pos = ::lseek(h->fd, static_cast<off_t>(dist), whence);
    if (pos == static_cast<off_t>(-1))
    {
        t_last_error = static_cast<DWORD>(errno);
        return INVALID_SET_FILE_POINTER;
    }
    if (lpDistanceToMoveHigh)
        *lpDistanceToMoveHigh = static_cast<LONG>(static_cast<std::int64_t>(pos) >> 32);
    return static_cast<DWORD>(pos & 0xFFFFFFFFull);
}

DWORD GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh)
{
    posix_handle* h = as_handle(hFile);
    if (!h || (h->kind != handle_kind::file && h->kind != handle_kind::mapping) || h->fd < 0)
    {
        t_last_error = static_cast<DWORD>(EBADF);
        return INVALID_FILE_SIZE;
    }
    struct stat st{};
    if (::fstat(h->fd, &st) != 0)
    {
        t_last_error = static_cast<DWORD>(errno);
        return INVALID_FILE_SIZE;
    }
    std::uint64_t sz = (st.st_size > 0) ? static_cast<std::uint64_t>(st.st_size) : 0ull;
    h->size = sz;
    if (lpFileSizeHigh)
        *lpFileSizeHigh = static_cast<DWORD>(sz >> 32);
    return static_cast<DWORD>(sz & 0xFFFFFFFFull);
}

HANDLE CreateFileMappingA(HANDLE hFile, LPSECURITY_ATTRIBUTES, DWORD flProtect, DWORD dwMaximumSizeHigh,
    DWORD dwMaximumSizeLow, LPCSTR)
{
    posix_handle* fh = as_handle(hFile);
    if (!fh || fh->kind != handle_kind::file || fh->fd < 0)
    {
        t_last_error = static_cast<DWORD>(EBADF);
        return nullptr;
    }

    int dup_fd = ::dup(fh->fd);
    if (dup_fd < 0)
    {
        t_last_error = static_cast<DWORD>(errno);
        return nullptr;
    }

    struct stat st{};
    std::uint64_t fsz = fh->size;
    if (::fstat(dup_fd, &st) == 0 && st.st_size > 0)
        fsz = static_cast<std::uint64_t>(st.st_size);

    std::uint64_t req_sz = (static_cast<std::uint64_t>(dwMaximumSizeHigh) << 32) | dwMaximumSizeLow;
    if (req_sz > 0)
        fsz = req_sz;

    auto mh = std::make_unique<posix_handle>();
    mh->kind = handle_kind::mapping;
    mh->fd = dup_fd;
    mh->size = fsz;
    mh->writable = (flProtect & PAGE_READWRITE) != 0;
    mh->path = fh->path;
    t_last_error = 0;
    return mh.release();
}

LPVOID MapViewOfFile(HANDLE hFileMappingObject, DWORD dwDesiredAccess, DWORD dwFileOffsetHigh,
    DWORD dwFileOffsetLow, SIZE_T dwNumberOfBytesToMap)
{
    posix_handle* mh = as_handle(hFileMappingObject);
    if (!mh || mh->kind != handle_kind::mapping || mh->fd < 0)
    {
        t_last_error = static_cast<DWORD>(EBADF);
        return nullptr;
    }

    std::uint64_t offset = (static_cast<std::uint64_t>(dwFileOffsetHigh) << 32) | dwFileOffsetLow;
    std::size_t len = dwNumberOfBytesToMap;
    if (len == 0)
    {
        if (offset >= mh->size)
            return nullptr;
        len = static_cast<std::size_t>(mh->size - offset);
    }
    if (len == 0)
        return nullptr;

    const bool write_access = (dwDesiredAccess & FILE_MAP_WRITE) != 0 || ((dwDesiredAccess & FILE_MAP_ALL_ACCESS) == FILE_MAP_ALL_ACCESS);
    int prot = write_access && mh->writable ? (PROT_READ | PROT_WRITE) : PROT_READ;
    int map_flags = (prot & PROT_WRITE) ? MAP_SHARED : MAP_PRIVATE;

    void* ptr = ::mmap(nullptr, len, prot, map_flags, mh->fd, static_cast<off_t>(offset));
    if (ptr == MAP_FAILED)
    {
        t_last_error = static_cast<DWORD>(errno);
        return nullptr;
    }

    {
        std::lock_guard<std::mutex> lk(map_views_mutex());
        mapped_views()[ptr] = len;
    }
    t_last_error = 0;
    return ptr;
}

BOOL UnmapViewOfFile(LPCVOID lpBaseAddress)
{
    if (!lpBaseAddress)
        return FALSE;
    std::size_t len = 0;
    {
        std::lock_guard<std::mutex> lk(map_views_mutex());
        auto& views = mapped_views();
        auto it = views.find(lpBaseAddress);
        if (it == views.end())
            return FALSE;
        len = it->second;
        views.erase(it);
    }
    return ::munmap(const_cast<void*>(lpBaseAddress), len) == 0 ? TRUE : FALSE;
}

BOOL CloseHandle(HANDLE hObject)
{
    posix_handle* h = as_handle(hObject);
    if (!h)
        return FALSE;

    if ((h->kind == handle_kind::file || h->kind == handle_kind::mapping) && h->fd >= 0)
        ::close(h->fd);

    if (h->kind == handle_kind::thread && h->thread_obj.joinable())
        h->thread_obj.detach();

    delete h;
    return TRUE;
}

DWORD GetFileAttributesA(LPCSTR lpFileName)
{
    if (!lpFileName || !lpFileName[0])
        return INVALID_FILE_ATTRIBUTES;
    std::string resolved = xr_posix_resolve_existing_path(lpFileName);
    struct stat st{};
    if (::stat(resolved.c_str(), &st) != 0)
    {
        t_last_error = static_cast<DWORD>(errno);
        return INVALID_FILE_ATTRIBUTES;
    }
    DWORD attrs = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if ((st.st_mode & S_IWUSR) == 0)
        attrs |= FILE_ATTRIBUTE_READONLY;
    return attrs;
}

BOOL SetFileAttributesA(LPCSTR lpFileName, DWORD dwFileAttributes)
{
    if (!lpFileName || !lpFileName[0])
        return FALSE;
    std::string resolved = xr_posix_resolve_existing_path(lpFileName);
    struct stat st{};
    if (::stat(resolved.c_str(), &st) != 0)
        return FALSE;
    mode_t mode = st.st_mode;
    if (dwFileAttributes & FILE_ATTRIBUTE_READONLY)
        mode &= ~static_cast<mode_t>(S_IWUSR | S_IWGRP | S_IWOTH);
    else
        mode |= S_IWUSR;
    return ::chmod(resolved.c_str(), mode) == 0 ? TRUE : FALSE;
}

BOOL DeleteFileA(LPCSTR lpFileName)
{
    std::string resolved = xr_posix_resolve_existing_path(lpFileName);
    return ::unlink(resolved.c_str()) == 0 ? TRUE : FALSE;
}

BOOL MoveFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName)
{
    std::string src = xr_posix_resolve_existing_path(lpExistingFileName);
    std::string dst = xr_posix_resolve_create_path(lpNewFileName);
    return ::rename(src.c_str(), dst.c_str()) == 0 ? TRUE : FALSE;
}

BOOL CopyFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, BOOL bFailIfExists)
{
    std::string src = xr_posix_resolve_existing_path(lpExistingFileName);
    std::string dst = xr_posix_resolve_create_path(lpNewFileName);
    std::error_code ec;
    auto opt = bFailIfExists ? std::filesystem::copy_options::none : std::filesystem::copy_options::overwrite_existing;
    return std::filesystem::copy_file(src, dst, opt, ec) ? TRUE : FALSE;
}

BOOL CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES)
{
    if (!lpPathName || !lpPathName[0])
        return FALSE;
    std::string resolved = xr_posix_resolve_create_path(lpPathName);
    std::error_code ec;
    return std::filesystem::create_directories(resolved, ec) || std::filesystem::is_directory(resolved, ec) ? TRUE : FALSE;
}

HANDLE CreateEventA(LPSECURITY_ATTRIBUTES, BOOL bManualReset, BOOL bInitialState, LPCSTR)
{
    auto h = std::make_unique<posix_handle>();
    h->kind = handle_kind::event;
    h->manual_reset = (bManualReset != FALSE);
    h->signaled = (bInitialState != FALSE);
    return h.release();
}

BOOL SetEvent(HANDLE hEvent)
{
    posix_handle* h = as_handle(hEvent);
    if (!h || h->kind != handle_kind::event)
        return FALSE;
    {
        std::lock_guard<std::mutex> lk(h->mtx);
        h->signaled = true;
    }
    if (h->manual_reset)
        h->cv.notify_all();
    else
        h->cv.notify_one();
    return TRUE;
}

BOOL ResetEvent(HANDLE hEvent)
{
    posix_handle* h = as_handle(hEvent);
    if (!h || h->kind != handle_kind::event)
        return FALSE;
    std::lock_guard<std::mutex> lk(h->mtx);
    h->signaled = false;
    return TRUE;
}

HANDLE CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T, DWORD(WINAPI* lpStartAddress)(LPVOID),
    LPVOID lpParameter, DWORD, LPDWORD lpThreadId)
{
    auto h = std::make_unique<posix_handle>();
    h->kind = handle_kind::thread;
    h->signaled = false;
    posix_handle* raw = h.get();
    raw->thread_obj = std::thread([raw, lpStartAddress, lpParameter]()
    {
        if (lpStartAddress)
            lpStartAddress(lpParameter);
        {
            std::lock_guard<std::mutex> lk(raw->mtx);
            raw->signaled = true;
        }
        raw->cv.notify_all();
    });
    if (lpThreadId)
        *lpThreadId = static_cast<DWORD>(std::hash<std::thread::id>{}(raw->thread_obj.get_id()) & 0xFFFFFFFFu);
    return h.release();
}

DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds)
{
    posix_handle* h = as_handle(hHandle);
    if (!h || (h->kind != handle_kind::event && h->kind != handle_kind::thread))
        return WAIT_FAILED;

    std::unique_lock<std::mutex> lk(h->mtx);
    auto ready = [&]() { return h->signaled; };
    if (dwMilliseconds == INFINITE)
    {
        h->cv.wait(lk, ready);
    }
    else if (!h->cv.wait_for(lk, std::chrono::milliseconds(dwMilliseconds), ready))
    {
        return WAIT_TIMEOUT;
    }
    if (h->kind == handle_kind::event && !h->manual_reset)
        h->signaled = false;
    return WAIT_OBJECT_0;
}

DWORD WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds)
{
    if (!lpHandles || nCount == 0)
        return WAIT_FAILED;

    if (bWaitAll)
    {
        auto deadline = (dwMilliseconds == INFINITE)
            ? std::chrono::steady_clock::time_point::max()
            : std::chrono::steady_clock::now() + std::chrono::milliseconds(dwMilliseconds);
        for (DWORD i = 0; i < nCount; ++i)
        {
            DWORD rem = INFINITE;
            if (dwMilliseconds != INFINITE)
            {
                auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                    rem = 0;
                else
                    rem = static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            }
            DWORD r = WaitForSingleObject(lpHandles[i], rem);
            if (r != WAIT_OBJECT_0)
                return r;
        }
        return WAIT_OBJECT_0;
    }

    auto deadline = (dwMilliseconds == INFINITE)
        ? std::chrono::steady_clock::time_point::max()
        : std::chrono::steady_clock::now() + std::chrono::milliseconds(dwMilliseconds);
    for (;;)
    {
        for (DWORD i = 0; i < nCount; ++i)
        {
            if (WaitForSingleObject(lpHandles[i], 0) == WAIT_OBJECT_0)
                return WAIT_OBJECT_0 + i;
        }
        if (dwMilliseconds != INFINITE && std::chrono::steady_clock::now() >= deadline)
            return WAIT_TIMEOUT;
        xray::pal::sleep_ms(1);
    }
}

void Sleep(DWORD dwMilliseconds)
{
    xray::pal::sleep_ms(dwMilliseconds);
}

BOOL SwitchToThread()
{
    xray::pal::yield_thread();
    return TRUE;
}

DWORD GetTickCount()
{
    return static_cast<DWORD>(xray::pal::monotonic_now_ms());
}

DWORD timeGetTime()
{
    return GetTickCount();
}

BOOL QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount)
{
    if (!lpPerformanceCount)
        return FALSE;
    lpPerformanceCount->QuadPart = static_cast<LONGLONG>(xray::pal::monotonic_now_ns());
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER* lpFrequency)
{
    if (!lpFrequency)
        return FALSE;
    lpFrequency->QuadPart = static_cast<LONGLONG>(xray::pal::monotonic_frequency_hz());
    return TRUE;
}

DWORD GetCurrentThreadId()
{
    return static_cast<DWORD>(xray::pal::current_thread_id() & 0xFFFFFFFFu);
}

DWORD GetCurrentProcessId()
{
    return static_cast<DWORD>(xray::pal::current_process_id() & 0xFFFFFFFFu);
}

void xr_set_command_line(int argc, char* const* argv)
{
    std::lock_guard<std::mutex> lk(cmdline_mutex());
    std::string& cmd = cached_cmdline();
    cmd.clear();
    for (int i = 0; i < argc; ++i)
    {
        if (!argv[i])
            continue;
        if (!cmd.empty())
            cmd.push_back(' ');
        std::string_view arg(argv[i]);
        if (arg.find(' ') != std::string_view::npos)
        {
            cmd.push_back('"');
            cmd.append(arg);
            cmd.push_back('"');
        }
        else
        {
            cmd.append(arg);
        }
    }
}

LPSTR GetCommandLineA()
{
    std::lock_guard<std::mutex> lk(cmdline_mutex());
    init_cmdline_from_proc_locked();
    return cached_cmdline().data();
}

DWORD GetModuleFileNameA(HMODULE, LPSTR lpFilename, DWORD nSize)
{
    if (!lpFilename || nSize == 0)
        return 0;
    std::string exe = xray::pal::executable_path().string();
    std::size_t copy_len = std::min<std::size_t>(exe.size(), nSize - 1);
    std::memcpy(lpFilename, exe.data(), copy_len);
    lpFilename[copy_len] = '\0';
    return static_cast<DWORD>(copy_len);
}

HMODULE GetModuleHandleA(LPCSTR)
{
    return nullptr;
}

DWORD GetCurrentDirectoryA(DWORD nBufferLength, LPSTR lpBuffer)
{
    if (!lpBuffer || nBufferLength == 0)
        return 0;
    if (!::getcwd(lpBuffer, nBufferLength))
    {
        lpBuffer[0] = '\0';
        return 0;
    }
    return static_cast<DWORD>(std::strlen(lpBuffer));
}

BOOL SetCurrentDirectoryA(LPCSTR lpPathName)
{
    std::string resolved = xr_posix_resolve_existing_path(lpPathName);
    return ::chdir(resolved.c_str()) == 0 ? TRUE : FALSE;
}

BOOL GetUserNameA(LPSTR lpBuffer, LPDWORD pcbBuffer)
{
    if (!lpBuffer || !pcbBuffer || *pcbBuffer == 0)
        return FALSE;
    const char* name = std::getenv("USER");
    if (!name || !name[0])
    {
        if (struct passwd* pw = ::getpwuid(::geteuid()))
            name = pw->pw_name;
    }
    if (!name || !name[0])
        name = "stalker";
    std::size_t len = std::strlen(name);
    if (len + 1 > *pcbBuffer)
    {
        *pcbBuffer = static_cast<DWORD>(len + 1);
        return FALSE;
    }
    std::memcpy(lpBuffer, name, len + 1);
    *pcbBuffer = static_cast<DWORD>(len + 1);
    return TRUE;
}

BOOL GetComputerNameA(LPSTR lpBuffer, LPDWORD nSize)
{
    if (!lpBuffer || !nSize || *nSize == 0)
        return FALSE;
    char host[256]{};
    if (::gethostname(host, sizeof(host) - 1) != 0)
        std::strcpy(host, "linux");
    std::size_t len = std::strlen(host);
    if (len + 1 > *nSize)
    {
        *nSize = static_cast<DWORD>(len);
        return FALSE;
    }
    std::memcpy(lpBuffer, host, len + 1);
    *nSize = static_cast<DWORD>(len);
    return TRUE;
}

void GetLocalTime(LPSYSTEMTIME lpSystemTime)
{
    time_t_to_systemtime(std::time(nullptr), false, lpSystemTime);
}

void GetSystemTime(LPSYSTEMTIME lpSystemTime)
{
    time_t_to_systemtime(std::time(nullptr), true, lpSystemTime);
}

void GetSystemInfo(LPSYSTEM_INFO lpSystemInfo)
{
    if (!lpSystemInfo)
        return;
    *lpSystemInfo = {};
    long pg = ::sysconf(_SC_PAGESIZE);
    DWORD gran = static_cast<DWORD>(xray::pal::allocation_granularity());
    lpSystemInfo->dwPageSize = (pg > 0) ? static_cast<DWORD>(pg) : 4096u;
    lpSystemInfo->dwAllocationGranularity = (gran > 0) ? gran : lpSystemInfo->dwPageSize;
    unsigned int hw = std::thread::hardware_concurrency();
    lpSystemInfo->dwNumberOfProcessors = hw > 0 ? hw : 1u;
}

void OutputDebugStringA(LPCSTR lpOutputString)
{
    xray::pal::output_debug_string(lpOutputString);
}

BOOL IsDebuggerPresent()
{
    return xray::pal::is_debugger_present() ? TRUE : FALSE;
}

void DebugBreak()
{
    xray::pal::debug_break();
}

DWORD GetLastError()
{
    return t_last_error;
}

void SetLastError(DWORD dwErrCode)
{
    t_last_error = dwErrCode;
}

HRESULT CoInitializeEx(LPVOID, DWORD)
{
    return S_OK;
}

void CoUninitialize()
{
}

UINT timeBeginPeriod(UINT)
{
    return 0;
}

UINT timeEndPeriod(UINT)
{
    return 0;
}

LPVOID VirtualAlloc(LPVOID, SIZE_T dwSize, DWORD, DWORD)
{
    if (dwSize == 0)
        return nullptr;
    void* p = ::mmap(nullptr, dwSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return (p == MAP_FAILED) ? nullptr : p;
}

BOOL VirtualFree(LPVOID lpAddress, SIZE_T dwSize, DWORD)
{
    if (!lpAddress)
        return FALSE;
    return ::munmap(lpAddress, dwSize) == 0 ? TRUE : FALSE;
}

std::uintptr_t _beginthread(void(__cdecl* start_address)(void*), unsigned, void* arglist)
{
    if (!start_address)
        return static_cast<std::uintptr_t>(-1);
    std::thread th([start_address, arglist]()
    {
        start_address(arglist);
    });
    std::uintptr_t id = static_cast<std::uintptr_t>(std::hash<std::thread::id>{}(th.get_id()));
    th.detach();
    return id ? id : 1u;
}

void InitializeCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
    if (!lpCriticalSection)
        return;
    pthread_mutexattr_t attr{};
    ::pthread_mutexattr_init(&attr);
    ::pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    ::pthread_mutex_init(&lpCriticalSection->mutex, &attr);
    ::pthread_mutexattr_destroy(&attr);
    lpCriticalSection->initialized = true;
}

void DeleteCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
    if (!lpCriticalSection || !lpCriticalSection->initialized)
        return;
    ::pthread_mutex_destroy(&lpCriticalSection->mutex);
    lpCriticalSection->initialized = false;
}

void EnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
    if (!lpCriticalSection)
        return;
    if (!lpCriticalSection->initialized)
        InitializeCriticalSection(lpCriticalSection);
    ::pthread_mutex_lock(&lpCriticalSection->mutex);
}

void LeaveCriticalSection(LPCRITICAL_SECTION lpCriticalSection)
{
    if (!lpCriticalSection || !lpCriticalSection->initialized)
        return;
    ::pthread_mutex_unlock(&lpCriticalSection->mutex);
}

namespace
{
// Windows-1251 (0x80..0xFF) to Unicode UCS-2 table
constexpr std::uint16_t k_cp1251_to_unicode[128] = {
    0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
    0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x003F,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
    0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
    0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457,
    0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
    0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
    0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
    0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F
};

char unicode_to_cp1251(std::uint32_t cp, char def_ch, bool* used_def) noexcept
{
    if (cp < 0x80u)
        return static_cast<char>(cp);
    for (int i = 0; i < 128; ++i)
    {
        if (k_cp1251_to_unicode[i] == cp)
            return static_cast<char>(0x80 + i);
    }
    if (used_def)
        *used_def = true;
    return def_ch;
}
} // namespace

int MultiByteToWideChar(UINT CodePage, DWORD, LPCSTR lpMultiByteStr, int cbMultiByte, LPWSTR lpWideCharStr, int cchWideChar)
{
    if (!lpMultiByteStr)
        return 0;
    std::size_t in_len = (cbMultiByte < 0) ? (std::strlen(lpMultiByteStr) + 1u) : static_cast<std::size_t>(cbMultiByte);
    std::vector<wchar_t> tmp;
    tmp.reserve(in_len);

    const auto* src = reinterpret_cast<const unsigned char*>(lpMultiByteStr);
    if (CodePage == CP_UTF8)
    {
        std::size_t i = 0;
        while (i < in_len)
        {
            std::uint32_t cp = 0xFFFDu;
            unsigned char b0 = src[i];
            if (b0 < 0x80u)
            {
                cp = b0;
                ++i;
            }
            else if ((b0 & 0xE0u) == 0xC0u && i + 1 < in_len)
            {
                cp = ((b0 & 0x1Fu) << 6) | (src[i + 1] & 0x3Fu);
                i += 2;
            }
            else if ((b0 & 0xF0u) == 0xE0u && i + 2 < in_len)
            {
                cp = ((b0 & 0x0Fu) << 12) | ((src[i + 1] & 0x3Fu) << 6) | (src[i + 2] & 0x3Fu);
                i += 3;
            }
            else if ((b0 & 0xF8u) == 0xF0u && i + 3 < in_len)
            {
                cp = ((b0 & 0x07u) << 18) | ((src[i + 1] & 0x3Fu) << 12) | ((src[i + 2] & 0x3Fu) << 6) | (src[i + 3] & 0x3Fu);
                i += 4;
            }
            else
            {
                ++i;
            }
            tmp.push_back(static_cast<wchar_t>(cp));
        }
    }
    else
    {
        for (std::size_t i = 0; i < in_len; ++i)
        {
            unsigned char c = src[i];
            tmp.push_back(c < 0x80u ? static_cast<wchar_t>(c) : static_cast<wchar_t>(k_cp1251_to_unicode[c - 0x80u]));
        }
    }

    int needed = static_cast<int>(tmp.size());
    if (!lpWideCharStr || cchWideChar == 0)
        return needed;
    if (cchWideChar < needed)
        return 0;
    std::memcpy(lpWideCharStr, tmp.data(), static_cast<std::size_t>(needed) * sizeof(wchar_t));
    return needed;
}

int WideCharToMultiByte(UINT CodePage, DWORD, LPCWSTR lpWideCharStr, int cchWideChar, LPSTR lpMultiByteStr, int cbMultiByte,
    LPCSTR lpDefaultChar, LPBOOL lpUsedDefaultChar)
{
    if (!lpWideCharStr)
        return 0;
    std::size_t in_len = (cchWideChar < 0) ? (std::wcslen(lpWideCharStr) + 1u) : static_cast<std::size_t>(cchWideChar);
    std::string out;
    out.reserve(in_len * 2u);
    char def_ch = (lpDefaultChar && lpDefaultChar[0]) ? lpDefaultChar[0] : '?';
    bool used_def = false;

    for (std::size_t i = 0; i < in_len; ++i)
    {
        std::uint32_t cp = static_cast<std::uint32_t>(lpWideCharStr[i]);
        if (CodePage == CP_UTF8)
        {
            if (cp < 0x80u)
            {
                out.push_back(static_cast<char>(cp));
            }
            else if (cp < 0x800u)
            {
                out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            else if (cp < 0x10000u)
            {
                out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
        }
        else
        {
            out.push_back(unicode_to_cp1251(cp, def_ch, &used_def));
        }
    }
    if (lpUsedDefaultChar)
        *lpUsedDefaultChar = used_def ? TRUE : FALSE;

    int needed = static_cast<int>(out.size());
    if (!lpMultiByteStr || cbMultiByte == 0)
        return needed;
    if (cbMultiByte < needed)
        return 0;
    std::memcpy(lpMultiByteStr, out.data(), static_cast<std::size_t>(needed));
    return needed;
}

#endif // !defined(_WIN32)
