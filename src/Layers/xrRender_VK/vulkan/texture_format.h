#pragma once

#include "rhi/rhi_types.h"

#include <limits>
#include <stdexcept>

namespace xray::render::vulkan
{

struct texture_block
{
    size_t extent;
    size_t bytes;
};

inline bool is_block_compressed(rhi::format format)
{
    switch (format)
    {
        case rhi::format::bc1_unorm:
        case rhi::format::bc1_srgb:
        case rhi::format::bc2_unorm:
        case rhi::format::bc2_srgb:
        case rhi::format::bc3_unorm:
        case rhi::format::bc3_srgb:
        case rhi::format::bc4_unorm:
        case rhi::format::bc4_snorm:
        case rhi::format::bc5_unorm:
        case rhi::format::bc5_snorm:
        case rhi::format::bc6h_ufloat:
        case rhi::format::bc6h_sfloat:
        case rhi::format::bc7_unorm:
        case rhi::format::bc7_srgb:
            return true;
        default:
            return false;
    }
}

inline texture_block sampled_texture_block(rhi::format format)
{
    switch (format)
    {
        case rhi::format::r8_unorm:
            return {1, 1};
        case rhi::format::r8g8_unorm:
        case rhi::format::r16_float:
            return {1, 2};
        case rhi::format::r8g8b8a8_unorm:
        case rhi::format::r8g8b8a8_srgb:
        case rhi::format::b8g8r8a8_unorm:
        case rhi::format::b8g8r8a8_srgb:
        case rhi::format::r11g11b10_float:
        case rhi::format::r16g16_unorm:
        case rhi::format::r16g16_float:
        case rhi::format::r32_float:
        case rhi::format::r32_uint:
            return {1, 4};
        case rhi::format::r16g16b16a16_unorm:
        case rhi::format::r16g16b16a16_float:
            return {1, 8};
        case rhi::format::r32g32b32a32_float:
            return {1, 16};
        case rhi::format::bc1_unorm:
        case rhi::format::bc1_srgb:
        case rhi::format::bc4_unorm:
        case rhi::format::bc4_snorm:
            return {4, 8};
        case rhi::format::bc2_unorm:
        case rhi::format::bc2_srgb:
        case rhi::format::bc3_unorm:
        case rhi::format::bc3_srgb:
        case rhi::format::bc5_unorm:
        case rhi::format::bc5_snorm:
        case rhi::format::bc6h_ufloat:
        case rhi::format::bc6h_sfloat:
        case rhi::format::bc7_unorm:
        case rhi::format::bc7_srgb:
            return {4, 16};
        default:
            throw std::runtime_error("Unsupported sampled texture format");
    }
}

struct texture_mip_layout
{
    size_t row_bytes;
    size_t rows;
    size_t size;
};

inline texture_mip_layout sampled_mip_layout(rhi::format format, u32 width, u32 height)
{
    if (!width || !height)
        throw std::runtime_error("Empty texture mip");
    auto block = sampled_texture_block(format);
    size_t columns = (size_t(width) - 1) / block.extent + 1;
    size_t rows = (size_t(height) - 1) / block.extent + 1;
    if (columns > SIZE_MAX / block.bytes || rows > SIZE_MAX / (columns * block.bytes))
        throw std::runtime_error("Texture mip size overflow");
    return {columns * block.bytes, rows, columns * block.bytes * rows};
}

} // namespace xray::render::vulkan
