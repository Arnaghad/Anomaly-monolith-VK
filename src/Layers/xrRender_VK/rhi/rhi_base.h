#pragma once

#include "pal/platform.h"

#include <cstddef>
#include <cstdint>

#if defined(XRAY_STATIC_BUILD)
#define XRAY_RENDER_VK_API
#elif defined(XRAY_RENDER_VULKAN_BUILDING)
#define XRAY_RENDER_VK_API XRAY_PAL_DLL_EXPORT
#else
#define XRAY_RENDER_VK_API XRAY_PAL_DLL_IMPORT
#endif

#ifndef XRAY_UNREFERENCED_PARAMETER
#define XRAY_UNREFERENCED_PARAMETER(parameter) (void)(parameter)
#endif

namespace xray::render
{

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s8 = std::int8_t;
using s16 = std::int16_t;
using s32 = std::int32_t;
using s64 = std::int64_t;
using f32 = float;
using f64 = double;

} // namespace xray::render
