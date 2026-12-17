#pragma once

#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace xray::render::vulkan
{

enum class vk_shadow_tile_tier : u8
{
    high = 0, // 512x512 in a 1024x1024 atlas (E/2)
    mid  = 1, // 256x256 in a 1024x1024 atlas (E/4)
    low  = 2  // 128x128 in a 1024x1024 atlas (E/8)
};

struct vk_shadow_tile
{
    u64 light_id = 0;
    vk_shadow_tile_tier tier = vk_shadow_tile_tier::low;
    u32 x = 0;
    u32 y = 0;
    u32 size = 0;
    float uv_offset[2] = {};
    float uv_scale[2] = {};
    u64 last_use = 0;
    bool occupied = false;
    bool dirty = true;
};

struct vk_shadow_caster_draw
{
    rhi::rhi_buffer_handle vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
    u32 first_index = 0;
    u32 index_count = 0;
    int32_t vertex_offset = 0;
    u32 vertex_stride = 0;
    u32 position_offset = 0;
    u32 uv_offset = 0;
    rhi::rhi_texture_handle alpha_texture = RHI_INVALID_HANDLE;
    u32 alpha_slot = 0;
    float alpha_cutoff = 0.0f;
    float bounds_min[3] = {};
    float bounds_max[3] = {};
    bool has_bounds = false;
    bool is_identity_world = false;
    float world[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
};

struct vk_local_shadow_light
{
    u64 light_id = 0;
    vk_shadow_tile_tier tier = vk_shadow_tile_tier::high;
    float light_view[16] = {};
    float light_proj[16] = {};
    float position[3] = {0.0f, 2.0f, 0.0f};
    float range = 12.0f;
    float color[3] = {1.0f, 0.72f, 0.38f};
    float intensity = 2.0f;
    float ambient = 0.08f;
    float depth_bias = 0.002f;
};

struct vk_shadow_atlas_stats
{
    u64 extent_cache_hits = 0;
    u64 extent_cache_misses = 0;
    u64 extent_evictions = 0;
    u64 tile_cache_hits = 0;
    u64 tile_cache_misses = 0;
    u64 tile_evictions = 0;
    u32 active_tiles = 0;
};

class XRAY_RENDER_VK_API vk_lru_shadow_atlas
{
public:
    static constexpr size_t k_max_extent_atlases = 3;

    vk_lru_shadow_atlas() = default;
    ~vk_lru_shadow_atlas();

    vk_lru_shadow_atlas(vk_lru_shadow_atlas const&) = delete;
    vk_lru_shadow_atlas& operator=(vk_lru_shadow_atlas const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    // 3-extent LRU backing texture pool (e.g., 512, 1024, 2048).
    rhi::rhi_texture_handle acquire_atlas_extent(u32 extent);

    // 3-tier LRU tile cache (high=E/2, mid=E/4, low=E/8) inside active atlas extent.
    vk_shadow_tile const& allocate_or_touch_tile(
        u64 light_id,
        vk_shadow_tile_tier tier,
        u32 atlas_extent,
        bool force_dirty = false);
    void invalidate_light(u64 light_id);
    void reset_tiles();

    // Static tile cache helpers for static/dynamic local shadow split.
    rhi::rhi_texture_handle acquire_static_cache(u32 atlas_extent);
    bool copy_tile_to_static_cache(u32 atlas_extent, vk_shadow_tile const& tile);
    bool copy_tile_from_static_cache(u32 atlas_extent, vk_shadow_tile const& tile);
    void ensure_atlas_depth_read(u32 atlas_extent);

    // Depth-only shadow atlas caster pass (outside any active pass).
    void begin_shadow_atlas_pass(u32 atlas_extent, bool clear_atlas = true);
    void render_tile_indirect_opaque(
        vk_shadow_tile const& tile,
        float const light_view[16],
        float const light_proj[16],
        rhi::rhi_buffer_handle vb,
        rhi::rhi_buffer_handle ib,
        u32 vertex_stride,
        u32 position_offset,
        rhi::rhi_buffer_handle indirect_buf,
        rhi::rhi_buffer_handle count_buf,
        u32 max_draw_count,
        bool clear_tile = false);
    void render_tile_casters(
        vk_shadow_tile const& tile,
        float const light_view[16],
        float const light_proj[16],
        std::vector<vk_shadow_caster_draw> const& casters,
        bool clear_tile = false);
    void end_shadow_atlas_pass();

    // Hardware PCF shadowed local-light composite into the currently active color pass.
    // scene_depth must be in depth_read state; active atlas is automatically in depth_read after end_shadow_atlas_pass().
    void render_shadowed_light(
        rhi::rhi_texture_handle scene_depth,
        rhi::rhi_texture_handle atlas_tex,
        vk_shadow_tile const& tile,
        vk_local_shadow_light const& light,
        float const inverse_camera_vp[16],
        u32 viewport_w,
        u32 viewport_h);

    vk_shadow_atlas_stats const& stats() const noexcept { return m_stats; }
    std::vector<vk_shadow_tile> const& tiles() const noexcept { return m_tiles; }
    rhi::rhi_sampler_handle comparison_sampler() const noexcept { return m_cmp_sampler; }

private:
    struct extent_slot
    {
        rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE;
        rhi::rhi_texture_handle static_cache = RHI_INVALID_HANDLE;
        u32 extent = 0;
        u64 last_use = 0;
        bool cleared = false;
        bool static_cache_cleared = false;
    };

    void rebuild_tile_layout(u32 atlas_extent);

    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_shadow_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_shadow_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_shadow_aref_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_shadow_aref_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_pcf_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_pcf_ps = RHI_INVALID_HANDLE;

    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_obj_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_shadow_lit_cb = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle m_cmp_sampler = RHI_INVALID_HANDLE;

    std::array<extent_slot, k_max_extent_atlases> m_extent_pool = {};
    u64 m_extent_serial = 0;

    u32 m_tile_layout_extent = 0;
    std::vector<vk_shadow_tile> m_tiles;
    std::unordered_map<u64, u32> m_light_to_tile;
    std::vector<u32> m_opaque_indices;
    std::vector<u32> m_aref_indices;
    std::vector<vulkan_backend::indexed_draw_item> m_draw_batch;
    u64 m_tile_serial = 0;

    rhi::rhi_texture_handle m_active_pass_atlas = RHI_INVALID_HANDLE;
    vk_shadow_atlas_stats m_stats = {};
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
