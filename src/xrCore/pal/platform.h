#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32) || defined(_WIN64)
#define XRAY_PLATFORM_WINDOWS 1
#define XRAY_PLATFORM_LINUX 0
#define XRAY_PLATFORM_POSIX 0
#else
#define XRAY_PLATFORM_WINDOWS 0
#if defined(__linux__)
#define XRAY_PLATFORM_LINUX 1
#else
#define XRAY_PLATFORM_LINUX 0
#endif
#if defined(__unix__) || defined(__APPLE__)
#define XRAY_PLATFORM_POSIX 1
#else
#define XRAY_PLATFORM_POSIX 0
#endif
#endif

#if defined(__x86_64__) || defined(_M_X64) || defined(_M_AMD64) || defined(__aarch64__) || defined(__LP64__) || defined(_WIN64)
#define XRAY_PLATFORM_64_BIT 1
#else
#define XRAY_PLATFORM_64_BIT 0
#endif

static_assert(XRAY_PLATFORM_64_BIT == 1, "Monolith-VK requires a 64-bit architecture");
static_assert(sizeof(void*) == 8, "Monolith-VK requires 64-bit pointers");

#if XRAY_PLATFORM_WINDOWS
#if defined(_MSC_VER)
#define XRAY_PAL_DLL_EXPORT __declspec(dllexport)
#define XRAY_PAL_DLL_IMPORT __declspec(dllimport)
#define XRAY_PAL_STDCALL __stdcall
#else
#define XRAY_PAL_DLL_EXPORT __attribute__((dllexport))
#define XRAY_PAL_DLL_IMPORT __attribute__((dllimport))
#define XRAY_PAL_STDCALL __stdcall
#endif
#define XRAY_PAL_SHARED_LIB_PREFIX ""
#define XRAY_PAL_SHARED_LIB_SUFFIX ".dll"
#define XRAY_PAL_EXE_SUFFIX ".exe"
#else
#define XRAY_PAL_DLL_EXPORT __attribute__((visibility("default")))
#define XRAY_PAL_DLL_IMPORT
#define XRAY_PAL_STDCALL
#define XRAY_PAL_SHARED_LIB_PREFIX "lib"
#define XRAY_PAL_SHARED_LIB_SUFFIX ".so"
#define XRAY_PAL_EXE_SUFFIX ""
#endif
