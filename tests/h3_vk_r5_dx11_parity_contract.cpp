#include "postprocess/vk_postprocess_stack.h"
#include "postprocess/vk_taa.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vk_secondary_recorder.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_platform_surface.h"

#include <array>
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
        std::fprintf(stderr, "[FAIL] h3_vk_r5_dx11_parity_contract: %s\n", msg);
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

vulkan::gpu_level_scene build_test_level(vulkan::vulkan_backend& backend, vulkan::vk_texture_manager& textures)
{
    vulkan::gpu_level_scene level;
    // Large quad in front of camera (camera at (0, 0, -5) looking at (0, 0, 0), +Z forward in LH)
    // Clockwise winding in LH facing -Z: (-2, 2, 0), (2, 2, 0), (2, -2, 0), (-2, -2, 0)
    std::array<vulkan::scene_vertex, 4> verts{};
    auto set_v = [](vulkan::scene_vertex& v, float x, float y, float z, float nx, float ny, float nz, float u, float tv)
    {
        v.pos[0] = x; v.pos[1] = y; v.pos[2] = z;
        v.normal[0] = nx; v.normal[1] = ny; v.normal[2] = nz;
        v.uv[0] = u; v.uv[1] = tv;
        v.lmap_uv[0] = 0.5f; v.lmap_uv[1] = 0.5f;
        v.color[0] = 0.9f; v.color[1] = 0.7f; v.color[2] = 0.5f; v.color[3] = 1.0f;
        v.baked_hemi = 1.0f;
    };
    set_v(verts[0], -2.5f,  2.5f, 0.0f, -0.25f,  0.25f, -0.935f, 0.0f, 0.0f);
    set_v(verts[1],  2.5f,  2.5f, 0.0f,  0.25f,  0.25f, -0.935f, 1.0f, 0.0f);
    set_v(verts[2],  2.5f, -2.5f, 0.0f,  0.25f, -0.25f, -0.935f, 1.0f, 1.0f);
    set_v(verts[3], -2.5f, -2.5f, 0.0f, -0.25f, -0.25f, -0.935f, 0.0f, 1.0f);

    std::array<u16, 6> indices = {0, 1, 2, 0, 2, 3};

    auto vb = backend.create_buffer(rhi::buffer_type::vertex, sizeof(verts), verts.data());
    auto ib = backend.create_buffer(rhi::buffer_type::index, sizeof(indices), indices.data());
    check(vb != RHI_INVALID_HANDLE && ib != RHI_INVALID_HANDLE, "create test level VB/IB");

    level.vertex_buffers.push_back(vb);
    level.index_buffers.push_back(ib);

    vulkan::gpu_level_batch batch;
    batch.vb = vb;
    batch.ib = ib;
    batch.index_offset = 0;
    batch.index_count = 6;
    batch.vertex_offset = 0;
    batch.diffuse_tex = textures.white_texture();
    batch.lmap1_tex = textures.white_texture();
    batch.lmap2_tex = textures.white_texture();
    batch.pass = vulkan::scene_material_pass::opaque;
    batch.double_sided = false;
    batch.has_lightmap = false;
    batch.tessellation_method = 1; // TESS_PN
    batch.bbox_min[0] = -2.5f; batch.bbox_min[1] = -2.5f; batch.bbox_min[2] = -0.5f;
    batch.bbox_max[0] =  2.5f; batch.bbox_max[1] =  2.5f; batch.bbox_max[2] =  0.5f;
    level.batches.push_back(batch);
    level.opaque_batches = 1;
    return level;
}

} // namespace

int main()
{
    auto surface = xray::pal::native_surface_handle::from_offscreen(299);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    // Verify HDR10 toggle state tracking
    check(!backend.hdr10_requested(), "hdr10 initially off");
    backend.set_hdr10_enabled(true);
    check(backend.hdr10_requested(), "hdr10 requested true");
    backend.set_hdr10_enabled(false);
    check(!backend.hdr10_requested(), "hdr10 requested false");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_scene_renderer scene;
    check(scene.initialize(backend, textures, compiler), "vk_scene_renderer::initialize");
    if (backend.tessellation_supported())
        check(scene.tessellation_ready(), "PN-triangles HS/DS compiled when tessellationShader supported");

    vulkan::vk_postprocess_stack pp;
    check(pp.initialize(backend, textures, compiler), "vk_postprocess_stack::initialize");

    vulkan::vk_secondary_recorder recorder;
    check(recorder.initialize(backend), "vk_secondary_recorder::initialize");

    vulkan::gpu_level_scene level = build_test_level(backend, textures);

    // Create 4x MSAA HDR16F scene target + ping-pong postprocess targets
    vulkan::vk_render_target_pair msaa_rt, pp0, pp1;
    check(msaa_rt.create(backend, 256, 256, true, rhi::format::r16g16b16a16_float, 4), "create MSAA 4x scene RT");
    if (backend.supports_samples(rhi::format::r16g16b16a16_float, 4) && backend.supports_samples(rhi::format::d32_float, 4))
        check(msaa_rt.samples() == 4u, "MSAA 4x sample count active");
    check(pp0.create(backend, 256, 256, false, rhi::format::r16g16b16a16_float), "create pp0 RT");
    check(pp1.create(backend, 256, 256, false, rhi::format::r16g16b16a16_float), "create pp1 RT");

    vulkan::scene_camera cam;
    cam.position[0] = 0.0f; cam.position[1] = 0.0f; cam.position[2] = -5.0f;
    cam.target[0] = 0.0f;   cam.target[1] = 0.0f;   cam.target[2] = 0.0f;
    cam.up[0] = 0.0f;       cam.up[1] = 1.0f;       cam.up[2] = 0.0f;
    cam.fov_y_rad = 1.04719755f;
    cam.aspect = 1.0f;
    cam.near_plane = 0.1f;
    cam.far_plane = 100.0f;

    vulkan::scene_lighting lighting;
    lighting.sun_direction[0] = 0.0f; lighting.sun_direction[1] = -0.3f; lighting.sun_direction[2] = 0.95f;
    lighting.sun_color[0] = 1.0f;     lighting.sun_color[1] = 0.95f;     lighting.sun_color[2] = 0.85f;
    lighting.ambient_color[0] = 0.45f; lighting.ambient_color[1] = 0.45f; lighting.ambient_color[2] = 0.45f;
    lighting.enable_tessellation = true;

    vulkan::managed_texture sky_dummy;
    std::vector<vulkan::ogf_instance> empty_ogf;

    float view[16]{}, proj[16]{}, vp[16]{}, inv_vp[16]{}, inv_proj[16]{};
    vulkan::vk_scene_renderer::set_look_at_lh_vk(view, cam.position, cam.target, cam.up);
    vulkan::vk_scene_renderer::apply_camera_projection(cam, proj);
    vulkan::vk_taa_renderer::mul_mat4(proj, view, vp);
    check(vulkan::vk_taa_renderer::invert_mat4(vp, inv_vp), "invert VP");
    check(vulkan::vk_taa_renderer::invert_mat4(proj, inv_proj), "invert proj");

    // -------------------------------------------------------------------------
    // Frame 1: Direct MSAA 4x render + PN-Triangles tessellation + HDR10 combine2 (SDR fallback)
    // -------------------------------------------------------------------------
    check(backend.begin_frame(), "begin_frame #1");
    backend.end_render_pass();

    msaa_rt.begin_pass(0.02f, 0.02f, 0.05f, 1.0f);
    scene.render_direct(cam, lighting, sky_dummy, sky_dummy, &level, empty_ogf);
    msaa_rt.end_pass_for_sampling();

    backend.begin_presentation_pass(false);
    vulkan::vk_r4_combine2_params c2;
    c2.hdr10_enabled = true;
    c2.hdr10_st2084_output = false;
    c2.hdr10_tonemapper = 0; // ACES Narkowicz
    c2.hdr10_exposure = 1.2f;
    c2.hdr10_gamma = 1.0f;
    pp.render_r4_combine2(msaa_rt.color_handle(), RHI_INVALID_HANDLE, c2, 256, 256, RHI_INVALID_HANDLE, msaa_rt.depth_handle());
    check(backend.end_frame(), "end_frame #1");
    check(backend.present(), "present #1");

    auto f1 = backend.capture_frame();
    check(f1.width == 256 && f1.height == 256, "capture #1 dimensions");
    u8 cr = 0, cg = 0, cb = 0;
    read_rgb(f1, 128, 128, cr, cg, cb);
    check(cr > 60 && cg > 50 && cb > 40, "Frame 1: MSAA + PN-triangles tessellation + HDR10 combine2 rendered lit center pixel");

    // -------------------------------------------------------------------------
    // Frame 2: Secondary-recorded MSAA + Tessellation -> preserve -> resolve ->
    //          Phase 3 postprocess chain (volumetric lights, smoke, sunshafts, mblur, DoF) ->
    //          HDR10 ST.2084 PQ output (Rec.2020 + AgX)
    // -------------------------------------------------------------------------
    check(backend.begin_frame(), "begin_frame #2");
    backend.end_render_pass();

    msaa_rt.begin_pass_secondary(0.02f, 0.02f, 0.05f, 1.0f);
    std::array<std::vector<vulkan::secondary_draw_cmd>, vulkan::vk_secondary_recorder::BUCKET_COUNT> buckets;
    scene.build_frame_buckets(cam, lighting, sky_dummy, sky_dummy, &level, empty_ogf, buckets);
    auto const inh = vulkan::secondary_pass_inheritance::from_backend(backend);
    std::vector<VkCommandBuffer> sec_cmds;
    recorder.record_buckets_parallel(backend, inh, buckets, sec_cmds);
    backend.execute_secondary_commands(sec_cmds);
    backend.end_render_pass();

    msaa_rt.begin_pass_preserve();
    msaa_rt.end_pass_for_sampling();

    // Volumetric lights
    vulkan::vk_volumetric_light_item vlight;
    vlight.position[0] = 0.0f; vlight.position[1] = 0.0f; vlight.position[2] = -2.0f;
    vlight.range = 6.0f;
    vlight.color[0] = 1.0f; vlight.color[1] = 0.8f; vlight.color[2] = 0.5f;
    vlight.type = 1;
    vlight.intensity = 1.2f;
    vulkan::vk_volumetric_lights_params vlp;
    std::copy_n(inv_vp, 16, vlp.inv_view_proj);
    std::copy_n(cam.position, 3, vlp.camera_pos);
    vlp.global_intensity = 1.0f;
    vlp.fog_far = 80.0f;
    vlp.lights = &vlight;
    vlp.light_count = 1;
    pp0.begin_pass();
    pp.render_volumetric_lights(msaa_rt.color_handle(), msaa_rt.depth_handle(), vlp, 256, 256);
    pp0.end_pass_for_sampling();

    // Volumetric smoke
    vulkan::vk_volumetric_smoke_box sbox;
    sbox.center[0] = 0.0f; sbox.center[1] = 0.0f; sbox.center[2] = -2.5f;
    sbox.radius = 2.0f;
    sbox.half_extents[0] = 1.5f; sbox.half_extents[1] = 1.5f; sbox.half_extents[2] = 1.5f;
    sbox.density = 0.5f;
    vulkan::vk_volumetric_smoke_params vsp;
    std::copy_n(inv_vp, 16, vsp.inv_view_proj);
    std::copy_n(cam.position, 3, vsp.camera_pos);
    vsp.time = 1.5f;
    vsp.fog_far = 80.0f;
    vsp.boxes = &sbox;
    vsp.box_count = 1;
    pp1.begin_pass();
    pp.render_volumetric_smoke(pp0.color_handle(), msaa_rt.depth_handle(), vsp, 256, 256);
    pp1.end_pass_for_sampling();

    // Sunshafts
    vulkan::vk_sunshafts_params ssp;
    ssp.sun_screen_uv[0] = 0.5f; ssp.sun_screen_uv[1] = 0.5f;
    ssp.sun_visibility = 1.0f;
    ssp.intensity = 0.7f;
    ssp.mode = 3; // combined
    ssp.quality = 2;
    std::copy_n(inv_proj, 16, ssp.inv_projection);
    pp0.begin_pass();
    pp.render_sunshafts(pp1.color_handle(), msaa_rt.depth_handle(), ssp, 256, 256);
    pp0.end_pass_for_sampling();

    // Motion blur
    vulkan::vk_mblur_params mbp;
    std::copy_n(inv_vp, 16, mbp.inv_view_proj);
    std::copy_n(vp, 16, mbp.prev_view_proj);
    mbp.intensity = 0.4f;
    mbp.sample_count = 8;
    pp1.begin_pass();
    pp.render_motion_blur(pp0.color_handle(), msaa_rt.depth_handle(), mbp, 256, 256);
    pp1.end_pass_for_sampling();

    // Depth of Field
    vulkan::vk_dof_params dofp;
    dofp.near_dist = 0.5f; dofp.focus_dist = 5.0f; dofp.far_dist = 30.0f; dofp.sky_dist = 60.0f;
    dofp.kernel_radius = 0.5f;
    std::copy_n(inv_proj, 16, dofp.inv_projection);
    pp0.begin_pass();
    pp.render_dof(pp1.color_handle(), msaa_rt.depth_handle(), dofp, 256, 256);
    pp0.end_pass_for_sampling();

    // Exercise all 9 HDR10 tonemappers + ST.2084 PQ encoding in Rec.2020
    backend.begin_presentation_pass(false);
    for (int tm = 0; tm <= 8; ++tm)
    {
        c2.hdr10_enabled = true;
        c2.hdr10_st2084_output = true;
        c2.hdr10_tonemapper = tm;
        c2.hdr10_colorspace = tm % 3;
        c2.hdr10_whitepoint_nits = 600.0f;
        pp.render_r4_combine2(pp0.color_handle(), RHI_INVALID_HANDLE, c2, 256, 256, RHI_INVALID_HANDLE, msaa_rt.depth_handle());
    }
    check(backend.end_frame(), "end_frame #2");
    check(backend.present(), "present #2");

    auto f2 = backend.capture_frame();
    read_rgb(f2, 128, 128, cr, cg, cb);
    check(cr > 30 && cg > 30 && cb > 30, "Frame 2: Full Phase 3 + Phase 4 MSAA/Tess/HDR10 PQ pipeline produced valid pixels");

    u32 const active_samples = msaa_rt.samples();
    bool const tess_ok = scene.tessellation_ready();
    scene.destroy_level(level);
    msaa_rt.destroy();
    pp0.destroy();
    pp1.destroy();
    recorder.shutdown();
    pp.shutdown();
    scene.shutdown();
    textures.shutdown();
    backend.shutdown();

    std::printf("[PASS] h3_vk_r5_dx11_parity_contract (msaa=%u, tess=%d)\n",
        active_samples, tess_ok ? 1 : 0);
    return 0;
}
