#pragma once

#include "rhi/rhi_types.h"
#include "vulkan/texture_format.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

namespace xray::render::vulkan
{

struct packed_texture_layout
{
    size_t total_bytes = 0;
    std::vector<size_t> offsets;
};

struct packed_texture_upload
{
    std::vector<unsigned char> bytes;
    std::vector<size_t> offsets;
};

inline packed_texture_layout plan_texture_upload(rhi::texture_desc const& d, std::vector<rhi::texture_subresource_data> const& data)
{
    bool cube = d.type == rhi::texture_type::type_cube;
    bool array = d.type == rhi::texture_type::type_2d_array;
    if ((!cube && !array && d.type != rhi::texture_type::type_2d) || !d.width || !d.height
        || (array ? !d.array_layers || d.array_layers > 256 : d.array_layers != (cube ? 6u : 1u)) || (cube && d.width != d.height)
        || d.usage != rhi::texture_usage::sampled || !d.mip_levels || d.samples != 1)
        throw std::runtime_error("Expected sampled 2D, 1..256-layer 2D array or square six-face cubemap");

    u32 levels = 1;
    for (u32 size = std::max(d.width, d.height); size > 1; size >>= 1)
        ++levels;
    if (d.mip_levels > levels || (!data.empty() && data.size() != size_t(d.mip_levels) * d.array_layers))
        throw std::runtime_error("Texture upload must contain each declared layer/mip exactly once");

    packed_texture_layout planned;
    planned.offsets.reserve(size_t(d.mip_levels) * d.array_layers);
    for (u32 layer = 0; layer < d.array_layers; ++layer)
    {
        for (u32 mip = 0; mip < d.mip_levels; ++mip)
        {
            auto layout = sampled_mip_layout(d.pixel_format, std::max(1u, d.width >> mip), std::max(1u, d.height >> mip));
            // Align each mip offset to 16 bytes for universal VkBufferImageCopy compatibility across 1B/2B/4B/8B/16B texel/block formats.
            size_t const aligned_offset = (planned.total_bytes + 15u) & ~size_t(15u);
            if (aligned_offset < planned.total_bytes || layout.size > SIZE_MAX - aligned_offset)
                throw std::runtime_error("Texture upload size overflow");
            planned.offsets.push_back(aligned_offset);
            planned.total_bytes = aligned_offset + layout.size;
        }
    }
    return planned;
}

inline void copy_texture_upload_into(
    rhi::texture_desc const& d,
    std::vector<rhi::texture_subresource_data> const& data,
    packed_texture_layout const& planned,
    unsigned char* dst)
{
    if (data.empty())
    {
        if (planned.total_bytes > 0)
            std::memset(dst, 0, planned.total_bytes);
        return;
    }

    for (u32 layer = 0; layer < d.array_layers; ++layer)
    {
        for (u32 mip = 0; mip < d.mip_levels; ++mip)
        {
            size_t const idx = size_t(layer) * d.mip_levels + mip;
            size_t const aligned_offset = planned.offsets[idx];
            auto layout = sampled_mip_layout(d.pixel_format, std::max(1u, d.width >> mip), std::max(1u, d.height >> mip));
            size_t const row = layout.row_bytes;
            size_t const h = layout.rows;

            rhi::texture_subresource_data const* source = nullptr;
            for (auto const& item : data)
            {
                if (item.mip_level == mip && item.layer == layer)
                {
                    if (source)
                        throw std::runtime_error("Duplicate mip upload");
                    source = &item;
                }
            }
            if (!source || !source->data)
                throw std::runtime_error("Missing mip data");
            size_t const pitch = source->row_pitch ? source->row_pitch : row;
            if (pitch < row || (h - 1 && pitch > (SIZE_MAX - row) / (h - 1)) || source->size < pitch * (h - 1) + row)
                throw std::runtime_error("Texture row pitch/data size invalid");
            unsigned char* out = dst + aligned_offset;
            if (pitch == row)
            {
                std::memcpy(out, source->data, row * h);
            }
            else
            {
                auto const* src = static_cast<unsigned char const*>(source->data);
                for (size_t y = 0; y < h; ++y)
                    std::memcpy(out + y * row, src + y * pitch, row);
            }
        }
    }
}

inline packed_texture_upload pack_texture(rhi::texture_desc const& d, std::vector<rhi::texture_subresource_data> const& data)
{
    auto planned = plan_texture_upload(d, data);
    packed_texture_upload packed;
    packed.offsets = std::move(planned.offsets);
    packed.bytes.resize(planned.total_bytes, 0);
    copy_texture_upload_into(d, data, {packed.bytes.size(), packed.offsets}, packed.bytes.data());
    return packed;
}

} // namespace xray::render::vulkan
