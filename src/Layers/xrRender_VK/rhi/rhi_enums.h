#pragma once

#include "rhi/rhi_base.h"
#include "rhi/rhi_comparison.h"
#include "rhi/rhi_types.h"

namespace xray::render::rhi
{

enum class topology : u8
{
    undefined = 0,
    point_list,
    line_list,
    line_strip,
    triangle_list,
    triangle_strip,
    line_list_adj,
    line_strip_adj,
    triangle_list_adj,
    triangle_strip_adj,
    patch_list_3
};

enum class filter_mode : u8
{
    min_mag_mip_point = 0,
    min_mag_point_mip_linear,
    min_point_mag_linear_mip_point,
    min_point_mag_mip_linear,
    min_linear_mag_mip_point,
    min_linear_mag_point_mip_linear,
    min_mag_linear_mip_point,
    min_mag_mip_linear,
    anisotropic,
    comparison_min_mag_mip_point,
    comparison_min_mag_point_mip_linear,
    comparison_min_point_mag_linear_mip_point,
    comparison_min_point_mag_mip_linear,
    comparison_min_linear_mag_mip_point,
    comparison_min_linear_mag_point_mip_linear,
    comparison_min_mag_linear_mip_point,
    comparison_min_mag_mip_linear,
    comparison_anisotropic
};

enum class address_mode : u8
{
    wrap = 1,
    mirror,
    clamp,
    border,
    mirror_once
};

enum class stencil_op : u8
{
    keep = 1,
    zero,
    replace,
    incr_sat,
    decr_sat,
    invert,
    incr,
    decr
};

enum class blend : u8
{
    zero = 1,
    one,
    src_color,
    inv_src_color,
    src_alpha,
    inv_src_alpha,
    dest_alpha,
    inv_dest_alpha,
    dest_color,
    inv_dest_color,
    src_alpha_sat,
    blend_factor,
    inv_blend_factor,
    src1_color,
    inv_src1_color,
    src1_alpha,
    inv_src1_alpha
};

enum class blend_op : u8
{
    add = 1,
    subtract,
    rev_subtract,
    min,
    max
};

enum class fill_mode : u8
{
    wireframe = 2,
    solid
};

enum class cull_mode : u8
{
    none = 1,
    front,
    back
};

enum class depth_write_mask : u8
{
    zero = 0,
    all
};

enum color_write_enable : u8
{
    color_write_enable_red   = 1,
    color_write_enable_green = 2,
    color_write_enable_blue  = 4,
    color_write_enable_alpha = 8,
    color_write_enable_all   = (color_write_enable_red | color_write_enable_green | color_write_enable_blue | color_write_enable_alpha),
    color_write_enable_none  = 0
};

enum clear_flags : u8
{
    clear_depth   = 0x01,
    clear_stencil = 0x02
};

enum class input_classification : u8
{
    per_vertex_data = 0,
    per_instance_data
};

enum class buffer_usage : u8
{
    gpu_default = 0,
    immutable,
    dynamic,
    staging
};

enum class resource_dimension : u8
{
    unknown = 0,
    buffer,
    texture_1d,
    texture_2d,
    texture_3d
};

} // namespace xray::render::rhi

#if defined(XRAY_RENDER_VULKAN_BUILDING) && __has_include(<vulkan/vulkan.h>)

#include <vulkan/vulkan.h>

namespace xray::render::rhi
{

inline VkPrimitiveTopology to_vk_topology(topology topo)
{
    switch (topo)
    {
        case topology::point_list:         return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        case topology::line_list:          return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case topology::line_strip:         return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        case topology::triangle_list:      return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case topology::triangle_strip:     return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case topology::line_list_adj:      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
        case topology::line_strip_adj:     return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
        case topology::triangle_list_adj:  return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
        case topology::triangle_strip_adj: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
        default:                           return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

inline VkFilter to_vk_filter_mag(filter_mode mode)
{
    switch (mode)
    {
        case filter_mode::min_mag_mip_point:
        case filter_mode::min_mag_point_mip_linear:
        case filter_mode::min_linear_mag_mip_point:
        case filter_mode::min_linear_mag_point_mip_linear:
        case filter_mode::comparison_min_mag_mip_point:
        case filter_mode::comparison_min_mag_point_mip_linear:
        case filter_mode::comparison_min_linear_mag_mip_point:
        case filter_mode::comparison_min_linear_mag_point_mip_linear:
            return VK_FILTER_NEAREST;
        default:
            return VK_FILTER_LINEAR;
    }
}

inline VkFilter to_vk_filter_min(filter_mode mode)
{
    switch (mode)
    {
        case filter_mode::min_mag_mip_point:
        case filter_mode::min_mag_point_mip_linear:
        case filter_mode::min_point_mag_linear_mip_point:
        case filter_mode::min_point_mag_mip_linear:
        case filter_mode::comparison_min_mag_mip_point:
        case filter_mode::comparison_min_mag_point_mip_linear:
        case filter_mode::comparison_min_point_mag_linear_mip_point:
        case filter_mode::comparison_min_point_mag_mip_linear:
            return VK_FILTER_NEAREST;
        default:
            return VK_FILTER_LINEAR;
    }
}

inline VkSamplerMipmapMode to_vk_mipmap_mode(filter_mode mode)
{
    switch (mode)
    {
        case filter_mode::min_mag_mip_point:
        case filter_mode::min_point_mag_linear_mip_point:
        case filter_mode::min_linear_mag_mip_point:
        case filter_mode::min_mag_linear_mip_point:
        case filter_mode::comparison_min_mag_mip_point:
        case filter_mode::comparison_min_point_mag_linear_mip_point:
        case filter_mode::comparison_min_linear_mag_mip_point:
        case filter_mode::comparison_min_mag_linear_mip_point:
            return VK_SAMPLER_MIPMAP_MODE_NEAREST;
        default:
            return VK_SAMPLER_MIPMAP_MODE_LINEAR;
    }
}

inline bool is_anisotropic(filter_mode mode)
{
    return mode == filter_mode::anisotropic || mode == filter_mode::comparison_anisotropic;
}

inline bool is_comparison_filter(filter_mode mode)
{
    return static_cast<u8>(mode) >= static_cast<u8>(filter_mode::comparison_min_mag_mip_point);
}

inline VkSamplerAddressMode to_vk_address_mode(address_mode mode)
{
    switch (mode)
    {
        case address_mode::wrap:        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case address_mode::mirror:      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case address_mode::clamp:       return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case address_mode::border:      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        case address_mode::mirror_once: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
        default:                        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

inline VkCompareOp to_vk_compare_op(comparison_func func)
{
    switch (func)
    {
        case comparison_func::never:         return VK_COMPARE_OP_NEVER;
        case comparison_func::less:          return VK_COMPARE_OP_LESS;
        case comparison_func::equal:         return VK_COMPARE_OP_EQUAL;
        case comparison_func::less_equal:    return VK_COMPARE_OP_LESS_OR_EQUAL;
        case comparison_func::greater:       return VK_COMPARE_OP_GREATER;
        case comparison_func::not_equal:     return VK_COMPARE_OP_NOT_EQUAL;
        case comparison_func::greater_equal: return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case comparison_func::always:        return VK_COMPARE_OP_ALWAYS;
        default:                             return VK_COMPARE_OP_ALWAYS;
    }
}

inline VkStencilOp to_vk_stencil_op(stencil_op op)
{
    switch (op)
    {
        case stencil_op::keep:     return VK_STENCIL_OP_KEEP;
        case stencil_op::zero:     return VK_STENCIL_OP_ZERO;
        case stencil_op::replace:  return VK_STENCIL_OP_REPLACE;
        case stencil_op::incr_sat: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case stencil_op::decr_sat: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case stencil_op::invert:   return VK_STENCIL_OP_INVERT;
        case stencil_op::incr:     return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case stencil_op::decr:     return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        default:                   return VK_STENCIL_OP_KEEP;
    }
}

inline VkBlendFactor to_vk_blend_factor(blend b)
{
    switch (b)
    {
        case blend::zero:             return VK_BLEND_FACTOR_ZERO;
        case blend::one:              return VK_BLEND_FACTOR_ONE;
        case blend::src_color:        return VK_BLEND_FACTOR_SRC_COLOR;
        case blend::inv_src_color:    return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case blend::src_alpha:        return VK_BLEND_FACTOR_SRC_ALPHA;
        case blend::inv_src_alpha:    return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case blend::dest_alpha:       return VK_BLEND_FACTOR_DST_ALPHA;
        case blend::inv_dest_alpha:   return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case blend::dest_color:       return VK_BLEND_FACTOR_DST_COLOR;
        case blend::inv_dest_color:   return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case blend::src_alpha_sat:    return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        case blend::blend_factor:     return VK_BLEND_FACTOR_CONSTANT_COLOR;
        case blend::inv_blend_factor: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        case blend::src1_color:       return VK_BLEND_FACTOR_SRC1_COLOR;
        case blend::inv_src1_color:   return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
        case blend::src1_alpha:       return VK_BLEND_FACTOR_SRC1_ALPHA;
        case blend::inv_src1_alpha:   return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
        default:                      return VK_BLEND_FACTOR_ONE;
    }
}

inline VkBlendOp to_vk_blend_op(blend_op op)
{
    switch (op)
    {
        case blend_op::add:          return VK_BLEND_OP_ADD;
        case blend_op::subtract:     return VK_BLEND_OP_SUBTRACT;
        case blend_op::rev_subtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
        case blend_op::min:          return VK_BLEND_OP_MIN;
        case blend_op::max:          return VK_BLEND_OP_MAX;
        default:                     return VK_BLEND_OP_ADD;
    }
}

inline VkPolygonMode to_vk_polygon_mode(fill_mode mode)
{
    switch (mode)
    {
        case fill_mode::wireframe: return VK_POLYGON_MODE_LINE;
        case fill_mode::solid:     return VK_POLYGON_MODE_FILL;
        default:                   return VK_POLYGON_MODE_FILL;
    }
}

inline VkCullModeFlags to_vk_cull_mode(cull_mode mode)
{
    switch (mode)
    {
        case cull_mode::none:  return VK_CULL_MODE_NONE;
        case cull_mode::front: return VK_CULL_MODE_FRONT_BIT;
        case cull_mode::back:  return VK_CULL_MODE_BACK_BIT;
        default:               return VK_CULL_MODE_BACK_BIT;
    }
}

inline VkFormat to_vk_format(format fmt)
{
    switch (fmt)
    {
        case format::r8_unorm:           return VK_FORMAT_R8_UNORM;
        case format::r8g8_unorm:         return VK_FORMAT_R8G8_UNORM;
        case format::r8g8b8a8_unorm:     return VK_FORMAT_R8G8B8A8_UNORM;
        case format::r8g8b8a8_srgb:      return VK_FORMAT_R8G8B8A8_SRGB;
        case format::b8g8r8a8_unorm:     return VK_FORMAT_B8G8R8A8_UNORM;
        case format::b8g8r8a8_srgb:      return VK_FORMAT_B8G8R8A8_SRGB;
        case format::r11g11b10_float:    return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        case format::r16_float:          return VK_FORMAT_R16_SFLOAT;
        case format::r16g16_float:       return VK_FORMAT_R16G16_SFLOAT;
        case format::r16g16_unorm:       return VK_FORMAT_R16G16_UNORM;
        case format::r16g16b16a16_float: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case format::r16g16b16a16_unorm: return VK_FORMAT_R16G16B16A16_UNORM;
        case format::r32_float:          return VK_FORMAT_R32_SFLOAT;
        case format::r32_uint:           return VK_FORMAT_R32_UINT;
        case format::r32g32_float:       return VK_FORMAT_R32G32_SFLOAT;
        case format::r32g32b32_float:    return VK_FORMAT_R32G32B32_SFLOAT;
        case format::r32g32b32a32_float: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case format::d24_s8_unorm:       return VK_FORMAT_D24_UNORM_S8_UINT;
        case format::d32_float:          return VK_FORMAT_D32_SFLOAT;
        case format::depth_stencil:      return VK_FORMAT_D24_UNORM_S8_UINT;
        case format::bc1_unorm:          return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case format::bc1_srgb:           return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
        case format::bc2_unorm:          return VK_FORMAT_BC2_UNORM_BLOCK;
        case format::bc2_srgb:           return VK_FORMAT_BC2_SRGB_BLOCK;
        case format::bc3_unorm:          return VK_FORMAT_BC3_UNORM_BLOCK;
        case format::bc3_srgb:           return VK_FORMAT_BC3_SRGB_BLOCK;
        case format::bc4_unorm:          return VK_FORMAT_BC4_UNORM_BLOCK;
        case format::bc4_snorm:          return VK_FORMAT_BC4_SNORM_BLOCK;
        case format::bc5_unorm:          return VK_FORMAT_BC5_UNORM_BLOCK;
        case format::bc5_snorm:          return VK_FORMAT_BC5_SNORM_BLOCK;
        case format::bc6h_ufloat:        return VK_FORMAT_BC6H_UFLOAT_BLOCK;
        case format::bc6h_sfloat:        return VK_FORMAT_BC6H_SFLOAT_BLOCK;
        case format::bc7_unorm:          return VK_FORMAT_BC7_UNORM_BLOCK;
        case format::bc7_srgb:           return VK_FORMAT_BC7_SRGB_BLOCK;
        default:                         return VK_FORMAT_UNDEFINED;
    }
}

} // namespace xray::render::rhi

#endif // XRAY_RENDER_VULKAN_BUILDING
