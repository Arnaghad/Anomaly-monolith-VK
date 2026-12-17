#include "materials/vk_material_library.h"
#include "pal/os.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_level_loader.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h2_vk_materials_blenders_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void set_process_env(char const* name, std::string const& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}

std::vector<u8> build_synthetic_shaders_xr()
{
#pragma pack(push, 4)
    struct blender_bin
    {
        u64 cls;
        char name[128];
        char computer[32];
        u32 time;
        u16 version;
    };
#pragma pack(pop)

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

    std::vector<u8> blenders;
    blender_bin b0 = {};
    b0.cls = 1;
    std::snprintf(b0.name, sizeof(b0.name), "def_shaders\\def_aref_test");
    b0.version = 1;
    append_chunk(blenders, 0, &b0, sizeof(b0));

    blender_bin b1 = {};
    b1.cls = 2;
    std::snprintf(b1.name, sizeof(b1.name), "effects\\flame_custom");
    b1.version = 1;
    append_chunk(blenders, 1, &b1, sizeof(b1));

    std::vector<u8> root;
    append_chunk(root, 2, blenders.data(), blenders.size());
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
    auto const unique_stamp = std::to_string(xray::pal::current_process_id()) + "_"
        + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path const cache_dir = std::filesystem::temp_directory_path() / ("monolith_h23_mat_cache_" + unique_stamp);
    struct cleanup_guard
    {
        std::filesystem::path dir;
        ~cleanup_guard()
        {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } guard{cache_dir};
    std::filesystem::create_directories(cache_dir);
    set_process_env("XRAY_SHADER_CACHE_DIR", cache_dir.string());

    auto surface = xray::pal::native_surface_handle::from_offscreen(201);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    // 1. Cold shader warmup
    {
        rhi::shader_compiler cold_compiler;
        vulkan::vk_material_library cold_lib;
        check(cold_lib.initialize(backend, cold_compiler), "cold vk_material_library::initialize");
        check(cold_lib.library_stats().shader_variants_compiled == 4, "cold compiled 4 base material shader stages");
        cold_lib.shutdown();
    }

    // 2. Warm cache hit check
    rhi::shader_compiler compiler;
    vulkan::vk_material_library materials;
    check(materials.initialize(backend, compiler), "warm vk_material_library::initialize");
    auto const warm_stats = materials.library_stats();
    check(warm_stats.shader_variants_compiled == 4 && warm_stats.shader_cache_hits == 4,
        "100% XSPV disk cache hit rate after warmup");

    // 3. Parse synthetic shaders.xr + real Anomaly .s scripts
    auto const xr_bytes = build_synthetic_shaders_xr();
    check(materials.parse_shaders_xr_bytes(xr_bytes.data(), xr_bytes.size()), "parse shaders.xr");
    auto const* mat_aref = materials.resolve("def_shaders/def_aref_test");
    auto const* mat_fx = materials.resolve("effects/flame_custom");
    check(mat_aref && mat_aref->desc.alpha_test, "shaders.xr mapped def_aref_test to alpha_test");
    check(mat_fx && mat_fx->desc.blend_enable && mat_fx->desc.dst_blend == rhi::blend::one,
        "shaders.xr mapped flame_custom to additive FX");

    std::filesystem::path const real_s = "/home/hturuta/Stalker/anomaly-monolith-vk/gamedata/shaders/r3/effects_sun.s";
    if (std::filesystem::exists(real_s))
    {
        check(materials.load_shader_script_file("effects/sun_real", real_s), "parse real Anomaly effects_sun.s");
        auto const* mat_sun = materials.resolve("effects/sun_real");
        check(mat_sun && mat_sun->desc.blend_enable && mat_sun->desc.dst_blend == rhi::blend::one && !mat_sun->desc.depth_write,
            "effects_sun.s mapped additive blend + zb(true, false)");
    }

    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    // Checkerboard texture: top-left/bottom-right transparent (alpha=0), others opaque green (alpha=255)
    std::vector<u8> checker(4 * 4 * 4, 0);
    for (u32 y = 0; y < 4; ++y)
    {
        for (u32 x = 0; x < 4; ++x)
        {
            bool const opaque = (x < 2);
            size_t idx = (y * 4 + x) * 4;
            checker[idx + 0] = 0;
            checker[idx + 1] = opaque ? 240 : 0;
            checker[idx + 2] = 0;
            checker[idx + 3] = opaque ? 255 : 0;
        }
    }
    auto aref_tex = textures.create_rgba8_2d("aref_checker", 4, 4, checker.data());

    // Render left alpha-tested quad + right additive quad
    std::array<vulkan::scene_vertex, 6> const left_quad = {{
        {-2.0f, +1.0f, 0.0f, 0, 0, -1, 0.0f, 0.0f, 0, 0, {1, 1, 1, 1}},
        {-0.2f, +1.0f, 0.0f, 0, 0, -1, 1.0f, 0.0f, 0, 0, {1, 1, 1, 1}},
        {-0.2f, -1.0f, 0.0f, 0, 0, -1, 1.0f, 1.0f, 0, 0, {1, 1, 1, 1}},
        {-2.0f, +1.0f, 0.0f, 0, 0, -1, 0.0f, 0.0f, 0, 0, {1, 1, 1, 1}},
        {-0.2f, -1.0f, 0.0f, 0, 0, -1, 1.0f, 1.0f, 0, 0, {1, 1, 1, 1}},
        {-2.0f, -1.0f, 0.0f, 0, 0, -1, 0.0f, 1.0f, 0, 0, {1, 1, 1, 1}}
    }};
    std::array<vulkan::scene_vertex, 6> const right_quad = {{
        {0.2f, +1.0f, 0.0f, 0, 0, -1, 0.0f, 0.0f, 0, 0, {1, 0, 0, 1}},
        {2.0f, +1.0f, 0.0f, 0, 0, -1, 1.0f, 0.0f, 0, 0, {1, 0, 0, 1}},
        {2.0f, -1.0f, 0.0f, 0, 0, -1, 1.0f, 1.0f, 0, 0, {1, 0, 0, 1}},
        {0.2f, +1.0f, 0.0f, 0, 0, -1, 0.0f, 0.0f, 0, 0, {1, 0, 0, 1}},
        {2.0f, -1.0f, 0.0f, 0, 0, -1, 1.0f, 1.0f, 0, 0, {1, 0, 0, 1}},
        {0.2f, -1.0f, 0.0f, 0, 0, -1, 0.0f, 1.0f, 0, 0, {1, 0, 0, 1}}
    }};
    auto vb_left = backend.create_buffer(rhi::buffer_type::vertex, sizeof(left_quad), left_quad.data());
    auto vb_right = backend.create_buffer(rhi::buffer_type::vertex, sizeof(right_quad), right_quad.data());

    vulkan::frame_constants fc = {};
    float const eye[3] = {0.0f, 0.0f, -5.0f};
    float const tgt[3] = {0.0f, 0.0f, 0.0f};
    float const up[3]  = {0.0f, 1.0f, 0.0f};
    vulkan::vk_scene_renderer::set_look_at_lh_vk(fc.view, eye, tgt, up);
    vulkan::vk_scene_renderer::set_perspective_lh_vk(fc.projection, 1.04719755f, 1.0f, 0.1f, 100.0f);
    auto fcb = backend.create_buffer(rhi::buffer_type::constant, sizeof(fc), &fc);

    vulkan::extended_forward_object_constants oc = {};
    vulkan::vk_scene_renderer::set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;
    oc.parameters[0] = 0.5f; // alpha_ref
    oc.light_direction[2] = 1.0f;
    oc.light_color[0] = oc.light_color[1] = oc.light_color[2] = 1.0f;
    oc.ambient_color[0] = oc.ambient_color[1] = oc.ambient_color[2] = 0.25f;
    auto ocb = backend.create_buffer(rhi::buffer_type::constant, sizeof(oc), &oc);

    rhi::vertex_input_layout layout;
    layout.stride = sizeof(vulkan::scene_vertex);
    layout.attributes = {
        {0, rhi::format::r32g32b32_float,    offsetof(vulkan::scene_vertex, pos)},
        {1, rhi::format::r32g32b32_float,    offsetof(vulkan::scene_vertex, normal)},
        {2, rhi::format::r32g32_float,       offsetof(vulkan::scene_vertex, uv)},
        {3, rhi::format::r32g32_float,       offsetof(vulkan::scene_vertex, lmap_uv)},
        {4, rhi::format::r32g32b32a32_float, offsetof(vulkan::scene_vertex, color)}
    };

    backend.clear_render_target(rhi::format::b8g8r8a8_unorm, 0.0f, 0.0f, 0.0f, 1.0f);
    check(backend.begin_frame(), "begin_frame");
    backend.bind_constant_buffer(0, fcb);
    backend.bind_constant_buffer(1, ocb);
    backend.set_vertex_layout(layout);
    backend.set_topology(rhi::topology::triangle_list);
    backend.bind_sampler(0, textures.nearest_clamp_sampler());

    // Draw 1: alpha_test left quad
    backend.bind_texture(0, aref_tex.handle);
    backend.set_rasterizer_state(rhi::fill_mode::solid, mat_aref->desc.cull);
    backend.set_depth_stencil_state(mat_aref->desc.depth_test, mat_aref->desc.depth_write, rhi::comparison_func::less_equal);
    backend.set_blend_state(mat_aref->desc.blend_enable, mat_aref->desc.src_blend, mat_aref->desc.dst_blend, mat_aref->desc.blend_op);
    backend.bind_shader(rhi::shader_stage::vertex, mat_aref->vs);
    backend.bind_shader(rhi::shader_stage::pixel, mat_aref->ps);
    backend.bind_vertex_buffer(vb_left, 0);
    backend.draw(6, 0);

    // Draw 2: additive selflight right quad
    backend.bind_texture(0, textures.white_texture());
    backend.set_rasterizer_state(rhi::fill_mode::solid, mat_fx->desc.cull);
    backend.set_depth_stencil_state(mat_fx->desc.depth_test, mat_fx->desc.depth_write, rhi::comparison_func::less_equal);
    backend.set_blend_state(mat_fx->desc.blend_enable, mat_fx->desc.src_blend, mat_fx->desc.dst_blend, mat_fx->desc.blend_op);
    backend.bind_shader(rhi::shader_stage::vertex, mat_fx->vs);
    backend.bind_shader(rhi::shader_stage::pixel, mat_fx->ps);
    backend.bind_vertex_buffer(vb_right, 0);
    backend.draw(6, 0);

    check(backend.end_frame(), "end_frame");
    check(backend.present(), "present");

    auto frame = backend.capture_frame();
    u8 r = 0, g = 0, b = 0;
    // Left half of left_quad (x=55, y=128) is opaque green
    read_rgb(frame, 55, 128, r, g, b);
    check(g > 180 && r < 20 && b < 20, "alpha_test kept opaque green texels");
    // Right half of left_quad (x=105, y=128) was discarded (black clear)
    read_rgb(frame, 105, 128, r, g, b);
    check(r < 15 && g < 15 && b < 15, "alpha_test discarded alpha=0 texels");
    // Right quad (x=190, y=128) additive red selflight
    read_rgb(frame, 190, 128, r, g, b);
    check(r > 200 && g < 20 && b < 20, "additive FX material rendered red");

    backend.destroy_buffer(vb_left);
    backend.destroy_buffer(vb_right);
    backend.destroy_buffer(fcb);
    backend.destroy_buffer(ocb);
    materials.shutdown();
    textures.shutdown();
    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0,
        "zero live Vulkan device allocations after material shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_vk_materials_blenders_contract\n");
    return 0;
}
