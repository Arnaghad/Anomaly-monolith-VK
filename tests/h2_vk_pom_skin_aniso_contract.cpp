#include "materials/vk_advanced_shading.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <algorithm>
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
        std::fprintf(stderr, "[FAIL] h2_vk_pom_skin_aniso_contract: %s\n", msg);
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

u32 luma_at(vulkan::vulkan_backend::captured_frame const& frame, u32 x, u32 y)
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

    auto surface = xray::pal::native_surface_handle::from_offscreen(242);
    vulkan::surface_adapter::set_surface_extent(surface, W, H);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_advanced_shading adv;
    check(adv.initialize(backend, textures, compiler), "vk_advanced_shading::initialize");

    // -------------------------------------------------------------------------
    // Part A: Enhanced 8-Step POM + 4-Step Binary Search over Anomaly *_bump / *_bump#
    // -------------------------------------------------------------------------
    {
        u32 constexpr T = 64;
        std::vector<u8> albedo_px(T * T * 4u);
        std::vector<u8> bump_px(T * T * 4u);
        std::vector<u8> bump_sharp_px(T * T * 4u);

        for (u32 y = 0; y < T; ++y)
        {
            for (u32 x = 0; x < T; ++x)
            {
                size_t const idx = (size_t(y) * T + x) * 4u;
                // High-contrast vertical stripe albedo
                bool const stripe = ((x / 8u) % 2u) == 0u;
                albedo_px[idx + 0] = stripe ? 235 : 35;
                albedo_px[idx + 1] = stripe ? 210 : 35;
                albedo_px[idx + 2] = stripe ? 180 : 40;
                albedo_px[idx + 3] = 255;

                // Anomaly *_bump (R=gloss, G=Nz, B=Ny, A=Nx) -> flat normal with moderate gloss
                bump_px[idx + 0] = 160;
                bump_px[idx + 1] = 255;
                bump_px[idx + 2] = 128;
                bump_px[idx + 3] = 128;

                // Anomaly *_bump# (RGB=128 zero error correction, A=height [0..255] sawtooth wave)
                float const phase = static_cast<float>(x) / static_cast<float>(T);
                u8 const height = static_cast<u8>(std::clamp((0.5f + 0.45f * std::sin(phase * 6.283185f * 2.0f)) * 255.0f, 0.0f, 255.0f));
                bump_sharp_px[idx + 0] = 128;
                bump_sharp_px[idx + 1] = 128;
                bump_sharp_px[idx + 2] = 128;
                bump_sharp_px[idx + 3] = height;
            }
        }

        auto albedo_tex = textures.create_rgba8_2d("pom_albedo", T, T, albedo_px.data());
        auto bump_tex = textures.create_rgba8_2d("pom_bump", T, T, bump_px.data());
        auto bump_sharp_tex = textures.create_rgba8_2d("pom_bump_sharp", T, T, bump_sharp_px.data());

        std::vector<vulkan::vk_advanced_vertex> verts = {
            {{-1.6f, -1.6f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            {{+1.6f, -1.6f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {2.0f, 1.0f}},
            {{+1.6f, +1.6f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {2.0f, 0.0f}},
            {{-1.6f, +1.6f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
        };
        std::vector<u16> idx = {0, 1, 2, 0, 2, 3};
        auto mesh = adv.upload_mesh(verts, idx);

        float view[16], proj[16];
        // Steep grazing camera angle along X so POM ray-marching produces strong parallax UV displacement
        float const eye[3] = {-2.6f, 0.0f, -1.1f};
        float const target[3] = {0.0f, 0.0f, 0.0f};
        float const up[3] = {0.0f, 1.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.0f, 1.0f, 0.1f, 50.0f);

        vulkan::vk_advanced_material_params mp;
        std::memcpy(mp.camera_pos, eye, sizeof(mp.camera_pos));
        mp.light_dir[0] = 0.0f; mp.light_dir[1] = 0.0f; mp.light_dir[2] = -1.0f;
        mp.light_intensity = 1.3f;
        mp.ambient = 0.2f;
        mp.pom_height_scale = 0.10f;
        mp.pom_steps = 8;
        mp.pom_binary_steps = 4;
        mp.anomaly_bump_packing = true;
        mp.profile = vulkan::vk_shading_profile::pom_standard;
        mp.albedo_tex = albedo_tex.handle;
        mp.bump_tex = bump_tex.handle;
        mp.bump_sharp_tex = bump_sharp_tex.handle;

        vulkan::vulkan_backend::captured_frame f_flat, f_pom;
        for (int pass = 0; pass < 2; ++pass)
        {
            mp.pom_enabled = (pass == 1);
            check(backend.begin_frame(), "begin_frame POM");
            adv.draw(mesh, view, proj, mp, W, H);
            check(backend.end_frame(), "end_frame POM");
            check(backend.present(), "present POM");
            if (pass == 0)
                f_flat = backend.capture_frame();
            else
                f_pom = backend.capture_frame();
        }

        u32 diff_pixels = 0;
        for (u32 y = H / 4; y < (3 * H) / 4; ++y)
        {
            for (u32 x = W / 4; x < (3 * W) / 4; ++x)
            {
                u8 r0, g0, b0, r1, g1, b1;
                read_rgb(f_flat, x, y, r0, g0, b0);
                read_rgb(f_pom, x, y, r1, g1, b1);
                if (std::abs(int(r0) - int(r1)) + std::abs(int(g0) - int(g1)) + std::abs(int(b0) - int(b1)) > 60)
                    ++diff_pixels;
            }
        }
        std::fprintf(stderr, "[INFO] POM vs flat displaced pixels = %u\n", diff_pixels);
        check(diff_pixels > 400, "Enhanced 8-step + binary POM shifts surface pixels at grazing view");

        adv.destroy_mesh(mesh);
        textures.destroy_texture(bump_sharp_tex.handle);
        textures.destroy_texture(bump_tex.handle);
        textures.destroy_texture(albedo_tex.handle);
    }

    // -------------------------------------------------------------------------
    // Part B: Pre-Integrated Skin SSS & Organic Mutant SSS at Terminator
    // -------------------------------------------------------------------------
    {
        // Curved half-cylinder facing -Z so x=0 is the exact terminator for L=(1,0,0)
        std::vector<vulkan::vk_advanced_vertex> verts;
        std::vector<u16> idx;
        int constexpr segs = 24;
        for (int i = 0; i <= segs; ++i)
        {
            float const u = static_cast<float>(i) / static_cast<float>(segs);
            float const theta = (u - 0.5f) * 3.14159265f;
            float const nx = std::sin(theta);
            float const nz = -std::cos(theta);
            float const x = (u - 0.5f) * 2.2f;
            float const z = (1.0f - std::cos(theta)) * 0.6f;
            verts.push_back({{x, -1.2f, z}, {nx, 0.0f, nz}, {1.0f, 0.0f, 0.0f, 1.0f}, {u, 1.0f}});
            verts.push_back({{x, +1.2f, z}, {nx, 0.0f, nz}, {1.0f, 0.0f, 0.0f, 1.0f}, {u, 0.0f}});
        }
        for (int i = 0; i < segs; ++i)
        {
            u16 a = u16(i * 2), b = u16(i * 2 + 1), c = u16((i + 1) * 2), d = u16((i + 1) * 2 + 1);
            idx.insert(idx.end(), {a, c, d, a, d, b});
        }
        auto cyl = adv.upload_mesh(verts, idx);

        float view[16], proj[16];
        float const eye[3] = {0.0f, 0.0f, -3.0f};
        float const target[3] = {0.0f, 0.0f, 0.0f};
        float const up[3] = {0.0f, 1.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.0f, 1.0f, 0.1f, 50.0f);

        vulkan::vk_advanced_material_params mp;
        std::memcpy(mp.camera_pos, eye, sizeof(mp.camera_pos));
        mp.tint[0] = mp.tint[1] = mp.tint[2] = 0.65f;
        mp.light_dir[0] = 1.0f; mp.light_dir[1] = 0.0f; mp.light_dir[2] = 0.0f;
        mp.light_intensity = 1.4f;
        mp.ambient = 0.04f;
        mp.spec_strength = 0.0f;
        mp.pom_enabled = false;
        mp.sss_strength = 0.95f;
        mp.sss_curvature = 0.75f;
        mp.sss_wrap_width = 0.55f;

        auto render_profile = [&](vulkan::vk_shading_profile prof)
        {
            mp.profile = prof;
            check(backend.begin_frame(), "begin_frame SSS");
            adv.draw(cyl, view, proj, mp, W, H);
            check(backend.end_frame(), "end_frame SSS");
            check(backend.present(), "present SSS");
            return backend.capture_frame();
        };

        auto f_std = render_profile(vulkan::vk_shading_profile::pom_standard);
        auto f_skin = render_profile(vulkan::vk_shading_profile::skin_sss);
        auto f_mutant = render_profile(vulkan::vk_shading_profile::organic_mutant_sss);

        u8 sr, sg, sb, kr, kg, kb, mr, mg, mb;
        read_rgb(f_std, W / 2, H / 2, sr, sg, sb);
        read_rgb(f_skin, W / 2, H / 2, kr, kg, kb);
        read_rgb(f_mutant, W / 2, H / 2, mr, mg, mb);
        std::fprintf(stderr, "[INFO] Terminator RGB std=(%u,%u,%u) skin=(%u,%u,%u) mutant=(%u,%u,%u)\n",
            sr, sg, sb, kr, kg, kb, mr, mg, mb);
        check(int(kr) > int(sr) + 30 && int(kr) - int(kb) > 35, "Pre-integrated skin SSS adds warm dermal scatter at terminator");
        check(int(mg) > int(sg) + 40 && int(mg) > int(mr) + 8 && int(mg) - int(mb) > 25, "Organic mutant SSS adds translucent green scatter at terminator");

        adv.destroy_mesh(cyl);
    }

    // -------------------------------------------------------------------------
    // Part C: Anisotropic GGX BRDF Directional Highlight Rotation
    // -------------------------------------------------------------------------
    {
        std::vector<vulkan::vk_advanced_vertex> verts = {
            {{-1.5f, -1.5f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
            {{+1.5f, -1.5f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
            {{+1.5f, +1.5f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
            {{-1.5f, +1.5f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
        };
        std::vector<u16> idx = {0, 1, 2, 0, 2, 3};
        auto plane = adv.upload_mesh(verts, idx);

        float view[16], proj[16];
        float const eye[3] = {0.0f, 0.0f, -2.5f};
        float const target[3] = {0.0f, 0.0f, 0.0f};
        float const up[3] = {0.0f, 1.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
        vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.0f, 1.0f, 0.1f, 50.0f);

        vulkan::vk_advanced_material_params mp;
        std::memcpy(mp.camera_pos, eye, sizeof(mp.camera_pos));
        mp.tint[0] = mp.tint[1] = mp.tint[2] = 0.02f; // isolate pure specular highlight
        mp.light_dir[0] = 0.0f; mp.light_dir[1] = 0.0f; mp.light_dir[2] = -1.0f;
        mp.light_intensity = 2.0f;
        mp.ambient = 0.0f;
        mp.pom_enabled = false;
        mp.roughness_x = 0.05f;
        mp.roughness_y = 0.65f;
        mp.f0 = 0.85f;
        mp.spec_strength = 1.5f;
        mp.profile = vulkan::vk_shading_profile::anisotropic_brdf;

        auto render_aniso = [&](float angle_rad)
        {
            mp.aniso_angle_rad = angle_rad;
            check(backend.begin_frame(), "begin_frame Aniso");
            adv.draw(plane, view, proj, mp, W, H);
            check(backend.end_frame(), "end_frame Aniso");
            check(backend.present(), "present Aniso");
            return backend.capture_frame();
        };

        auto f_vert = render_aniso(0.0f);
        auto f_horiz = render_aniso(1.5707963f);

        u32 const off = 42u;
        u32 const vert_h = luma_at(f_vert, W / 2 + off, H / 2);
        u32 const vert_v = luma_at(f_vert, W / 2, H / 2 + off);
        u32 const horz_h = luma_at(f_horiz, W / 2 + off, H / 2);
        u32 const horz_v = luma_at(f_horiz, W / 2, H / 2 + off);
        std::fprintf(stderr, "[INFO] Aniso 0deg(H=%u,V=%u) 90deg(H=%u,V=%u)\n", vert_h, vert_v, horz_h, horz_v);
        check(vert_v > vert_h + 40, "Anisotropic 0deg elongates highlight vertically (tight X, rough Y)");
        check(horz_h > horz_v + 40, "Anisotropic 90deg rotates highlight horizontally");

        adv.destroy_mesh(plane);
    }

    adv.shutdown();
    textures.shutdown();

    backend.shutdown();

    auto const perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0, "Zero live GPU allocations on shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "Zero Vulkan validation errors");

    std::fprintf(stderr, "[PASS] h2_vk_pom_skin_aniso_contract\n");
    return 0;
}
