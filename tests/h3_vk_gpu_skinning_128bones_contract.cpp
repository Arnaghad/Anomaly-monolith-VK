#include "materials/vk_advanced_shading.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_gpu_skinning.h"
#include "scene/vk_ogf_loader.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h3_vk_gpu_skinning_128bones_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void append_bytes(std::vector<u8>& dst, void const* src, size_t n)
{
    auto const* p = static_cast<u8 const*>(src);
    dst.insert(dst.end(), p, p + n);
}

void append_chunk(std::vector<u8>& dst, u32 id, std::vector<u8> const& payload)
{
    u32 sz = static_cast<u32>(payload.size());
    append_bytes(dst, &id, 4);
    append_bytes(dst, &sz, 4);
    append_bytes(dst, payload.data(), payload.size());
}

std::vector<u8> build_synthetic_ogf(u32 bone_count, bool use_4l, u16 bone_a, u16 bone_b)
{
    std::vector<u8> ogf;

    // Chunk 1: OGF_HEADER (44 bytes)
    {
        std::vector<u8> ch;
        u8 ver = 4;
        u8 type = 10; // MT_SKELETON_ANIM
        u16 shader_id = 0;
        float bb_min[3] = {-0.6f, -0.6f, -0.1f};
        float bb_max[3] = {+0.6f, +0.6f, +0.1f};
        float bs_c[3] = {0.0f, 0.0f, 0.0f};
        float bs_r = 0.9f;
        append_bytes(ch, &ver, 1);
        append_bytes(ch, &type, 1);
        append_bytes(ch, &shader_id, 2);
        append_bytes(ch, bb_min, 12);
        append_bytes(ch, bb_max, 12);
        append_bytes(ch, bs_c, 12);
        append_bytes(ch, &bs_r, 4);
        append_chunk(ogf, 1, ch);
    }

    // Chunk 13: OGF_S_BONE_NAMES
    {
        std::vector<u8> ch;
        append_bytes(ch, &bone_count, 4);
        u8 fobb[60] = {};
        for (u32 i = 0; i < bone_count; ++i)
        {
            std::string name = "bip01_bone_" + std::to_string(i);
            std::string parent = (i == 0) ? "" : ("bip01_bone_" + std::to_string((i - 1) / 2));
            append_bytes(ch, name.c_str(), name.size() + 1);
            append_bytes(ch, parent.c_str(), parent.size() + 1);
            append_bytes(ch, fobb, sizeof(fobb));
        }
        append_chunk(ogf, 13, ch);
    }

    // Chunk 2: OGF_TEXTURE
    {
        std::vector<u8> ch;
        char const tex[] = "act\\act_stalker_test";
        char const sh[] = "models\\model";
        append_bytes(ch, tex, sizeof(tex));
        append_bytes(ch, sh, sizeof(sh));
        append_chunk(ogf, 2, ch);
    }

    // Chunk 3: OGF_VERTICES (2L backward compat vs 4L 128-bone)
    {
        std::vector<u8> ch;
        u32 fvf = use_4l ? (5u * 0x12071980u) : (2u * 0x12071980u);
        u32 vcount = 4;
        append_bytes(ch, &fvf, 4);
        append_bytes(ch, &vcount, 4);

        float const pts[4][3] = {
            {-0.55f, -0.55f, 0.0f},
            {+0.55f, -0.55f, 0.0f},
            {+0.55f, +0.55f, 0.0f},
            {-0.55f, +0.55f, 0.0f}
        };
        float const uvs[4][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
        float const n[3] = {0.0f, 0.0f, -1.0f};
        float const t[3] = {1.0f, 0.0f, 0.0f};
        float const b[3] = {0.0f, 1.0f, 0.0f};

        for (int i = 0; i < 4; ++i)
        {
            if (use_4l)
            {
#pragma pack(push, 1)
                struct raw4
                {
                    u16 m[4];
                    float p[3], n[3], t[3], b[3], w[3], u, v;
                } v = {};
#pragma pack(pop)
                v.m[0] = bone_a;
                v.m[1] = bone_b;
                v.m[2] = bone_a;
                v.m[3] = bone_b;
                std::memcpy(v.p, pts[i], 12);
                std::memcpy(v.n, n, 12);
                std::memcpy(v.t, t, 12);
                std::memcpy(v.b, b, 12);
                v.w[0] = 0.5f;
                v.w[1] = 0.5f;
                v.w[2] = 0.0f;
                v.u = uvs[i][0];
                v.v = uvs[i][1];
                append_bytes(ch, &v, sizeof(v));
            }
            else
            {
#pragma pack(push, 1)
                struct raw2
                {
                    u16 m0, m1;
                    float p[3], n[3], t[3], b[3], w, u, v;
                } v = {};
#pragma pack(pop)
                v.m0 = bone_a;
                v.m1 = bone_b;
                std::memcpy(v.p, pts[i], 12);
                std::memcpy(v.n, n, 12);
                std::memcpy(v.t, t, 12);
                std::memcpy(v.b, b, 12);
                v.w = 0.4f;
                v.u = uvs[i][0];
                v.v = uvs[i][1];
                append_bytes(ch, &v, sizeof(v));
            }
        }
        append_chunk(ogf, 3, ch);
    }

    // Chunk 4: OGF_INDICES (6 indices = 2 tris for LOD0 + 3 indices = 1 tri for LOD1)
    {
        std::vector<u8> ch;
        u32 icount = 9;
        u16 idx[9] = {0, 2, 1, 0, 3, 2, 0, 2, 1};
        append_bytes(ch, &icount, 4);
        append_bytes(ch, idx, sizeof(idx));
        append_chunk(ogf, 4, ch);
    }

    // Chunk 6: OGF_SWIDATA (2 SWI entries)
    {
        std::vector<u8> ch;
        u32 reserved[4] = {};
        u32 swi_count = 2;
        append_bytes(ch, reserved, sizeof(reserved));
        append_bytes(ch, &swi_count, 4);
        u32 off0 = 0; u16 nt0 = 2; u16 nv0 = 4;
        u32 off1 = 6; u16 nt1 = 1; u16 nv1 = 3;
        append_bytes(ch, &off0, 4); append_bytes(ch, &nt0, 2); append_bytes(ch, &nv0, 2);
        append_bytes(ch, &off1, 4); append_bytes(ch, &nt1, 2); append_bytes(ch, &nv1, 2);
        append_chunk(ogf, 6, ch);
    }

    return ogf;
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

} // namespace

int main()
{
    u32 constexpr W = 256;
    u32 constexpr H = 256;

    // -------------------------------------------------------------------------
    // Part A: Backward-Compatible 64-Bone 2L & Upgraded 128-Bone 4L OGF v4 Parser
    // -------------------------------------------------------------------------
    {
        auto raw_64 = build_synthetic_ogf(64, false, 12, 63);
        vulkan::ogf_model model64;
        check(vulkan::parse_ogf_v4(raw_64.data(), raw_64.size(), model64), "parse 64-bone 2L OGF v4");
        check(model64.bones.size() == 64 && model64.max_bone_index == 63, "64-bone OGF metadata preserved");
        check(model64.meshes.size() == 1 && model64.meshes[0].link_count == 2, "64-bone 2L link count == 2");

        auto raw_128 = build_synthetic_ogf(128, true, 95, 127);
        vulkan::ogf_model model128;
        check(vulkan::parse_ogf_v4(raw_128.data(), raw_128.size(), model128), "parse 128-bone 4L OGF v4");
        check(model128.bones.size() == 128 && model128.max_bone_index == 127, "128-bone OGF reached bone index 127");
        check(model128.bones[127].parent_id == 63 && model128.meshes[0].swi_lods.size() == 2, "128-bone hierarchy & SWI parsed");
        check(model128.meshes[0].skeletal_vertices.size() == 4
            && model128.meshes[0].skeletal_vertices[0].bones[0] == 95
            && model128.meshes[0].skeletal_vertices[0].bones[1] == 127,
            "Skeletal vertices preserve high bone IDs 95 & 127");
    }

    // -------------------------------------------------------------------------
    // Part B: GPU Compute Skinning Dispatch + High-Bone Pose & 128-Bit VisiMask
    // -------------------------------------------------------------------------
    auto surface = xray::pal::native_surface_handle::from_offscreen(301);
    vulkan::surface_adapter::set_surface_extent(surface, W, H);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_advanced_shading adv;
    check(adv.initialize(backend, textures, compiler), "vk_advanced_shading::initialize");

    vulkan::vk_gpu_skinning skinning;
    check(skinning.initialize(backend, compiler), "vk_gpu_skinning::initialize");

    auto raw_128 = build_synthetic_ogf(128, true, 95, 127);
    vulkan::ogf_model model;
    check(vulkan::parse_ogf_v4(raw_128.data(), raw_128.size(), model), "parse runtime 128-bone model");
    auto gpu_mesh = skinning.upload_mesh(model.meshes[0].skeletal_vertices, model.meshes[0].indices);
    check(gpu_mesh.valid(), "upload 128-bone skeletal mesh");

    float view[16], proj[16];
    float const eye[3] = {0.0f, 0.0f, -3.5f};
    float const target[3] = {0.0f, 0.0f, 0.0f};
    float const up[3] = {0.0f, 1.0f, 0.0f};
    vulkan::vk_scene_renderer::set_look_at_lh_vk(view, eye, target, up);
    vulkan::vk_scene_renderer::set_perspective_lh_vk(proj, 1.0f, 1.0f, 0.1f, 50.0f);

    vulkan::vk_advanced_material_params mp;
    std::memcpy(mp.camera_pos, eye, sizeof(mp.camera_pos));
    mp.light_intensity = 0.0f;
    mp.ambient = 0.92f;
    mp.pom_enabled = false;
    mp.tint[0] = 0.95f; mp.tint[1] = 0.75f; mp.tint[2] = 0.35f; mp.tint[3] = 1.0f;

    std::vector<float> bone_mats(128u * 16u, 0.0f);
    for (u32 b = 0; b < 128; ++b)
        vulkan::identity(bone_mats.data() + b * 16u);

    auto run_skin_frame = [&](u64 vis_lo, u64 vis_hi)
    {
        check(backend.begin_frame(), "begin_frame GPU skinning");
        backend.end_render_pass();

        skinning.dispatch_skinning(gpu_mesh, bone_mats.data(), 128, vis_lo, vis_hi);

        backend.begin_presentation_pass(false);
        adv.draw(gpu_mesh.as_advanced_mesh(), view, proj, mp, W, H);
        check(backend.end_frame(), "end_frame GPU skinning");
        check(backend.present(), "present GPU skinning");
        return backend.capture_frame();
    };

    // Frame 1: Bind pose (identity) -> quad centered in viewport
    auto f_bind = run_skin_frame(~0ull, ~0ull);
    u32 const c1 = avg_luma(f_bind, W / 2 - 12, H / 2 - 12, W / 2 + 12, H / 2 + 12);
    u32 const r1 = avg_luma(f_bind, W - 48, H / 2 - 12, W - 24, H / 2 + 12);
    std::fprintf(stderr, "[INFO] Skin bind center=%u right=%u\n", c1, r1);
    check(c1 > 150 && r1 < 40, "Bind-pose 128-bone mesh renders at center");

    // Frame 2: Translate bones 95 and 127 by +1.25 along X -> quad shifts cleanly to right side
    bone_mats[95u * 16u + 3u] = 1.25f;
    bone_mats[127u * 16u + 3u] = 1.25f;
    auto f_posed = run_skin_frame(~0ull, ~0ull);
    u32 const c2 = avg_luma(f_posed, W / 2 - 12, H / 2 - 12, W / 2 + 12, H / 2 + 12);
    u32 const r2 = avg_luma(f_posed, W - 48, H / 2 - 12, W - 24, H / 2 + 12);
    std::fprintf(stderr, "[INFO] Skin posed(b95,b127 +X) center=%u right=%u\n", c2, r2);
    check(r2 > 150 && c2 < 40, "GPU compute skinning deforms bones >64 (95 & 127) cleanly");

    // Frame 3: Clear bones 95 & 127 in upper 64-bit mask -> hidden bones collapse cleanly
    u64 const hide_95_127 = ~((1ull << (95u - 64u)) | (1ull << (127u - 64u)));
    auto f_hidden = run_skin_frame(~0ull, hide_95_127);
    u32 const r3 = avg_luma(f_hidden, W - 48, H / 2 - 12, W - 24, H / 2 + 12);
    std::fprintf(stderr, "[INFO] Skin hidden(b95,b127 off) right=%u\n", r3);
    check(r3 < 40, "128-bit bone visibility mask hides bones 95 & 127 cleanly");
    check(skinning.stats().dispatches == 3 && skinning.stats().vertices_skinned == 12, "Skinning stats recorded");

    vulkan::vk_scene_renderer scene;
    check(scene.initialize(backend, textures, compiler), "initialize OGF scene");
    auto scene_model = scene.upload_ogf(model);
    check(scene_model.submeshes.size() == 1, "upload OGF scene model");
    vulkan::vk_secondary_recorder recorder;
    check(recorder.initialize(backend), "initialize OGF secondary recorder");

    vulkan::scene_camera camera;
    std::memcpy(camera.position, eye, sizeof(eye));
    std::memcpy(camera.target, target, sizeof(target));
    camera.fov_y_rad = 1.0f;
    vulkan::scene_lighting lighting;
    lighting.sky_tint[0] = lighting.sky_tint[1] = lighting.sky_tint[2] = 0.0f;
    for (size_t i = 0; i < 3; ++i)
    {
        lighting.sun_color[i] = 0.0f;
        lighting.ambient_color[i] = 1.0f;
    }
    std::vector<vulkan::ogf_instance> instances(2);
    instances[0].model = instances[1].model = &scene_model;
    auto left_pose = bone_mats;
    left_pose[95u * 16u + 3u] = left_pose[127u * 16u + 3u] = -1.25f;
    auto prepare_scene = [&]
    {
        check(backend.begin_frame(), "begin OGF scene frame");
        backend.end_render_pass();
        scene.prepare_ogf_skinning(instances[0], left_pose);
        scene.prepare_ogf_skinning(instances[1], bone_mats);
    };
    auto finish_scene = [&]
    {
        check(backend.end_frame(), "end OGF scene frame");
        check(backend.present(), "present OGF scene frame");
        return backend.capture_frame();
    };

    prepare_scene();
    backend.begin_presentation_pass(false);
    scene.render_direct(camera, lighting, {}, {}, nullptr, instances);
    auto direct_frame = finish_scene();
    check(avg_luma(direct_frame, 24, 116, 48, 140) > 150
        && avg_luma(direct_frame, 208, 116, 232, 140) > 150,
        "Direct OGF draws use both poses of the same model independently");

    instances.emplace_back();
    instances.back().model = &scene_model;
    vulkan::vk_scene_renderer::set_translation(instances.back().world, 0.0f, 0.0f, 40.0f);
    prepare_scene();
    backend.begin_presentation_pass_secondary(false);
    std::array<std::vector<vulkan::secondary_draw_cmd>, vulkan::vk_secondary_recorder::BUCKET_COUNT> buckets;
    scene.build_frame_buckets(camera, lighting, {}, {}, nullptr, instances, buckets);
    auto const& draws = buckets[static_cast<size_t>(vulkan::render_bucket::dynamic_ogf)];
    check(draws.size() == 3 && draws[0].vb != draws[1].vb && draws[0].index_count == 6
        && draws[1].index_count == 6 && draws[2].index_count == 3 && draws[2].first_index == 6,
        "OGF secondary draws use independent skinned buffers and the selected SWI slice");
    std::vector<VkCommandBuffer> commands;
    recorder.record_buckets_parallel(backend, vulkan::secondary_pass_inheritance::from_backend(backend), buckets, commands);
    backend.execute_secondary_commands(commands);
    auto secondary_frame = finish_scene();
    check(avg_luma(secondary_frame, 24, 116, 48, 140) > 150
        && avg_luma(secondary_frame, 208, 116, 232, 140) > 150,
        "Secondary OGF draws render both skinned poses");

    recorder.shutdown();
    scene.destroy_ogf(scene_model);
    scene.shutdown();
    skinning.destroy_mesh(gpu_mesh);
    skinning.shutdown();
    adv.shutdown();
    textures.shutdown();
    backend.shutdown();

    auto const perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0, "Zero live GPU allocations on shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "Zero Vulkan validation errors");

    std::fprintf(stderr, "[PASS] h3_vk_gpu_skinning_128bones_contract\n");
    return 0;
}
