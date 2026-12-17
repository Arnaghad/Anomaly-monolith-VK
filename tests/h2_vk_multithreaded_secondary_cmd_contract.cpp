#include "rhi/shader_compiler.h"
#include "scene/vk_level_loader.h"
#include "ui/vk_texture_manager.h"
#include "ui/vk_ui_renderer.h"
#include "vulkan/material_contract.h"
#include "vulkan/pipeline_key.h"
#include "vulkan/vk_secondary_recorder.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <array>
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
        std::fprintf(stderr, "[FAIL] h2_vk_multithreaded_secondary_cmd_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

char const* k_bucket_vs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
};

struct VSIn
{
    [[vk::location(0)]] float3 pos   : POSITION0;
    [[vk::location(1)]] float4 color : COLOR0;
    [[vk::location(2)]] float2 uv    : TEXCOORD0;
};

struct VSOut
{
    float4 pos   : SV_Position;
    float4 color : COLOR0;
    float2 uv    : TEXCOORD0;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.color = input.color * tint;
    o.uv = input.uv;
    return o;
}
)";

char const* k_bucket_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_tex : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
};

float4 main(float4 pos : SV_Position, float4 color : COLOR0, float2 uv : TEXCOORD0) : SV_Target0
{
    return g_tex.Sample(g_sampler, uv) * color;
}
)";

void set_identity(float (&m)[16]) noexcept
{
    std::memset(m, 0, sizeof(m));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void set_ortho_vk(float (&m)[16], float w, float h) noexcept
{
    std::memset(m, 0, sizeof(m));
    m[0] = 2.0f / w; m[3] = -1.0f;
    m[5] = 2.0f / h; m[7] = -1.0f;
    m[10] = 1.0f;
    m[15] = 1.0f;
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
    auto surface = xray::pal::native_surface_handle::from_offscreen(103);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    vulkan::vk_secondary_recorder recorder;
    check(recorder.initialize(backend), "vk_secondary_recorder::initialize");

    rhi::shader_compiler compiler;
    rhi::shader_compile_options opts;
    opts.entry = "main";
    auto vs_res = compiler.compile(k_bucket_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps_res = compiler.compile(k_bucket_ps_hlsl, rhi::shader_stage::pixel, opts);
    check(vs_res.success && ps_res.success, "compile bucket HLSL shaders");

    auto vs = backend.create_shader(rhi::shader_stage::vertex, vs_res.bytecode.data(), vs_res.bytecode.size() * sizeof(u32), "main");
    auto ps = backend.create_shader(rhi::shader_stage::pixel, ps_res.bytecode.data(), ps_res.bytecode.size() * sizeof(u32), "main");
    check(vs != RHI_INVALID_HANDLE && ps != RHI_INVALID_HANDLE, "create shader handles");

    // 5 non-overlapping tiles along X, one per render bucket
    struct bucket_tile
    {
        float x0, x1;
        float r, g, b;
    };
    std::array<bucket_tile, 5> const tiles = {{
        {16.0f,  56.0f,  1.0f, 0.0f, 0.0f}, // bucket 0: static_geom -> Red
        {64.0f,  104.0f, 0.0f, 1.0f, 0.0f}, // bucket 1: dynamic_ogf -> Green
        {112.0f, 152.0f, 0.0f, 0.0f, 1.0f}, // bucket 2: grass       -> Blue
        {160.0f, 200.0f, 1.0f, 1.0f, 0.0f}, // bucket 3: shadows     -> Yellow
        {208.0f, 248.0f, 0.0f, 1.0f, 1.0f}  // bucket 4: particles   -> Cyan
    }};

    std::array<rhi::rhi_buffer_handle, 5> vbs = {};
    std::array<rhi::rhi_texture_handle, 5> texs = {};
    for (size_t b = 0; b < 5; ++b)
    {
        float const x0 = tiles[b].x0, x1 = tiles[b].x1;
        float const y0 = 96.0f, y1 = 160.0f;
        std::array<vulkan::ui_vertex, 6> const verts = {{
            {x0, y0, 0.0f, 1, 1, 1, 1, 0, 0},
            {x1, y0, 0.0f, 1, 1, 1, 1, 1, 0},
            {x1, y1, 0.0f, 1, 1, 1, 1, 1, 1},
            {x0, y0, 0.0f, 1, 1, 1, 1, 0, 0},
            {x1, y1, 0.0f, 1, 1, 1, 1, 1, 1},
            {x0, y1, 0.0f, 1, 1, 1, 1, 0, 1}
        }};
        vbs[b] = backend.create_buffer(rhi::buffer_type::vertex, sizeof(verts), verts.data());
        check(vbs[b] != RHI_INVALID_HANDLE, "create bucket tile VB");

        u8 const px[4] = {
            static_cast<u8>(tiles[b].r * 255.0f),
            static_cast<u8>(tiles[b].g * 255.0f),
            static_cast<u8>(tiles[b].b * 255.0f),
            255u
        };
        texs[b] = backend.create_texture(rhi::texture_desc{}, {{0, 0, px, 4, 0}});
        check(texs[b] != RHI_INVALID_HANDLE, "create bucket tile texture");
    }

    rhi::vertex_input_layout ui_layout;
    ui_layout.stride = sizeof(vulkan::ui_vertex);
    ui_layout.attributes = {
        {0, rhi::format::r32g32b32_float,    0},
        {1, rhi::format::r32g32b32a32_float, 12},
        {2, rhi::format::r32g32_float,       28}
    };

    vulkan::frame_constants fc = {};
    set_identity(fc.view);
    set_ortho_vk(fc.projection, 256.0f, 256.0f);
    std::vector<u8> frame_bytes(sizeof(fc));
    std::memcpy(frame_bytes.data(), &fc, sizeof(fc));

    // Render 4 consecutive frames to exercise MAX_FRAMES_IN_FLIGHT wrap-around
    for (int frame_idx = 0; frame_idx < 4; ++frame_idx)
    {
        backend.clear_render_target(rhi::format::b8g8r8a8_unorm, 0.0f, 0.0f, 0.0f, 1.0f);
        check(backend.begin_frame(), "begin_frame");
        // Switch active primary presentation pass to SECONDARY_COMMAND_BUFFERS_BIT
        backend.end_render_pass();
        backend.begin_presentation_pass_secondary(false);

        auto const inheritance = vulkan::secondary_pass_inheritance::from_backend(backend);
        vulkan::pipeline_key pkey;
        pkey.vs_shader = vs;
        pkey.ps_shader = ps;
        pkey.prim_topology = rhi::topology::triangle_list;
        pkey.fill = rhi::fill_mode::solid;
        pkey.cull = rhi::cull_mode::none;
        pkey.depth_enable = false;
        pkey.depth_write = false;
        pkey.depth_func = rhi::comparison_func::always;
        pkey.vertex_layout = ui_layout;
        VkPipeline pipe = backend.resolve_pipeline_for_pass(pkey);
        check(pipe != VK_NULL_HANDLE, "resolve pipeline for secondary pass");

        std::array<std::vector<vulkan::secondary_draw_cmd>, vulkan::vk_secondary_recorder::BUCKET_COUNT> buckets;
        for (size_t b = 0; b < 5; ++b)
        {
            vulkan::secondary_draw_cmd cmd;
            cmd.pipeline = pipe;
            VkDeviceSize sz = 0;
            check(backend.get_buffer_vk(vbs[b], cmd.vb, sz), "get_buffer_vk");
            cmd.vertex_count = 6;
            cmd.set0_ubo = frame_bytes;

            vulkan::object_constants oc = {};
            set_identity(oc.world);
            oc.tint[0] = 1.0f;
            oc.tint[1] = 1.0f;
            oc.tint[2] = 1.0f;
            oc.tint[3] = 1.0f;
            cmd.set2_ubo.resize(sizeof(oc));
            std::memcpy(cmd.set2_ubo.data(), &oc, sizeof(oc));

            size_t const tex_idx = (b + static_cast<size_t>(3 - frame_idx)) % 5u;
            check(backend.get_texture_vk(texs[tex_idx], cmd.image_views[0], cmd.image_layouts[0]), "get_texture_vk");

            buckets[b].push_back(std::move(cmd));
        }

        std::vector<VkCommandBuffer> recorded_cmds;
        recorder.record_buckets_parallel(backend, inheritance, buckets, recorded_cmds);

        auto const st = recorder.last_stats();
        check(st.last_workers_dispatched == 5, "all 5 parallel bucket workers dispatched");
        check(st.last_command_buffers_recorded == 5, "5 secondary command buffers recorded");
        check(recorded_cmds.size() == 5, "5 secondary command buffers returned in deterministic bucket order");

        backend.execute_secondary_commands(recorded_cmds);
        check(backend.end_frame(), "end_frame");
        check(backend.present(), "present");
    }

    auto frame = backend.capture_frame();
    check(frame.width == 256 && frame.height == 256, "captured 256x256 secondary frame");

    u8 r = 0, g = 0, b = 0;
    // Uncovered corner must remain clear black
    read_rgb(frame, 8, 8, r, g, b);
    check(r < 10 && g < 10 && b < 10, "background pixel stayed clear black");

    // Verify all 5 bucket tiles rendered with their exact colors
    read_rgb(frame, 36, 128, r, g, b);
    check(r > 200 && g < 20 && b < 20, "bucket 0 (static_geom) rendered red");

    read_rgb(frame, 84, 128, r, g, b);
    check(g > 200 && r < 20 && b < 20, "bucket 1 (dynamic_ogf) rendered green");

    read_rgb(frame, 132, 128, r, g, b);
    check(b > 200 && r < 20 && g < 20, "bucket 2 (grass) rendered blue");

    read_rgb(frame, 180, 128, r, g, b);
    check(r > 200 && g > 200 && b < 20, "bucket 3 (shadows) rendered yellow");

    read_rgb(frame, 228, 128, r, g, b);
    check(g > 200 && b > 200 && r < 20, "bucket 4 (particles) rendered cyan");

    for (auto tex : texs)
        backend.destroy_texture(tex);
    for (auto buf : vbs)
        backend.destroy_buffer(buf);
    backend.destroy_shader(vs);
    backend.destroy_shader(ps);
    recorder.shutdown();
    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0,
        "zero live Vulkan device allocations after multithreaded secondary shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_vk_multithreaded_secondary_cmd_contract\n");
    return 0;
}
