#include "materials/vk_advanced_shading.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_runtime_lod.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h3_vk_runtime_lod_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void read_rgb(vulkan::vulkan_backend::captured_frame const& frame, u32 x, u32 y, u8& r, u8& g, u8& b)
{
    size_t const idx = (size_t(y) * frame.width + x) * 4u;
    b = frame.bgra[idx + 0];
    g = frame.bgra[idx + 1];
    r = frame.bgra[idx + 2];
}

} // namespace

int main()
{
    u32 constexpr W = 256;
    u32 constexpr H = 256;

    // -------------------------------------------------------------------------
    // Part A: Screen-Area AABB Runtime LOD Selection, Culling & Hysteresis
    // -------------------------------------------------------------------------
    float view[16], proj[16];
    float const eye[3] = {0.0f, 0.0f, 0.0f};
    float const target[3] = {0.0f, 0.0f, 1.0f};
    float const up[3] = {0.0f, 1.0f, 0.0f};
    vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
    vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.04719755f, 1.0f, 0.1f, 1500.0f);

    float const bb_min[3] = {-0.8f, -0.9f, -0.5f};
    float const bb_max[3] = {+0.8f, +0.9f, +0.5f};
    // LOD0: 0..240 indices (80 tris), LOD1: 240..300 (20 tris), LOD2: 300..312 (4 tris)
    auto chain = vulkan::vk_runtime_lod::build_default_3tier(bb_min, bb_max, 240, 240, 60, 300, 12);

    vulkan::vk_runtime_lod lod_mgr;
    auto select_at_z = [&](float z, u32 prev_lod = UINT32_MAX)
    {
        float world[16];
        vulkan::vk_scene_renderer::set_translation(world, 0.0f, 0.0f, z);
        return lod_mgr.select_lod(chain, world, view, proj, prev_lod);
    };

    auto const s_near = select_at_z(2.8f);
    check(s_near.frustum_visible && !s_near.distance_culled && s_near.lod_index == 0, "Near object selects LOD0");

    auto const s_mid = select_at_z(9.5f);
    check(s_mid.frustum_visible && !s_mid.distance_culled && s_mid.lod_index == 1, "Mid-distance object selects LOD1");

    auto const s_far = select_at_z(32.0f);
    check(s_far.frustum_visible && !s_far.distance_culled && s_far.lod_index == 2, "Far object selects LOD2");

    auto const s_tiny = select_at_z(1100.0f);
    check(s_tiny.distance_culled, "Sub-pixel distant object culled cleanly");

    float behind_world[16];
    vulkan::vk_scene_renderer::set_translation(behind_world, 0.0f, 0.0f, -5.0f);
    auto const s_behind = lod_mgr.select_lod(chain, behind_world, view, proj);
    check(!s_behind.frustum_visible, "Behind-camera AABB frustum-culled");

    // AABB straddling the camera plane with in-front corners near the right/top edge must stay visible at LOD0.
    float straddle_world[16];
    vulkan::vk_scene_renderer::set_translation(straddle_world, 1.088f, 1.188f, 0.0f);
    auto const s_straddle = lod_mgr.select_lod(chain, straddle_world, view, proj);
    check(s_straddle.frustum_visible && !s_straddle.distance_culled && s_straddle.lod_index == 0,
        "Near-plane-straddling AABB keeps LOD0 without false culling");

    // Verify hysteresis: near 0.28 threshold, prev=0 stays 0 slightly below 0.28 while prev=1 stays 1 slightly above 0.28
    float border_z = 6.20f; // cov ≈ 0.2735 (inside [0.265, 0.295] hysteresis band)
    auto const s_h0 = select_at_z(border_z, 0);
    auto const s_h1 = select_at_z(border_z, 1);
    std::fprintf(stderr, "[INFO] LOD selections near=%u mid=%u far=%u hyst=(%u,%u) saved=%llu\n",
        s_near.lod_index, s_mid.lod_index, s_far.lod_index, s_h0.lod_index, s_h1.lod_index,
        static_cast<unsigned long long>(lod_mgr.stats().triangles_saved));
    check(s_h0.lod_index == 0 && s_h1.lod_index == 1, "Hysteresis prevents LOD thrashing across threshold");
    check(lod_mgr.stats().triangles_saved > 0 && lod_mgr.stats().models_culled >= 2, "LOD statistics tracked");

    // Verify OGF SWI thresholds keep small props (e.g. 0.3m wall lamps) at LOD0 at close/mid range.
    vulkan::ogf_submesh small_prop;
    small_prop.bbox_min[0] = -0.15f; small_prop.bbox_min[1] = -0.15f; small_prop.bbox_min[2] = -0.10f;
    small_prop.bbox_max[0] = +0.15f; small_prop.bbox_max[1] = +0.15f; small_prop.bbox_max[2] = +0.10f;
    small_prop.bsphere_radius = 0.18f;
    small_prop.raw_indices.resize(300u, 0u);
    small_prop.swi_lods = {
        {0u, 60u, 40u},
        {180u, 30u, 24u},
        {270u, 10u, 12u}
    };
    auto const swi_chain = vulkan::vk_runtime_lod::build_from_ogf_swi(small_prop);
    vulkan::vk_runtime_lod swi_mgr;
    swi_mgr.set_lod_scale(1.5f);
    auto select_swi_at_z = [&](float z)
    {
        float w[16];
        vulkan::vk_scene_renderer::set_translation(w, 0.0f, 0.0f, z);
        return swi_mgr.select_lod(swi_chain, w, view, proj);
    };
    auto const swi_close = select_swi_at_z(4.0f);
    auto const swi_far = select_swi_at_z(90.0f);
    check(swi_close.frustum_visible && !swi_close.distance_culled && swi_close.lod_index == 0,
        "Small OGF SWI prop stays at LOD0 at close range");
    check(swi_far.frustum_visible && !swi_far.distance_culled && swi_far.lod_index == 2,
        "Small OGF SWI prop drops to coarsest LOD at long range");

    // -------------------------------------------------------------------------
    // Part B: GPU Multi-LOD Index-Slice Rendering Verification
    // -------------------------------------------------------------------------
    auto surface = xray::pal::native_surface_handle::from_offscreen(302);
    vulkan::surface_adapter::set_surface_extent(surface, W, H);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_advanced_shading adv;
    check(adv.initialize(backend, textures, compiler), "vk_advanced_shading::initialize");

    // Combined vertex/index buffer holding distinct geometry slices for LOD0 (full quad), LOD1 (center strip), LOD2 (small triangle)
    std::vector<vulkan::vk_advanced_vertex> verts = {
        // LOD0 quad: verts 0..3
        {{-0.8f, -0.8f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {0, 1}},
        {{+0.8f, -0.8f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {1, 1}},
        {{+0.8f, +0.8f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {1, 0}},
        {{-0.8f, +0.8f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {0, 0}},
        // LOD1 medium triangle: verts 4..6
        {{-0.6f, -0.6f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {0, 1}},
        {{+0.6f, -0.6f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {1, 1}},
        {{ 0.0f, +0.6f, 0.0f}, {0, 0, -1}, {1, 0, 0, 1}, {0.5f, 0}}
    };
    std::vector<u16> combined_idx = {
        // LOD0 slice (offset 0, count 6)
        0, 1, 2, 0, 2, 3,
        // LOD1 slice (offset 6, count 3)
        4, 5, 6
    };
    auto mesh = adv.upload_mesh(verts, combined_idx);

    vulkan::vk_lod_chain gpu_chain;
    std::memcpy(gpu_chain.bbox_min, bb_min, 12);
    std::memcpy(gpu_chain.bbox_max, bb_max, 12);
    gpu_chain.levels = {
        {0u, 6u, 0.25f, 2u},
        {6u, 3u, 0.0f, 1u}
    };

    auto render_lod_at = [&](float z, float tint_r, float tint_g, float tint_b)
    {
        float w[16];
        vulkan::vk_scene_renderer::set_translation(w, 0.0f, 0.0f, z);
        auto sel = lod_mgr.select_lod(gpu_chain, w, view, proj);
        check(sel.frustum_visible && sel.index_count > 0, "Selected valid LOD slice for GPU draw");

        vulkan::vk_advanced_material_params mp;
        std::memcpy(mp.world, w, sizeof(w));
        std::memcpy(mp.camera_pos, eye, sizeof(mp.camera_pos));
        mp.light_intensity = 0.0f;
        mp.ambient = 0.9f;
        mp.pom_enabled = false;
        mp.tint[0] = tint_r; mp.tint[1] = tint_g; mp.tint[2] = tint_b; mp.tint[3] = 1.0f;

        check(backend.begin_frame(), "begin_frame LOD GPU");
        adv.draw(mesh, view, proj, mp, W, H, sel.index_offset, sel.index_count);
        check(backend.end_frame(), "end_frame LOD GPU");
        check(backend.present(), "present LOD GPU");
        return backend.capture_frame();
    };

    auto f_lod0 = render_lod_at(2.5f, 0.2f, 0.9f, 0.2f);
    auto f_lod1 = render_lod_at(8.0f, 0.2f, 0.4f, 0.95f);
    u8 r0, g0, b0, r1, g1, b1;
    read_rgb(f_lod0, W / 2, H / 2, r0, g0, b0);
    read_rgb(f_lod1, W / 2, H / 2, r1, g1, b1);
    check(g0 > 180 && g0 > b0 + 50, "GPU LOD0 slice rendered green quad at near distance");
    check(b1 > 180 && b1 > r1 + 50, "GPU LOD1 slice rendered blue simplified mesh at mid distance");

    adv.destroy_mesh(mesh);
    adv.shutdown();
    textures.shutdown();
    backend.shutdown();

    auto const perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0, "Zero live GPU allocations on shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "Zero Vulkan validation errors");

    std::fprintf(stderr, "[PASS] h3_vk_runtime_lod_contract\n");
    return 0;
}
