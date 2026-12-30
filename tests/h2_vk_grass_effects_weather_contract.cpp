#include "effects/vk_detail_grass.h"
#include "effects/grass_window.h"
#include "effects/vk_environment_weather.h"
#include "effects/vk_particles_wallmarks.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <array>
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
        std::fprintf(stderr, "[FAIL] h2_vk_grass_effects_weather_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

std::vector<u8> build_synthetic_details_blob(u32 version)
{
    auto append_chunk = [](std::vector<u8>& dst, u32 id, void const* payload, size_t sz)
    {
        u32 const s = static_cast<u32>(sz);
        auto* pid = reinterpret_cast<u8 const*>(&id);
        auto* psz = reinterpret_cast<u8 const*>(&s);
        dst.insert(dst.end(), pid, pid + 4);
        dst.insert(dst.end(), psz, psz + 4);
        if (sz > 0)
        {
            auto const* p = static_cast<u8 const*>(payload);
            dst.insert(dst.end(), p, p + sz);
        }
    };

#pragma pack(push, 1)
    struct hdr_bin { u32 version, object_count; int offs_x, offs_z; u32 size_x, size_z; };
    struct slot_v3 { u32 y_base:12, y_height:8, id0:6, id1:6, id2:6, id3:6, c_dir:4, c_hemi:4, c_r:4, c_g:4, c_b:4; u16 palette[4]; };
    struct slot_v4 { u32 id0:14, id1:14, c_dir:4; u32 id2:14, id3:14, c_hemi:4; u32 y_base:12, y_height:8, c_r:4, c_g:4, c_b:4; u16 palette[4]; };
#pragma pack(pop)

    std::vector<u8> root;
    hdr_bin h = {version, 1, 0, 0, 1, 1};
    append_chunk(root, 0, &h, sizeof(h));

    // Chunk 1: 1 .dm object
    std::vector<u8> dm;
    std::string const sh = "flora\\detail";
    std::string const tx = "detail\\detail_grass";
    dm.insert(dm.end(), sh.c_str(), sh.c_str() + sh.size() + 1);
    dm.insert(dm.end(), tx.c_str(), tx.c_str() + tx.size() + 1);
    u32 const flags = 0, vc = 3, ic = 3;
    float const min_s = version == 3 ? 1.5f : 0.8f;
    float const max_s = version == 3 ? 1.49f : 1.2f;
    auto push_pod = [&](auto const& v) { auto* p = reinterpret_cast<u8 const*>(&v); dm.insert(dm.end(), p, p + sizeof(v)); };
    push_pod(flags); push_pod(min_s); push_pod(max_s); push_pod(vc); push_pod(ic);
    vulkan::detail_vertex_in const verts[3] = {{0,0,0,0,0}, {1,1,0,1,0}, {1,0,0,1,1}};
    u16 const idx[3] = {0, 1, 2};
    dm.insert(dm.end(), reinterpret_cast<u8 const*>(verts), reinterpret_cast<u8 const*>(verts) + sizeof(verts));
    dm.insert(dm.end(), reinterpret_cast<u8 const*>(idx), reinterpret_cast<u8 const*>(idx) + sizeof(idx));

    std::vector<u8> objs;
    append_chunk(objs, 0, dm.data(), dm.size());
    append_chunk(root, 1, objs.data(), objs.size());

    if (version == 3)
    {
        slot_v3 s = {};
        s.y_base = 1000; s.y_height = 5;
        s.id0 = 0; s.id1 = 0x3f; s.id2 = 0x3f; s.id3 = 0x3f;
        s.c_r = 4; s.c_g = 15; s.c_b = 4; s.c_hemi = 12;
        s.palette[0] = 0xffffu;
        append_chunk(root, 2, &s, sizeof(s));
    }
    else
    {
        slot_v4 s = {};
        s.y_base = 1000; s.y_height = 5;
        s.id0 = 0; s.id1 = 0x3fff; s.id2 = 0x3fff; s.id3 = 0x3fff;
        s.c_r = 4; s.c_g = 15; s.c_b = 4; s.c_hemi = 12;
        s.palette[0] = 0xffffu;
        append_chunk(root, 2, &s, sizeof(s));
    }
    return root;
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
    // Cross both sides of a dense patch in quarter-metre camera steps.
    {
        vulkan::grass_window window;
        float eye[3] = {};
        float coverage = 70.0f;
        auto rebuild = [&](float radius) { return std::min(coverage, radius + window.max_travel); };
        check(window.update(eye, 0.46f, 1.f, 150.f, rebuild) && window.visible_radius == 60.f,
            "capped grass reserves camera travel");
        for (int i = 1; i <= 90; ++i)
        {
            float const previous = window.visible_radius;
            eye[0] += 0.25f;
            coverage = i <= 41 ? 60.f : 70.f;
            bool const refreshed = window.update(eye, 0.46f, 1.f, 150.f, rebuild);
            check(refreshed == (i % 41 == 0), "grass cache only recenters beyond the guard band");
            check(std::abs(previous - window.visible_radius) <= 0.25f, "no fade jump on grass recenter");
            check(window.visible_radius + eye[0] - window.center[0] <= window.coverage,
                "camera fade stays inside the cached grass disk");
            if (i == 80)
                check(window.visible_radius == 50.f, "fade follows reduced grass budget");
        }
        check(window.visible_radius > 50.f, "grass range recovers in sparse areas");
        coverage = 110.f;
        check(window.update(eye, 0.55f, 1.f, 100.f, rebuild) && window.visible_radius == 100.f,
            "uncapped grass keeps the configured draw radius");
        eye[2] += 10.f;
        check(!window.update(eye, 0.55f, 1.f, 100.f, rebuild) && window.visible_radius == 100.f,
            "default preset has enough cached grass at the edge of the travel limit");
        check(!window.update(eye, 0.55f, 1.f, 100.f, rebuild) && window.visible_radius == 100.f,
            "stationary camera leaves the grass window unchanged");
        coverage = 8.f;
        check(window.update(eye, 0.04f, 1.f, 10.f, rebuild) && window.visible_radius < 8.f,
            "small dense window does not force a twelve metre minimum");
        eye[2] += 2.f;
        check(window.update(eye, 0.04f, 1.f, 10.f, rebuild), "short window refreshes before leaving cached grass");
        check(window.update(eye, 0.04f, 1.f, 0.f, [](float) { return 0.f; }) && window.visible_radius == 0.f,
            "zero radius disables grass");
        eye[0] += 20.f;
        check(!window.update(eye, 0.04f, 1.f, 0.f, rebuild) && window.visible_radius == 0.f,
            "moving with grass disabled does not rebuild the cache");
    }

    // 1. Verify BOTH DETAIL_VERSION_3 & DETAIL_VERSION_4 level.details parsing
    for (u32 ver : {3u, 4u})
    {
        auto const blob = build_synthetic_details_blob(ver);
        vulkan::grass_level_data gd;
        check(vulkan::parse_level_details_bytes(blob.data(), blob.size(), gd), "parse level.details v3/v4");
        check(gd.version == ver && gd.models.size() == 1 && gd.slots.size() == 1,
            "level.details retains model id and occupied slot");
        check(std::abs(gd.slots[0].y_height - 0.5f) < 0.0001f, "slot uses quantized height from level.details");
        std::vector<vulkan::grass_instance_desc> instances;
        vulkan::scatter_grass_slot(gd.slots[0], gd.models, 1.0f, 1.0f, instances);
        check(instances.size() == 4 && instances[0].model_id == 0 && instances[0].pos_scale[0] < 1.0f
                && instances[1].pos_scale[0] > 1.0f, "palette scatter selects the real model across the slot");
        check(instances[0].pos_scale[3] >= gd.models[0].min_scale * 0.5f
                && instances[0].pos_scale[3] <= gd.models[0].max_scale * 0.9f,
            "instance scale uses the detail model range");
    }

    // 2. Verify 24h dynamic weather cycle & midnight wrap-around
    vulkan::vk_weather_cycle weather;
    auto const noon = weather.evaluate(12.0f);
    auto const night_wrap = weather.evaluate(22.0f);
    check(noon.sun_color[0] > 0.9f && noon.rain_density < 0.05f, "noon preset bright and dry");
    check(night_wrap.rain_density > 0.4f && night_wrap.sky0_name == "sky_sunset" && night_wrap.sky1_name == "sky_storm_night",
        "evening->midnight wrap-around blends storm_night");
    weather.step_environment(0.0f, 2.0f);
    check(weather.wetness() > 0.1f, "rain increases surface wetness");
    weather.trigger_thunderbolt(1.0f);

    // 3. Initialize Vulkan 1.4 systems
    auto surface = xray::pal::native_surface_handle::from_offscreen(202);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_detail_grass grass;
    check(grass.initialize(backend, textures, compiler), "vk_detail_grass::initialize");

    vulkan::vk_effects_renderer fx;
    check(fx.initialize(backend, textures, compiler), "vk_effects_renderer::initialize");

    // Both triangles sample the opaque upper left texel in the detail atlas.
    u8 const atlas_pixels[] = {255,255,255,255, 255,0,0,0, 255,0,0,0, 255,0,0,0};
    auto const atlas = textures.create_rgba8_2d("detail_atlas", 2, 2, atlas_pixels);
    vulkan::detail_model_data model;
    model.vertices = {{-0.5f, 1, 0, 0.24f, 0.24f}, {0.5f, 1, 0, 0.26f, 0.24f},
        {0.5f, 0, 0, 0.26f, 0.26f}, {-0.5f, 0, 0, 0.24f, 0.26f}};
    model.indices = {0, 1, 2, 0, 2, 3};
    grass.set_models({model}, {atlas.handle});

    // 2 grass blades on left: blade #0 within cull distance -> visible green; blade #1 far beyond max_distance -> culled!
    vulkan::grass_instance_desc visible_blade;
    visible_blade.pos_scale[0] = -1.6f; visible_blade.pos_scale[1] = -0.6f; visible_blade.pos_scale[2] = 0.0f; visible_blade.pos_scale[3] = 1.6f;
    visible_blade.color_hemi[0] = 0.0f; visible_blade.color_hemi[1] = 1.0f; visible_blade.color_hemi[2] = 0.0f; visible_blade.color_hemi[3] = 1.0f;
    visible_blade.wind_phase[2] = 1.0f; visible_blade.wind_phase[3] = 1.0f;
    visible_blade.model_id = 0;

    vulkan::grass_instance_desc culled_blade = visible_blade;
    culled_blade.pos_scale[2] = 500.0f; // outside 50m cull radius!
    grass.upload_instances({visible_blade, culled_blade});
    check(grass.model_count() == 1 && grass.vertex_count() == 12, "grass expands the indexed detail models");

    // Dynamic NPC bone-attached red wallmark + static blue wallmark + yellow particle
    vulkan::vk_wallmark_system wallmarks;
    float const blue_c[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float const red_c[4]  = {1.0f, 0.0f, 0.0f, 1.0f};
    float const nrm[3]    = {0.0f, 0.0f, -1.0f};
    float const static_p[3] = {0.0f, 0.0f, 0.0f};
    float const local_p[3]  = {0.0f, 0.0f, 0.0f};
    wallmarks.add_static_wallmark(static_p, nrm, 0.5f, blue_c);
    wallmarks.add_npc_bone_wallmark(42, 0, local_p, nrm, 0.55f, red_c);

    // Move NPC entity 42 bone #0 to (+1.6, 0.0, 0.0) -> red decal must appear on right side of screen!
    std::array<float, 16> npc_bone = {};
    std::memset(npc_bone.data(), 0, 64);
    npc_bone[0] = npc_bone[5] = npc_bone[10] = npc_bone[15] = 1.0f;
    npc_bone[3] = 1.6f;
    wallmarks.update_npc_bones(42, {npc_bone});
    check(std::abs(wallmarks.decals()[1].position[0] - 1.6f) < 1e-4f, "NPC bone wallmark followed bone world matrix");

    vulkan::vk_particle_system particles;
    vulkan::vk_particle pt;
    pt.position[0] = 0.0f; pt.position[1] = 1.4f; pt.position[2] = 0.0f;
    pt.color[0] = 1.0f; pt.color[1] = 1.0f; pt.color[2] = 0.0f; pt.color[3] = 1.0f;
    pt.size = 1.0f;
    particles.spawn(pt);

    vulkan::scene_camera cam;
    cam.position[0] = 0.0f; cam.position[1] = 0.0f; cam.position[2] = -5.0f;
    cam.target[0] = 0.0f; cam.target[1] = 0.0f; cam.target[2] = 0.0f;

    vulkan::scene_lighting light;
    light.sun_color[0] = light.sun_color[1] = light.sun_color[2] = 1.0f;
    light.ambient_color[0] = light.ambient_color[1] = light.ambient_color[2] = 0.25f;

    vulkan::vk_weather_effects_renderer weather_fx;
    auto const storm = weather.evaluate(0.0f);

    backend.clear_render_target(rhi::format::b8g8r8a8_unorm, 0.0f, 0.0f, 0.0f, 1.0f);
    check(backend.begin_frame(), "begin_frame");

    // Compute dispatch MUST run outside render pass before vertex draw!
    backend.end_render_pass();
    grass.dispatch_cull_and_wind(cam.position, 50.0f, 0.5f, 0.0f);
    backend.begin_presentation_pass(false);

    grass.render(cam, light);
    wallmarks.render(fx, cam);
    particles.render(fx, cam);
    weather_fx.render_rain(fx, cam, storm, 0.25f);
    float const bstart[3] = {-1.8f, 2.2f, 2.0f};
    float const bend[3]   = {-1.4f, 0.8f, 2.0f};
    weather_fx.render_thunderbolt(fx, cam, bstart, bend, weather.thunder_flash());
    weather_fx.render_lens_flare(fx, cam, storm);

    check(backend.end_frame(), "end_frame");
    check(backend.present(), "present");

    auto frame = backend.capture_frame();
    u8 r = 0, g = 0, b = 0;

    // Left blade (~x=55, y=128): compute-expanded green grass blade
    read_rgb(frame, 55, 128, r, g, b);
    check(g > 180 && r < 40 && b < 40, "grass samples the model's opaque atlas UV region");

    // Center (x=128, y=128): static blue wallmark
    read_rgb(frame, 128, 128, r, g, b);
    check(b > 180 && r < 40 && g < 40, "static wallmark rendered blue");

    // Right (x=200, y=128): NPC bone-attached red wallmark
    read_rgb(frame, 200, 128, r, g, b);
    check(r > 180 && g < 40 && b < 40, "dynamic NPC bone wallmark rendered red at bone transform");

    // Top center (x=128, y=64): yellow additive particle
    read_rgb(frame, 128, 64, r, g, b);
    check(r > 180 && g > 180 && b < 60, "additive particle rendered yellow");

    // A first-person casing shares its emitter position with the weapon,
    // even when an NPC uses the same sprite with a much wider world FOV.
    {
        auto world = cam;
        world.position[2] = 0.f;
        world.target[2] = 1.f;
        world.aspect = 16.f / 9.f;
        world.fov_y_rad = 1.74532925f; // 100 degrees
        float weapon_proj[16];
        vulkan::vk_scene_renderer::set_perspective_lh_vk(weapon_proj, 0.6518805f, world.aspect, 0.01f, 50.f);
        auto const hud = vulkan::hud_particle_camera(world, weapon_proj);
        vulkan::vk_particle_system shell;
        pt.position[0] = 0.12f;
        pt.position[1] = -0.06f;
        pt.position[2] = 0.5f;
        pt.size = 0.035f;
        shell.spawn(pt);
        check(backend.begin_frame(), "begin HUD particle frame");
        shell.render(fx, world);
        shell.render(fx, hud);
        check(backend.end_frame() && backend.present(), "present HUD particle frame");
        auto const shot = backend.capture_frame();
        read_rgb(shot, 142, 141, r, g, b);
        check(r > 180 && g > 180 && b < 60, "world casing keeps scene projection");
        read_rgb(shot, 179, 173, r, g, b);
        check(r > 180 && g > 180 && b < 60, "first-person casing projects at the HUD ejection port");

        world.jitter_x = 0.002f;
        world.jitter_y = -0.003f;
        float scene_proj[16], shell_proj[16];
        vulkan::vk_scene_renderer::apply_camera_projection(world, scene_proj);
        vulkan::vk_scene_renderer::apply_camera_projection(vulkan::hud_particle_camera(world, weapon_proj), shell_proj);
        for (int i = 0; i < 16; ++i)
            check(std::abs(shell_proj[i] - ((i == 0 || i == 5) ? weapon_proj[i] : scene_proj[i])) < 1e-5f,
                "HUD particles preserve scene depth and TAA jitter for soft blending");
    }

    // A blade crosses a thin roof at y=0. Only its underground pixels
    // inside the footprint should disappear, even with a camera outside.
    auto render_grass = [&]()
    {
        check(backend.begin_frame(), "begin grass frame");
        backend.end_render_pass();
        grass.dispatch_cull_and_wind(cam.position, 50.0f, 0.5f, 0.0f);
        backend.begin_presentation_pass(false);
        grass.render(cam, light);
        check(backend.end_frame() && backend.present(), "present grass frame");
        return backend.capture_frame();
    };
    light.grass_exclusion = {{-1.6f, -0.505f, 0.f}, {0.4f, 0.5f, 1.f}};
    auto const roof = render_grass();
    read_rgb(roof, 55, 140, r, g, b);
    check(g < 40, "submerged roots clipped under roof");
    read_rgb(roof, 55, 116, r, g, b);
    check(g > 180, "above-ground blade stays visible");
    read_rgb(roof, 84, 140, r, g, b);
    check(g > 180, "blade outside roof stays visible");
    light.grass_exclusion = {};
    auto const outside = render_grass();
    read_rgb(outside, 55, 140, r, g, b);
    check(g > 180, "zero extents restore unmodified grass");

    // Both models share one compute workgroup but occupy separate indirect draws.
    grass.set_models({model, model}, {atlas.handle, atlas.handle});
    auto blue_blade = visible_blade;
    blue_blade.model_id = 1;
    blue_blade.pos_scale[0] = 1.6f;
    blue_blade.color_hemi[1] = 0.0f;
    blue_blade.color_hemi[2] = 1.0f;
    auto other_blue_blade = blue_blade;
    other_blue_blade.pos_scale[0] = 2.3f;
    grass.upload_instances({visible_blade, culled_blade, blue_blade, other_blue_blade});
    for (int i = 0; i < 3; ++i)
    {
        auto const mixed = render_grass();
        read_rgb(mixed, 55, 128, r, g, b);
        check(g > 180 && b < 40, "mixed grass workgroup keeps the first model visible");
        read_rgb(mixed, 200, 128, r, g, b);
        check(b > 180 && g < 40, "mixed grass workgroup keeps the second model visible");
    }

    // Dynamic local lights (point anomalies, campfires, and spotlights) must illuminate grass blades.
    {
        auto const saved_light = light;
        light = {};
        light.exposure = 1.0f;
        light.ambient_color[0] = light.ambient_color[1] = light.ambient_color[2] = 0.02f;
        light.sun_color[0] = light.sun_color[1] = light.sun_color[2] = 0.0f;
        light.hemi_color[0] = light.hemi_color[1] = light.hemi_color[2] = 0.0f;

        auto const dark_base = render_grass();
        u8 base_r = 0, base_g = 0, base_b = 0;
        read_rgb(dark_base, 55, 128, base_r, base_g, base_b);
        check(base_g < 40, "grass stays dark without dynamic lights");

        vulkan::scene_dynamic_light anomaly_pt;
        anomaly_pt.type = 1u;
        anomaly_pt.position[0] = -0.1f;
        anomaly_pt.position[1] = 0.2f;
        anomaly_pt.position[2] = 0.0f;
        anomaly_pt.color[0] = 0.6f;
        anomaly_pt.color[1] = 1.2f;
        anomaly_pt.color[2] = 2.0f;
        anomaly_pt.range = 8.0f;
        light.dynamic_lights = {anomaly_pt};
        auto const lit_pt = render_grass();
        read_rgb(lit_pt, 55, 128, r, g, b);
        check(g > base_g + 40, "point light horizontally beside grass illuminates blade");

        vulkan::scene_dynamic_light spot_away = anomaly_pt;
        spot_away.type = 2u;
        spot_away.cone_rad = 0.5f;
        spot_away.color[0] = 0.6f;
        spot_away.color[1] = 1.8f;
        spot_away.color[2] = 0.6f;
        spot_away.direction[0] = 1.0f;
        spot_away.direction[1] = 0.0f;
        spot_away.direction[2] = 0.0f;
        light.dynamic_lights = {spot_away};
        auto const dark_spot = render_grass();
        read_rgb(dark_spot, 55, 128, r, g, b);
        check(g < 40, "spotlight pointing away leaves grass blade dark");

        vulkan::scene_dynamic_light spot_on = spot_away;
        spot_on.direction[0] = -1.0f;
        light.dynamic_lights = {spot_on};
        auto const lit_spot = render_grass();
        read_rgb(lit_spot, 55, 128, r, g, b);
        check(g > base_g + 40, "spotlight pointing at grass illuminates blade");

        light = saved_light;
    }

    // Verify MUL_2X textured wallmark (e.g. DXT3 blood drop with rgb=123/255, alpha=0 outside drop)
    // leaves outer transparent corners at neutral background (no dark square halo) while tinting center.
    std::vector<u8> blood_tex_pixels(16 * 16 * 4, 0);
    for (u32 y = 0; y < 16; ++y)
    {
        for (u32 x = 0; x < 16; ++x)
        {
            size_t const i = (size_t(y) * 16u + x) * 4u;
            bool const in_drop = (x >= 6 && x <= 9 && y >= 6 && y <= 9);
            blood_tex_pixels[i + 0] = in_drop ? 110 : 123;
            blood_tex_pixels[i + 1] = in_drop ? 2 : 123;
            blood_tex_pixels[i + 2] = in_drop ? 2 : 123;
            blood_tex_pixels[i + 3] = in_drop ? 255 : 0;
        }
    }
    auto const blood_tex = textures.create_rgba8_2d("wm_blood_drop_test", 16, 16, blood_tex_pixels.data());
    wallmarks.clear();
    float const white_c[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    wallmarks.add_static_wallmark(static_p, nrm, 1.2f, white_c, blood_tex.handle, 30.0f, 0.0f, true);

    backend.clear_render_target(rhi::format::b8g8r8a8_unorm, 0.214f, 0.214f, 0.214f, 1.0f);
    check(backend.begin_frame(), "begin_frame #2 (MUL_2X wallmark)");
    wallmarks.render(fx, cam);
    check(backend.end_frame() && backend.present(), "present #2 (MUL_2X wallmark)");
    auto const frame2 = backend.capture_frame();
    read_rgb(frame2, 128, 128, r, g, b);
    check(r > 100 && r < 140 && g < 30 && b < 30, "MUL_2X blood wallmark center renders dark red drop");
    read_rgb(frame2, 100, 100, r, g, b);
    check(r >= 122 && r <= 134 && g >= 122 && g <= 134 && b >= 122 && b <= 134,
        "MUL_2X blood wallmark transparent corner has no dark square halo");

    // Regression: stale/truncated 32-bit handle (generation stripped to 0) must fall back cleanly instead of throwing.
    check(blood_tex.handle > 0xFFFFFFFFull, "texture handle encodes generation in upper 32 bits");
    auto const truncated_tex = static_cast<rhi::rhi_texture_handle>(static_cast<u32>(blood_tex.handle));
    wallmarks.clear();
    wallmarks.add_static_wallmark(static_p, nrm, 0.8f, white_c, truncated_tex, 30.0f, 0.0f, true);
    check(backend.begin_frame(), "begin_frame #3 (truncated wallmark handle fallback)");
    wallmarks.render(fx, cam);
    check(backend.end_frame() && backend.present(), "present #3 (truncated wallmark handle fallback)");

    fx.shutdown();
    grass.shutdown();
    textures.shutdown();
    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0,
        "zero live Vulkan device allocations after H2.3 effects/grass shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_vk_grass_effects_weather_contract\n");
    return 0;
}
