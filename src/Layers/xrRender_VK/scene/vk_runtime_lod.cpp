#include "scene/vk_runtime_lod.h"

#include "postprocess/vk_taa.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace xray::render::vulkan
{

vk_lod_chain vk_runtime_lod::build_from_ogf_swi(ogf_submesh const& submesh)
{
    vk_lod_chain chain;
    std::memcpy(chain.bbox_min, submesh.bbox_min, sizeof(chain.bbox_min));
    std::memcpy(chain.bbox_max, submesh.bbox_max, sizeof(chain.bbox_max));

    for (auto const& slide : submesh.swi_lods)
    {
        u32 const index_count = static_cast<u32>(slide.num_tris) * 3u;
        if (index_count == 0 || slide.offset > submesh.raw_indices.size()
            || index_count > submesh.raw_indices.size() - slide.offset)
            continue;
        chain.levels.push_back({slide.offset, index_count, 0.0f, slide.num_tris});
    }

    if (chain.levels.empty())
    {
        vk_lod_level lvl;
        lvl.index_offset = 0;
        auto const& indices = submesh.raw_indices.empty() ? submesh.indices : submesh.raw_indices;
        lvl.index_count = static_cast<u32>(indices.size());
        lvl.min_screen_coverage = 0.0f;
        lvl.triangle_count = lvl.index_count / 3u;
        chain.levels.push_back(lvl);
        return chain;
    }

    size_t const count = chain.levels.size();
    if (count > 1u)
    {
        float radius = submesh.bsphere_radius;
        if (!(radius > 0.0f) || !std::isfinite(radius))
        {
            float const dx = submesh.bbox_max[0] - submesh.bbox_min[0];
            float const dy = submesh.bbox_max[1] - submesh.bbox_min[1];
            float const dz = submesh.bbox_max[2] - submesh.bbox_min[2];
            radius = 0.5f * std::sqrt(std::max(0.0f, dx * dx + dy * dy + dz * dz));
        }
        // Match R4 calcLOD() (GLOD ssa start/end 256/64): SSA = R / dist^2 makes screen coverage at
        // LOD transitions scale with sqrt(R), with a 4:1 range from LOD0 exit to the coarsest SWI.
        float const cov_start = std::clamp(0.045f * std::sqrt(std::clamp(radius, 0.08f, 4.0f)), 0.015f, 0.075f);
        float const cov_end = cov_start * 0.25f;
        for (size_t i = 0; i + 1u < count; ++i)
        {
            float const t = (count > 2u) ? (static_cast<float>(i) / static_cast<float>(count - 2u)) : 0.0f;
            chain.levels[i].min_screen_coverage = cov_start + (cov_end - cov_start) * t;
        }
        chain.levels.back().min_screen_coverage = 0.0f;
        float const step = (cov_start - cov_end) / static_cast<float>(count - 1u);
        chain.hysteresis = std::clamp(step * 0.25f, 0.0005f, 0.005f);
    }
    return chain;
}

vk_lod_chain vk_runtime_lod::build_default_3tier(
    float const bb_min[3],
    float const bb_max[3],
    u32 lod0_idx_count,
    u32 lod1_idx_off,
    u32 lod1_idx_count,
    u32 lod2_idx_off,
    u32 lod2_idx_count)
{
    vk_lod_chain chain;
    std::memcpy(chain.bbox_min, bb_min, sizeof(chain.bbox_min));
    std::memcpy(chain.bbox_max, bb_max, sizeof(chain.bbox_max));
    chain.levels = {
        {0u, lod0_idx_count, 0.28f, lod0_idx_count / 3u},
        {lod1_idx_off, lod1_idx_count, 0.09f, lod1_idx_count / 3u},
        {lod2_idx_off, lod2_idx_count, 0.0f, lod2_idx_count / 3u}
    };
    return chain;
}

vk_lod_selection vk_runtime_lod::select_lod(
    vk_lod_chain const& chain,
    float const world[16],
    float const view[16],
    float const proj[16],
    u32 prev_lod)
{
    ++m_stats.models_tested;
    vk_lod_selection sel;

    if (chain.levels.empty())
    {
        sel.frustum_visible = false;
        ++m_stats.models_culled;
        return sel;
    }

    float mv[16] = {};
    float mvp[16] = {};
    vk_taa_renderer::mul_mat4(view, world, mv);
    vk_taa_renderer::mul_mat4(proj, mv, mvp);

    bool any_front = false;
    bool any_behind = false;
    bool all_left = true, all_right = true;
    bool all_bottom = true, all_top = true;
    bool all_near = true, all_far = true;

    float min_x = 1.0f, max_x = -1.0f;
    float min_y = 1.0f, max_y = -1.0f;

    for (unsigned mask = 0; mask < 8u; ++mask)
    {
        float const lx = (mask & 1u) ? chain.bbox_max[0] : chain.bbox_min[0];
        float const ly = (mask & 2u) ? chain.bbox_max[1] : chain.bbox_min[1];
        float const lz = (mask & 4u) ? chain.bbox_max[2] : chain.bbox_min[2];

        float const cx = mvp[0] * lx + mvp[1] * ly + mvp[2] * lz + mvp[3];
        float const cy = mvp[4] * lx + mvp[5] * ly + mvp[6] * lz + mvp[7];
        float const cz = mvp[8] * lx + mvp[9] * ly + mvp[10] * lz + mvp[11];
        float const cw = mvp[12] * lx + mvp[13] * ly + mvp[14] * lz + mvp[15];

        if (cw > 1e-4f)
        {
            any_front = true;
            float const nx = std::clamp(cx / cw, -1.0f, 1.0f);
            float const ny = std::clamp(cy / cw, -1.0f, 1.0f);
            min_x = std::min(min_x, nx);
            max_x = std::max(max_x, nx);
            min_y = std::min(min_y, ny);
            max_y = std::max(max_y, ny);
        }
        else
        {
            any_behind = true;
        }

        if (cx >= -cw) all_left = false;
        if (cx <= cw)  all_right = false;
        if (cy >= -cw) all_bottom = false;
        if (cy <= cw)  all_top = false;
        if (cz >= 0.0f && cw > 1e-4f) all_near = false;
        if (cz <= cw)  all_far = false;
    }

    if (!any_front || all_left || all_right || all_bottom || all_top || all_near || all_far)
    {
        sel.frustum_visible = false;
        ++m_stats.models_culled;
        return sel;
    }

    if (any_behind)
    {
        // AABB straddles the camera plane; unprojected behind-camera corners would otherwise
        // collapse the screen-space bounds of close objects and falsely cull or drop LOD.
        min_x = -1.0f;
        max_x = 1.0f;
        min_y = -1.0f;
        max_y = 1.0f;
    }

    sel.vertical_coverage = std::clamp((max_y - min_y) * 0.5f, 0.0f, 1.0f);
    sel.horizontal_coverage = std::clamp((max_x - min_x) * 0.5f, 0.0f, 1.0f);
    sel.screen_area = sel.vertical_coverage * sel.horizontal_coverage;
    sel.effective_coverage = std::max(sel.vertical_coverage, std::sqrt(sel.screen_area)) * m_lod_scale;

    if (sel.effective_coverage < chain.cull_coverage)
    {
        sel.distance_culled = true;
        ++m_stats.models_culled;
        return sel;
    }

    u32 chosen = static_cast<u32>(chain.levels.size() - 1u);
    for (u32 i = 0; i < static_cast<u32>(chain.levels.size()); ++i)
    {
        float threshold = chain.levels[i].min_screen_coverage;
        if (prev_lod < static_cast<u32>(chain.levels.size()))
        {
            if (prev_lod <= i)
                threshold -= chain.hysteresis; // stickier staying at higher detail (down-switch lower)
            else
                threshold += chain.hysteresis; // require clear margin before switching back up
        }
        if (sel.effective_coverage >= threshold)
        {
            chosen = i;
            break;
        }
    }

    sel.lod_index = chosen;
    sel.index_offset = chain.levels[chosen].index_offset;
    sel.index_count = chain.levels[chosen].index_count;

    if (chosen == 0)
        ++m_stats.lod0_selected;
    else if (chosen == 1)
        ++m_stats.lod1_selected;
    else
        ++m_stats.lod2_plus_selected;

    u32 const lod0_tris = chain.levels[0].triangle_count;
    u32 const chosen_tris = chain.levels[chosen].triangle_count;
    if (lod0_tris > chosen_tris)
        m_stats.triangles_saved += (lod0_tris - chosen_tris);

    return sel;
}

} // namespace xray::render::vulkan
