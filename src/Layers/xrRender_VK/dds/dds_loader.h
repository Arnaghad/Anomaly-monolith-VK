#pragma once

#include "rhi/rhi_base.h"
#include "rhi/rhi_types.h"

#include <cstddef>
#include <filesystem>
#include <vector>

namespace xray::render::dds
{

struct loaded_dds_texture
{
    rhi::texture_desc description;
    std::vector<std::vector<u8>> mips; // layer-major: layer * mip_levels + mip
    bool promoted_from_sub4x4_bc = false;
    bool has_dx10_header = false;
    rhi::format original_format = rhi::format::unknown;
    mutable int8_t cached_cutout_alpha = -1; // -1 = unknown, 0 = opaque, 1 = cutout

    std::vector<rhi::texture_subresource_data> subresource_views() const;
    bool has_cutout_alpha() const noexcept;
};

struct dds_load_options
{
    bool srgb = false;
    bool promote_sub4x4_bc = true;
    bool force_rgba8_on_cpu_decode = false;
    u32 skip_mips = 0;
};

XRAY_RENDER_VK_API loaded_dds_texture load_dds_from_memory(
    void const* data,
    size_t size,
    dds_load_options const& options = {}
);

XRAY_RENDER_VK_API loaded_dds_texture load_dds_from_file(
    std::filesystem::path const& path,
    dds_load_options const& options = {}
);

} // namespace xray::render::dds
