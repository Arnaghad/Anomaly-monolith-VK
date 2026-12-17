#pragma once

#include "scene/vk_ogf_loader.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace xray::render::vulkan
{

struct vk_lod_level
{
    u32 index_offset = 0;
    u32 index_count = 0;
    float min_screen_coverage = 0.0f;
    u32 triangle_count = 0;
};

struct vk_lod_chain
{
    float bbox_min[3] = {-0.5f, -0.5f, -0.5f};
    float bbox_max[3] = {+0.5f, +0.5f, +0.5f};
    std::vector<vk_lod_level> levels;
    float hysteresis = 0.015f;
    float cull_coverage = 0.002f;
};

struct vk_lod_selection
{
    u32 lod_index = 0;
    u32 index_offset = 0;
    u32 index_count = 0;
    float vertical_coverage = 0.0f;
    float horizontal_coverage = 0.0f;
    float screen_area = 0.0f;
    float effective_coverage = 0.0f;
    bool frustum_visible = true;
    bool distance_culled = false;
};

struct vk_lod_frame_stats
{
    u64 models_tested = 0;
    u64 models_culled = 0;
    u64 lod0_selected = 0;
    u64 lod1_selected = 0;
    u64 lod2_plus_selected = 0;
    u64 triangles_saved = 0;
};

class XRAY_RENDER_VK_API vk_runtime_lod
{
public:
    vk_lod_selection select_lod(
        vk_lod_chain const& chain,
        float const world[16],
        float const view[16],
        float const proj[16],
        u32 prev_lod = UINT32_MAX);

    static vk_lod_chain build_from_ogf_swi(ogf_submesh const& submesh);
    static vk_lod_chain build_default_3tier(
        float const bb_min[3],
        float const bb_max[3],
        u32 lod0_idx_count,
        u32 lod1_idx_off,
        u32 lod1_idx_count,
        u32 lod2_idx_off,
        u32 lod2_idx_count);

    vk_lod_frame_stats const& stats() const noexcept { return m_stats; }
    void reset_stats() noexcept { m_stats = {}; }
    void set_lod_scale(float scale) noexcept { m_lod_scale = std::clamp(scale, 0.1f, 2.0f); }
    float lod_scale() const noexcept { return m_lod_scale; }

private:
    vk_lod_frame_stats m_stats = {};
    float m_lod_scale = 1.0f;
};

} // namespace xray::render::vulkan
