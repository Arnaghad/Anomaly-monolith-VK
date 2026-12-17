#include "materials/vk_advanced_shading.h"
#include "postprocess/vk_postprocess_stack.h"
#include "postprocess/vk_taa.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "shadows/vk_lru_shadow_atlas.h"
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
        std::fprintf(stderr, "[FAIL] h2_vk_lru_shadow_atlas_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

u32 avg_luma(vulkan::vulkan_backend::captured_frame const& frame, u32 x0, u32 y0, u32 x1, u32 y1)
{
    u64 sum = 0;
    u64 count = 0;
    for (u32 y = y0; y < y1; ++y)
    {
        for (u32 x = x0; x < x1; ++x)
        {
            size_t const idx = (size_t(y) * frame.width + x) * 4u;
            u32 const b = frame.bgra[idx + 0];
            u32 const g = frame.bgra[idx + 1];
            u32 const r = frame.bgra[idx + 2];
            sum += (r + g + b) / 3u;
            ++count;
        }
    }
    return count ? static_cast<u32>(sum / count) : 0u;
}

bool rects_overlap(vulkan::vk_shadow_tile const& a, vulkan::vk_shadow_tile const& b)
{
    return a.x < b.x + b.size && a.x + a.size > b.x && a.y < b.y + b.size && a.y + a.size > b.y;
}

} // namespace

int main()
{
    u32 constexpr W = 256;
    u32 constexpr H = 256;

    auto surface = xray::pal::native_surface_handle::from_offscreen(243);
    vulkan::surface_adapter::set_surface_extent(surface, W, H);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_advanced_shading adv;
    check(adv.initialize(backend, textures, compiler), "vk_advanced_shading::initialize");

    vulkan::vk_taa_renderer taa;
    check(taa.initialize(backend, textures, compiler), "vk_taa_renderer::initialize");

    vulkan::vk_lru_shadow_atlas atlas;
    check(atlas.initialize(backend, textures, compiler), "vk_lru_shadow_atlas::initialize");

    // -------------------------------------------------------------------------
    // Part A: 3-Extent LRU Backing Pool & 3-Tier Local-Light Tile Allocator
    // -------------------------------------------------------------------------
    {
        auto e512 = atlas.acquire_atlas_extent(512);
        auto e1024 = atlas.acquire_atlas_extent(1024);
        auto e2048 = atlas.acquire_atlas_extent(2048);
        check(e512 != e1024 && e1024 != e2048, "3 distinct backing extent atlases allocated");
        check(atlas.stats().extent_cache_misses == 3 && atlas.stats().extent_evictions == 0, "Initial 3 extents cached");

        auto e512_hit = atlas.acquire_atlas_extent(512);
        check(e512_hit == e512 && atlas.stats().extent_cache_hits == 1, "Extent 512 cache hit");

        auto e256 = atlas.acquire_atlas_extent(256);
        check(e256 != RHI_INVALID_HANDLE && atlas.stats().extent_evictions == 1, "4th extent evicted LRU slot cleanly");

        for (u64 i = 1; i <= 2; ++i)
        {
            auto const& t = atlas.allocate_or_touch_tile(100 + i, vulkan::vk_shadow_tile_tier::high, 1024);
            check(t.size == 512, "High tier tile size == 512");
        }
        for (u64 i = 1; i <= 4; ++i)
        {
            auto const& t = atlas.allocate_or_touch_tile(200 + i, vulkan::vk_shadow_tile_tier::mid, 1024);
            check(t.size == 256, "Mid tier tile size == 256");
        }
        for (u64 i = 1; i <= 16; ++i)
        {
            auto const& t = atlas.allocate_or_touch_tile(300 + i, vulkan::vk_shadow_tile_tier::low, 1024);
            check(t.size == 128, "Low tier tile size == 128");
        }
        check(atlas.stats().active_tiles == 22, "All 22 tier tiles allocated simultaneously");

        auto const& all_tiles = atlas.tiles();
        check(all_tiles.size() == 22, "Tile layout has 22 slots");
        for (size_t i = 0; i < all_tiles.size(); ++i)
        {
            for (size_t j = i + 1; j < all_tiles.size(); ++j)
                check(!rects_overlap(all_tiles[i], all_tiles[j]), "All 22 tiles are pairwise non-overlapping");
        }

        atlas.allocate_or_touch_tile(101, vulkan::vk_shadow_tile_tier::high, 1024);
        check(atlas.stats().tile_cache_hits == 1, "Re-acquiring 101 hits tile cache");
        atlas.allocate_or_touch_tile(103, vulkan::vk_shadow_tile_tier::high, 1024);
        check(atlas.stats().tile_evictions == 1 && atlas.stats().active_tiles == 22, "3rd high light evicted LRU high tile 102");
        atlas.reset_tiles();
    }

    // -------------------------------------------------------------------------
    // Part B: GPU Shadow Depth Atlas Pass + Hardware PCF SampleCmpLevelZero Pass
    // -------------------------------------------------------------------------
    {
        vulkan::vk_render_target_pair gbuf_rt, lit_rt;
        check(gbuf_rt.create(backend, W, H, true), "create scene depth RT");
        check(lit_rt.create(backend, W, H, false), "create shadowed output RT");

        std::vector<vulkan::vk_advanced_vertex> recv_verts = {
            {{-3.0f, -3.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            {{+3.0f, -3.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
            {{+3.0f, +3.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
            {{-3.0f, +3.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
        };
        std::vector<u16> quad_idx = {0, 1, 2, 0, 2, 3};
        auto recv_mesh = adv.upload_mesh(recv_verts, quad_idx);

        std::vector<vulkan::vk_advanced_vertex> caster_verts = {
            {{-3.0f, -3.0f, -1.2f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            {{-0.05f, -3.0f, -1.2f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
            {{-0.05f, +3.0f, -1.2f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
            {{-3.0f, +3.0f, -1.2f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
        };
        auto caster_mesh = adv.upload_mesh(caster_verts, quad_idx);

        float cam_view[16], cam_proj[16];
        float const cam_eye[3] = {0.0f, 0.0f, -3.0f};
        float const target[3] = {0.0f, 0.0f, 0.0f};
        float const up[3] = {0.0f, 1.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(cam_view, cam_eye, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(cam_proj, 1.0f, 1.0f, 0.1f, 50.0f);

        float vp[16], inv_vp[16];
        vulkan::vk_taa_renderer::mul_mat4(cam_proj, cam_view, vp);
        check(vulkan::vk_taa_renderer::invert_mat4(vp, inv_vp), "invert camera VP");

        vulkan::vk_local_shadow_light campfire;
        campfire.light_id = 777;
        campfire.tier = vulkan::vk_shadow_tile_tier::high;
        campfire.position[0] = 0.0f; campfire.position[1] = 0.0f; campfire.position[2] = -5.0f;
        campfire.range = 16.0f;
        campfire.color[0] = 1.0f; campfire.color[1] = 0.72f; campfire.color[2] = 0.35f;
        campfire.intensity = 2.6f;
        campfire.ambient = 0.03f;
        campfire.depth_bias = 0.002f;
        vulkan::vk_scene_renderer::set_look_at_lh_vk(campfire.light_view, campfire.position, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(campfire.light_proj, 1.2f, 1.0f, 0.2f, 20.0f);

        vulkan::vk_advanced_material_params rmp;
        std::memcpy(rmp.camera_pos, cam_eye, sizeof(rmp.camera_pos));
        rmp.light_intensity = 0.0f;
        rmp.ambient = 0.1f;
        rmp.pom_enabled = false;

        check(backend.begin_frame(), "begin_frame Shadow Atlas");
        backend.end_render_pass();

        gbuf_rt.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
        adv.draw(recv_mesh, cam_view, cam_proj, rmp, W, H);
        gbuf_rt.end_pass_for_sampling();

        u32 constexpr atlas_extent = 1024;
        auto atlas_tex = atlas.acquire_atlas_extent(atlas_extent);
        auto const tile = atlas.allocate_or_touch_tile(campfire.light_id, campfire.tier, atlas_extent);
        check(tile.size == 512 && tile.dirty, "Campfire tile allocated in 512 tier and initially dirty");

        vulkan::vk_shadow_caster_draw cdraw;
        cdraw.vb = caster_mesh.vb;
        cdraw.ib = caster_mesh.ib;
        cdraw.index_count = caster_mesh.index_count;
        cdraw.vertex_stride = sizeof(vulkan::vk_advanced_vertex);
        cdraw.position_offset = 0;
        vulkan::vk_scene_renderer::set_identity(cdraw.world);

        atlas.begin_shadow_atlas_pass(atlas_extent, true);
        atlas.render_tile_casters(tile, campfire.light_view, campfire.light_proj, {cdraw});
        atlas.end_shadow_atlas_pass();

        auto const mid_tile = atlas.allocate_or_touch_tile(campfire.light_id + 1, vulkan::vk_shadow_tile_tier::mid, atlas_extent);
        check(mid_tile.y >= atlas_extent / 2, "Mid tier tile resides in bottom half for static shadow cache");
        atlas.begin_shadow_atlas_pass(atlas_extent, false);
        atlas.render_tile_casters(mid_tile, campfire.light_view, campfire.light_proj, {cdraw});
        atlas.end_shadow_atlas_pass();
        check(atlas.copy_tile_to_static_cache(atlas_extent, mid_tile), "Copy mid tile to static shadow cache");
        check(atlas.copy_tile_from_static_cache(atlas_extent, mid_tile), "Restore mid tile from static shadow cache");
        atlas.ensure_atlas_depth_read(atlas_extent);

        lit_rt.begin_pass();
        atlas.render_shadowed_light(gbuf_rt.depth_handle(), atlas_tex, tile, campfire, inv_vp, W, H);
        lit_rt.end_pass_for_sampling();

        backend.begin_presentation_pass(false);
        taa.blit_to_current_pass(lit_rt.color_handle(), W, H);
        check(backend.end_frame(), "end_frame Shadow Atlas");
        check(backend.present(), "present Shadow Atlas");

        auto frame = backend.capture_frame();
        u32 const luma_shadowed = avg_luma(frame, 20, H / 2 - 20, W / 2 - 24, H / 2 + 20);
        u32 const luma_lit = avg_luma(frame, W / 2 + 24, H / 2 - 20, W - 20, H / 2 + 20);
        std::fprintf(stderr, "[INFO] Campfire PCF luma shadowed=%u lit=%u\n", luma_shadowed, luma_lit);
        check(luma_shadowed < 65, "Shadowed region behind caster stays dark");
        check(luma_lit > 140 && luma_lit > luma_shadowed + 75, "Lit region receives warm campfire light via PCF");

        lit_rt.destroy();
        gbuf_rt.destroy();
        adv.destroy_mesh(caster_mesh);
        adv.destroy_mesh(recv_mesh);
    }

    atlas.shutdown();
    taa.shutdown();
    adv.shutdown();
    textures.shutdown();

    backend.shutdown();

    auto const perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0, "Zero live GPU allocations on shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "Zero Vulkan validation errors");

    std::fprintf(stderr, "[PASS] h2_vk_lru_shadow_atlas_contract\n");
    return 0;
}
