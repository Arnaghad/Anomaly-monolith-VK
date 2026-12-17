#pragma once

// POSIX / Linux Win32 & MSVC-CRT compatibility shim for X-Ray Monolith (Milestone L1+).
// Included from xrCore_platform.h exclusively on non-Windows hosts.
// CRITICAL: Never define _WIN32 or WIN32 here; only define _WINDOWS_ so _types.h
// does not redefine BOOL/TRUE/FALSE/LPSTR/LPCSTR while POSIX branches stay active.

#if !defined(_WIN32)

#ifndef _WINDOWS_
#define _WINDOWS_
#endif

#include <alloca.h>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <utime.h>
#include <x86intrin.h>

#if defined(__x86_64__) || defined(_M_X64)
#ifndef _M_AMD64
#define _M_AMD64 100
#endif
#ifndef _M_X64
#define _M_X64 100
#endif
#endif

// -----------------------------------------------------------------------------
// MSVC / Win32 qualifiers (no-ops on GCC/Clang Linux x86-64)
// -----------------------------------------------------------------------------
#ifndef __cdecl
#define __cdecl
#endif
#ifndef _cdecl
#define _cdecl
#endif
#ifndef __stdcall
#define __stdcall
#endif
#ifndef _stdcall
#define _stdcall
#endif
#ifndef __fastcall
#define __fastcall
#endif
#ifndef _fastcall
#define _fastcall
#endif
#ifndef WINAPI
#define WINAPI
#endif
#ifndef APIENTRY
#define APIENTRY
#endif
#ifndef CALLBACK
#define CALLBACK
#endif
#ifndef __declspec
#define __declspec(x)
#endif
#ifndef UNALIGNED
#define UNALIGNED
#endif
#ifndef __w64
#define __w64
#endif
#ifndef CONST
#define CONST const
#endif

// -----------------------------------------------------------------------------
// Exact-width LP64 Win32 primitive typedefs (LONG/DWORD/BOOL MUST be 32-bit)
// -----------------------------------------------------------------------------
typedef std::int32_t BOOL;
typedef BOOL* PBOOL;
typedef BOOL* LPBOOL;
#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

typedef std::uint8_t BYTE, UCHAR, BOOLEAN;
typedef BYTE* PBYTE;
typedef BYTE* LPBYTE;
typedef std::int16_t SHORT;
typedef std::uint16_t WORD, USHORT;
typedef WORD* PWORD;
typedef WORD* LPWORD;
typedef std::int32_t INT, LONG, HRESULT;
typedef std::uint32_t UINT, UINT32, ULONG, DWORD;
typedef DWORD* PDWORD;
typedef DWORD* LPDWORD;
typedef LONG* PLONG;
typedef LONG* LPLONG;
typedef std::int64_t LONGLONG;
typedef std::uint64_t ULONGLONG, DWORD64;
#ifndef __int8
#define __int8 char
#endif
#ifndef __int16
#define __int16 short
#endif
#ifndef __int32
#define __int32 int
#endif
#ifndef __int64
#define __int64 long long
#endif
typedef std::intptr_t INT_PTR, LONG_PTR, SSIZE_T;
typedef std::uintptr_t UINT_PTR, ULONG_PTR, DWORD_PTR, SIZE_T;

typedef char CHAR, *LPSTR, *PSTR;
typedef const char *LPCSTR, *PCSTR;
typedef wchar_t WCHAR, *LPWSTR, *PWSTR;
typedef const wchar_t *LPCWSTR, *PCWSTR;

typedef void *LPVOID, *PVOID;
typedef const void* LPCVOID;
#ifndef VOID
#define VOID void
#endif
typedef void *HANDLE, *HMODULE, *HINSTANCE, *HWND, *HDC, *HICON, *HCURSOR, *HMENU, *HBITMAP, *HRSRC, *HGLOBAL, *HKEY, *HMONITOR;
typedef HANDLE* PHANDLE;
typedef HANDLE* LPHANDLE;
typedef std::intptr_t LRESULT;
typedef std::uintptr_t WPARAM;
typedef std::intptr_t LPARAM;
typedef int errno_t;
typedef std::int64_t __time64_t;
typedef std::int32_t __time32_t;

// -----------------------------------------------------------------------------
// Common Win32 structs
// -----------------------------------------------------------------------------
union LARGE_INTEGER
{
    struct
    {
        DWORD LowPart;
        LONG HighPart;
    };
    struct
    {
        DWORD LowPart;
        LONG HighPart;
    } u;
    LONGLONG QuadPart;
};
typedef LARGE_INTEGER* PLARGE_INTEGER;

union ULARGE_INTEGER
{
    struct
    {
        DWORD LowPart;
        DWORD HighPart;
    };
    struct
    {
        DWORD LowPart;
        DWORD HighPart;
    } u;
    ULONGLONG QuadPart;
};
typedef ULARGE_INTEGER* PULARGE_INTEGER;

struct FILETIME
{
    DWORD dwLowDateTime = 0;
    DWORD dwHighDateTime = 0;
};
typedef FILETIME* PFILETIME;
typedef FILETIME* LPFILETIME;

struct SYSTEMTIME
{
    WORD wYear = 0;
    WORD wMonth = 0;
    WORD wDayOfWeek = 0;
    WORD wDay = 0;
    WORD wHour = 0;
    WORD wMinute = 0;
    WORD wSecond = 0;
    WORD wMilliseconds = 0;
};
typedef SYSTEMTIME* PSYSTEMTIME;
typedef SYSTEMTIME* LPSYSTEMTIME;

struct RECT
{
    LONG left = 0;
    LONG top = 0;
    LONG right = 0;
    LONG bottom = 0;
};
typedef RECT* PRECT;
typedef RECT* LPRECT;
typedef const RECT* LPCRECT;

struct POINT
{
    LONG x = 0;
    LONG y = 0;
};
typedef POINT* PPOINT;
typedef POINT* LPPOINT;

struct GUID
{
    std::uint32_t Data1 = 0;
    std::uint16_t Data2 = 0;
    std::uint16_t Data3 = 0;
    std::uint8_t Data4[8] = {};
    bool operator==(GUID const& o) const noexcept
    {
        return std::memcmp(this, &o, sizeof(GUID)) == 0;
    }
    bool operator!=(GUID const& o) const noexcept { return !(*this == o); }
};
typedef GUID CLSID;
typedef GUID IID;
typedef const GUID& REFGUID;
typedef const IID& REFIID;
typedef const CLSID& REFCLSID;

struct SECURITY_ATTRIBUTES
{
    DWORD nLength = sizeof(SECURITY_ATTRIBUTES);
    LPVOID lpSecurityDescriptor = nullptr;
    BOOL bInheritHandle = FALSE;
};
typedef SECURITY_ATTRIBUTES* PSECURITY_ATTRIBUTES;
typedef SECURITY_ATTRIBUTES* LPSECURITY_ATTRIBUTES;

struct SYSTEM_INFO
{
    DWORD dwOemId = 0;
    DWORD dwPageSize = 4096;
    LPVOID lpMinimumApplicationAddress = nullptr;
    LPVOID lpMaximumApplicationAddress = nullptr;
    DWORD_PTR dwActiveProcessorMask = 1;
    DWORD dwNumberOfProcessors = 1;
    DWORD dwProcessorType = 0;
    DWORD dwAllocationGranularity = 4096;
    WORD wProcessorLevel = 0;
    WORD wProcessorRevision = 0;
};
typedef SYSTEM_INFO* LPSYSTEM_INFO;

struct CRITICAL_SECTION
{
    pthread_mutex_t mutex{};
    bool initialized = false;
};
typedef CRITICAL_SECTION* LPCRITICAL_SECTION;

// -----------------------------------------------------------------------------
// Win32 & CRT constants
// -----------------------------------------------------------------------------
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#ifndef _MAX_DRIVE
#define _MAX_DRIVE 3
#endif
#ifndef _MAX_DIR
#define _MAX_DIR 256
#endif
#ifndef _MAX_FNAME
#define _MAX_FNAME 256
#endif
#ifndef _MAX_EXT
#define _MAX_EXT 256
#endif
#ifndef _TRUNCATE
#define _TRUNCATE (static_cast<std::size_t>(-1))
#endif

#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(-1)))
#define INVALID_FILE_ATTRIBUTES (static_cast<DWORD>(-1))
#define INVALID_SET_FILE_POINTER (static_cast<DWORD>(-1))
#define INVALID_FILE_SIZE (static_cast<DWORD>(-1))

#define FILE_ATTRIBUTE_READONLY 0x00000001u
#define FILE_ATTRIBUTE_HIDDEN 0x00000002u
#define FILE_ATTRIBUTE_SYSTEM 0x00000004u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define FILE_ATTRIBUTE_ARCHIVE 0x00000020u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define FILE_FLAG_NO_BUFFERING 0x20000000u

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define FILE_SHARE_WRITE 0x00000002u
#define FILE_SHARE_DELETE 0x00000004u

#define CREATE_NEW 1u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define TRUNCATE_EXISTING 5u

#define FILE_BEGIN 0u
#define FILE_CURRENT 1u
#define FILE_END 2u

#define PAGE_NOACCESS 0x01u
#define PAGE_READONLY 0x02u
#define PAGE_READWRITE 0x04u
#define FILE_MAP_WRITE 0x0002u
#define FILE_MAP_READ 0x0004u
#define FILE_MAP_ALL_ACCESS 0x000F001Fu

#define MEM_COMMIT 0x00001000u
#define MEM_RESERVE 0x00002000u
#define MEM_DECOMMIT 0x00004000u
#define MEM_RELEASE 0x00008000u

#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0x00000000u
#define WAIT_ABANDONED 0x00000080u
#define WAIT_TIMEOUT 0x00000102u
#define WAIT_FAILED 0xFFFFFFFFu

#ifndef S_OK
#define S_OK static_cast<HRESULT>(0)
#endif
#ifndef S_FALSE
#define S_FALSE static_cast<HRESULT>(1)
#endif
#ifndef E_FAIL
#define E_FAIL static_cast<HRESULT>(0x80004005u)
#endif
#ifndef SUCCEEDED
#define SUCCEEDED(hr) (static_cast<HRESULT>(hr) >= 0)
#endif
#ifndef FAILED
#define FAILED(hr) (static_cast<HRESULT>(hr) < 0)
#endif

#define COINIT_MULTITHREADED 0x0u
#define COINIT_APARTMENTTHREADED 0x2u
#define DLL_PROCESS_ATTACH 1u
#define DLL_THREAD_ATTACH 2u
#define DLL_THREAD_DETACH 3u
#define DLL_PROCESS_DETACH 0u

#ifndef MB_OK
#define MB_OK 0x00000000u
#define MB_ICONERROR 0x00000010u
#define MB_ICONWARNING 0x00000030u
#define MB_YESNO 0x00000004u
#define IDYES 6
#define IDNO 7
#define IDOK 1
#endif

#ifndef MAKEFOURCC
#define MAKEFOURCC(ch0, ch1, ch2, ch3)                                                                                \
    (static_cast<DWORD>(static_cast<BYTE>(ch0)) | (static_cast<DWORD>(static_cast<BYTE>(ch1)) << 8) |               \
     (static_cast<DWORD>(static_cast<BYTE>(ch2)) << 16) | (static_cast<DWORD>(static_cast<BYTE>(ch3)) << 24))
#endif
#ifndef LOWORD
#define LOWORD(l) (static_cast<WORD>(static_cast<DWORD_PTR>(l) & 0xffffu))
#endif
#ifndef HIWORD
#define HIWORD(l) (static_cast<WORD>((static_cast<DWORD_PTR>(l) >> 16) & 0xffffu))
#endif
#ifndef RGB
#define RGB(r, g, b)                                                                                                  \
    (static_cast<DWORD>(static_cast<BYTE>(r) | (static_cast<WORD>(static_cast<BYTE>(g)) << 8) |                     \
                        (static_cast<DWORD>(static_cast<BYTE>(b)) << 16)))
#endif

#define ZeroMemory(dst, sz) std::memset((dst), 0, (sz))
#define CopyMemory(dst, src, sz) std::memcpy((dst), (src), (sz))
#define MoveMemory(dst, src, sz) std::memmove((dst), (src), (sz))
#define FillMemory(dst, sz, val) std::memset((dst), (val), (sz))

// Open / Share / Find constants
#ifndef O_BINARY
#define O_BINARY 0
#endif
#ifndef _O_BINARY
#define _O_BINARY 0
#endif
#ifndef _O_RDONLY
#define _O_RDONLY O_RDONLY
#endif
#ifndef _O_WRONLY
#define _O_WRONLY O_WRONLY
#endif
#ifndef _O_RDWR
#define _O_RDWR O_RDWR
#endif
#ifndef _O_CREAT
#define _O_CREAT O_CREAT
#endif
#ifndef _O_TRUNC
#define _O_TRUNC O_TRUNC
#endif
#ifndef _O_APPEND
#define _O_APPEND O_APPEND
#endif
#ifndef O_SEQUENTIAL
#define O_SEQUENTIAL 0
#endif
#ifndef _O_SEQUENTIAL
#define _O_SEQUENTIAL 0
#endif
#ifndef _SH_DENYNO
#define _SH_DENYNO 0x40
#endif
#ifndef _SH_DENYWR
#define _SH_DENYWR 0x20
#endif
#ifndef SH_DENYWR
#define SH_DENYWR 0x20
#endif
#ifndef _S_IREAD
#define _S_IREAD S_IRUSR
#endif
#ifndef _S_IWRITE
#define _S_IWRITE S_IWUSR
#endif
#ifndef _A_NORMAL
#define _A_NORMAL 0x00u
#define _A_RDONLY 0x01u
#define _A_HIDDEN 0x02u
#define _A_SYSTEM 0x04u
#define _A_SUBDIR 0x10u
#define _A_ARCH 0x20u
#endif
#define _utimbuf utimbuf

// FPU control no-ops on Linux x86-64 (SSE2 math is already standard)
#define _MCW_PC 0x00030000u
#define _MCW_RC 0x00000300u
#define _MCW_EM 0x0008001Fu
#define _MCW_IC 0x00040000u
#define _MCW_DN 0x03000000u
#define MCW_PC _MCW_PC
#define MCW_RC _MCW_RC
#define MCW_EM _MCW_EM
#define MCW_IC _MCW_IC
#define MCW_DN _MCW_DN
#define _PC_24 0x00020000u
#define _PC_53 0x00010000u
#define _PC_64 0x00000000u
#define _RC_CHOP 0x00000300u
#define _RC_NEAR 0x00000000u
inline unsigned int _clear87() noexcept { return 0; }
inline unsigned int _control87(unsigned int, unsigned int) noexcept { return 0; }

// -----------------------------------------------------------------------------
// MSVC CRT & intrinsic inline shims
// -----------------------------------------------------------------------------
inline int _stricmp(const char* a, const char* b) noexcept { return ::strcasecmp(a, b); }
inline int stricmp(const char* a, const char* b) noexcept { return ::strcasecmp(a, b); }
inline int _strnicmp(const char* a, const char* b, std::size_t n) noexcept { return ::strncasecmp(a, b, n); }
inline int strnicmp(const char* a, const char* b, std::size_t n) noexcept { return ::strncasecmp(a, b, n); }

inline char* _strlwr(char* s) noexcept
{
    if (!s)
        return nullptr;
    for (char* p = s; *p; ++p)
        *p = static_cast<char>(std::tolower(static_cast<unsigned char>(*p)));
    return s;
}
inline char* strlwr(char* s) noexcept { return _strlwr(s); }
inline errno_t _strlwr_s(char* s, std::size_t sz) noexcept
{
    if (!s || sz == 0)
        return EINVAL;
    for (std::size_t i = 0; i < sz && s[i]; ++i)
        s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    return 0;
}

inline char* _strupr(char* s) noexcept
{
    if (!s)
        return nullptr;
    for (char* p = s; *p; ++p)
        *p = static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
    return s;
}
inline char* strupr(char* s) noexcept { return _strupr(s); }
inline errno_t _strupr_s(char* s, std::size_t sz) noexcept
{
    if (!s || sz == 0)
        return EINVAL;
    for (std::size_t i = 0; i < sz && s[i]; ++i)
        s[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    return 0;
}

inline char* _strrev(char* s) noexcept
{
    if (!s)
        return nullptr;
    std::size_t len = std::strlen(s);
    for (std::size_t i = 0; i < len / 2; ++i)
    {
        char tmp = s[i];
        s[i] = s[len - 1 - i];
        s[len - 1 - i] = tmp;
    }
    return s;
}

inline char* _strdup(const char* s) noexcept { return s ? ::strdup(s) : nullptr; }

#ifndef _snprintf
#define _snprintf std::snprintf
#endif
#ifndef _vsnprintf
#define _vsnprintf std::vsnprintf
#endif
#ifndef _alloca
#define _alloca alloca
#endif
#ifndef __min
#define __min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef __max
#define __max(a, b) (((a) > (b)) ? (a) : (b))
#endif

inline int _vscprintf(const char* format, va_list args) noexcept
{
    va_list copy;
    va_copy(copy, args);
    int len = std::vsnprintf(nullptr, 0, format, copy);
    va_end(copy);
    return len;
}

inline int vsprintf_s(char* dst, std::size_t sizeInBytes, const char* fmt, va_list ap) noexcept
{
    if (!dst || sizeInBytes == 0 || !fmt)
        return -1;
    int r = std::vsnprintf(dst, sizeInBytes, fmt, ap);
    dst[sizeInBytes - 1] = '\0';
    return r;
}

template <std::size_t N>
inline int vsprintf_s(char (&dst)[N], const char* fmt, va_list ap) noexcept
{
    return vsprintf_s(dst, N, fmt, ap);
}

inline int vsnprintf_s(char* dst, std::size_t sizeInBytes, std::size_t maxCount, const char* fmt, va_list ap) noexcept
{
    if (!dst || sizeInBytes == 0 || !fmt)
        return -1;
    std::size_t limit = sizeInBytes;
    if (maxCount != _TRUNCATE && (maxCount + 1) < limit)
        limit = maxCount + 1;
    int r = std::vsnprintf(dst, limit, fmt, ap);
    dst[limit - 1] = '\0';
    return r;
}

inline int sprintf_s(char* dst, std::size_t sizeInBytes, const char* fmt, ...) noexcept
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf_s(dst, sizeInBytes, fmt, ap);
    va_end(ap);
    return r;
}

template <std::size_t N>
inline int sprintf_s(char (&dst)[N], const char* fmt, ...) noexcept
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf_s(dst, N, fmt, ap);
    va_end(ap);
    return r;
}

inline int _snprintf_s(char* dst, std::size_t sizeInBytes, std::size_t maxCount, const char* fmt, ...) noexcept
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf_s(dst, sizeInBytes, maxCount, fmt, ap);
    va_end(ap);
    return r;
}

template <std::size_t N>
inline int _snprintf_s(char (&dst)[N], std::size_t maxCount, const char* fmt, ...) noexcept
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf_s(dst, N, maxCount, fmt, ap);
    va_end(ap);
    return r;
}

inline errno_t strcpy_s(char* dst, std::size_t sizeInBytes, const char* src) noexcept
{
    if (!dst || sizeInBytes == 0)
        return EINVAL;
    if (!src)
    {
        dst[0] = '\0';
        return EINVAL;
    }
    std::size_t i = 0;
    for (; i + 1 < sizeInBytes && src[i] != '\0'; ++i)
        dst[i] = src[i];
    dst[i] = '\0';
    return (src[i] == '\0') ? 0 : ERANGE;
}

template <std::size_t N>
inline errno_t strcpy_s(char (&dst)[N], const char* src) noexcept
{
    return strcpy_s(dst, N, src);
}

inline errno_t strncpy_s(char* dst, std::size_t sizeInBytes, const char* src, std::size_t count) noexcept
{
    if (!dst || sizeInBytes == 0)
        return EINVAL;
    if (!src)
    {
        dst[0] = '\0';
        return EINVAL;
    }
    std::size_t limit = sizeInBytes - 1;
    if (count != _TRUNCATE && count < limit)
        limit = count;
    std::size_t i = 0;
    for (; i < limit && src[i] != '\0'; ++i)
        dst[i] = src[i];
    dst[i] = '\0';
    return 0;
}

template <std::size_t N>
inline errno_t strncpy_s(char (&dst)[N], const char* src, std::size_t count) noexcept
{
    return strncpy_s(dst, N, src, count);
}

inline errno_t strcat_s(char* dst, std::size_t sizeInBytes, const char* src) noexcept
{
    if (!dst || sizeInBytes == 0 || !src)
        return EINVAL;
    std::size_t len = 0;
    while (len < sizeInBytes && dst[len] != '\0')
        ++len;
    if (len >= sizeInBytes)
        return ERANGE;
    return strcpy_s(dst + len, sizeInBytes - len, src);
}

template <std::size_t N>
inline errno_t strcat_s(char (&dst)[N], const char* src) noexcept
{
    return strcat_s(dst, N, src);
}

inline errno_t memcpy_s(void* dst, std::size_t dstSize, const void* src, std::size_t count) noexcept
{
    if (count == 0)
        return 0;
    if (!dst || !src || count > dstSize)
        return EINVAL;
    std::memcpy(dst, src, count);
    return 0;
}

inline errno_t memmove_s(void* dst, std::size_t dstSize, const void* src, std::size_t count) noexcept
{
    if (count == 0)
        return 0;
    if (!dst || !src || count > dstSize)
        return EINVAL;
    std::memmove(dst, src, count);
    return 0;
}

#ifndef sscanf_s
#define sscanf_s std::sscanf
#endif

inline char* _itoa(int value, char* str, int radix) noexcept
{
    if (!str || radix < 2 || radix > 36)
        return nullptr;
    if (radix == 10 && value < 0)
    {
        std::snprintf(str, 34, "%d", value);
        return str;
    }
    unsigned int u = static_cast<unsigned int>(value);
    char buf[40]{};
    int i = 0;
    do
    {
        unsigned int d = u % static_cast<unsigned int>(radix);
        buf[i++] = static_cast<char>(d < 10 ? ('0' + d) : ('a' + (d - 10)));
        u /= static_cast<unsigned int>(radix);
    } while (u != 0);
    int out = 0;
    while (i > 0)
        str[out++] = buf[--i];
    str[out] = '\0';
    return str;
}
inline char* itoa(int value, char* str, int radix) noexcept { return _itoa(value, str, radix); }

inline char* _ltoa(long value, char* str, int radix) noexcept
{
    if (!str)
        return nullptr;
    if (radix == 16)
        std::snprintf(str, 64, "%lx", static_cast<unsigned long>(value));
    else
        std::snprintf(str, 64, "%ld", value);
    return str;
}

inline char* _ultoa(unsigned long value, char* str, int radix) noexcept
{
    if (!str)
        return nullptr;
    if (radix == 16)
        std::snprintf(str, 64, "%lx", value);
    else
        std::snprintf(str, 64, "%lu", value);
    return str;
}

inline char* _i64toa(std::int64_t value, char* str, int radix) noexcept
{
    if (!str)
        return nullptr;
    if (radix == 16)
        std::snprintf(str, 64, "%llx", static_cast<unsigned long long>(value));
    else
        std::snprintf(str, 64, "%lld", static_cast<long long>(value));
    return str;
}

inline char* _ui64toa(std::uint64_t value, char* str, int radix) noexcept
{
    if (!str)
        return nullptr;
    if (radix == 16)
        std::snprintf(str, 64, "%llx", static_cast<unsigned long long>(value));
    else
        std::snprintf(str, 64, "%llu", static_cast<unsigned long long>(value));
    return str;
}

inline errno_t _i64toa_s(std::int64_t value, char* str, std::size_t sizeInBytes, int radix) noexcept
{
    if (!str || sizeInBytes == 0 || radix < 2 || radix > 36)
        return EINVAL;
    if (radix == 10 && value < 0)
    {
        int n = std::snprintf(str, sizeInBytes, "%lld", static_cast<long long>(value));
        return (n >= 0 && static_cast<std::size_t>(n) < sizeInBytes) ? 0 : ERANGE;
    }
    std::uint64_t u = static_cast<std::uint64_t>(value);
    char buf[72]{};
    int i = 0;
    do
    {
        std::uint64_t d = u % static_cast<std::uint64_t>(radix);
        buf[i++] = static_cast<char>(d < 10 ? ('0' + d) : ('a' + (d - 10)));
        u /= static_cast<std::uint64_t>(radix);
    } while (u != 0);
    if (static_cast<std::size_t>(i + 1) > sizeInBytes)
        return ERANGE;
    int out = 0;
    while (i > 0)
        str[out++] = buf[--i];
    str[out] = '\0';
    return 0;
}

inline errno_t _ui64toa_s(std::uint64_t value, char* str, std::size_t sizeInBytes, int radix) noexcept
{
    if (!str || sizeInBytes == 0 || radix < 2 || radix > 36)
        return EINVAL;
    std::uint64_t u = value;
    char buf[72]{};
    int i = 0;
    do
    {
        std::uint64_t d = u % static_cast<std::uint64_t>(radix);
        buf[i++] = static_cast<char>(d < 10 ? ('0' + d) : ('a' + (d - 10)));
        u /= static_cast<std::uint64_t>(radix);
    } while (u != 0);
    if (static_cast<std::size_t>(i + 1) > sizeInBytes)
        return ERANGE;
    int out = 0;
    while (i > 0)
        str[out++] = buf[--i];
    str[out] = '\0';
    return 0;
}

inline std::int64_t _strtoi64(const char* nptr, char** endptr, int base) noexcept
{
    return std::strtoll(nptr, endptr, base);
}
inline std::uint64_t _strtoui64(const char* nptr, char** endptr, int base) noexcept
{
    return std::strtoull(nptr, endptr, base);
}
inline std::int64_t _atoi64(const char* s) noexcept { return std::atoll(s); }

inline int _isnan(double x) noexcept { return std::isnan(x) ? 1 : 0; }
inline int _finite(double x) noexcept { return std::isfinite(x) ? 1 : 0; }
inline double _copysign(double x, double y) noexcept { return std::copysign(x, y); }
inline double _chgsign(double x) noexcept { return -x; }

#ifndef _FPCLASS_SNAN
#define _FPCLASS_SNAN 0x0001
#define _FPCLASS_QNAN 0x0002
#define _FPCLASS_NINF 0x0004
#define _FPCLASS_NN   0x0008
#define _FPCLASS_ND   0x0010
#define _FPCLASS_NZ   0x0020
#define _FPCLASS_PZ   0x0040
#define _FPCLASS_PD   0x0080
#define _FPCLASS_PN   0x0100
#define _FPCLASS_PINF 0x0200
#endif

inline int _fpclass(double x) noexcept
{
    bool neg = std::signbit(x);
    switch (std::fpclassify(x))
    {
    case FP_NAN:       return _FPCLASS_QNAN;
    case FP_INFINITE:  return neg ? _FPCLASS_NINF : _FPCLASS_PINF;
    case FP_ZERO:      return neg ? _FPCLASS_NZ : _FPCLASS_PZ;
    case FP_SUBNORMAL: return neg ? _FPCLASS_ND : _FPCLASS_PD;
    case FP_NORMAL:
    default:           return neg ? _FPCLASS_NN : _FPCLASS_PN;
    }
}

#ifndef _rotl
inline unsigned int _rotl(unsigned int value, int shift) noexcept
{
    unsigned int s = static_cast<unsigned int>(shift) & 31u;
    return s == 0 ? value : ((value << s) | (value >> (32u - s)));
}
#endif
#ifndef _rotr
inline unsigned int _rotr(unsigned int value, int shift) noexcept
{
    unsigned int s = static_cast<unsigned int>(shift) & 31u;
    return s == 0 ? value : ((value >> s) | (value << (32u - s)));
}
#endif
#ifndef _lrotl
inline unsigned long _lrotl(unsigned long value, int shift) noexcept { return _rotl(static_cast<unsigned int>(value), shift); }
#endif
#ifndef _lrotr
inline unsigned long _lrotr(unsigned long value, int shift) noexcept { return _rotr(static_cast<unsigned int>(value), shift); }
#endif

inline void* _aligned_malloc(std::size_t size, std::size_t alignment) noexcept
{
    if (alignment < sizeof(void*))
        alignment = sizeof(void*);
    void* ptr = nullptr;
    if (::posix_memalign(&ptr, alignment, size ? size : 1) != 0)
        return nullptr;
    return ptr;
}
inline void _aligned_free(void* ptr) noexcept { std::free(ptr); }
inline void* _aligned_realloc(void* ptr, std::size_t size, std::size_t alignment) noexcept
{
    if (!ptr)
        return _aligned_malloc(size, alignment);
    if (size == 0)
    {
        _aligned_free(ptr);
        return nullptr;
    }
    void* dst = _aligned_malloc(size, alignment);
    if (!dst)
        return nullptr;
    std::size_t old_sz = ::malloc_usable_size(ptr);
    std::size_t copy_sz = old_sz < size ? old_sz : size;
    if (copy_sz)
        std::memcpy(dst, ptr, copy_sz);
    _aligned_free(ptr);
    return dst;
}
inline void* _expand(void*, std::size_t) noexcept { return nullptr; }
inline std::size_t _msize(void* ptr) noexcept { return ptr ? ::malloc_usable_size(ptr) : 0; }

inline void _tzset() noexcept { ::tzset(); }
inline __time64_t _time64(__time64_t* t) noexcept
{
    std::time_t val = std::time(nullptr);
    if (t) *t = static_cast<__time64_t>(val);
    return static_cast<__time64_t>(val);
}
inline std::tm* _localtime64(const __time64_t* t) noexcept
{
    if (!t) return nullptr;
    std::time_t val = static_cast<std::time_t>(*t);
    return std::localtime(&val);
}
inline char* _strdate(char* buf) noexcept
{
    if (!buf)
        return nullptr;
    std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    ::localtime_r(&now, &tm_val);
    std::snprintf(buf, 16, "%02d/%02d/%02d", tm_val.tm_mon + 1, tm_val.tm_mday, tm_val.tm_year % 100);
    return buf;
}
inline char* _strtime(char* buf) noexcept
{
    if (!buf)
        return nullptr;
    std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    ::localtime_r(&now, &tm_val);
    std::snprintf(buf, 16, "%02d:%02d:%02d", tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    return buf;
}

inline void __cpuid(int cpuInfo[4], int leaf) noexcept
{
    asm volatile("cpuid"
        : "=a"(cpuInfo[0]), "=b"(cpuInfo[1]), "=c"(cpuInfo[2]), "=d"(cpuInfo[3])
        : "a"(leaf), "c"(0));
}

inline LONG InterlockedIncrement(volatile LONG* addend) noexcept { return __atomic_add_fetch(addend, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedDecrement(volatile LONG* addend) noexcept { return __atomic_sub_fetch(addend, 1, __ATOMIC_SEQ_CST); }
inline LONG InterlockedExchange(volatile LONG* target, LONG value) noexcept { return __atomic_exchange_n(target, value, __ATOMIC_SEQ_CST); }
inline LONG InterlockedCompareExchange(volatile LONG* dest, LONG exch, LONG cmp) noexcept
{
    __atomic_compare_exchange_n(dest, &cmp, exch, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}
inline LONG InterlockedExchangeAdd(volatile LONG* addend, LONG value) noexcept
{
    return __atomic_fetch_add(addend, value, __ATOMIC_SEQ_CST);
}
inline LONG _InterlockedIncrement(volatile LONG* a) noexcept { return InterlockedIncrement(a); }
inline LONG _InterlockedDecrement(volatile LONG* a) noexcept { return InterlockedDecrement(a); }
inline LONG _InterlockedExchange(volatile LONG* t, LONG v) noexcept { return InterlockedExchange(t, v); }
inline LONG _InterlockedCompareExchange(volatile LONG* d, LONG e, LONG c) noexcept { return InterlockedCompareExchange(d, e, c); }
inline LONG _InterlockedExchangeAdd(volatile LONG* a, LONG v) noexcept { return InterlockedExchangeAdd(a, v); }

inline FILE* _fdopen(int fd, const char* mode) noexcept { return ::fdopen(fd, mode); }
inline int _close(int fd) noexcept { return ::close(fd); }
inline int _read(int fd, void* buf, unsigned int count) noexcept { return static_cast<int>(::read(fd, buf, count)); }
inline int _write(int fd, const void* buf, unsigned int count) noexcept { return static_cast<int>(::write(fd, buf, count)); }
inline long _lseek(int fd, long offset, int whence) noexcept { return static_cast<long>(::lseek(fd, offset, whence)); }
inline int _chsize(int fd, long size) noexcept { return ::ftruncate(fd, size); }
inline int _commit(int fd) noexcept { return ::fsync(fd); }

// -----------------------------------------------------------------------------
// POSIX path resolution & Win32 file/process/threading shims (win32_compat.cpp)
// -----------------------------------------------------------------------------
std::string xr_posix_resolve_existing_path(const char* raw);
std::string xr_posix_resolve_create_path(const char* raw);
FILE* xr_posix_fopen(const char* path, const char* mode);
int xr_posix_remove(const char* path);
int xr_posix_rename(const char* oldpath, const char* newpath);
int xr_posix_resolve_path_buf(const char* raw, int for_create, char* out, std::size_t out_size);

int _open(const char* path, int oflag, ...);
int _sopen(const char* path, int oflag, int shflag, ...);
errno_t _sopen_s(int* pfh, const char* path, int oflag, int shflag, int pmode);
long _filelength(int fd);
#define filelength _filelength
int _mkdir(const char* path);
int _rmdir(const char* path);
int _unlink(const char* path);
int _chmod(const char* path, int pmode);
int _access(const char* path, int mode);
int _utime(const char* path, struct utimbuf* times);
int xr_posix_stat(const char* path, struct stat* st);
#define _stat stat

void _splitpath(const char* path, char* drive, char* dir, char* fname, char* ext);
errno_t _splitpath_s(const char* path, char* drive, std::size_t driveCount, char* dir, std::size_t dirCount,
    char* fname, std::size_t fnameCount, char* ext, std::size_t extCount);
void _makepath(char* path, const char* drive, const char* dir, const char* fname, const char* ext);
errno_t _makepath_s(char* path, std::size_t sizeInBytes, const char* drive, const char* dir, const char* fname, const char* ext);

struct _finddata64i32_t
{
    unsigned attrib = 0;
    __time64_t time_create = 0;
    __time64_t time_access = 0;
    __time64_t time_write = 0;
    DWORD size = 0;
    char name[260] = {};
};
#define _finddata_t _finddata64i32_t

std::intptr_t _findfirst(const char* filespec, struct _finddata64i32_t* fileinfo);
int _findnext(std::intptr_t handle, struct _finddata64i32_t* fileinfo);
int _findclose(std::intptr_t handle);

HANDLE CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
    LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
#define CreateFile CreateFileA

BOOL ReadFile(HANDLE hFile, LPVOID lpBuffer, DWORD nNumberOfBytesToRead, LPDWORD lpNumberOfBytesRead, LPVOID lpOverlapped);
BOOL WriteFile(HANDLE hFile, LPCVOID lpBuffer, DWORD nNumberOfBytesToWrite, LPDWORD lpNumberOfBytesWritten, LPVOID lpOverlapped);
DWORD SetFilePointer(HANDLE hFile, LONG lDistanceToMove, PLONG lpDistanceToMoveHigh, DWORD dwMoveMethod);
DWORD GetFileSize(HANDLE hFile, LPDWORD lpFileSizeHigh);

HANDLE CreateFileMappingA(HANDLE hFile, LPSECURITY_ATTRIBUTES lpFileMappingAttributes, DWORD flProtect,
    DWORD dwMaximumSizeHigh, DWORD dwMaximumSizeLow, LPCSTR lpName);
#define CreateFileMapping CreateFileMappingA

LPVOID MapViewOfFile(HANDLE hFileMappingObject, DWORD dwDesiredAccess, DWORD dwFileOffsetHigh,
    DWORD dwFileOffsetLow, SIZE_T dwNumberOfBytesToMap);
BOOL UnmapViewOfFile(LPCVOID lpBaseAddress);
BOOL CloseHandle(HANDLE hObject);

DWORD GetFileAttributesA(LPCSTR lpFileName);
#define GetFileAttributes GetFileAttributesA
BOOL SetFileAttributesA(LPCSTR lpFileName, DWORD dwFileAttributes);
#define SetFileAttributes SetFileAttributesA
BOOL DeleteFileA(LPCSTR lpFileName);
#define DeleteFile DeleteFileA
BOOL MoveFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName);
#define MoveFile MoveFileA
BOOL CopyFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, BOOL bFailIfExists);
#define CopyFile CopyFileA
BOOL CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes);
#define CreateDirectory CreateDirectoryA

HANDLE CreateEventA(LPSECURITY_ATTRIBUTES lpEventAttributes, BOOL bManualReset, BOOL bInitialState, LPCSTR lpName);
#define CreateEvent CreateEventA
BOOL SetEvent(HANDLE hEvent);
BOOL ResetEvent(HANDLE hEvent);
HANDLE CreateThread(LPSECURITY_ATTRIBUTES lpThreadAttributes, SIZE_T dwStackSize,
    DWORD(WINAPI* lpStartAddress)(LPVOID), LPVOID lpParameter, DWORD dwCreationFlags, LPDWORD lpThreadId);
DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
DWORD WaitForMultipleObjects(DWORD nCount, const HANDLE* lpHandles, BOOL bWaitAll, DWORD dwMilliseconds);

void Sleep(DWORD dwMilliseconds);
BOOL SwitchToThread();
DWORD GetTickCount();
DWORD timeGetTime();
BOOL QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* lpFrequency);
DWORD GetCurrentThreadId();
DWORD GetCurrentProcessId();

void xr_set_command_line(int argc, char* const* argv);
LPSTR GetCommandLineA();
#define GetCommandLine GetCommandLineA
DWORD GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename, DWORD nSize);
#define GetModuleFileName GetModuleFileNameA
HMODULE GetModuleHandleA(LPCSTR lpModuleName);
#define GetModuleHandle GetModuleHandleA
DWORD GetCurrentDirectoryA(DWORD nBufferLength, LPSTR lpBuffer);
#define GetCurrentDirectory GetCurrentDirectoryA
BOOL SetCurrentDirectoryA(LPCSTR lpPathName);
#define SetCurrentDirectory SetCurrentDirectoryA
BOOL GetUserNameA(LPSTR lpBuffer, LPDWORD pcbBuffer);
#define GetUserName GetUserNameA
BOOL GetComputerNameA(LPSTR lpBuffer, LPDWORD nSize);
#define GetComputerName GetComputerNameA

void GetLocalTime(LPSYSTEMTIME lpSystemTime);
void GetSystemTime(LPSYSTEMTIME lpSystemTime);
void GetSystemInfo(LPSYSTEM_INFO lpSystemInfo);

void OutputDebugStringA(LPCSTR lpOutputString);
#define OutputDebugString OutputDebugStringA
inline int MessageBoxA(HWND, LPCSTR lpText, LPCSTR lpCaption, UINT) noexcept
{
    std::fprintf(stderr, "[%s] %s\n", lpCaption ? lpCaption : "Message", lpText ? lpText : "");
    return IDOK;
}
#define MessageBox MessageBoxA
BOOL IsDebuggerPresent();
void DebugBreak();
DWORD GetLastError();
void SetLastError(DWORD dwErrCode);

HRESULT CoInitializeEx(LPVOID pvReserved, DWORD dwCoInit);
void CoUninitialize();
UINT timeBeginPeriod(UINT uPeriod);
UINT timeEndPeriod(UINT uPeriod);

LPVOID VirtualAlloc(LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect);
BOOL VirtualFree(LPVOID lpAddress, SIZE_T dwSize, DWORD dwFreeType);
inline BOOL IsBadReadPtr(const void* lp, UINT_PTR) noexcept { return lp == nullptr ? TRUE : FALSE; }
std::uintptr_t _beginthread(void(__cdecl* start_address)(void*), unsigned stack_size, void* arglist);

void InitializeCriticalSection(LPCRITICAL_SECTION lpCriticalSection);
void DeleteCriticalSection(LPCRITICAL_SECTION lpCriticalSection);
void EnterCriticalSection(LPCRITICAL_SECTION lpCriticalSection);
void LeaveCriticalSection(LPCRITICAL_SECTION lpCriticalSection);

#ifndef CP_ACP
#define CP_ACP 0
#define CP_UTF8 65001
#endif
int MultiByteToWideChar(UINT CodePage, DWORD dwFlags, LPCSTR lpMultiByteStr, int cbMultiByte, LPWSTR lpWideCharStr, int cchWideChar);
int WideCharToMultiByte(UINT CodePage, DWORD dwFlags, LPCWSTR lpWideCharStr, int cchWideChar, LPSTR lpMultiByteStr, int cbMultiByte, LPCSTR lpDefaultChar, LPBOOL lpUsedDefaultChar);

#endif // !defined(_WIN32)
