#pragma once

#include <vulkan/vulkan_core.h>

#include <cstdint>

namespace xray::render::vulkan
{

inline constexpr uint32_t required_api_version = VK_API_VERSION_1_4;

inline constexpr bool supports_required_api(uint32_t version)
{
    return VK_API_VERSION_VARIANT(version) == 0 && version >= required_api_version;
}

} // namespace xray::render::vulkan
