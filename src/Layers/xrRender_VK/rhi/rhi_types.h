#pragma once

#include "rhi/rhi_base.h"
#include "rhi/rhi_comparison.h"

#include <cstddef>
#include <vector>

namespace xray::render::rhi
{

// -----------------------------------------------------------------------
// Resource Handles
// -----------------------------------------------------------------------
using rhi_buffer_handle = u64;
using rhi_texture_handle = u64;
using rhi_shader_handle = u64;
using rhi_pipeline_handle = u64;
using rhi_sampler_handle = u64;

#define RHI_INVALID_HANDLE 0

// -----------------------------------------------------------------------
// Enums
// -----------------------------------------------------------------------

enum class buffer_type : u8
{
    vertex,
    index,
    constant,
    structured,
    indirect
};

enum class texture_type : u8
{
    type_1d,
    type_2d,
    type_3d,
    type_cube,
    type_cube_array,
    type_2d_array
};

enum class format : u32
{
    unknown = 0,

    // Core 8-bit / 16-bit / 32-bit uncompressed formats
    r8_unorm,
    r8g8_unorm,
    r8g8b8a8_unorm,
    r8g8b8a8_srgb,
    b8g8r8a8_unorm,
    b8g8r8a8_srgb,

    // Packed HDR / floating-point formats
    r11g11b10_float,
    r16_float,
    r16g16_float,
    r16g16_unorm,
    r16g16b16a16_float,
    r16g16b16a16_unorm,
    r32_float,
    r32_uint,
    r32g32_float,
    r32g32b32_float,
    r32g32b32a32_float,

    // Depth-stencil formats
    d24_s8_unorm,
    d32_float,
    depth_stencil,

    // Block-compressed formats (DXT1..3/BC1..3 + Anomaly/HD BC4/5/6H/7)
    bc1_unorm,
    bc1_srgb,
    bc2_unorm,
    bc2_srgb,
    bc3_unorm,
    bc3_srgb,
    bc4_unorm,
    bc4_snorm,
    bc5_unorm,
    bc5_snorm,
    bc6h_ufloat,
    bc6h_sfloat,
    bc7_unorm,
    bc7_srgb,
};

enum class shader_stage : u8
{
    vertex,
    pixel,
    geometry,
    hull,
    domain,
    compute
};

enum class index_format : u8
{
    uint16,
    uint32
};

enum class texture_usage : u8
{
    sampled,
    render_target,
    storage,
    depth_stencil
};

struct texture_desc
{
    texture_type type = texture_type::type_2d;
    u32 width = 1;
    u32 height = 1;
    u32 mip_levels = 1;
    u32 array_layers = 1;
    format pixel_format = format::r8g8b8a8_unorm;
    texture_usage usage = texture_usage::sampled;
    u32 samples = 1;
};

struct texture_subresource_data
{
    u32 mip_level = 0;
    u32 layer = 0;
    void const* data = nullptr;
    size_t size = 0;
    size_t row_pitch = 0;
};

enum class sampler_filter : u8
{
    nearest,
    linear
};

enum class sampler_address : u8
{
    repeat,
    clamp,
    mirror
};

struct sampler_desc
{
    sampler_filter min_filter = sampler_filter::linear;
    sampler_filter mag_filter = sampler_filter::linear;
    sampler_filter mip_filter = sampler_filter::linear;
    sampler_address address_u = sampler_address::repeat;
    sampler_address address_v = sampler_address::repeat;
    bool comparison = false;
    comparison_func compare = comparison_func::less_equal;
    float min_lod = 0;
    float max_lod = 16;
    float lod_bias = 0;
    float anisotropy = 1;
};
static_assert(sizeof(sampler_desc) == 24); // Preserve the 64-byte material userdata contract.

struct vertex_attribute
{
    u32 location = 0;
    format type = format::unknown;
    u32 offset = 0;
    u32 binding = 0;
    bool operator==(vertex_attribute const&) const = default;
};

struct vertex_input_layout
{
    u32 stride = 0;
    u32 instance_stride = 0;
    std::vector<vertex_attribute> attributes;
    bool operator==(vertex_input_layout const&) const = default;
};

enum class resource_state : u8
{
    undefined,
    generic,
    shader_resource,
    render_target,
    depth_write,
    depth_read,
    copy_src,
    copy_dst,
    unordered_access
};

enum class attachment_load : u8
{
    load,
    clear,
    discard
};

enum class attachment_store : u8
{
    store,
    discard
};

struct color_attachment
{
    rhi_texture_handle texture = 0;
    attachment_load load = attachment_load::clear;
    attachment_store store = attachment_store::store;
    float clear[4] = {0, 0, 0, 0};
    rhi_texture_handle resolve_texture = 0;
};

struct depth_attachment
{
    rhi_texture_handle texture = 0;
    attachment_load load = attachment_load::clear;
    attachment_store store = attachment_store::store;
    float clear_depth = 1;
    u32 clear_stencil = 0;
    rhi_texture_handle resolve_texture = 0;
};

struct render_pass_desc
{
    std::vector<color_attachment> colors;
    depth_attachment depth;
};

} // namespace xray::render::rhi
