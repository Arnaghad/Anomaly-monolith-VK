#include "effects/vk_detail_grass.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_gpu_skinning.h"
#include "ui/vk_texture_manager.h"
#include "ui/vk_ui_renderer.h"
#include "vulkan/material_contract.h"
#include "vulkan/pipeline_key.h"
#include "vulkan/vk_render_thread.h"
#include "vulkan/vk_secondary_recorder.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_platform_surface.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h4_vk_parallel_pipeline_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

char const* k_simple_vs_hlsl = R"(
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
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    o.pos = mul(projection, mul(view, wp));
    o.color = input.color * tint;
    return o;
}
)";

char const* k_simple_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_tex : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
};

float4 main(float4 pos : SV_Position, float4 color : COLOR0) : SV_Target0
{
    return color;
}
)";

void set_identity(float (&m)[16]) noexcept
{
    std::memset(m, 0, sizeof(m));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

std::vector<vulkan::grass_instance_desc> make_grass_instances(size_t count)
{
    std::vector<vulkan::grass_instance_desc> out(count);
    for (size_t i = 0; i < count; ++i)
    {
        auto& g = out[i];
        g.pos_scale[0] = static_cast<float>(i % 64) * 0.5f - 16.0f;
        g.pos_scale[1] = 0.0f;
        g.pos_scale[2] = static_cast<float>(i / 64) * 0.5f - 16.0f;
        g.pos_scale[3] = 1.0f;
        g.color_hemi[0] = 0.3f;
        g.color_hemi[1] = 0.7f;
        g.color_hemi[2] = 0.25f;
        g.color_hemi[3] = 1.0f;
        g.wind_phase[0] = static_cast<float>(i) * 0.1f;
        g.wind_phase[1] = 0.5f;
        g.wind_phase[2] = 0.25f;
        g.wind_phase[3] = 0.6f;
        g.model_id = u32(-1);
        g.direct_visibility = 1.0f;
    }
    return out;
}

void test_render_thread_snapshot_overlap(
    vulkan::vulkan_backend& backend,
    vulkan::vk_texture_manager& textures,
    vulkan::vk_secondary_recorder& recorder,
    rhi::shader_compiler& compiler,
    rhi::rhi_shader_handle vs,
    rhi::rhi_shader_handle ps,
    rhi::vertex_input_layout const& ui_layout)
{
    vulkan::vk_ui_renderer ui;
    check(ui.initialize(backend, textures, compiler), "vk_ui_renderer::initialize for render thread test");

    // Distinct red and green 16x16 UI textures to verify double-buffered UI command lists don't alias across frames.
    std::vector<u8> red_rgba(16u * 16u * 4u, 0u);
    std::vector<u8> green_rgba(16u * 16u * 4u, 0u);
    for (size_t i = 0; i < 16u * 16u; ++i)
    {
        red_rgba[i * 4u + 0u] = 255u;
        red_rgba[i * 4u + 3u] = 255u;
        green_rgba[i * 4u + 1u] = 255u;
        green_rgba[i * 4u + 3u] = 255u;
    }

    rhi::texture_desc tex_desc{};
    tex_desc.width = 16u;
    tex_desc.height = 16u;
    tex_desc.mip_levels = 1u;
    tex_desc.array_layers = 1u;
    tex_desc.pixel_format = rhi::format::r8g8b8a8_unorm;
    auto make_sub = [](std::vector<u8> const& bytes)
    {
        rhi::texture_subresource_data sub{};
        sub.data = bytes.data();
        sub.size = bytes.size();
        sub.row_pitch = 16u * 4u;
        return sub;
    };
    auto const red_tex = backend.create_texture(tex_desc, {make_sub(red_rgba)});
    auto const green_tex = backend.create_texture(tex_desc, {make_sub(green_rgba)});
    check(red_tex != RHI_INVALID_HANDLE && green_tex != RHI_INVALID_HANDLE, "create red/green UI test textures");

    std::array<vulkan::ui_vertex, 3> tri_verts{};
    auto const tri_vb = backend.create_buffer(rhi::buffer_type::vertex, sizeof(tri_verts), tri_verts.data());
    check(tri_vb != RHI_INVALID_HANDLE, "create secondary triangle vertex buffer");

    VkBuffer vk_tri_vb = VK_NULL_HANDLE;
    VkDeviceSize vk_tri_vb_size = 0;
    check(backend.get_buffer_vk(tri_vb, vk_tri_vb, vk_tri_vb_size), "resolve secondary triangle VkBuffer");

    VkImageView fb_view = VK_NULL_HANDLE;
    VkImageLayout fb_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    check(backend.get_texture_vk(backend.fallback_texture_handle(), fb_view, fb_layout), "resolve fallback VkImageView");
    VkSampler fb_sampler = VK_NULL_HANDLE;
    check(backend.get_sampler_vk(backend.fallback_sampler_handle(), fb_sampler), "resolve fallback VkSampler");

    vulkan::frame_constants fc{};
    set_identity(fc.view);
    set_identity(fc.projection);
    vulkan::object_constants oc{};
    set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;

    std::array<vulkan::vk_ui_command_list, 2> ui_lists;
    std::array<std::array<std::vector<vulkan::secondary_draw_cmd>, vulkan::vk_secondary_recorder::BUCKET_COUNT>, 2> bucket_lists;
    std::array<std::vector<VkCommandBuffer>, 2> ordered_cmds;

    vulkan::vk_render_thread render_thread;
    render_thread.start(backend);
    check(render_thread.is_running(), "vk_render_thread::start");
    check(!render_thread.is_render_thread(), "main thread must not report is_render_thread()");
    check(render_thread.thread_id() != 0u, "render_thread must have nonzero thread_id()");

    constexpr int k_frames = 16;
    std::array<u32, 2> last_ui3d_marker{0u, 0u};
    std::atomic<int> render_failures{0};

    for (int f = 0; f < k_frames; ++f)
    {
        int const slot = f & 1;
        auto& ui_list = ui_lists[slot];
        auto& buckets = bucket_lists[slot];
        auto& cmds = ordered_cmds[slot];

        // Overlap Main Thread parallel capture + deferred UI recording with Render Thread executing frame f-1.
        std::atomic<u64> accum{0};
        recorder.dispatch_parallel_tasks(512u, [&](size_t idx, u32)
        {
            accum.fetch_add(idx + 1u, std::memory_order_relaxed);
        }, 32u);
        check(accum.load() == (512ull * 513ull) / 2ull, "main-thread parallel capture task sum mismatch");

        ui_list.clear();
        ui.begin_recording(&ui_list, 256u, 256u, false);
        check(ui.is_recording(), "vk_ui_renderer::is_recording() must be true while recording");
        rhi::rhi_texture_handle const bg_tex = (f % 2 == 0) ? red_tex : green_tex;
        rhi::rhi_texture_handle const box_tex = (f % 2 == 0) ? green_tex : red_tex;
        ui.draw_quad(bg_tex, 0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 0.0f, 1.0f, 1.0f);
        ui.push_scissor(16u, 16u, 80u, 80u);
        ui.draw_quad(box_tex, 0.0f, 0.0f, 128.0f, 128.0f, 0.0f, 0.0f, 1.0f, 1.0f);
        ui.pop_scissor();
        ui.record_ui3d_marker(static_cast<u32>(f + 1));
        ui.end_recording();
        check(!ui.is_recording(), "vk_ui_renderer::is_recording() must be false after end_recording()");

        // Synchronize previous frame f-1 before touching double-buffered slot or backend on Main Thread.
        render_thread.wait_idle();
        render_thread.check_error();

        if (f == 8)
        {
            // Verify Main Thread owns backend after wait_idle() and can safely create/destroy GPU resources mid-stream.
            check(backend.owner_thread() != render_thread.thread_id(),
                "wait_idle() must return backend ownership away from render thread");
            auto const mid_tex = backend.create_texture(tex_desc, {make_sub(red_rgba)});
            check(mid_tex != RHI_INVALID_HANDLE, "mid-stream main-thread texture creation succeeded");
            backend.destroy_texture(mid_tex);
        }

        // Verify previous frame pixels when it ran on frame f-1 >= 1 (offscreen capture happens before wait_idle via capture below).
        for (auto& b : buckets)
            b.clear();
        for (size_t b = 0; b < 2u; ++b)
        {
            vulkan::secondary_draw_cmd draw{};
            draw.vb = vk_tri_vb;
            draw.vertex_count = 3u;
            draw.set0_ptr = &fc;
            draw.set0_size = sizeof(fc);
            draw.set2_ptr = &oc;
            draw.set2_size = sizeof(oc);
            draw.image_views[0] = fb_view;
            draw.image_layouts[0] = fb_layout;
            draw.sampler = fb_sampler;
            buckets[b].push_back(std::move(draw));
        }

        double wait_ms = 0.0;
        render_thread.submit_frame([&, f, slot]()
        {
            if (!render_thread.is_render_thread() || backend.owner_thread() != render_thread.thread_id())
            {
                render_failures.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            if (!backend.begin_frame())
            {
                render_failures.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            backend.end_render_pass();

            backend.begin_presentation_pass_secondary(false);
            auto const fmts = backend.current_pass_color_formats();
            vulkan::pipeline_key sec_key{};
            sec_key.vs_shader = vs;
            sec_key.ps_shader = ps;
            sec_key.vertex_layout = ui_layout;
            sec_key.color_format = fmts.empty() ? static_cast<u32>(VK_FORMAT_B8G8R8A8_UNORM) : static_cast<u32>(fmts[0]);
            sec_key.color_formats.assign(fmts.begin(), fmts.end());
            sec_key.depth_format = static_cast<u32>(VK_FORMAT_UNDEFINED);
            sec_key.samples = backend.current_pass_samples();
            sec_key.cull = rhi::cull_mode::none;
            VkPipeline const sec_pipe = backend.resolve_pipeline_for_pass(sec_key);
            for (size_t b = 0; b < 2u; ++b)
                bucket_lists[slot][b][0].pipeline = sec_pipe;

            auto const inheritance = vulkan::secondary_pass_inheritance::from_backend(backend);
            recorder.record_buckets_parallel(backend, inheritance, bucket_lists[slot], ordered_cmds[slot]);
            backend.execute_secondary_commands(ordered_cmds[slot]);
            backend.end_render_pass();

            backend.begin_presentation_pass(true);
            ui.replay(ui_lists[slot], [&](u32 marker)
            {
                last_ui3d_marker[slot] = marker;
            });
            backend.end_frame();
            if (!backend.present())
            {
                render_failures.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            // Capture last frame pixels directly from Render Thread before shutting down.
            if (f == k_frames - 1)
            {
                auto const cap = backend.capture_frame();
                if (cap.width != 256u || cap.height != 256u || cap.bgra.size() != 256u * 256u * 4u)
                {
                    render_failures.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                // Frame k_frames - 1 == 15 (odd): bg_tex = green, scissored (16..96, 16..96) = red.
                auto pixel_at = [&](u32 x, u32 y) -> std::array<u8, 3>
                {
                    size_t const off = (static_cast<size_t>(y) * cap.width + x) * 4u;
                    return {cap.bgra[off + 0u], cap.bgra[off + 1u], cap.bgra[off + 2u]};
                };
                auto const bg = pixel_at(200u, 200u);   // outside box and scissor: should be green (G > 200, R < 30)
                auto const clipped = pixel_at(110u, 110u); // inside (0..128) box but clipped by (16..96) scissor: must stay green
                auto const box = pixel_at(48u, 48u);    // inside scissor: should be red
                // Note: BGRA order in capture_frame() means idx 0=B, idx 1=G, idx 2=R
                if (bg[1] < 200u || bg[2] > 30u || clipped[1] < 200u || clipped[2] > 30u || box[2] < 200u || box[1] > 30u)
                    render_failures.fetch_add(1, std::memory_order_relaxed);
            }
        }, &wait_ms);
        (void)wait_ms;
    }

    render_thread.wait_idle();
    render_thread.check_error();
    check(render_failures.load() == 0, "render thread frame execution or pixel readback failed");
    check(last_ui3d_marker[(k_frames - 1) & 1] == static_cast<u32>(k_frames), "UI3D marker replay callback mismatch");
    render_thread.stop();
    check(!render_thread.is_running(), "vk_render_thread::stop");

    backend.wait_idle();
    backend.destroy_buffer(tri_vb);
    backend.destroy_texture(red_tex);
    backend.destroy_texture(green_tex);
    ui.shutdown();
}

} // namespace

int main()
{
    auto surface = xray::pal::native_surface_handle::from_offscreen(402);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    rhi::shader_compiler compiler;

    // -------------------------------------------------------------------------
    // 1. vk_secondary_recorder::dispatch_parallel_tasks reuse & correctness
    // -------------------------------------------------------------------------
    vulkan::vk_secondary_recorder recorder;
    check(recorder.initialize(backend), "vk_secondary_recorder::initialize");
    u32 const worker_count = recorder.worker_count();
    check(worker_count >= 1u, "vk_secondary_recorder worker_count >= 1");

    // Empty dispatch is a safe no-op
    recorder.dispatch_parallel_tasks(0, [](size_t, u32) { check(false, "empty dispatch must not run"); });

    constexpr size_t k_items = 2048;
    for (int burst = 0; burst < 6; ++burst)
    {
        std::vector<std::atomic<int>> visited(k_items);
        for (auto& v : visited)
            v.store(0, std::memory_order_relaxed);

        std::atomic<int> bad_worker{0};
        recorder.dispatch_parallel_tasks(k_items, [&](size_t idx, u32 widx)
        {
            if (widx >= worker_count)
                bad_worker.fetch_add(1, std::memory_order_relaxed);
            visited[idx].fetch_add(1, std::memory_order_relaxed);
        }, 16);

        check(bad_worker.load() == 0, "worker_idx must be < worker_count()");
        for (size_t i = 0; i < k_items; ++i)
            check(visited[i].load() == 1, "each parallel task item must run exactly once");
    }

    // Exception propagation through dispatch_parallel_tasks
    {
        bool caught = false;
        try
        {
            recorder.dispatch_parallel_tasks(64, [](size_t idx, u32)
            {
                if (idx == 17)
                    throw std::runtime_error("h4_recorder_expected_error");
            }, 4);
        }
        catch (std::runtime_error const& e)
        {
            caught = (std::string(e.what()) == "h4_recorder_expected_error");
        }
        check(caught, "dispatch_parallel_tasks must propagate exceptions cleanly");
    }

    // -------------------------------------------------------------------------
    // 2. Concurrent vulkan_backend pipeline cache lookups (std::shared_mutex)
    // -------------------------------------------------------------------------
    rhi::shader_compile_options opts;
    opts.entry = "main";
    auto vs_res = compiler.compile(k_simple_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps_res = compiler.compile(k_simple_ps_hlsl, rhi::shader_stage::pixel, opts);
    check(vs_res.success && ps_res.success, "compile pipeline test shaders");

    auto vs = backend.create_shader(rhi::shader_stage::vertex, vs_res.bytecode.data(), vs_res.bytecode.size() * sizeof(u32), "main");
    auto ps = backend.create_shader(rhi::shader_stage::pixel, ps_res.bytecode.data(), ps_res.bytecode.size() * sizeof(u32), "main");
    check(vs != RHI_INVALID_HANDLE && ps != RHI_INVALID_HANDLE, "create shader handles");

    rhi::vertex_input_layout ui_layout;
    ui_layout.stride = sizeof(vulkan::ui_vertex);
    ui_layout.attributes = {
        {0, rhi::format::r32g32b32_float,    0},
        {1, rhi::format::r32g32b32a32_float, 12},
        {2, rhi::format::r32g32_float,       28}
    };

    vulkan::pipeline_key base_key{};
    base_key.vs_shader = vs;
    base_key.ps_shader = ps;
    base_key.vertex_layout = ui_layout;
    base_key.color_format = static_cast<u32>(VK_FORMAT_B8G8R8A8_UNORM);
    base_key.color_formats = {static_cast<u32>(VK_FORMAT_B8G8R8A8_UNORM)};
    base_key.depth_format = static_cast<u32>(VK_FORMAT_UNDEFINED);
    base_key.samples = 1;
    base_key.blend_enable = false;
    base_key.depth_enable = false;
    base_key.depth_write = false;
    base_key.cull = rhi::cull_mode::none;

    // Hammer concurrent cache misses (different blend/cull keys) and cache hits (same keys)
    {
        std::array<vulkan::pipeline_key, 4> keys = {base_key, base_key, base_key, base_key};
        keys[1].blend_enable = true;
        keys[1].src_blend = rhi::blend::src_alpha;
        keys[1].dst_blend = rhi::blend::inv_src_alpha;
        keys[2].blend_enable = true;
        keys[2].src_blend = rhi::blend::one;
        keys[2].dst_blend = rhi::blend::one;
        keys[3].cull = rhi::cull_mode::back;

        constexpr int k_threads = 8;
        std::array<std::array<VkPipeline, 4>, k_threads> resolved{};
        std::atomic<int> failures{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < k_threads; ++t)
        {
            threads.emplace_back([t, &backend, &keys, &resolved, &failures]()
            {
                try
                {
                    for (int rep = 0; rep < 32; ++rep)
                    {
                        for (size_t k = 0; k < keys.size(); ++k)
                        {
                            VkPipeline p = backend.resolve_pipeline_for_pass(keys[k]);
                            if (p == VK_NULL_HANDLE)
                            {
                                failures.fetch_add(1, std::memory_order_relaxed);
                                return;
                            }
                            if (rep == 0)
                                resolved[t][k] = p;
                            else if (resolved[t][k] != p)
                            {
                                failures.fetch_add(1, std::memory_order_relaxed);
                                return;
                            }
                        }
                    }
                }
                catch (...)
                {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        for (auto& th : threads)
            th.join();

        check(failures.load() == 0, "Concurrent pipeline resolution must succeed without races");
        for (size_t k = 0; k < keys.size(); ++k)
        {
            for (int t = 1; t < k_threads; ++t)
                check(resolved[t][k] == resolved[0][k], "All threads must resolve identical VkPipeline handle");
        }
    }

    // -------------------------------------------------------------------------
    // 3. Batched vk_gpu_skinning dispatches with single flush_skinning_barriers
    // -------------------------------------------------------------------------
    vulkan::vk_gpu_skinning skinning;
    check(skinning.initialize(backend, compiler), "vk_gpu_skinning::initialize");

    std::vector<vulkan::ogf_skeletal_vertex> skel_verts(64);
    for (size_t i = 0; i < skel_verts.size(); ++i)
    {
        skel_verts[i].pos[0] = static_cast<float>(i) * 0.01f;
        skel_verts[i].normal[1] = 1.0f;
        skel_verts[i].tangent[0] = 1.0f;
        skel_verts[i].binormal[2] = 1.0f;
        skel_verts[i].bones[0] = 0;
        skel_verts[i].weights[0] = 1.0f;
    }
    std::vector<u16> skel_indices = {0, 1, 2, 2, 3, 0};

    std::array<vulkan::vk_gpu_skinned_mesh, 4> meshes;
    for (auto& m : meshes)
    {
        m = skinning.upload_mesh(skel_verts, skel_indices);
        check(m.valid(), "upload_mesh valid");
    }

    float bone_mat[16];
    set_identity(bone_mat);

    // -------------------------------------------------------------------------
    // 4. vk_detail_grass persistent grow-only buffers (zero handle churn)
    // -------------------------------------------------------------------------
    vulkan::vk_detail_grass grass;
    check(grass.initialize(backend, textures, compiler), "vk_detail_grass::initialize");

    auto const batch_256 = make_grass_instances(256);
    auto const batch_128 = make_grass_instances(128);
    auto const batch_200 = make_grass_instances(200);
    auto const batch_1024 = make_grass_instances(1024);
    auto const batch_900 = make_grass_instances(900);

    grass.upload_instances(batch_256);
    auto const ssbo_initial = grass.instance_buffer_handle();
    auto const vb_initial = grass.expanded_vb_handle();
    u64 const reallocs_initial = grass.buffer_reallocation_count();
    check(ssbo_initial != RHI_INVALID_HANDLE && vb_initial != RHI_INVALID_HANDLE, "initial grass buffers valid");
    check(reallocs_initial == 2u, "initial upload should allocate 2 buffers (ssbo + expanded vb)");
    check(grass.instance_count() == 256u, "grass instance_count == 256");

    // Repeated uploads within capacity must reuse exact handles with 0 reallocations
    grass.upload_instances(batch_256);
    grass.upload_instances(batch_128);
    grass.upload_instances(batch_200);
    check(grass.instance_buffer_handle() == ssbo_initial, "grass instance_ssbo reused without handle churn");
    check(grass.expanded_vb_handle() == vb_initial, "grass expanded_vb reused without handle churn");
    check(grass.buffer_reallocation_count() == reallocs_initial, "zero reallocations when capacity suffices");
    check(grass.instance_count() == 200u, "grass instance_count == 200");

    // Empty upload clears count without freeing persistent buffers
    grass.upload_instances({});
    check(grass.instance_count() == 0u, "empty upload sets instance_count == 0");
    check(grass.instance_buffer_handle() == ssbo_initial, "empty upload keeps persistent ssbo");
    check(grass.expanded_vb_handle() == vb_initial, "empty upload keeps persistent vb");

    // Larger upload grows capacity once, then smaller upload reuses grown capacity
    grass.upload_instances(batch_1024);
    auto const ssbo_grown = grass.instance_buffer_handle();
    auto const vb_grown = grass.expanded_vb_handle();
    u64 const reallocs_grown = grass.buffer_reallocation_count();
    check(reallocs_grown == reallocs_initial + 2u, "growing beyond capacity reallocates both buffers once");
    check(grass.instance_count() == 1024u, "grass instance_count == 1024");

    grass.upload_instances(batch_900);
    check(grass.instance_buffer_handle() == ssbo_grown, "grown grass instance_ssbo reused");
    check(grass.expanded_vb_handle() == vb_grown, "grown grass expanded_vb reused");
    check(grass.buffer_reallocation_count() == reallocs_grown, "no reallocation after growing capacity");

    // Execute batched skinning + grass compute dispatch inside a real Vulkan frame to validate barriers!
    check(backend.begin_frame(), "begin_frame");
    backend.end_render_pass();

    skinning.reset_stats();
    for (auto const& m : meshes)
        skinning.dispatch_skinning(m, bone_mat, 1, ~0ull, ~0ull, false);
    check(skinning.stats().dispatches == 4u, "4 batched skinning dispatches recorded");
    check(skinning.stats().barrier_flushes == 0u, "no barrier emitted before flush_skinning_barriers()");

    skinning.flush_skinning_barriers();
    check(skinning.stats().barrier_flushes == 1u, "single batched barrier flush emitted");
    check(skinning.stats().batched_barriers == 4u, "all 4 destination VBs covered by single barrier flush");

    // Verify immediate barrier mode still works and increments flushes
    skinning.dispatch_skinning(meshes[0], bone_mat, 1, ~0ull, ~0ull, true);
    check(skinning.stats().dispatches == 5u, "5 total skinning dispatches");
    check(skinning.stats().barrier_flushes == 2u, "immediate mode emits barrier directly");

    float const cam_pos[3] = {0.0f, 1.5f, 0.0f};
    grass.dispatch_cull_and_wind(cam_pos, 60.0f, 1.0f, 0.5f, true, nullptr);

    // Verify inline non-blocking texture, buffer, and existing device-local grass SSBO uploads inside an open frame.
    std::vector<u8> inline_rgba(64u * 64u * 4u, 200u);
    rhi::texture_desc inline_tex_desc{};
    inline_tex_desc.width = 64u;
    inline_tex_desc.height = 64u;
    inline_tex_desc.mip_levels = 1u;
    inline_tex_desc.array_layers = 1u;
    inline_tex_desc.pixel_format = rhi::format::r8g8b8a8_unorm;
    rhi::texture_subresource_data inline_sub{};
    inline_sub.data = inline_rgba.data();
    inline_sub.size = inline_rgba.size();
    inline_sub.row_pitch = 64u * 4u;
    auto const inline_tex = backend.create_texture(inline_tex_desc, {inline_sub});
    check(inline_tex != RHI_INVALID_HANDLE, "inline frame texture upload succeeded");

    std::vector<u8> inline_vb_bytes(8192u, 0x2Au);
    auto const inline_vb = backend.create_buffer(rhi::buffer_type::vertex, inline_vb_bytes.size(), inline_vb_bytes.data());
    check(inline_vb != RHI_INVALID_HANDLE, "inline frame device-local vertex buffer upload succeeded");

    grass.upload_instances(batch_200);
    check(grass.instance_count() == 200u, "inline frame grass SSBO update succeeded");
    grass.dispatch_cull_and_wind(cam_pos, 60.0f, 1.1f, 0.5f, true, nullptr);

    backend.begin_presentation_pass(false);
    grass.prewarm_active_pass_pipelines();
    backend.end_frame();
    check(backend.present(), "present");

    // Verify batched off-frame uploads and VkPipelineCache disk round-trip.
    backend.begin_upload_batch();
    auto const batch_tex = backend.create_texture(inline_tex_desc, {inline_sub});
    auto const batch_vb = backend.create_buffer(rhi::buffer_type::vertex, inline_vb_bytes.size(), inline_vb_bytes.data());
    backend.end_upload_batch();
    check(batch_tex != RHI_INVALID_HANDLE && batch_vb != RHI_INVALID_HANDLE, "batched off-frame uploads succeeded");

    auto const cache_file = std::filesystem::temp_directory_path() / "h4_vk_parallel_pipeline_cache_test.bin";
    std::error_code ec;
    std::filesystem::remove(cache_file, ec);
    backend.load_pipeline_cache(cache_file);
    backend.save_pipeline_cache();
    check(std::filesystem::exists(cache_file, ec) && std::filesystem::file_size(cache_file, ec) > 0u,
        "VkPipelineCache persisted non-empty file to disk");
    backend.load_pipeline_cache(cache_file);
    std::filesystem::remove(cache_file, ec);

    backend.destroy_texture(inline_tex);
    backend.destroy_buffer(inline_vb);
    backend.destroy_texture(batch_tex);
    backend.destroy_buffer(batch_vb);

    test_render_thread_snapshot_overlap(backend, textures, recorder, compiler, vs, ps, ui_layout);

    for (auto& m : meshes)
        skinning.destroy_mesh(m);
    skinning.shutdown();
    grass.shutdown();
    backend.destroy_shader(vs);
    backend.destroy_shader(ps);
    recorder.shutdown();
    textures.shutdown();
    backend.shutdown();

    std::printf("[PASS] h4_vk_parallel_pipeline_contract\n");
    return 0;
}
