#pragma once

// MinGW-w64 / GCC compatibility shims for X-Ray Monolith (H0).
// Never define _MSC_VER globally; keep shims localized to __GNUC__ && !_MSC_VER.

#if defined(__GNUC__) && !defined(_MSC_VER)

#include <cstdio>
#include <cstring>
#include <cerrno>
#ifdef _WIN32
#include <float.h>
#ifndef MCW_RC
#define MCW_RC _MCW_RC
#endif
#ifndef MCW_EM
#define MCW_EM _MCW_EM
#endif
#ifndef MCW_IC
#define MCW_IC _MCW_IC
#endif
#ifndef MCW_DN
#define MCW_DN _MCW_DN
#endif
#include <malloc.h>
#include <intrin.h>
#endif

#ifndef __forceinline
#define __forceinline inline __attribute__((always_inline))
#endif

#ifndef _inline
#define _inline inline
#endif

#ifndef __assume
#define __assume(cond) do { if (!(cond)) __builtin_unreachable(); } while (0)
#endif

#ifndef __debugbreak
#define __debugbreak() __builtin_trap()
#endif

#ifndef _ReturnAddress
#define _ReturnAddress() __builtin_return_address(0)
#endif

#ifndef _cdecl
#define _cdecl __cdecl
#endif

// Provide MSVC __cpuidex using GCC inline asm
inline void __cpuidex(int cpuInfo[4], int function_id, int subfunction_id)
{
    asm volatile("cpuid"
        : "=a"(cpuInfo[0]), "=b"(cpuInfo[1]), "=c"(cpuInfo[2]), "=d"(cpuInfo[3])
        : "a"(function_id), "c"(subfunction_id));
}

#ifndef _countof
template <typename T, size_t N>
constexpr size_t _countof(T (&)[N]) noexcept { return N; }
#endif

#ifndef stricmp
#define stricmp _stricmp
#endif
#ifndef strnicmp
#define strnicmp _strnicmp
#endif
#ifndef strlwr
#define strlwr _strlwr
#endif
#ifndef strupr
#define strupr _strupr
#endif

// SAL annotations fallback if <sal.h> is minimal in MinGW
#ifndef _In_
#define _In_
#endif
#ifndef _Out_
#define _Out_
#endif
#ifndef _Inout_
#define _Inout_
#endif
#ifndef _In_z_
#define _In_z_
#endif
#ifndef _Out_writes_
#define _Out_writes_(x)
#endif
#ifndef _In_opt_
#define _In_opt_
#endif
#ifndef __in_range
#define __in_range(a, b)
#endif
#ifndef __out_ecount
#define __out_ecount(x)
#endif
#ifndef __out_ecount_opt
#define __out_ecount_opt(x)
#endif
#ifndef __in_ecount
#define __in_ecount(x)
#endif
#ifndef __in_ecount_opt
#define __in_ecount_opt(x)
#endif

#endif // defined(__GNUC__) && !defined(_MSC_VER)
