#pragma once

#include "rhi/rhi_base.h"
#include "rhi/rhi_types.h"

#include <cstddef>
#include <vector>

namespace xray::render::vulkan
{

struct frame_constants { float view[16], projection[16]; };
struct object_constants { float world[16], tint[4], parameters[4]; };
struct postprocess_constants { float viewport[4], source_bounds[4], filter[4], bloom[4]; };
struct temporal_constants { float inverse_view_projection[16], previous_view_projection[16], viewport[4], source_bounds[4], filter[4], temporal[4]; };
struct decal_constants { float inverse_projection[16], view_to_decal[16], viewport[4], extents[4], tint[4], normal_parameters[4], reflection_parameters[4], bindless_indices[4]; };
static_assert(sizeof(decal_constants) == 224 && offsetof(decal_constants, bindless_indices) == 208);
constexpr u64 decal_object_abi = 1ull << 31;

struct screen_effect_constants { float inverse_projection[16], viewport[4], source_bounds[4], ao_parameters[4], filter_parameters[4]; };
static_assert(sizeof(screen_effect_constants) == 128 && offsetof(screen_effect_constants, filter_parameters) == 112);
constexpr u64 screen_effect_object_abi = 1ull << 21;
constexpr u64 temporal_object_abi = 1ull << 22;
constexpr u64 multisample_texture_binding(unsigned slot) { return 1ull << (24 + slot); }

struct surface_object_constants { object_constants object; float surface[4]; };
struct mapped_surface_object_constants { surface_object_constants scalar; float map_parameters[4]; };
struct material_object_constants { mapped_surface_object_constants mapped; float specular[4]; };
struct emissive_material_object_constants { material_object_constants material; float emissive[4]; };
struct detailed_surface_object_constants { mapped_surface_object_constants mapped; float detail_normal_parameters[4]; };

struct extended_gbuffer_object_constants
{
    detailed_surface_object_constants detailed;
    float sequence_uv[4];
    float extra_parameters[4];
    float reflection_parameters[4];
    float bindless_indices[4];
    float sss_parameters[4];
};

struct extended_material_object_constants
{
    emissive_material_object_constants emissive_material;
    float sequence_uv[4];
    float variation_parameters[4];
    float variation_color[4];
    float diffuse_attenuation[4];
    float detail_diffuse[4];
    float reflection_parameters[4];
    float bindless_indices[4];
    float bindless_indices_extra[4];
};

struct extended_forward_object_constants
{
    float world[16];
    float tint[4];
    float parameters[4];
    float forward_params[4];
    float light_direction[4];
    float light_color[4];
    float ambient_color[4];
    float projection_params[4];
    float volume_params[4];
    float viewport_params[4];
    float extra_forward[4];
    float reflection_parameters[4];
    float bindless_indices[4];
};

constexpr u32 k_max_scene_lights = 32;
constexpr u32 k_max_local_shadow_lights = 16;
struct scene_forward_object_constants
{
    float world[16];
    float tint[4];
    float parameters[4];            // x: sky_blend, y: alpha_cutoff, z: srgb_output, w: material_mode (0=lmap, 1=unmapped/tree, 2=emissive)
    float forward_params[4];        // rgb: hemi_color, w: static sky transmission / OGF hemi_factor
    float light_direction[4];       // xyz: sun_dir, w: exposure (0 = raw linear)
    float light_color[4];           // rgb: sun_color, w: TAA mask (1 static, -1 dynamic, 0 preserve alpha)
    float ambient_color[4];         // rgb: ambient_color, w: 1.0
    float projection_params[4];     // rgb: fog_color, w: fog_density (0 = fog off)
    float volume_params[4];         // x: fog_near, y: fog_far, z: tree_flag_or_contrast, w: active_light_mask (bitcast u32)
    float viewport_params[4];       // xyz: camera_pos, w: specular_strength
    float extra_forward[4];         // rgb: tree_c_scale_rgb, w: tree_c_scale_hemi
    float reflection_parameters[4]; // rgb: tree_c_bias_rgb, w: tree_c_bias_hemi
    float bindless_indices[4];
    float light_pos_range[k_max_scene_lights][4];   // xyz: pos, w: inv_range
    float light_color_type[k_max_scene_lights][4];  // rgb: color, w: type (0=off, 1=point, 2=spot)
    float light_dir_cone[k_max_scene_lights][4];    // xyz: spot_dir, w: cos_half_cone
    float sun_shadow_vp[16];                        // sun light view*proj (near cascade)
    float shadow_params[4];                         // xy: tile uv_offset, z: uv_scale (0=off), w: inv_atlas_extent
    float sun_shadow_vp1[16];                       // sun light view*proj (far cascade)
    float shadow_params1[4];                        // xy: far tile uv_offset, z: uv_scale (0=off), w: inv_atlas_extent
    float env_params[4];                            // x: env0_slot, y: env1_slot, z: sky0_slot, w: sky1_slot
    float sky_params[4];                            // rgb: sky_tint, w: sky_rotation_rad
    float r4_params[4];                             // x: tm_scale, y: bindless_env_enabled, z: local_shadow_mask (bitcast u32), w: encode_srgb_direct
    float local_shadow_layout[k_max_scene_lights][4]; // x: first_tile, y: tiles_per_row, z: uv_scale, w: atlas_y in UV space
    float cluster_params[4];                        // x: CLUSTER_X/vp_w (0=disabled), y: CLUSTER_Y/vp_h, z: log_z_scale, w: log_z_bias
    float cluster_depth[4];                         // x: zn*zf, y: zf, z: zf-zn, w: zn
};

struct lighting_constants
{
    float inverse_projection[16], viewport[4], light_direction[4], light_color[4], light_factors[4];
    float light_position_range[4], spot_parameters[4];
    float ambient[4], fog_color_distance[4], fog_parameters[4];
};

struct shadow_lighting_constants
{
    lighting_constants lighting;
    float matrices[4][16], splits[4], parameters[4];
};

constexpr u64 shadow_lighting_object_abi = 262144;
constexpr u64 lighting_object_abi = 4096;
constexpr u64 local_lighting_object_abi = 8192;
constexpr u64 emissive_material_object_abi = 16384;
constexpr u64 environment_lighting_object_abi = 32768;
constexpr u64 surface_object_abi = 16;
constexpr u64 mapped_surface_object_abi = 32;
constexpr u64 normal_texture_binding = 64;
constexpr u64 roughness_texture_binding = 128;
constexpr u64 detailed_surface_object_abi = 1024;
constexpr u64 detail_normal_texture_binding = 2048;
constexpr u64 material_object_abi = 256;
constexpr u64 specular_texture_binding = 512;
constexpr u64 shadow_depth_binding = 65536;
constexpr u64 comparison_sampler_binding = 131072;
constexpr u64 cube_texture_binding = 524288;
constexpr u64 array_texture_binding = 1ull << 23;
constexpr u64 normal_array_binding = 1ull << 29;
constexpr u64 specular_array_binding = 1ull << 30;
constexpr u64 postprocess_object_abi = 1048576;
constexpr u64 extended_gbuffer_object_abi = 1ull << 32;
constexpr u64 extended_material_object_abi = 1ull << 33;
constexpr u64 extra_texture_binding = 1ull << 34;
constexpr u64 extra_texture_binding_1 = 1ull << 35;
constexpr u64 extra_texture_binding_2 = 1ull << 36;
constexpr u64 extended_forward_object_abi = 1ull << 37;
constexpr u64 bindless_2d_binding = 1ull << 38;
constexpr u64 bindless_cube_binding = 1ull << 39;
constexpr u64 compute_storage_binding = 1ull << 40;
constexpr u64 compute_constant_binding = 1ull << 41;
constexpr u64 scene_forward_object_abi = 1ull << 42;
constexpr u64 extra_array_binding = 1ull << 43;

constexpr u64 array_binding(unsigned slot)
{
    switch (slot)
    {
        case 0: return array_texture_binding;
        case 1: return normal_array_binding;
        case 3: return specular_array_binding;
        case 6: return extra_array_binding;
        default: return 0;
    }
}

static_assert(sizeof(frame_constants) == 128 && sizeof(object_constants) == 96);
static_assert(sizeof(temporal_constants) == 192 && offsetof(temporal_constants, previous_view_projection) == 64
    && offsetof(temporal_constants, viewport) == 128 && offsetof(temporal_constants, source_bounds) == 144
    && offsetof(temporal_constants, filter) == 160 && offsetof(temporal_constants, temporal) == 176);
static_assert(sizeof(postprocess_constants) == 64 && offsetof(postprocess_constants, source_bounds) == 16
    && offsetof(postprocess_constants, filter) == 32 && offsetof(postprocess_constants, bloom) == 48);
static_assert(sizeof(surface_object_constants) == 112);
static_assert(sizeof(mapped_surface_object_constants) == 128);
static_assert(sizeof(detailed_surface_object_constants) == 144);
static_assert(sizeof(material_object_constants) == 144);
static_assert(sizeof(emissive_material_object_constants) == 160 && offsetof(emissive_material_object_constants, emissive) == 144);
static_assert(sizeof(extended_gbuffer_object_constants) == 224 && offsetof(extended_gbuffer_object_constants, sequence_uv) == 144 && offsetof(extended_gbuffer_object_constants, extra_parameters) == 160 && offsetof(extended_gbuffer_object_constants, reflection_parameters) == 176 && offsetof(extended_gbuffer_object_constants, bindless_indices) == 192 && offsetof(extended_gbuffer_object_constants, sss_parameters) == 208);
static_assert(sizeof(extended_material_object_constants) == 288 && offsetof(extended_material_object_constants, sequence_uv) == 160 && offsetof(extended_material_object_constants, variation_parameters) == 176 && offsetof(extended_material_object_constants, variation_color) == 192 && offsetof(extended_material_object_constants, diffuse_attenuation) == 208 && offsetof(extended_material_object_constants, detail_diffuse) == 224 && offsetof(extended_material_object_constants, reflection_parameters) == 240 && offsetof(extended_material_object_constants, bindless_indices) == 256 && offsetof(extended_material_object_constants, bindless_indices_extra) == 272);
static_assert(sizeof(extended_forward_object_constants) == 256 && offsetof(extended_forward_object_constants, extra_forward) == 208 && offsetof(extended_forward_object_constants, reflection_parameters) == 224 && offsetof(extended_forward_object_constants, bindless_indices) == 240);
static_assert(sizeof(scene_forward_object_constants) == 2544
    && offsetof(scene_forward_object_constants, light_pos_range) == 256
    && offsetof(scene_forward_object_constants, light_color_type) == 768
    && offsetof(scene_forward_object_constants, light_dir_cone) == 1280
    && offsetof(scene_forward_object_constants, sun_shadow_vp) == 1792
    && offsetof(scene_forward_object_constants, shadow_params) == 1856
    && offsetof(scene_forward_object_constants, sun_shadow_vp1) == 1872
    && offsetof(scene_forward_object_constants, shadow_params1) == 1936
    && offsetof(scene_forward_object_constants, env_params) == 1952
    && offsetof(scene_forward_object_constants, sky_params) == 1968
    && offsetof(scene_forward_object_constants, r4_params) == 1984
    && offsetof(scene_forward_object_constants, local_shadow_layout) == 2000
    && offsetof(scene_forward_object_constants, cluster_params) == 2512
    && offsetof(scene_forward_object_constants, cluster_depth) == 2528);
static_assert(sizeof(lighting_constants) == 208);
static_assert(sizeof(shadow_lighting_constants) == 496 && offsetof(shadow_lighting_constants, matrices) == 208
    && offsetof(shadow_lighting_constants, splits) == 464 && offsetof(shadow_lighting_constants, parameters) == 480);
static_assert(offsetof(lighting_constants, light_position_range) == 128 && offsetof(lighting_constants, spot_parameters) == 144);
static_assert(offsetof(lighting_constants, ambient) == 160 && offsetof(lighting_constants, fog_color_distance) == 176 && offsetof(lighting_constants, fog_parameters) == 192);

inline void identity(float* m)
{
    for (int i = 0; i < 16; ++i)
        m[i] = i % 5 == 0 ? 1.f : 0.f;
}

XRAY_RENDER_VK_API u64 reflect_material_contract(
    std::vector<u32> const& words,
    rhi::shader_stage stage,
    char const* entry,
    bool demote = false,
    bool multisample = false,
    bool bindless = false,
    bool tessellation = false
);

} // namespace xray::render::vulkan
