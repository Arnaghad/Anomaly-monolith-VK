#include "postprocess/vk_postprocess_stack.h"
#include "postprocess/vk_taa.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "ui/vk_ui_renderer.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h2_vk_pip_sss_nvg_ppe_contract: %s\n", msg);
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
    auto surface = xray::pal::native_surface_handle::from_offscreen(203);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_ui_renderer ui;
    check(ui.initialize(backend, textures, compiler), "vk_ui_renderer::initialize");
    ui.set_viewport_size(256, 256);

    vulkan::vk_postprocess_stack pp;
    check(pp.initialize(backend, textures, compiler), "vk_postprocess_stack::initialize");

    vulkan::vk_render_target_pair main_rt, pip_rt, ao_rt, sss_rt, ppe_rt;
    check(main_rt.create(backend, 256, 256, true), "create main RT+depth");
    check(pip_rt.create(backend, 128, 128, true), "create True PiP RT");
    check(ao_rt.create(backend, 256, 256, false), "create SSAO RT");
    check(sss_rt.create(backend, 256, 256, false), "create SSS wetness/SSR RT");
    check(ppe_rt.create(backend, 256, 256, false), "create PPE RT");

    u8 r = 0, g = 0, b = 0;

    // -------------------------------------------------------------------------
    // Pass Set 1: Native True PiP / 3DSS Scope + SSS (SSAO & Wetness) + Beef NVG Gen3 Green
    // -------------------------------------------------------------------------
    check(backend.begin_frame(), "begin_frame #1");
    backend.end_render_pass();

    // 1. Render zoomed PiP optic into separate RT (bright magenta center optic target)
    pip_rt.begin_pass(0.95f, 0.1f, 0.95f, 1.0f);
    pip_rt.end_pass_for_sampling();

    // 2. Render main 3D scene RT (neutral mid-blue background)
    main_rt.begin_pass(0.25f, 0.45f, 0.85f, 1.0f);
    main_rt.end_pass_for_sampling();

    // 3. SSAO depth occlusion pass (reads main_rt depth with nearest sampler)
    ao_rt.begin_pass(1.0f, 1.0f, 1.0f, 1.0f);
    vulkan::vk_sss_params sss;
    sss.ao_radius = 1.0f;
    sss.ao_bias = 0.01f;
    sss.ao_strength = 0.8f;
    sss.wetness = 0.5f;
    sss.puddle_level = 0.0f;
    pp.render_ssao(main_rt.depth_handle(), sss, 256, 256);
    ao_rt.end_pass_for_sampling();

    // 4. SSS Wetness/SSR composite
    sss_rt.begin_pass();
    pp.render_sss_wetness_ssr(main_rt.color_handle(), ao_rt.color_handle(), sss, 256, 256);
    sss_rt.end_pass_for_sampling();

    // 5. Composite PiP lens into ppe_rt (center circular optic shows zoomed PiP RT)
    ppe_rt.begin_pass();
    vulkan::vk_pip_params pip;
    pip.center_u = 0.5f;
    pip.center_v = 0.5f;
    pip.radius_u = 0.25f;
    pip.radius_v = 0.25f;
    pp.composite_pip_scope(sss_rt.color_handle(), pip_rt.color_handle(), pip, 256, 256);
    ppe_rt.end_pass_for_sampling();

    // 6. Final presentation pass with Beef's NVG (Gen3 Green + circular vignette!)
    backend.begin_presentation_pass(false);
    vulkan::vk_nvg_params nvg;
    nvg.mode = vulkan::vk_nvg_mode::gen3_green;
    nvg.gain = 1.8f;
    nvg.vignette_radius = 0.72f;
    nvg.noise_amount = 0.0f;
    pp.render_beef_nvg(ppe_rt.color_handle(), nvg, 256, 256);
    check(backend.end_frame(), "end_frame #1");
    check(backend.present(), "present #1");

    auto f1 = backend.capture_frame();
    read_rgb(f1, 128, 128, r, g, b);
    check(g > 150 && g > r && g > b, "NVG Gen3 center is bright phosphor green");
    read_rgb(f1, 4, 4, r, g, b);
    check(r < 20 && g < 20 && b < 20, "NVG outer vignette corner is dark");

    // -------------------------------------------------------------------------
    // Pass Set 2: Pure True PiP Composite check (no NVG) + PPE check + White Phosphor NVG check
    // -------------------------------------------------------------------------
    check(backend.begin_frame(), "begin_frame #2");
    backend.end_render_pass();

    // Composite PiP directly -> center is PiP magenta, outside is main scene blue, then run mild PPE warm tint
    ppe_rt.begin_pass();
    pp.composite_pip_scope(main_rt.color_handle(), pip_rt.color_handle(), pip, 256, 256);
    ppe_rt.end_pass_for_sampling();

    backend.begin_presentation_pass(false);
    vulkan::vk_ppe_params ppe;
    ppe.color_base[0] = 1.0f; ppe.color_base[1] = 1.0f; ppe.color_base[2] = 1.0f;
    pp.render_ppe(ppe_rt.color_handle(), ppe, 256, 256);
    check(backend.end_frame(), "end_frame #2");
    check(backend.present(), "present #2");

    auto f2 = backend.capture_frame();
    read_rgb(f2, 128, 128, r, g, b); // inside True PiP scope circle
    check(r > 200 && b > 200 && g < 120, "True PiP scope lens shows zoomed magenta optic RT");
    read_rgb(f2, 20, 20, r, g, b); // outside PiP lens -> main scene blue
    check(b > 180 && r < 160, "outside True PiP circle shows main scene blue RT");

    // Pass Set 3: White Phosphor NVG
    check(backend.begin_frame(), "begin_frame #3");
    nvg.mode = vulkan::vk_nvg_mode::white_phosphor;
    pp.render_beef_nvg(main_rt.color_handle(), nvg, 256, 256);
    check(backend.end_frame(), "end_frame #3");
    check(backend.present(), "present #3");

    auto f3 = backend.capture_frame();
    read_rgb(f3, 128, 128, r, g, b);
    check(b > 180 && g > 170 && r > 150, "Beef NVG White Phosphor center produces crisp blue-white");
    read_rgb(f3, 4, 4, r, g, b);
    check(r < 20 && g < 20 && b < 20, "Beef NVG White Phosphor corner darkened by vignette");

    check(backend.begin_frame(), "begin menu composition frame");
    backend.end_render_pass();
    constexpr float gray = 96.0f / 255.0f;
    ppe_rt.begin_pass(gray, gray, gray, 1.0f);
    ui.draw_quad(RHI_INVALID_HANDLE, 128, 0, 256, 256, 0, 0, 1, 1, 0xff0000ffu, vulkan::ui_blend_mode::opaque);
    ppe_rt.end_pass_for_sampling();

    constexpr float neutral = 127.0f / 255.0f;
    ao_rt.begin_pass(neutral, neutral, 0.0f, neutral);
    ui.draw_quad(RHI_INVALID_HANDLE, 110, 0, 135, 64, 0, 0, 1, 1, 0xff007fffu, vulkan::ui_blend_mode::opaque);
    ao_rt.end_pass_for_sampling();

    backend.begin_presentation_pass();
    pp.composite_menu(ppe_rt.color_handle(), ao_rt.color_handle(), true, 256, 256);
    check(backend.end_frame() && backend.present(), "present composed menu");
    auto menu = backend.capture_frame();
    read_rgb(menu, 124, 32, r, g, b);
    check(r > 250 && g < 5 && b < 5, "menu distortion displaces the magnifier region");
    read_rgb(menu, 124, 90, r, g, b);
    check(r >= 95 && r <= 97 && r == g && g == b, "neutral distortion preserves authored SDR colors");

    // At either distance, a detached foreground surface must not occlude the wall.
    // A small recess between two nearby surfaces should still produce contact occlusion.
    constexpr u32 depth_extent = 256;
    float projection[16];
    vulkan::vk_scene_renderer::set_perspective_lh_vk(projection, 1.2f, 1.0f, 0.10f, 100.0f);
    check(vulkan::vk_taa_renderer::invert_mat4(projection, sss.inv_projection), "invert the SSAO test projection");
    sss.ao_radius = 0.43f;
    sss.ao_bias = 0.015f;
    std::vector<float> depths(depth_extent * depth_extent);
    for (u32 y = 0; y < depth_extent; ++y)
    {
        float const wall_depth = y < depth_extent / 2 ? 8.0f : 2.0f;
        for (u32 x = 0; x < depth_extent; ++x)
        {
            float z = wall_depth;
            if (x >= 40 && x < 82)
                z -= 1.0f;
            if ((x >= 175 && x < 190) || (x >= 193 && x < 208))
                z -= 0.2f;
            depths[y * depth_extent + x] = projection[10] + projection[11] / z;
        }
    }

    rhi::texture_desc depth_desc;
    depth_desc.width = depth_desc.height = depth_extent;
    depth_desc.pixel_format = rhi::format::r32_float;
    auto const depth_fixture = backend.create_texture(depth_desc, {
        {0, 0, depths.data(), depths.size() * sizeof(float), depth_extent * sizeof(float)},
    });
    check(depth_fixture != RHI_INVALID_HANDLE, "upload the synthetic SSAO depth image");
    check(backend.begin_frame(), "begin SSAO contact-occlusion frame");
    pp.render_ssao(depth_fixture, sss, depth_extent, depth_extent);
    check(backend.end_frame() && backend.present(), "present SSAO contact-occlusion test");
    auto const ao = backend.capture_frame();
    for (u32 const y : {64u, 192u})
    {
        read_rgb(ao, 82, y, r, g, b);
        check(r >= 250, "SSAO leaves the wall beside a separated foreground silhouette unoccluded");
        read_rgb(ao, 191, y, r, g, b);
        check(r < 225, "SSAO preserves contact occlusion inside a recess at either distance");
    }

    // GTAO (mode 4) + edge-aware separable bilateral blur on the same depth fixture
    vulkan::vk_sss_params gtao = sss;
    gtao.ssao_mode = 4;
    gtao.ssao_quality = 3;
    gtao.ao_strength = 0.85f;
    gtao.frame_index = 0;

    check(backend.begin_frame(), "begin GTAO contact-occlusion frame");
    pp.render_ssao(depth_fixture, gtao, depth_extent, depth_extent);
    check(backend.end_frame() && backend.present(), "present GTAO contact-occlusion test");
    auto const gtao_raw = backend.capture_frame();
    for (u32 const y : {64u, 192u})
    {
        read_rgb(gtao_raw, 82, y, r, g, b);
        check(r >= 250, "GTAO leaves the wall beside a separated foreground silhouette unoccluded");
        read_rgb(gtao_raw, 191, y, r, g, b);
        check(r < 225, "GTAO produces contact occlusion inside a recess at either distance");
        read_rgb(gtao_raw, 120, y, r, g, b);
        check(r >= 250, "GTAO leaves an open flat wall unoccluded");
    }

    check(backend.begin_frame(), "begin GTAO bilateral denoise frame");
    backend.end_render_pass();
    ao_rt.begin_pass(1.0f, 1.0f, 1.0f, 1.0f);
    pp.render_ssao(depth_fixture, gtao, depth_extent, depth_extent);
    ao_rt.end_pass_for_sampling();

    ppe_rt.begin_pass(1.0f, 1.0f, 1.0f, 1.0f);
    pp.render_ao_bilateral_blur(ao_rt.color_handle(), depth_fixture, gtao, true, depth_extent, depth_extent);
    ppe_rt.end_pass_for_sampling();

    backend.begin_presentation_pass(false);
    pp.render_ao_bilateral_blur(ppe_rt.color_handle(), depth_fixture, gtao, false, depth_extent, depth_extent);
    check(backend.end_frame() && backend.present(), "present GTAO bilateral denoise test");
    auto const gtao_blurred = backend.capture_frame();
    for (u32 const y : {64u, 192u})
    {
        read_rgb(gtao_blurred, 82, y, r, g, b);
        check(r >= 250, "GTAO bilateral blur prevents dark halo bleeding across foreground silhouette");
        read_rgb(gtao_blurred, 191, y, r, g, b);
        check(r < 235, "GTAO bilateral blur preserves contact occlusion inside recess");
    }
    backend.destroy_texture(depth_fixture);

    // Close grazing flat wall at wide FOV (99 deg) and dynamic small near plane (0.03m)
    // with half-res GTAO over 2x-res depth buffer: must stay completely unoccluded (no dark lines).
    {
        constexpr u32 close_w = 512;
        constexpr u32 close_h = 512;
        float close_proj[16];
        constexpr float fov_99_rad = 99.0f * (3.14159265358979323846f / 180.0f);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(close_proj, fov_99_rad, 16.0f / 9.0f, 0.03f, 350.0f);
        vulkan::vk_sss_params close_gtao = gtao;
        close_gtao.ssao_quality = 1; // Low (2 slices x 3 steps, matching user.ltx)
        check(vulkan::vk_taa_renderer::invert_mat4(close_proj, close_gtao.inv_projection),
              "invert close grazing wall projection");

        // Flat vertical wall at view-space x = 0.22m on right half (x >= 0.02), front wall at z = 4.0m elsewhere
        float const tan_hy = std::tan(fov_99_rad * 0.5f);
        float const tan_hx = tan_hy * (16.0f / 9.0f);
        std::vector<float> close_depths(close_w * close_h);
        for (u32 y = 0; y < close_h; ++y)
        {
            for (u32 x = 0; x < close_w; ++x)
            {
                float const ndc_x = ((static_cast<float>(x) + 0.5f) / static_cast<float>(close_w)) * 2.0f - 1.0f;
                float z = 4.0f;
                if (ndc_x > 0.05f)
                {
                    float const wall_z = 0.22f / (ndc_x * tan_hx);
                    if (wall_z < z)
                        z = wall_z;
                }
                close_depths[y * close_w + x] = close_proj[10] + close_proj[11] / z;
            }
        }

        rhi::texture_desc close_desc;
        close_desc.width = close_w;
        close_desc.height = close_h;
        close_desc.pixel_format = rhi::format::r32_float;
        auto const close_depth_tex = backend.create_texture(close_desc, {
            {0, 0, close_depths.data(), close_depths.size() * sizeof(float), close_w * sizeof(float)},
        });
        check(close_depth_tex != RHI_INVALID_HANDLE, "upload close grazing wall depth fixture");

        check(backend.begin_frame(), "begin close grazing wall GTAO frame");
        pp.render_ssao(close_depth_tex, close_gtao, depth_extent, depth_extent);
        check(backend.end_frame() && backend.present(), "present close grazing wall GTAO test");
        auto const close_gtao_img = backend.capture_frame();
        for (u32 const x : {160u, 192u, 220u, 244u, 254u})
        {
            read_rgb(close_gtao_img, x, 128, r, g, b);
            check(r >= 250, "half-res GTAO on close grazing wall at small near plane has no false darkening");
        }
        backend.destroy_texture(close_depth_tex);
    }

    // R4 Combine2 with read-only shared depth distortion pass + D32_SFLOAT depth sampling via Load
    check(backend.begin_frame(), "begin R4 combine2 distortion frame");
    backend.end_render_pass();
    main_rt.begin_pass(0.5f, 0.5f, 0.5f, 1.0f);
    ui.draw_quad(RHI_INVALID_HANDLE, 128, 0, 256, 256, 0, 0, 1, 1, 0xff0000ffu, vulkan::ui_blend_mode::opaque);
    main_rt.end_pass_for_sampling();

    ao_rt.begin_pass_with_read_only_depth(main_rt.depth_handle(), neutral, neutral, 0.0f, 0.0f);
    ui.draw_quad(RHI_INVALID_HANDLE, 110, 0, 135, 64, 0, 0, 1, 1, 0xff007fffu, vulkan::ui_blend_mode::opaque);
    ao_rt.end_pass_for_sampling();

    backend.begin_presentation_pass();
    vulkan::vk_r4_combine2_params c2;
    c2.distort_scale = 0.05f;
    c2.bloom_scale = 0.0f;
    c2.srgb_output = true;
    pp.render_r4_combine2(main_rt.color_handle(), RHI_INVALID_HANDLE, c2, 256, 256,
        ao_rt.color_handle(), main_rt.depth_handle());
    check(backend.end_frame() && backend.present(), "present R4 combine2 distortion test");
    auto const c2_frame = backend.capture_frame();
    read_rgb(c2_frame, 124, 32, r, g, b);
    check(r > 220 && g < 30 && b < 30, "R4 combine2 refracts red scene across distortion quad");
    read_rgb(c2_frame, 20, 20, r, g, b);
    check(r >= 120 && r <= 135 && g >= 120 && g <= 135 && b >= 120 && b <= 135,
        "R4 combine2 leaves neutral distortion pixels untouched");

    // Async 8x8 screen-luminance downsample + readback: inverse tonemap recovers identical HDR across scales.
    {
        vulkan::vk_render_target_pair lum_rt;
        check(lum_rt.create(backend, 8, 8, false, rhi::format::r8g8b8a8_unorm), "create 8x8 luminance RT");

        auto make_tonemapped_tex = [&](float tm_scale)
        {
            float const x = 0.20f * tm_scale;
            float const y = x * (1.0f + x / 2.89f) / (1.0f + x);
            u8 const v = static_cast<u8>(std::clamp(y * 255.0f + 0.5f, 0.0f, 255.0f));
            std::vector<u8> px(16u * 16u * 4u);
            for (size_t i = 0; i < px.size(); i += 4)
            {
                px[i + 0] = v;
                px[i + 1] = v;
                px[i + 2] = v;
                px[i + 3] = 255;
            }
            rhi::texture_desc d;
            d.width = 16;
            d.height = 16;
            d.pixel_format = rhi::format::r8g8b8a8_unorm;
            return backend.create_texture(d, {{0, 0, px.data(), px.size(), 16u * 4u}});
        };
        auto const src_a = make_tonemapped_tex(1.2f);
        auto const src_b = make_tonemapped_tex(2.0f);
        check(src_a != RHI_INVALID_HANDLE && src_b != RHI_INVALID_HANDLE, "upload luminance test textures");

        auto record_lum = [&](rhi::rhi_texture_handle tex, float scale)
        {
            check(backend.begin_frame(), "begin luminance frame");
            backend.end_render_pass();
            lum_rt.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
            pp.render_luminance_downsample(tex, scale, 8, 8);
            lum_rt.end_pass_for_sampling();
            backend.record_async_luminance_readback(lum_rt.color_handle(), scale);
            backend.begin_presentation_pass();
            check(backend.end_frame() && backend.present(), "present luminance frame");
        };
        record_lum(src_a, 1.2f);
        record_lum(src_b, 2.0f);
        record_lum(src_a, 1.2f);

        for (float expected_scale : {1.2f, 2.0f, 1.2f})
        {
            check(backend.begin_frame(), "begin luminance readback frame");
            std::vector<u8> rgba;
            u32 rw = 0, rh = 0;
            float rtag = 0.0f;
            check(backend.try_read_async_luminance(rgba, rw, rh, rtag), "try_read_async_luminance returns data");
            check(rw == 8 && rh == 8 && rgba.size() == 8u * 8u * 4u && std::abs(rtag - expected_scale) < 1e-4f,
                "luminance readback metadata matches frame slot");
            float const enc = float(rgba[0]) / 255.0f;
            float const decoded_hdr = std::exp2(enc * 6.0f - 6.0f);
            check(std::abs(decoded_hdr - 0.20f) < 0.015f,
                "decoded HDR luminance matches 0.20 independently of prior tm_scale");
            check(backend.end_frame() && backend.present(), "present luminance readback frame");
        }

        backend.destroy_texture(src_a);
        backend.destroy_texture(src_b);
        lum_rt.destroy();
    }

    // Pre-combine2 HUD overlay pass with cleared external depth must receive transition fade and injury PPE tint.
    {
        vulkan::vk_render_target_pair hdr_rt;
        check(hdr_rt.create(backend, 256, 256, false, rhi::format::r16g16b16a16_float), "create HDR RT for HUD PPE test");
        rhi::texture_desc ddesc;
        ddesc.type = rhi::texture_type::type_2d;
        ddesc.width = 256;
        ddesc.height = 256;
        ddesc.pixel_format = rhi::format::d32_float;
        ddesc.usage = rhi::texture_usage::depth_stencil;
        ddesc.samples = 1;
        auto const hud_depth = backend.create_texture(ddesc, {});
        check(hud_depth != RHI_INVALID_HANDLE, "create external HUD depth texture");

        auto render_hud_with_ppe = [&](vulkan::vk_ppe_params const& ppe)
        {
            check(backend.begin_frame(), "begin HUD PPE frame");
            backend.end_render_pass();
            // Simulate finished world HDR frame (neutral grey).
            hdr_rt.begin_pass(0.2f, 0.2f, 0.2f, 1.0f);
            hdr_rt.end_pass_for_sampling();
            // Re-open preserving world HDR color with a cleared external HUD depth buffer,
            // then draw a neutral-grey HUD quad (same path as vkRender::execute_world_snapshot).
            hdr_rt.begin_pass_with_cleared_depth(hud_depth, true);
            ui.draw_quad(RHI_INVALID_HANDLE, 64, 64, 192, 192, 0, 0, 1, 1, 0xff808080u, vulkan::ui_blend_mode::opaque);
            hdr_rt.end_pass_for_sampling();
            backend.begin_presentation_pass();
            vulkan::vk_r4_combine2_params c2;
            c2.bloom_scale = 0.0f;
            c2.distort_scale = 0.0f;
            c2.apply_ppe = true;
            c2.ppe = ppe;
            pp.render_r4_combine2(hdr_rt.color_handle(), RHI_INVALID_HANDLE, c2, 256, 256);
            check(backend.end_frame() && backend.present(), "present HUD PPE frame");
            return backend.capture_frame();
        };

        // Transition fade to black must darken the HUD quad identically to the world.
        vulkan::vk_ppe_params fade_black;
        fade_black.color_base[0] = fade_black.color_base[1] = fade_black.color_base[2] = 0.0f;
        auto const fade_frame = render_hud_with_ppe(fade_black);
        read_rgb(fade_frame, 128, 128, r, g, b);
        check(r < 10 && g < 10 && b < 10, "HUD drawn pre-combine2 fades to black during level transition");

        // Injury red tint must color the neutral-grey HUD quad strongly red.
        vulkan::vk_ppe_params hit_red;
        hit_red.color_base[0] = 1.0f; hit_red.color_base[1] = 0.25f; hit_red.color_base[2] = 0.25f;
        hit_red.color_add[0] = 0.35f; hit_red.color_add[1] = 0.0f; hit_red.color_add[2] = 0.0f;
        auto const hit_frame = render_hud_with_ppe(hit_red);
        read_rgb(hit_frame, 128, 128, r, g, b);
        check(r > g + 70 && r > b + 70, "HUD drawn pre-combine2 receives injury red PPE tint");

        backend.destroy_texture(hud_depth);
        hdr_rt.destroy();
    }

    ppe_rt.destroy();
    sss_rt.destroy();
    ao_rt.destroy();
    pip_rt.destroy();
    main_rt.destroy();
    pp.shutdown();
    ui.shutdown();
    textures.shutdown();
    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0,
        "zero live Vulkan device allocations after PiP/SSS/NVG/PPE shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_vk_pip_sss_nvg_ppe_contract\n");
    return 0;
}
