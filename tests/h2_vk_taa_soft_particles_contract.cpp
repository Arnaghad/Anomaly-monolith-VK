#include "effects/vk_soft_particles.h"
#include "materials/vk_advanced_shading.h"
#include "postprocess/vk_postprocess_stack.h"
#include "postprocess/vk_taa.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <cmath>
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
        std::fprintf(stderr, "[FAIL] h2_vk_taa_soft_particles_contract: %s\n", msg);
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

u32 luminance_at(vulkan::vulkan_backend::captured_frame const& frame, u32 x, u32 y)
{
    u8 r = 0, g = 0, b = 0;
    read_rgb(frame, x, y, r, g, b);
    return (u32(r) + u32(g) + u32(b)) / 3u;
}

} // namespace

int main()
{
    u32 constexpr W = 256;
    u32 constexpr H = 256;

    auto surface = xray::pal::native_surface_handle::from_offscreen(241);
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

    vulkan::vk_soft_particles soft_particles;
    check(soft_particles.initialize(backend, textures, compiler), "vk_soft_particles::initialize");

    vulkan::vk_render_target_pair scene_rt;
    check(scene_rt.create(backend, W, H, true), "create scene RT + depth");

    // -------------------------------------------------------------------------
    // Part A: TAA Halton Jitter + 8-frame History Convergence & Camera-Cut Reset
    // -------------------------------------------------------------------------
    {
        float prev_jx = 0.0f;
        for (u32 i = 1; i <= 8; ++i)
        {
            float const hx = vulkan::vk_taa_renderer::halton(i, 2);
            float const hy = vulkan::vk_taa_renderer::halton(i, 3);
            check(std::abs(hx) <= 0.5f && std::abs(hy) <= 0.5f, "Halton jitter bounded in [-0.5, +0.5]");
            if (i > 1)
                check(std::abs(hx - prev_jx) > 1e-4f, "Halton sequence changes every frame");
            prev_jx = hx;
        }

        std::vector<vulkan::vk_advanced_vertex> quad_verts = {
            {{-0.75f, -0.75f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            {{+0.75f, -0.75f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
            {{+0.75f, +0.75f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
            {{-0.75f, +0.75f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
        };
        std::vector<u16> quad_idx = {0, 1, 2, 0, 2, 3};
        auto quad_mesh = adv.upload_mesh(quad_verts, quad_idx);
        check(quad_mesh.vb != RHI_INVALID_HANDLE, "upload TAA test quad");

        float view[16], proj[16];
        float const eye[3] = {0.0f, 0.0f, -3.0f};
        float const target[3] = {0.0f, 0.0f, 0.0f};
        float const up[3] = {0.0f, 1.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.0f, 1.0f, 0.1f, 50.0f);

        vulkan::vk_advanced_material_params mp;
        std::memcpy(mp.camera_pos, eye, sizeof(mp.camera_pos));
        mp.light_dir[0] = 0.0f; mp.light_dir[1] = 0.0f; mp.light_dir[2] = -1.0f;
        mp.light_intensity = 0.0f;
        mp.ambient = 0.90f;
        mp.pom_enabled = false;
        mp.tint[0] = 0.95f; mp.tint[1] = 0.90f; mp.tint[2] = 0.85f; mp.tint[3] = 1.0f;
        float const a = 0.35f;
        mp.world[0] = std::cos(a); mp.world[1] = -std::sin(a);
        mp.world[4] = std::sin(a); mp.world[5] = std::cos(a);

        vulkan::vk_taa_settings taa_cfg;
        taa_cfg.enabled = true;
        taa_cfg.history_weight = 0.88f;
        taa_cfg.depth_tolerance = 0.02f;

        vulkan::vulkan_backend::captured_frame frame1, frame8;
        for (u32 f = 1; f <= 8; ++f)
        {
            auto ctx = taa.begin_frame(W, H, f, view, proj, taa_cfg);
            if (f == 1)
                check(ctx.history_reset, "TAA frame 1 resets history");
            else
                check(!ctx.history_reset, "TAA frames 2..8 accumulate history");

            check(backend.begin_frame(), "begin_frame TAA");
            backend.end_render_pass();

            scene_rt.begin_pass(0.02f, 0.02f, 0.04f, 1.0f);
            adv.draw(quad_mesh, view, ctx.jittered_projection, mp, W, H);
            scene_rt.end_pass_for_sampling();

            auto resolved = taa.resolve(ctx, scene_rt.color_handle(), scene_rt.depth_handle());
            check(resolved != RHI_INVALID_HANDLE, "TAA resolve returned valid handle");

            backend.begin_presentation_pass(false);
            taa.blit_to_current_pass(resolved, W, H);
            check(backend.end_frame(), "end_frame TAA");
            check(backend.present(), "present TAA");

            if (f == 1)
                frame1 = backend.capture_frame();
            else if (f == 8)
                frame8 = backend.capture_frame();
        }

        u32 const center1 = luminance_at(frame1, W / 2, H / 2);
        u32 const center8 = luminance_at(frame8, W / 2, H / 2);
        u32 const corner8 = luminance_at(frame8, 8, 8);
        std::fprintf(stderr, "[INFO] TAA center1=%u center8=%u corner8=%u\n", center1, center8, corner8);
        check(center1 > 160 && center8 > 160, "TAA preserved quad interior brightness");
        check(corner8 < 70, "TAA preserved dark background outside quad");

        // Camera cut (>0.5 view delta) must force history reset without error
        float cut_view[16];
        float const cut_eye[3] = {3.0f, 0.0f, -3.0f};
        float const cut_target[3] = {3.0f, 0.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(cut_view, cut_eye, cut_target, up);
        auto cut_ctx = taa.begin_frame(W, H, 9, cut_view, proj, taa_cfg);
        check(cut_ctx.history_reset && cut_ctx.constants.temporal[1] < 0.5f, "Camera cut triggers TAA history reset");

        // Simulate a model changing coverage without a depth discontinuity.
        // White neighbors keep the old color inside the neighborhood clamp.
        u32 constexpr previous_model_x = W / 2 - 20;
        u32 constexpr current_model_x = W / 2 + 20;
        std::vector<u8> before_masked(W * H * 4, 255);
        std::vector<u8> after_masked(W * H * 4, 255);
        for (u32 y = 0; y < H; ++y)
        {
            for (u32 x = previous_model_x - 2; x <= previous_model_x + 2; ++x)
                before_masked[(y * W + x) * 4 + 3] = 0;
            for (u32 x : {previous_model_x, W / 2, current_model_x})
                std::memset(after_masked.data() + (y * W + x) * 4, 0, 3);
            after_masked[(y * W + current_model_x) * 4 + 3] = 0;
        }
        auto const before_color = textures.create_rgba8_2d("taa_before_masked", W, H, before_masked.data());
        auto const after_color = textures.create_rgba8_2d("taa_after_masked", W, H, after_masked.data());
        taa_cfg.use_history_mask = true;
        taa.invalidate();
        u32 frame_id = 10;
        for (auto handle : {before_color.handle, after_color.handle})
        {
            auto ctx = taa.begin_frame(W, H, frame_id++, view, proj, taa_cfg);
            check(backend.begin_frame(), "begin_frame masked TAA");
            backend.end_render_pass();
            scene_rt.begin_pass();
            adv.draw(quad_mesh, view, ctx.jittered_projection, mp, W, H);
            scene_rt.end_pass_for_sampling();

            auto const resolved = taa.resolve(ctx, handle, scene_rt.depth_handle());
            backend.begin_presentation_pass(false);
            taa.blit_to_current_pass(resolved, W, H);
            check(backend.end_frame() && backend.present(), "present masked TAA");
        }
        auto const masked = backend.capture_frame();
        check(luminance_at(masked, previous_model_x, H / 2) < 10, "newly revealed ground rejects the old model");
        check(luminance_at(masked, current_model_x, H / 2) < 10, "current model rejects the old background");
        check(luminance_at(masked, W / 2, H / 2) > 160, "unmasked surfaces still accumulate temporal history");

        adv.destroy_mesh(quad_mesh);
    }

    // -------------------------------------------------------------------------
    // Part B: Soft Particles Depth Fade vs Opaque Wall Intersection
    // -------------------------------------------------------------------------
    {
        std::vector<vulkan::vk_advanced_vertex> wall_verts = {
            {{-4.0f, -4.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            {{ 0.0f, -4.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
            {{ 0.0f, +4.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
            {{-4.0f, +4.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
        };
        std::vector<u16> wall_idx = {0, 1, 2, 0, 2, 3};
        auto wall_mesh = adv.upload_mesh(wall_verts, wall_idx);
        check(wall_mesh.vb != RHI_INVALID_HANDLE, "upload soft-particle wall mesh");

        float view[16], proj[16];
        float const eye[3] = {0.0f, 0.0f, -3.0f};
        float const target[3] = {0.0f, 0.0f, 0.0f};
        float const up[3] = {0.0f, 1.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.0f, 1.0f, 0.1f, 50.0f);

        vulkan::vk_advanced_material_params wmp;
        std::memcpy(wmp.camera_pos, eye, sizeof(wmp.camera_pos));
        wmp.tint[0] = wmp.tint[1] = wmp.tint[2] = 0.08f;
        wmp.light_intensity = 0.0f;
        wmp.ambient = 0.25f;
        wmp.pom_enabled = false;

        check(backend.begin_frame(), "begin_frame Soft Particles");
        backend.end_render_pass();

        scene_rt.begin_pass(0.02f, 0.02f, 0.02f, 1.0f);
        adv.draw(wall_mesh, view, proj, wmp, W, H);
        scene_rt.end_pass_for_sampling();

        vulkan::vk_render_target_pair comp_rt;
        check(comp_rt.create(backend, W, H, false), "create soft-particle color pass");
        comp_rt.begin_pass(0.02f, 0.02f, 0.02f, 1.0f);

        std::vector<vulkan::vk_soft_particle_vertex> pverts = {
            {{-2.0f, -1.5f, -0.02f}, {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 1.0f}},
            {{+2.0f, -1.5f, -0.02f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 1.0f}},
            {{+2.0f, +1.5f, -0.02f}, {1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 0.0f}},
            {{-2.0f, +1.5f, -0.02f}, {1.0f, 1.0f, 1.0f, 1.0f}, {0.0f, 0.0f}}
        };
        std::vector<u16> pidx = {0, 1, 2, 0, 2, 3};
        vulkan::vk_soft_particle_params pparams;
        pparams.near_plane = 0.1f;
        pparams.far_plane = 50.0f;
        pparams.softness_distance = 1.5f;
        pparams.perspective = true;
        pparams.blend = vulkan::vk_soft_particle_blend::additive;

        soft_particles.draw(pverts, pidx, view, proj,
            textures.white_texture(), scene_rt.depth_handle(), pparams, W, H);
        comp_rt.end_pass_for_sampling();

        backend.begin_presentation_pass(false);
        taa.blit_to_current_pass(comp_rt.color_handle(), W, H);
        check(backend.end_frame(), "end_frame Soft Particles");
        check(backend.present(), "present Soft Particles");

        auto frame = backend.capture_frame();
        u32 const luma_near_wall = luminance_at(frame, W / 4, H / 2);
        u32 const luma_open_air = luminance_at(frame, (3 * W) / 4, H / 2);
        std::fprintf(stderr, "[INFO] Soft particle luma near_wall=%u open_air=%u\n", luma_near_wall, luma_open_air);
        check(luma_near_wall < luma_open_air / 2u, "Soft particle fades cleanly near wall depth intersection");
        check(luma_open_air > 180, "Soft particle remains full brightness in open air");

        comp_rt.destroy();
        adv.destroy_mesh(wall_mesh);
    }

    scene_rt.destroy();
    soft_particles.shutdown();
    taa.shutdown();
    adv.shutdown();
    textures.shutdown();

    backend.shutdown();

    auto const perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0, "Zero live GPU allocations on shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "Zero Vulkan validation errors");

    std::fprintf(stderr, "[PASS] h2_vk_taa_soft_particles_contract\n");
    return 0;
}
