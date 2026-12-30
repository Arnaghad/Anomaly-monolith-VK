#pragma once

#include "rhi/shader_compiler.h"
#include "scene/vk_gpu_skinning.h"
#include "scene/vk_level_loader.h"
#include "scene/vk_ogf_loader.h"
#include "scene/vk_runtime_lod.h"
#include "shadows/vk_lru_shadow_atlas.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vk_secondary_recorder.h"
#include "vulkan/vulkan_backend.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

class IRenderable;

namespace xray::render::vulkan
{

inline constexpr u32 k_scene_shadow_atlas_extent = 4096;

struct scene_camera
{
    float position[3] = {0.0f, 1.5f, -5.0f};
    float target[3]   = {0.0f, 1.0f, 0.0f};
    float up[3]       = {0.0f, 1.0f, 0.0f};
    float fov_y_rad   = 1.04719755f; // 60 deg
    float aspect      = 1.0f;
    float near_plane  = 0.1f;
    float far_plane   = 250.0f;
    float jitter_x    = 0.0f;
    float jitter_y    = 0.0f;
};

enum class scene_material_pass : u8
{
    skip        = 0,
    opaque      = 1,
    alpha_test  = 2,
    transparent = 3,
    additive    = 4,
    sun_shadow_only = 5
};

struct scene_dynamic_light
{
    float position[3] = {0.0f, 0.0f, 0.0f};
    float range = 0.0f;
    float color[3] = {1.0f, 1.0f, 1.0f};
    u32 type = 1; // 1 = point, 2 = spot
    float direction[3] = {0.0f, -1.0f, 0.0f};
    float cone_rad = 0.785398f;
    float virtual_size = 0.0f;
    bool casts_shadow = false;
    IRenderable const* shadow_ignore = nullptr;
};

struct scene_local_shadow
{
    u32 first_tile = 0;
    u32 tile_size = 0;
    u32 atlas_y = 0;
    float near_plane = 0.06f;
};

// World-space box. Zero extents disable the correction.
struct sealed_room
{
    float center[3] = {};
    float half_extent[3] = {};
};

struct sun_cascade_settings
{
    float distance = 100.0f;
    bool near_half_res = false;
    bool far_half_res = false;
    bool near_small_aref = true;
    bool far_small_aref = true;
    bool optimized = false;

    static sun_cascade_settings from_options(u32 quality, bool optimize, float sun_far, float cascade_width)
    {
        // The legacy sun limit is a distance, while the SSFX orthographic
        // cascade spans [-width/2, width/2] in light space.
        constexpr float optimized_ranges[] = {0.0f, 55.0f, 75.0f, 100.0f, 130.0f};
        float const range = std::clamp(std::max(sun_far, cascade_width * 0.5f), 51.0f, 180.0f);
        return {optimize ? optimized_ranges[std::min(quality, 4u)] : range,
            quality == 0, quality == 0 || (optimize && quality == 1),
            !optimize || quality >= 1, !optimize || quality >= 3, optimize};
    }

    // Keep the entire camera-relative fade inside the cached projection,
    // including motion between refreshes, texel snapping and depth bias.
    float far_half_extent() const { return distance + 8.0f; }
};

struct scene_lighting
{
    sealed_room sky_occluder; // Skylight fades over the outer half metre.
    sealed_room grass_exclusion; // Clip submerged blade geometry inside a thin roof.
    float sun_direction[3]  = {-0.4f, -0.8f, 0.4f};
    float sun_color[3]      = {1.0f, 0.92f, 0.80f};
    float ambient_color[3]  = {0.25f, 0.28f, 0.35f};
    float sky_tint[4]       = {1.0f, 1.0f, 1.0f, 1.0f};
    float sky_blend         = 0.0f;
    float hemi_color[3]     = {0.0f, 0.0f, 0.0f};
    float hemi_factor       = 1.0f;
    float tree_light_scale  = 1.5f;
    float fog_color[3]      = {0.5f, 0.5f, 0.5f};
    float fog_near          = 10.0f;
    float fog_far           = 250.0f;
    float fog_density       = 0.0f;
    float exposure          = 0.0f; // 0 = raw linear (unit tests); >0 = R4 tm_scale
    float specular_strength = 0.0f;
    bool  srgb_output       = false;
    bool  taa_history_mask  = false;
    bool  direct_swapchain  = false; // encode sRGB in pixel shader when drawing directly into swapchain
    float sky_rotation      = 0.0f;
    float sky_deblock       = 0.0f; // 0 = raw bilinear; >0 = edge-preserving DXT1 deblocking + dithering
    float fog_skyblend      = 1.0f;
    float clouds_color[4]   = {0.0f, 0.0f, 0.0f, 0.0f};
    float clouds_time       = 0.0f;
    u32 continual_time_ms   = 0;
    u32   env0_bindless_slot = 0;
    u32   env1_bindless_slot = 0;
    rhi::rhi_texture_handle env0_tex    = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle env1_tex    = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle clouds0_tex = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle clouds1_tex = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle  clouds_vb   = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle  clouds_ib   = RHI_INVALID_HANDLE;
    u32   clouds_index_count = 0;
    std::vector<scene_dynamic_light> dynamic_lights;
    rhi::rhi_texture_handle shadow_atlas_tex     = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle shadow_atlas_sampler = RHI_INVALID_HANDLE;
    u32 local_shadow_mask = 0;
    std::array<scene_local_shadow, k_max_scene_lights> local_shadows = {};
    float sun_shadow_vp[16]     = {};
    float sun_shadow_params[4]  = {}; // x: uv_off.x, y: uv_off.y, z: uv_scale (0=off), w: inv_atlas_extent
    float sun_shadow_vp1[16]    = {};
    float sun_shadow_params1[4] = {}; // xyz: far tile, w: inverse shadow distance
    bool  enable_grass_shadow   = true;
    bool  enable_detail_bump    = true;
    bool  enable_steep_parallax = false;
    bool  enable_soft_water     = false;
    bool  enable_tessellation   = false;
    float gloss_scale           = 1.0f;
    float local_shadow_quality  = 1.0f;
    sun_cascade_settings sun_cascades;
    rhi::rhi_texture_handle pda_screen_tex = RHI_INVALID_HANDLE;
    float pda_params[4] = {0.0f, 0.0f, 1.0f, 0.0f}; // x=display_factor, y=psy_influence, z=brightness, w=time_sec
};

struct terrain_detail_textures
{
    rhi::rhi_texture_handle color = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle bump = RHI_INVALID_HANDLE;
};

struct gpu_level_batch
{
    rhi::rhi_buffer_handle vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
    u32 index_offset = 0;
    u32 index_count = 0;
    u32 vertex_offset = 0;
    rhi::rhi_texture_handle diffuse_tex = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle lmap1_tex = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle lmap2_tex = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle bump_tex = RHI_INVALID_HANDLE;
    u32 diffuse_slot = 0;
    u32 lmap1_slot = 0;
    u32 lmap2_slot = 0;
    u32 bump_slot = 0;
    rhi::rhi_texture_handle terrain_mask = RHI_INVALID_HANDLE;
    terrain_detail_textures terrain_details;
    float terrain_detail_scale = 0.0f;
    float bbox_min[3] = {};
    float bbox_max[3] = {};
    scene_material_pass pass = scene_material_pass::opaque;
    bool double_sided = false;
    bool is_camouflage_net = false;
    bool is_water = false;
    u8 decal_bias_mode = 0; // 0 = none, 1 = surface decal (def_aref/wm), 2 = wallmark (wmark_shift)
    bool has_lightmap = false;
    bool has_world = false;
    u8 tessellation_method = 0;
    float world[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    float tree_scale[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    float tree_bias[5]  = {};
};

struct static_shadow_entry
{
    u32 batch_index = 0;
    float bbox_min[3] = {};
    float bbox_max[3] = {};
    float max_extent = 0.0f;
    u8 flags = 0; // bit0=valid_aabb, bit1=alpha_test, bit2=sun_shadow_only, bit3=has_world, bit4=gpu_shadow_meta
};

struct gpu_shadow_batch_meta
{
    float bbox_min[3] = {};
    u32 index_count = 0;
    float bbox_max[3] = {};
    u32 first_index = 0;
    int32_t vertex_offset = 0;
    float max_extent = 0.0f;
    u32 flags = 0;
    u32 pad = 0;
};
static_assert(sizeof(gpu_shadow_batch_meta) == 48);

struct gpu_shadow_indirect_args
{
    rhi::rhi_buffer_handle vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle indirect_buf = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle count_buf = RHI_INVALID_HANDLE;
    u32 max_draw_count = 0;
    u32 vertex_stride = 0;
    u32 position_offset = 0;

    bool valid() const noexcept
    {
        return vb != RHI_INVALID_HANDLE && ib != RHI_INVALID_HANDLE
            && indirect_buf != RHI_INVALID_HANDLE && count_buf != RHI_INVALID_HANDLE
            && max_draw_count > 0u;
    }
};

struct shadow_spatial_grid
{
    static constexpr u32 k_dim = 32;
    bool built = false;
    size_t source_batch_count = 0;
    float min_x = 0.0f;
    float min_z = 0.0f;
    float inv_cell_x = 0.0f;
    float inv_cell_z = 0.0f;
    std::vector<static_shadow_entry> entries;
    std::array<std::vector<u32>, k_dim * k_dim> cells;
    std::vector<u32> unbounded;
};

struct gpu_level_scene
{
    std::vector<rhi::rhi_buffer_handle> vertex_buffers;
    std::vector<rhi::rhi_buffer_handle> index_buffers;
    std::vector<gpu_level_batch> batches;
    shadow_spatial_grid shadow_grid;
    rhi::rhi_buffer_handle mega_vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle mega_ib = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle gpu_shadow_meta_buf = RHI_INVALID_HANDLE;
    u32 gpu_shadow_meta_count = 0;
    u32 sector_count = 0;
    u32 portal_count = 0;
    u32 hom_tri_count = 0;
    u32 opaque_batches = 0;
    u32 terrain_batches = 0;
    u32 alpha_test_batches = 0;
    u32 transparent_batches = 0;
    u32 additive_batches = 0;
    u32 skipped_batches = 0;
    u32 bump_mapped_batches = 0;
    std::vector<std::string> sample_skipped_shaders;
};

struct gpu_ogf_submesh
{
    rhi::rhi_buffer_handle vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle skin_source = RHI_INVALID_HANDLE;
    u32 vertex_count = 0;
    managed_texture diffuse;
    std::shared_ptr<texture_sequence const> screen_sequence;
    rhi::rhi_texture_handle bump_tex = RHI_INVALID_HANDLE;
    u32 bump_slot = 0;
    vk_lod_chain lod;
    scene_material_pass pass = scene_material_pass::opaque;
    bool double_sided = false;
    bool light_plane = false;
    bool window_dirt = false;
    bool is_pda_screen = false;

    managed_texture const& diffuse_at(u32 time_ms) const noexcept
    {
        return screen_sequence ? screen_sequence->frame_at(time_ms) : diffuse;
    }

    float material_mode() const noexcept
    {
        if (window_dirt)
            return 0.0f;
        return light_plane ? 3.0f : (screen_sequence || pass == scene_material_pass::additive ? 2.0f : 1.0f);
    }
};

struct gpu_ogf_model
{
    std::vector<gpu_ogf_submesh> submeshes;
};

struct ogf_instance
{
    gpu_ogf_model const* model = nullptr;
    float world[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float hemi_factor = -1.0f;
    float sun_factor = -1.0f;
    bool has_hemi_cube = false;
    float hemi_cube[6] = {}; // +X, -X, +Y, -Y, +Z, -Z (CROS_impl::CubeFaces order)
    float sky_bounce = 0.f;
    IRenderable const* owner = nullptr;

private:
    friend class vk_scene_renderer;
    mutable gpu_ogf_model const* lod_model = nullptr;
    mutable std::vector<u32> previous_lods;
    gpu_ogf_model const* skinned_model = nullptr;
    u64 skinning_serial = 0;
    u32 skinning_calc_serial = 0;
    u64 skinning_vis_lo = 0;
    u64 skinning_vis_hi = 0;
    std::vector<rhi::rhi_buffer_handle> skinned_vertices;
    std::vector<u32> skinned_buffer_indices;
};

class XRAY_RENDER_VK_API vk_scene_renderer
{
public:
    vk_scene_renderer() = default;
    ~vk_scene_renderer();

    vk_scene_renderer(vk_scene_renderer const&) = delete;
    vk_scene_renderer& operator=(vk_scene_renderer const&) = delete;

    using sequence_loader = std::function<std::shared_ptr<texture_sequence const>(std::string const&)>;
    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler,
        sequence_loader load_sequence = {});
    void shutdown() noexcept;

    gpu_level_scene upload_level(
        level_data const& level,
        std::vector<std::pair<std::string, managed_texture>> const& texture_overrides = {},
        std::span<terrain_detail_textures const> terrain_details = {});
    static bool is_terrain_material(std::string const& shader, std::string const& texture);
    void destroy_level(gpu_level_scene& level) noexcept;

    gpu_ogf_model upload_ogf(
        ogf_model const& model,
        rhi::rhi_texture_handle diffuse_override = RHI_INVALID_HANDLE);
    void destroy_ogf(gpu_ogf_model& model) noexcept;

    // Record a pose before beginning the render pass. The result is valid for this frame.
    void begin_skinning_batch() noexcept { m_skinning_batch_active = true; }
    void end_skinning_batch();
    bool try_reuse_ogf_skinning(ogf_instance& instance, u32 calc_serial,
        u64 visibility_lo = ~0ull, u64 visibility_hi = ~0ull) noexcept;
    void prepare_ogf_skinning(ogf_instance& instance, std::span<float const> bone_matrices,
        u64 visibility_lo = ~0ull, u64 visibility_hi = ~0ull, u32 calc_serial = 0);

    void render_direct(
        scene_camera const& camera,
        scene_lighting const& lighting,
        managed_texture const& sky0,
        managed_texture const& sky1,
        gpu_level_scene const* level,
        std::vector<ogf_instance> const& instances);

    void render_overlay_models(
        float const view[16],
        float const projection[16],
        scene_lighting const& lighting,
        std::vector<ogf_instance> const& instances);

    u32 render_soft_water(
        scene_camera const& camera,
        scene_lighting const& lighting,
        gpu_level_scene const* level,
        rhi::rhi_texture_handle scene_depth_tex,
        float time_sec,
        u32 viewport_w,
        u32 viewport_h);

    void build_frame_buckets(
        scene_camera const& camera,
        scene_lighting const& lighting,
        managed_texture const& sky0,
        managed_texture const& sky1,
        gpu_level_scene const* level,
        std::vector<ogf_instance> const& instances,
        std::array<std::vector<secondary_draw_cmd>, vk_secondary_recorder::BUCKET_COUNT>& out_buckets);

    static constexpr u32 k_light_cluster_x = 32;
    static constexpr u32 k_light_cluster_y = 18;
    static constexpr u32 k_light_cluster_z = 16;

    void update_light_clusters(scene_camera const& camera, scene_lighting const& lighting,
        u32 viewport_w, u32 viewport_h);
    rhi::rhi_texture_handle active_light_cluster_texture() const noexcept { return m_cluster_tex[m_cluster_slot]; }

    gpu_shadow_indirect_args dispatch_gpu_shadow_cull(
        gpu_level_scene const& level,
        float const light_view[16],
        float light_half_extent,
        float light_z_far,
        u32 cascade_slot,
        bool include_sun_occluders = true);

    void collect_shadow_casters(
        gpu_level_scene const* level,
        std::vector<ogf_instance> const& instances,
        float const center[3],
        float radius,
        std::vector<vk_shadow_caster_draw>& out_casters,
        bool include_small_aref = true,
        float const* light_view = nullptr,
        float light_half_extent = 0.0f,
        float light_z_far = 320.0f,
        bool include_sun_occluders = true,
        IRenderable const* ignore_object = nullptr,
        IRenderable const* ignore_object2 = nullptr,
        std::vector<ogf_instance> const* extra_instances = nullptr,
        bool skip_gpu_static_opaque = false);

    u32 render_local_shadows(vk_lru_shadow_atlas& atlas, scene_lighting& lighting,
        gpu_level_scene const* level, std::vector<ogf_instance> const& instances,
        IRenderable const* actor_ignore = nullptr,
        std::vector<ogf_instance> const* extra_instances = nullptr);

    void set_geometry_lod(float scale) noexcept { m_lod.set_lod_scale(scale); }
    float geometry_lod() const noexcept { return m_lod.lod_scale(); }
    bool tessellation_ready() const noexcept { return m_static_pn_hs != RHI_INVALID_HANDLE && m_static_pn_ds != RHI_INVALID_HANDLE; }
    void prewarm_active_pass_pipelines(bool tessellation_enabled);
    void set_optimize_flags(int opt_static, int opt_dynamic, bool opt_shadow_geom) noexcept
    {
        m_opt_static = std::clamp(opt_static, 0, 4);
        m_opt_dynamic = std::clamp(opt_dynamic, 0, 4);
        m_opt_shadow_geom = opt_shadow_geom;
    }

    static void set_identity(float (&m)[16]) noexcept;
    static void set_translation(float (&m)[16], float x, float y, float z) noexcept;
    static void set_look_at_lh_vk(float (&view)[16], float const eye[3], float const target[3], float const up[3]) noexcept;
    static void set_perspective_lh_vk(float (&proj)[16], float fov_y_rad, float aspect, float zn, float zf) noexcept;
    static void set_ortho_lh_vk(float (&proj)[16], float left, float right, float bottom, float top, float zn, float zf) noexcept;
    static void apply_camera_projection(scene_camera const& camera, float (&proj)[16]) noexcept;

private:
    struct ogf_draw
    {
        rhi::rhi_buffer_handle vb;
        u32 index_offset;
        u32 index_count;
        bool skinned;
    };

    struct skinning_buffer
    {
        rhi::rhi_buffer_handle handle = RHI_INVALID_HANDLE;
        u32 capacity = 0;
        u64 serial = 0;
    };

    ogf_draw select_ogf_draw(ogf_instance const& instance, size_t mesh_index, float const* view,
        float const* projection, bool allow_cull = true);
    void draw_ogf_instances(float const view[16], float const projection[16],
        scene_lighting const& lighting, std::vector<ogf_instance> const& instances, bool transparent_pass,
        u32 sky0_slot = 0, u32 sky1_slot = 0, bool allow_cull = true, bool enable_clusters = false);

    rhi::rhi_texture_handle resolve_tex(
        std::string const& name,
        std::vector<std::pair<std::string, managed_texture>> const& overrides,
        rhi::rhi_texture_handle fallback) const;

    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;
    sequence_loader m_load_sequence;

    rhi::rhi_shader_handle m_static_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_static_pn_hs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_static_pn_ds = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_static_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_static_shadow_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_static_aref_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_static_aref_shadow_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_terrain_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_terrain_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_terrain_shadow_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_skinned_ogf_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ogf_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ogf_shadow_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ogf_aref_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ogf_aref_shadow_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_sky_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_sky_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_clouds_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_clouds_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_soft_water_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_pda_ps = RHI_INVALID_HANDLE;

    rhi::rhi_buffer_handle m_cube_vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_cube_ib = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_object_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_sky_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_clouds_cb = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle m_flat_bump = RHI_INVALID_HANDLE;

    rhi::rhi_shader_handle m_light_cluster_cull_cs = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_cluster_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_cluster_dummy_buf = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_cluster_buf[2] = {RHI_INVALID_HANDLE, RHI_INVALID_HANDLE};
    rhi::rhi_texture_handle m_cluster_tex[2] = {RHI_INVALID_HANDLE, RHI_INVALID_HANDLE};
    u32 m_cluster_slot = 0;
    u64 m_cluster_serial = 0;
    float m_cluster_params[4] = {};
    float m_cluster_depth[4] = {};

    rhi::rhi_shader_handle m_shadow_cull_cs = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_shadow_cull_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_sun_indirect_buf[2][2] = {{RHI_INVALID_HANDLE, RHI_INVALID_HANDLE}, {RHI_INVALID_HANDLE, RHI_INVALID_HANDLE}};
    rhi::rhi_buffer_handle m_sun_count_buf[2][2] = {{RHI_INVALID_HANDLE, RHI_INVALID_HANDLE}, {RHI_INVALID_HANDLE, RHI_INVALID_HANDLE}};
    u32 m_sun_indirect_capacity[2][2] = {};

    rhi::vertex_input_layout m_scene_layout;
    rhi::vertex_input_layout m_terrain_layout;
    rhi::vertex_input_layout m_skinned_layout;
    rhi::vertex_input_layout m_sky_layout;
    rhi::vertex_input_layout m_clouds_layout;
    struct local_shadow_tile_cache_entry
    {
        float pos[3] = {};
        float dir[3] = {};
        float range = 0.0f;
        float cone = 0.0f;
        float near_plane = 0.0f;
        u8 type = 0;
        u32 faces = 0;
        u64 dyn_hash = 0;
        IRenderable const* shadow_ignore = nullptr;
        IRenderable const* actor_ignore = nullptr;
        bool has_skinned = false;
        u32 last_refresh_frame = 0;
        bool has_shadow = false;
        bool static_cached = false;
        bool has_static_shadow = false;
        u64 gen = 0;
    };

    std::vector<vk_shadow_caster_draw> m_local_casters;
    std::vector<vk_shadow_caster_draw> m_local_face_casters;
    std::unordered_map<u64, local_shadow_tile_cache_entry> m_local_shadow_cache;
    std::array<u64, 128> m_local_shadow_cell_gen = {};
    u64 m_local_shadow_gen = 0;
    rhi::rhi_texture_handle m_local_shadow_cached_atlas = RHI_INVALID_HANDLE;
    gpu_level_scene const* m_local_shadow_cached_level = nullptr;
    u32 m_local_shadow_frame = 0;
    std::vector<u32> m_shadow_visit_stamps;
    u32 m_shadow_visit_gen = 0;
    struct ubo_staging_arena
    {
        static constexpr size_t BLOCK_SIZE = 64 * 1024;
        std::vector<std::vector<u8>> blocks;
        size_t block_cursor = 0;
        size_t byte_cursor = 0;

        void reset() noexcept
        {
            block_cursor = 0;
            byte_cursor = 0;
        }

        void const* push(void const* data, size_t size)
        {
            size_t const aligned = (size + 15) & ~size_t(15);
            size_t const need = std::max<size_t>(aligned, 16);
            if (blocks.capacity() < 32)
                blocks.reserve(32);
            for (;;)
            {
                if (block_cursor == blocks.size())
                    blocks.emplace_back(std::max(BLOCK_SIZE, need));
                auto& blk = blocks[block_cursor];
                if (byte_cursor + need <= blk.size())
                {
                    void* dst = blk.data() + byte_cursor;
                    std::memcpy(dst, data, size);
                    byte_cursor += need;
                    return dst;
                }
                ++block_cursor;
                byte_cursor = 0;
            }
        }
    };

    vk_gpu_skinning m_skinning;
    bool m_skinning_batch_active = false;
    vk_runtime_lod m_lod;
    int m_opt_static = 0;
    int m_opt_dynamic = 0;
    bool m_opt_shadow_geom = false;
    std::vector<skinning_buffer> m_skinning_buffers;
    size_t m_skinning_alloc_cursor = 0;
    ubo_staging_arena m_ubo_arena;
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
