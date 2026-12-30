#include "rhi/shader_compiler.h"
#include "postprocess/vk_postprocess_stack.h"
#include "postprocess/vk_taa.h"
#include "scene/vk_level_loader.h"
#include "scene/vk_hud_daylight.h"
#include "scene/vk_ogf_loader.h"
#include "scene/vk_scene_renderer.h"
#include "shadows/vk_sun_shadow_grid.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <algorithm>
#include <array>
#include <cmath>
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
        std::fprintf(stderr, "[FAIL] h2_vk_level_ogf_scene_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void append_bytes(std::vector<u8>& dst, void const* src, size_t len)
{
    auto const* p = static_cast<u8 const*>(src);
    dst.insert(dst.end(), p, p + len);
}

void append_u32(std::vector<u8>& dst, u32 v) { append_bytes(dst, &v, 4); }
void append_u16(std::vector<u8>& dst, u16 v) { append_bytes(dst, &v, 2); }

std::vector<u8> make_chunk(u32 id, std::vector<u8> const& payload)
{
    std::vector<u8> out;
    out.reserve(8 + payload.size());
    append_u32(out, id);
    append_u32(out, static_cast<u32>(payload.size()));
    append_bytes(out, payload.data(), payload.size());
    return out;
}

#pragma pack(push, 1)
struct packed_level_vertex
{
    float px, py, pz;
    u32 normal_d3d;
    int16_t u, v;
    int16_t lu, lv;
    u32 baked_color = 0x00ffffffu;
    u32 tangent = 0x0180ff80u;
    u32 binormal = 0x00008080u;
};

struct d3d9_decl
{
    u16 stream, offset;
    u8 type, method, usage, usage_index;
};

struct ogf_hdr_bin
{
    u8 version;
    u8 type;
    u16 shader_id;
    float bb_min[3];
    float bb_max[3];
    float bs_c[3];
    float bs_r;
};

struct portal_bin
{
    u16 front, back;
    float verts[6][3];
    u32 count;
};

struct hom_poly_bin
{
    float v1[3], v2[3], v3[3];
    u32 flags;
};

struct ogf_fvf_vertex
{
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};
#pragma pack(pop)

std::vector<u8> build_synthetic_level_bytes()
{
    std::vector<u8> root;

    // 1. fsL_HEADER
    {
        std::vector<u8> hdr;
        append_u16(hdr, 14);
        append_u16(hdr, 1);
        auto ch = make_chunk(1, hdr);
        append_bytes(root, ch.data(), ch.size());
    }

    // 2. fsL_SHADERS
    {
        std::vector<u8> sh;
        append_u32(sh, 1);
        std::string const spec = "def_shaders\\def_aref/level_green,lmap1,lmap2";
        append_bytes(sh, spec.c_str(), spec.size() + 1);
        auto ch = make_chunk(2, sh);
        append_bytes(root, ch.data(), ch.size());
    }

    // 3. fsL_VISUALS (1 root hierarchy visual 0 + 1 leaf visual 1)
    {
        std::vector<u8> vis_container;

        // Visual 0: root MT_HIERRARHY
        {
            std::vector<u8> v0;
            ogf_hdr_bin h = {4, 1 /*MT_HIERRARHY*/, 0, {-3, -2, -1}, {0, 2, 1}, {-1.5f, 0, 0}, 3.0f};
            auto c_hdr = make_chunk(1, std::vector<u8>(reinterpret_cast<u8*>(&h), reinterpret_cast<u8*>(&h) + sizeof(h)));
            append_bytes(v0, c_hdr.data(), c_hdr.size());
            std::vector<u8> cl;
            append_u32(cl, 1);
            append_u32(cl, 1);
            auto c_cl = make_chunk(10, cl);
            append_bytes(v0, c_cl.data(), c_cl.size());
            auto vc = make_chunk(0, v0);
            append_bytes(vis_container, vc.data(), vc.size());
        }

        // Visual 1: leaf MT_PROGRESSIVE referencing VB=0, IB=0 with inline SWI.
        {
            std::vector<u8> v1;
            ogf_hdr_bin h = {4, 2 /*MT_PROGRESSIVE*/, 0, {-3.0f, -1.5f, -0.1f}, {-0.5f, 1.5f, 0.1f}, {-1.75f, 0.0f, 0.0f}, 2.0f};
            auto c_hdr = make_chunk(1, std::vector<u8>(reinterpret_cast<u8*>(&h), reinterpret_cast<u8*>(&h) + sizeof(h)));
            append_bytes(v1, c_hdr.data(), c_hdr.size());
            std::vector<u8> gc;
            append_u32(gc, 0); // vb_id
            append_u32(gc, 0); // v_base
            append_u32(gc, 4); // v_count
            append_u32(gc, 0); // ib_id
            append_u32(gc, 0); // i_base
            append_u32(gc, 6); // i_count
            auto c_gc = make_chunk(21, gc);
            append_bytes(v1, c_gc.data(), c_gc.size());
            std::vector<u8> swi(16, 0);
            append_u32(swi, 1); // window count
            append_u32(swi, 0); // index offset
            append_u16(swi, 2); // triangles
            append_u16(swi, 4); // vertices
            auto c_swi = make_chunk(6, swi);
            append_bytes(v1, c_swi.data(), c_swi.size());
            auto vc = make_chunk(1, v1);
            append_bytes(vis_container, vc.data(), vc.size());
        }

        auto ch = make_chunk(3, vis_container);
        append_bytes(root, ch.data(), ch.size());
    }

    // 4. fsL_PORTALS (1 portal linking sector 0 and sector 1)
    {
        portal_bin p = {};
        p.front = 0;
        p.back = 1;
        p.count = 4;
        p.verts[0][0] = -1.0f; p.verts[0][1] = 1.0f; p.verts[0][2] = 0.0f;
        p.verts[1][0] =  1.0f; p.verts[1][1] = 1.0f; p.verts[1][2] = 0.0f;
        p.verts[2][0] =  1.0f; p.verts[2][1] = -1.0f; p.verts[2][2] = 0.0f;
        p.verts[3][0] = -1.0f; p.verts[3][1] = -1.0f; p.verts[3][2] = 0.0f;
        auto ch = make_chunk(4, std::vector<u8>(reinterpret_cast<u8*>(&p), reinterpret_cast<u8*>(&p) + sizeof(p)));
        append_bytes(root, ch.data(), ch.size());
    }

    // 5. fsL_SECTORS (2 sectors: sector 0 -> portal 0 -> sector 1)
    {
        std::vector<u8> secs;
        for (u32 s = 0; s < 2; ++s)
        {
            std::vector<u8> sp;
            std::vector<u8> pids;
            append_u16(pids, 0);
            auto c_p = make_chunk(1, pids);
            append_bytes(sp, c_p.data(), c_p.size());
            std::vector<u8> rvid;
            append_u32(rvid, 0);
            auto c_r = make_chunk(2, rvid);
            append_bytes(sp, c_r.data(), c_r.size());
            auto sc = make_chunk(s, sp);
            append_bytes(secs, sc.data(), sc.size());
        }
        auto ch = make_chunk(8, secs);
        append_bytes(root, ch.data(), ch.size());
    }

    return root;
}

std::vector<u8> build_synthetic_level_geom_bytes()
{
    std::vector<u8> root;

    // fsL_VB (9)
    {
        std::vector<u8> vb;
        append_u32(vb, 1); // 1 VB
        d3d9_decl const decl[] = {
            {0, 0,  2 /*FLOAT3*/, 0, 0 /*POS*/, 0},
            {0, 12, 4 /*D3DCOLOR*/, 0, 3 /*NORMAL*/, 0},
            {0, 16, 6 /*SHORT2*/, 0, 5 /*TEXCOORD*/, 0},
            {0, 20, 6 /*SHORT2*/, 0, 5 /*TEXCOORD*/, 1},
            {0, 24, 4 /*D3DCOLOR*/, 0, 10 /*COLOR*/, 0},
            {0, 28, 4 /*D3DCOLOR*/, 0, 6 /*TANGENT*/, 0},
            {0, 32, 4 /*D3DCOLOR*/, 0, 7 /*BINORMAL*/, 0},
            {0x00ff, 0, 17 /*END*/, 0, 0, 0}
        };
        append_bytes(vb, decl, sizeof(decl));
        append_u32(vb, 4); // 4 vertices

        // Normal (0, 0, -1) with hemisphere visibility 18/255 in its alpha byte.
        u32 const nrm_neg_z = 0x12808000u;
        packed_level_vertex verts[4] = {
            {-3.0f, +1.5f, 0.0f, nrm_neg_z, 0,    0,    16384, 16384},
            {-0.5f, +1.5f, 0.0f, nrm_neg_z, 1024, 0,    16384, 16384},
            {-0.5f, -1.5f, 0.0f, nrm_neg_z, 1024, 1024, 16384, 16384},
            {-3.0f, -1.5f, 0.0f, nrm_neg_z, 0,    1024, 16384, 16384}
        };
        append_bytes(vb, verts, sizeof(verts));
        auto ch = make_chunk(9, vb);
        append_bytes(root, ch.data(), ch.size());
    }

    // fsL_IB (10)
    {
        std::vector<u8> ib;
        append_u32(ib, 1); // 1 IB
        append_u32(ib, 6); // 6 indices
        u16 const idx[6] = {0, 1, 2, 0, 2, 3};
        append_bytes(ib, idx, sizeof(idx));
        auto ch = make_chunk(10, ib);
        append_bytes(root, ch.data(), ch.size());
    }

    return root;
}

std::vector<u8> build_synthetic_level_hom_bytes()
{
    hom_poly_bin tri = {};
    tri.v1[0] = -10.0f; tri.v1[1] = -2.0f; tri.v1[2] = 5.0f;
    tri.v2[0] =  10.0f; tri.v2[1] = -2.0f; tri.v2[2] = 5.0f;
    tri.v3[0] =   0.0f; tri.v3[1] =  6.0f; tri.v3[2] = 5.0f;
    tri.flags = 1;
    std::vector<u8> p(reinterpret_cast<u8*>(&tri), reinterpret_cast<u8*>(&tri) + sizeof(tri));
    return make_chunk(1, p);
}

std::vector<u8> build_synthetic_ogf_v4_bytes()
{
    std::vector<u8> child;
    {
        ogf_hdr_bin h = {4, 0 /*MT_NORMAL*/, 0, {-1.0f, -1.5f, -0.1f}, {1.0f, 1.5f, 0.1f}, {0.0f, 0.0f, 0.0f}, 2.0f};
        auto c1 = make_chunk(1, std::vector<u8>(reinterpret_cast<u8*>(&h), reinterpret_cast<u8*>(&h) + sizeof(h)));
        append_bytes(child, c1.data(), c1.size());

        std::vector<u8> tex;
        std::string const tname = "prop\\prop_crate";
        std::string const sname = "models\\model";
        append_bytes(tex, tname.c_str(), tname.size() + 1);
        append_bytes(tex, sname.c_str(), sname.size() + 1);
        auto c2 = make_chunk(2, tex);
        append_bytes(child, c2.data(), c2.size());

        std::vector<u8> vdata;
        append_u32(vdata, 0x0112u); // XYZ | NORMAL | TEX1
        append_u32(vdata, 4);
        ogf_fvf_vertex const verts[4] = {
            {-1.0f, +1.5f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f},
            {+1.0f, +1.5f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f},
            {+1.0f, -1.5f, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 1.0f},
            {-1.0f, -1.5f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f}
        };
        append_bytes(vdata, verts, sizeof(verts));
        auto c3 = make_chunk(3, vdata);
        append_bytes(child, c3.data(), c3.size());

        std::vector<u8> idata;
        append_u32(idata, 6);
        u16 const idx[6] = {0, 1, 2, 0, 2, 3};
        append_bytes(idata, idx, sizeof(idx));
        auto c4 = make_chunk(4, idata);
        append_bytes(child, c4.data(), c4.size());
    }

    // Wrap in MT_HIERRARHY parent to verify recursive child OGF loading
    std::vector<u8> parent;
    {
        ogf_hdr_bin h = {4, 1 /*MT_HIERRARHY*/, 0, {-1.0f, -1.5f, -0.1f}, {1.0f, 1.5f, 0.1f}, {0.0f, 0.0f, 0.0f}, 2.0f};
        auto c1 = make_chunk(1, std::vector<u8>(reinterpret_cast<u8*>(&h), reinterpret_cast<u8*>(&h) + sizeof(h)));
        append_bytes(parent, c1.data(), c1.size());
        auto c_child = make_chunk(0, child);
        auto c9 = make_chunk(9, c_child);
        append_bytes(parent, c9.data(), c9.size());
    }
    return parent;
}

void read_rgb(vulkan::vulkan_backend::captured_frame const& frame, u32 x, u32 y, u8& r, u8& g, u8& b)
{
    size_t const idx = (size_t(y) * frame.width + x) * 4u;
    b = frame.bgra[idx + 0];
    g = frame.bgra[idx + 1];
    r = frame.bgra[idx + 2];
}

void check_sun_shadow_grid()
{
    // At medium quality the optimized far tile is half resolution. Check
    // both scales far from the origin, where rotating the grid is most visible.
    for (float texel : {40.0f / 2048.0f, 126.0f / 1024.0f})
    {
        vulkan::sun_shadow_grid grid;
        float camera[3] = {345.2f, 2.4f, -275.9f};
        float const receiver[3] = {camera[0], camera[1] - 1.5f, camera[2] + 3.0f};
        double previous[2] = {};
        for (int frame = 0; frame < 100; ++frame)
        {
            // Cross the old up-vector switch at abs(sun.y) == 0.98.
            float const angle = 0.201f + std::min(frame, 50) * 0.00002f;
            float const horizontal = std::sin(angle);
            if (frame > 50)
                camera[0] += 0.037f;
            grid.update(0.6f * horizontal, -std::cos(angle), 0.8f * horizontal, camera);
            float const focus[3] = {camera[0], camera[1], camera[2] + 12.0f};
            float view[16], center[3];
            grid.build_view(focus, texel, 320.0f, view, center);
            for (int row = 0; row < 3; ++row)
            {
                auto project = [&](float const point[3])
                {
                    auto const* axis = view + 4 * row;
                    return double(axis[0]) * point[0] + double(axis[1]) * point[1] + double(axis[2]) * point[2] + axis[3];
                };
                double const mid = row == 2 ? 160.0 : 0.0;
                check(std::abs(project(center) - mid) < 0.0002, "sun culling center matches light view");
                check(std::abs(project(focus) - mid) < (row == 2 ? 1.0 : texel) + 0.0002,
                    "sun grid tracks camera within one snap interval");
                if (row == 2)
                    continue;
                double const current = project(receiver) / texel;
                if (frame > 0)
                    check(std::abs(std::remainder(current - previous[row], 1.0)) < 0.01,
                        "nearby receiver keeps sub-texel phase during sun and camera motion");
                previous[row] = current;
            }
        }
    }
}

} // namespace

int main()
{
    check_sun_shadow_grid();

    // 1. Parse Anomaly-format level + level.geom + level.hom + OGF v4
    auto const level_bytes = build_synthetic_level_bytes();
    auto const geom_bytes = build_synthetic_level_geom_bytes();
    auto const hom_bytes = build_synthetic_level_hom_bytes();
    auto const ogf_bytes = build_synthetic_ogf_v4_bytes();

    vulkan::level_data level;
    check(vulkan::parse_level_file_bytes(level_bytes.data(), level_bytes.size(), level), "parse_level_file_bytes");
    check(vulkan::parse_level_geom_bytes(geom_bytes.data(), geom_bytes.size(), level.geom), "parse_level_geom_bytes");
    check(vulkan::parse_level_hom_bytes(hom_bytes.data(), hom_bytes.size(), level.hom_triangles), "parse_level_hom_bytes");

    check(level.sectors.size() == 2 && level.portals.size() == 1, "level sectors=2 and portals=1");
    check(level.hom_triangles.size() == 1, "level HOM triangles=1");
    check(level.geom.vertex_buffers.size() == 1 && level.geom.vertex_buffers[0].size() == 4, "level VB unpacked 4 vertices");
    // l01_escape: check the two atlas densities on solid fence panels. The
    // diagonal shares a top corner which must only be moved once.
    for (float height_texels : {3.0f, 17.0f})
    {
        auto fence = level;
        auto& material = fence.shaders[0];
        material.texture = height_texels == 3.0f ? "wood\\wood_veranda_02" : "wood\\wood_veranda_01";
        auto& vertices = fence.geom.vertex_buffers[0];
        for (auto& vertex : vertices)
        {
            vertex.lmap_uv[0] = (vertex.pos[0] < -1.0f ? 116.5f : 123.3f) / 1024.0f;
            vertex.lmap_uv[1] = (vertex.pos[1] > 0 ? 759.5f : 759.5f - height_texels) / 1024.0f;
            vertex.pos[1] = vertex.pos[1] > 0 ? 0.1f : 0.0f;
        }
        auto const top = vertices[0].lmap_uv[1];
        auto const bottom = vertices[2].lmap_uv[1];
        material.lmap2 = "lmap#6_2";
        vulkan::correct_cordon_fence_lightmaps(fence);
        check(vertices[0].lmap_uv[1] == top, "narrow cross rails retain their lightmap UVs");
        vertices[0].pos[1] = vertices[1].pos[1] = 1.68f;
        material.lmap2 = "lmap#5_2";
        vulkan::correct_cordon_fence_lightmaps(fence);
        check(vertices[0].lmap_uv[1] == top, "unrelated atlas remains unchanged");
        material.lmap2 = "lmap#6_2";
        vulkan::correct_cordon_fence_lightmaps(fence);
        float const inset = (top - vertices[0].lmap_uv[1]) * 1024.0f;
        check(inset >= 1.0f && inset <= 2.0f && vertices[0].lmap_uv[1] == vertices[1].lmap_uv[1]
            && vertices[2].lmap_uv[1] == bottom && vertices[3].lmap_uv[1] == bottom,
            "only upper fence corners move off the black border, once per vertex");
    }

    auto const& packed_lighting = level.geom.vertex_buffers[0][0];
    check(std::abs(packed_lighting.baked_hemi - 18.0f / 255.0f) < 0.0001f && packed_lighting.color[3] == 0.0f,
        "packed normals and vertex colors preserve separate hemisphere and sun visibility");
    check(packed_lighting.packed_tangent == 0x0180ff80u && packed_lighting.packed_binormal == 0x00008080u
        && std::abs(packed_lighting.uv[0] - 1.0f / (255.0f * 1024.0f)) < 1e-7f,
        "level.geom retains the tangent frame and fractional terrain UVs");
    auto visible_sectors = vulkan::compute_visible_sectors(level, 0);
    check(visible_sectors.size() == 2, "portal traversal visits both sectors");

    vulkan::ogf_model ogf;
    check(vulkan::parse_ogf_v4(ogf_bytes.data(), ogf_bytes.size(), ogf), "parse_ogf_v4");
    check(ogf.meshes.size() == 1 && ogf.meshes[0].indices.size() == 6, "OGF hierarchy parsed child mesh");

    // l05_bar: the guard door must meet both jambs in the closed pose.
    {
        auto door = ogf;
        auto& sheet = door.meshes.front();
        sheet.texture = "mtl\\mtl_pod_green";
        sheet.skeletal_vertices.resize(sheet.vertices.size());
        for (auto& vertex : sheet.vertices)
        {
            vertex.pos[0] = vertex.pos[0] < 0.f ? -1.205f : -0.004f;
            vertex.pos[1] = vertex.pos[1] < 0.f ? 0.0073f : 2.318f;
            vertex.pos[2] = 0.0569f;
            vertex.normal[2] = 0.85f;
        }
        check(vulkan::match_bar_guard_door(door) && sheet.texture == "prop\\prop_door7",
            "Rostok door uses the surrounding gate material");
        for (size_t i = 0; i < sheet.vertices.size(); ++i)
        {
            auto const& v = sheet.vertices[i];
            auto const& skin = sheet.skeletal_vertices[i];
            check(std::abs(v.uv[0] - (v.pos[1] < 1.f ? 0.43965f : 0.15507f)) < 0.002f
                && std::abs(v.uv[1] - (v.pos[0] < -1.f ? 0.4921f : 0.64017f)) < 0.001f
                && skin.uv[0] == v.uv[0] && skin.uv[1] == v.uv[1] && skin.normal[2] == 1.f,
                "gate UVs and exterior normal survive skinning");
        }
    }

    // 2. Initialize Vulkan 1.4 scene renderer
    auto surface = xray::pal::native_surface_handle::from_offscreen(102);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_scene_renderer scene;
    auto tv_sequence = std::make_shared<vulkan::texture_sequence>();
    auto load_sequence = [&](std::string const& name) { return name == "fx\\fx_stalker" ? tv_sequence : nullptr; };
    check(scene.initialize(backend, textures, compiler, load_sequence), "vk_scene_renderer::initialize");

    // Optional real Anomaly Bar lightmap DDS validation
    std::filesystem::path const bar_lmap = XRAY_ANOMALY_DATA_ROOT "/gamedata/levels/l05_bar/lmap#10_2.dds";
    if (std::filesystem::exists(bar_lmap))
    {
        auto real_lm = textures.load_dds_file(bar_lmap, "bar/lmap10_2");
        check(real_lm.handle != RHI_INVALID_HANDLE, "load real Anomaly Bar lightmap DDS");
    }

    // Textures for static level, dynamic OGF, and dual skybox cubemaps
    u8 const green_px[4]  = {0, 235, 0, 255};
    u8 const red_px[4]    = {235, 15, 0, 255};
    u8 const lmap_px[4]   = {180, 180, 180, 255};
    auto tex_green = textures.create_rgba8_2d("level_green", 1, 1, green_px);
    auto tex_red   = textures.create_rgba8_2d("ogf_red", 1, 1, red_px);
    auto tex_lmap1 = textures.create_rgba8_2d("lmap1", 1, 1, lmap_px);
    auto tex_lmap2 = textures.create_rgba8_2d("lmap2", 1, 1, lmap_px);

    std::array<std::vector<u8>, 6> blue_faces, red_faces;
    for (int f = 0; f < 6; ++f)
    {
        blue_faces[f] = {0, 0, 220, 255};
        red_faces[f]  = {220, 0, 0, 255};
    }
    auto sky0 = textures.create_cubemap_rgba8("sky_blue", 1, blue_faces);
    auto sky1 = textures.create_cubemap_rgba8("sky_red", 1, red_faces);

    auto gpu_lvl = scene.upload_level(level, {
        {"level_green", tex_green},
        {"lmap1", tex_lmap1},
        {"lmap2", tex_lmap2}
    });
    check(gpu_lvl.batches.size() == 1, "uploaded 1 static level batch");
    check(gpu_lvl.opaque_batches == 1 && gpu_lvl.alpha_test_batches == 0,
        "fully opaque texture stays opaque even with an alpha-reference shader name");

    auto gpu_ogf = scene.upload_ogf(ogf, tex_red.handle);
    check(gpu_ogf.submeshes.size() == 1, "uploaded 1 dynamic OGF submesh");

    vulkan::scene_camera cam;
    cam.position[0] = 0.0f; cam.position[1] = 0.0f; cam.position[2] = -5.0f;
    cam.target[0]   = 0.0f; cam.target[1]   = 0.0f; cam.target[2]   = 0.0f;

    vulkan::scene_lighting light;
    light.sun_direction[0] = 0.0f; light.sun_direction[1] = 0.0f; light.sun_direction[2] = 1.0f; // shining toward -Z normals
    light.sun_color[0] = 1.0f; light.sun_color[1] = 1.0f; light.sun_color[2] = 1.0f;
    light.ambient_color[0] = 0.35f; light.ambient_color[1] = 0.35f; light.ambient_color[2] = 0.35f;
    light.sky_blend = 0.5f;

    vulkan::ogf_instance inst;
    inst.model = &gpu_ogf;
    vulkan::vk_scene_renderer::set_translation(inst.world, 1.8f, 0.0f, 0.0f);

    check(backend.begin_frame(), "begin_frame");
    scene.render_direct(cam, light, sky0, sky1, &gpu_lvl, {inst});
    check(backend.end_frame(), "end_frame");
    check(backend.present(), "present");

    auto frame = backend.capture_frame();
    check(frame.width == 256 && frame.height == 256, "captured 256x256 scene");

    u8 r = 0, g = 0, b = 0;
    // Top center: dual-cubemap blended skybox (blue + red blend = strong R & B, low G)
    read_rgb(frame, 128, 16, r, g, b);
    check(r > 120 && b > 120 && g < 30, "dual-cubemap skybox blended blue+red into purple");

    // Left mid: static lightmapped green level geometry
    read_rgb(frame, 64, 128, r, g, b);
    check(g > 180 && r < 40 && b < 40, "static lightmapped level geometry rendered green");

    // Right mid: lit dynamic OGF instance
    read_rgb(frame, 196, 128, r, g, b);
    check(r > 180 && g < 110 && b < 40, "dynamic OGF visual rendered lit red");

    // Only the tangent-space normal faces the side light. Moving closer shrinks
    // both position and UV derivatives without changing the surface orientation.
    {
        u8 const bump_px[4] = {0, 128, 128, 255}; // X-Ray ABG normal along +U
        textures.create_rgba8_2d("side_lit_bump", 1, 1, bump_px, false);
        auto model = ogf;
        model.meshes.front().texture = "side_lit";
        auto gpu_model = scene.upload_ogf(model, tex_red.handle);
        vulkan::ogf_instance object;
        object.model = &gpu_model;
        vulkan::vk_scene_renderer::set_translation(object.world, 0.0f, 0.0f, 0.0f);
        auto side = light;
        side.exposure = 1.0f;
        side.sun_direction[0] = -1.0f;
        side.sun_direction[2] = 0.0f;
        std::fill_n(side.ambient_color, 3, 0.0f);
        auto render_bump = [&](float distance)
        {
            auto eye = cam;
            eye.position[2] = -distance;
            check(backend.begin_frame(), "OGF bump begin_frame");
            scene.render_direct(eye, side, {}, {}, nullptr, {object});
            check(backend.end_frame() && backend.present(), "present OGF bump");
            read_rgb(backend.capture_frame(), 128, 128, r, g, b);
            return int(r);
        };
        int const distant = render_bump(5.0f);
        check(distant > 150, "OGF bump receives side light at a distance");
        check(std::abs(render_bump(0.5f) - distant) <= 2, "OGF bump retains side light at close range");
        scene.destroy_ogf(gpu_model);
    }

    // Hanging lamps contain a shaft with explicit reverse faces and a separate
    // self-lit bulb. Exercise both additive materials on the same instance.
    {
        auto fixture = ogf;
        auto& shaft = fixture.meshes.front();
        shaft.shader = "models\\lightplanes";
        shaft.raw_indices = {0, 1, 2, 0, 2, 3, 2, 1, 0, 3, 2, 0};
        shaft.indices = shaft.raw_indices;
        auto bulb = ogf.meshes.front();
        bulb.shader = "models\\selflight";
        for (auto& vertex : bulb.vertices)
            vertex.pos[0] += 1.8f;
        fixture.meshes.push_back(bulb);
        auto gpu_fixture = scene.upload_ogf(fixture, tex_red.handle);
        vulkan::ogf_instance lamp;
        lamp.model = &gpu_fixture;
        lamp.tint[3] = 0.6f;
        auto indoor = light;
        indoor.exposure = 2.0f;
        std::fill_n(indoor.sky_tint, 3, 0.0f);
        vulkan::vk_secondary_recorder recorder;
        check(recorder.initialize(backend), "initialize lamp recorder");
        auto render_fixture = [&](bool secondary, vulkan::ogf_instance const& object, vulkan::scene_lighting const& lighting)
        {
            check(backend.begin_frame(), "fixture begin_frame");
            if (secondary)
            {
                backend.end_render_pass();
                backend.begin_presentation_pass_secondary(false);
                std::array<std::vector<vulkan::secondary_draw_cmd>, vulkan::vk_secondary_recorder::BUCKET_COUNT> buckets;
                scene.build_frame_buckets(cam, lighting, {}, {}, nullptr, {object}, buckets);
                std::vector<VkCommandBuffer> commands;
                recorder.record_buckets_parallel(backend, vulkan::secondary_pass_inheritance::from_backend(backend), buckets, commands);
                backend.execute_secondary_commands(commands);
            }
            else
                scene.render_direct(cam, lighting, {}, {}, nullptr, {object});
            check(backend.end_frame() && backend.present(), "present fixture");
            return backend.capture_frame();
        };
        for (bool secondary : {false, true})
        {
            auto const lit = render_fixture(secondary, lamp, indoor);
            read_rgb(lit, 128, 128, r, g, b);
            check(r > 25 && r < 125, "lamp shaft contributes once without washing out the background");
            read_rgb(lit, 210, 128, r, g, b);
            check(r > 140, "lamp bulb keeps its own emissive material");
        }
        float const angle = 1.35f;
        lamp.world[0] = lamp.world[10] = std::cos(angle);
        lamp.world[2] = std::sin(angle);
        lamp.world[8] = -std::sin(angle);
        read_rgb(render_fixture(false, lamp, indoor), 128, 128, r, g, b);
        check(r < 35, "lamp shaft fades when viewed edge-on");
        scene.destroy_ogf(gpu_fixture);

        // A one-sided window and a breakable pane can share the transparent
        // pass. Distinct mip colors expose any sharing of their material mode.
        auto windows = ogf;
        auto& pane = windows.meshes.front();
        pane.shader = "models\\window";
        pane.texture = "glas\\glas_g-01";
        auto single = pane;
        single.texture = "veh\\veh_zaz968";
        for (auto& vertex : single.vertices)
            vertex.pos[0] += 2.1f;
        auto reverse = pane.vertices;
        for (auto& vertex : reverse)
            vertex.normal[2] *= -1.0f;
        pane.vertices.insert(pane.vertices.end(), reverse.begin(), reverse.end());
        pane.raw_indices = {0, 1, 2, 4, 6, 5, 0, 2, 3, 4, 7, 6};
        pane.indices = pane.raw_indices;
        windows.meshes.insert(windows.meshes.begin(), single);

        rhi::texture_desc glass_desc;
        glass_desc.width = glass_desc.height = 4;
        glass_desc.mip_levels = 3;
        std::array<std::array<u8, 4>, 16> base;
        base.fill({255, 0, 255, 128});
        std::array<std::array<u8, 4>, 4> stains;
        stains.fill({0, 255, 255, 128});
        auto glass = backend.create_texture(glass_desc,
            {{0, 0, base.data(), sizeof(base), 16}, {1, 0, stains.data(), sizeof(stains), 8}, {2, 0, base.data(), 4, 4}});
        check(glass != RHI_INVALID_HANDLE, "create window mip chain");
        auto gpu_windows = scene.upload_ogf(windows, glass);
        check(gpu_windows.submeshes.size() == 2 && gpu_windows.submeshes[0].double_sided
            && !gpu_windows.submeshes[1].double_sided, "only paired window faces use backface culling");
        vulkan::ogf_instance window;
        window.model = &gpu_windows;
        auto diffuse = light;
        std::fill_n(diffuse.sky_tint, 3, 0.0f);
        std::fill_n(diffuse.sun_color, 3, 0.0f);
        std::fill_n(diffuse.ambient_color, 3, 1.0f);
        for (bool secondary : {false, true})
        {
            auto const image = render_fixture(secondary, window, diffuse);
            read_rgb(image, 215, 128, r, g, b);
            check(r > 100 && g < 30, "single-sided window keeps its original texture");
            int const single_layer = b;
            read_rgb(image, 128, 128, r, g, b);
            check(g > 80 && std::abs(int(b) - single_layer) <= 2,
                "magnified dirt uses filtered stains and blends only once");
        }
        scene.destroy_ogf(gpu_windows);
        backend.destroy_texture(glass);

        // A TV also has a static DDS with the same name. The .seq must win on
        // both recording paths and must not inherit lighting from its casing.
        auto tv = ogf;
        auto& screen = tv.meshes.front();
        screen.shader = "models\\selflightl";
        screen.texture = "fx\\fx_stalker";
        textures.create_rgba8_2d(screen.texture, 1, 1, lmap_px);
        tv_sequence->frames = {tex_red, tex_green, tex_green};
        tv_sequence->frame_duration_ms = 100;
        auto casing = ogf.meshes.front();
        casing.texture = "ogf_red";
        for (auto& vertex : casing.vertices)
            vertex.pos[0] += 1.8f;
        tv.meshes.insert(tv.meshes.begin(), casing);
        auto gpu_tv = scene.upload_ogf(tv);
        vulkan::ogf_instance television;
        television.model = &gpu_tv;
        auto dark = light;
        std::fill_n(dark.sun_color, 3, 0.0f);
        std::fill_n(dark.ambient_color, 3, 0.0f);
        for (bool secondary : {false, true})
        {
            for (u32 time : {99u, 100u, 299u, 300u})
            {
                dark.continual_time_ms = time;
                auto const image = render_fixture(secondary, television, dark);
                read_rgb(image, 128, 128, r, g, b);
                bool const red = time == 99u || time == 300u;
                check((red ? r > 200 && g < 100 : g > 200 && r < 30) && b < 30,
                    "TV uses the self-lit sequence at 10 fps including repeats and wraparound");
            }
        }
        scene.destroy_ogf(gpu_tv);
        recorder.shutdown();
    }

    auto vertex_lit_level = level;
    vertex_lit_level.shaders[0].lmap1.clear();
    vertex_lit_level.shaders[0].lmap2.clear();
    auto indoor_light = light;
    indoor_light.exposure = 1.0f;
    indoor_light.ambient_color[1] = 0.04f;
    indoor_light.hemi_color[1] = 1.0f;
    auto render_vertex_lighting = [&](vulkan::level_data const& input)
    {
        auto uploaded = scene.upload_level(input);
        check(backend.begin_frame(), "vertex lighting begin_frame");
        scene.render_direct(cam, indoor_light, {}, {}, &uploaded, {});
        check(backend.end_frame() && backend.present(), "present vertex lighting");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        scene.destroy_level(uploaded);
        return g;
    };
    // l05_bar: the basement ceiling and hearth lintel have no baked sun,
    // but their lightmap alpha reaches 11 and 18 respectively. The static
    // vertex-lit grill prop reaches 33. Isolate sky from the warm local lamps.
    auto render_baked_sky = [&](u8 hemi, u8 sun)
    {
        u8 const sun_px[] = {0, 0, 0, sun};
        u8 const hemi_px[] = {0, 0, 0, hemi};
        auto sun_tex = textures.create_rgba8_2d("test_sun_" + std::to_string(sun), 1, 1, sun_px);
        auto hemi_tex = textures.create_rgba8_2d("test_hemi_" + std::to_string(hemi), 1, 1, hemi_px);
        auto uploaded = scene.upload_level(level, {
            {"level_green", tex_green}, {"lmap1", sun_tex}, {"lmap2", hemi_tex}
        });
        check(backend.begin_frame(), "baked sky begin_frame");
        scene.render_direct(cam, indoor_light, {}, {}, &uploaded, {});
        check(backend.end_frame() && backend.present(), "present baked sky");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        scene.destroy_level(uploaded);
        return g;
    };
    auto const ambient_only = render_baked_sky(0, 0);
    auto const window_light = render_baked_sky(11, 0);
    auto const fence_light = render_baked_sky(26, 0);
    auto const shaded_green = render_vertex_lighting(vertex_lit_level);
    check(window_light > ambient_only && fence_light > window_light && shaded_green > ambient_only,
        "weak sky lighting remains visible at windows, on fences and on static props");
    indoor_light.sky_occluder = {{-1.5f, 0.f, 0.f}, {2.f, 2.f, 1.f}};
    check(render_baked_sky(11, 0) == ambient_only && render_baked_sky(18, 0) == ambient_only,
        "weak basement lightmap residuals cannot light the ceiling or hearth");
    for (auto& vertex : vertex_lit_level.geom.vertex_buffers[0])
        vertex.baked_hemi = 33.0f / 255.0f;
    check(render_vertex_lighting(vertex_lit_level) == ambient_only,
        "indoor static props do not infer direct sun from residual hemisphere visibility");

    indoor_light.sky_occluder.center[0] = 10.0f;
    check(render_baked_sky(11, 0) == window_light && render_baked_sky(26, 0) == fence_light
        && render_baked_sky(11, 128) > window_light,
        "a sealed room elsewhere on the level does not suppress sky or sun");
    indoor_light.sky_occluder = {};
    for (auto& vertex : vertex_lit_level.geom.vertex_buffers[0])
    {
        vertex.baked_hemi = 1.0f;
        vertex.color[3] = 1.0f;
    }
    check(render_vertex_lighting(vertex_lit_level) > 2 * shaded_green,
        "indoor static props retain their baked visibility under outdoor lighting");

    // The Rostok net has a coincident reverse face with its own baked lighting.
    auto net_level = level;
    net_level.shaders[0].shader = "def_shaders\\def_trans";
    net_level.shaders[0].texture = "prop\\prop_mask_setka";
    auto& net_vertices = net_level.geom.vertex_buffers[0];
    auto reverse_face = net_vertices;
    for (auto& vertex : reverse_face)
    {
        vertex.pos[2] = 0.6f * vertex.pos[1];
        vertex.normal[1] = -0.5145f;
        vertex.normal[2] = 0.8575f;
        vertex.lmap_uv[0] = 0.75f;
        vertex.baked_hemi = 0.3f;
    }
    for (auto& vertex : net_vertices)
    {
        vertex.pos[2] = 0.6f * vertex.pos[1];
        vertex.normal[1] = 0.5145f;
        vertex.normal[2] = -0.8575f;
        vertex.lmap_uv[0] = 0.25f;
        vertex.baked_hemi = 0.3f;
    }
    net_vertices.insert(net_vertices.end(), reverse_face.begin(), reverse_face.end());
    auto& net_indices = net_level.geom.index_buffers[0];
    net_indices.insert(net_indices.end(), {4, 6, 5, 4, 7, 6});
    auto& net_visual = net_level.visuals[1];
    net_visual.swi_num_tris = 0;
    net_visual.v_count = 8;
    net_visual.i_count = 12;

    u8 const net_albedo[] = {40, 220, 40, 192};
    u8 const net_hemi[] = {0, 0, 0, 160, 0, 0, 0, 8};
    auto const net_tex = textures.create_rgba8_2d("prop\\prop_mask_setka", 1, 1, net_albedo);
    auto const net_hemi_tex = textures.create_rgba8_2d("net_hemi", 2, 1, net_hemi);
    auto gpu_net = scene.upload_level(net_level,
        {{"prop\\prop_mask_setka", net_tex}, {"lmap1", tex_lmap1}, {"lmap2", net_hemi_tex}});
    check(gpu_net.transparent_batches == 1, "the net retains alpha blending");
    auto net_light = indoor_light;
    auto render_net = [&](vulkan::scene_camera const& view, u32 x)
    {
        check(backend.begin_frame(), "net begin_frame");
        scene.render_direct(view, net_light, {}, {}, &gpu_net, {});
        check(backend.end_frame() && backend.present(), "present net");
        read_rgb(backend.capture_frame(), x, 128, r, g, b);
        return g;
    };
    auto reverse_view = cam;
    reverse_view.position[2] = -cam.position[2];
    auto const front = render_net(cam, 64);
    auto const back = render_net(reverse_view, 192);
    check(front > back + 30 && back > 0, "direct sun still distinguishes the sides of the net");
    auto& net_batch = gpu_net.batches.front();
    net_batch.index_count = 6;
    check(render_net(cam, 64) == front, "the reverse face cannot darken the front of the net");
    net_batch.index_offset += 6;
    check(render_net(reverse_view, 192) == back, "the back of the net draws only its own face");

    std::fill_n(net_light.sun_color, 3, 0.0f);
    auto const back_sky = render_net(reverse_view, 192);
    net_batch.index_offset -= 6;
    auto const front_sky = render_net(cam, 64);
    check(front_sky > back_sky + 4 && back_sky > front_sky * 3 / 5,
        "the inside of the net is shaded under diffuse sky");
    auto const net_hemi_slot = net_batch.lmap2_slot;
    net_batch.lmap2_tex = tex_lmap2.handle;
    if (backend.supports_bindless())
        net_batch.lmap2_slot = backend.register_bindless_texture(tex_lmap2.handle);
    check(render_net(cam, 64) == front_sky, "a brighter lightmap chart cannot change the outside sky fill");
    net_batch.index_offset += 6;
    check(render_net(reverse_view, 192) == back_sky, "a brighter lightmap chart cannot change the inside sky fill");
    net_batch.lmap2_tex = net_hemi_tex.handle;
    net_batch.lmap2_slot = net_hemi_slot;

    net_batch.is_camouflage_net = false;
    check(back_sky > render_net(reverse_view, 192) + 10, "skylight reaches the underside of the net");
    net_light.hemi_color[1] = 0.0f;
    auto const sky_off = render_net(reverse_view, 192);
    net_batch.is_camouflage_net = true;
    check(render_net(reverse_view, 192) == sky_off, "net transmission follows the sky brightness");
    scene.destroy_level(gpu_net);

    // The alpha channel of the terrain mask selects the fourth detail layer.
    u8 const terrain_pixel[] = {128, 128, 128, 0};
    u8 const mask_pixel[] = {0, 0, 0, 255};
    u8 const detail_pixels[5][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {255, 255, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 255}};
    auto const terrain_base = textures.create_rgba8_2d("terrain_base", 1, 1, terrain_pixel);
    auto const terrain_mask = textures.create_rgba8_2d("terrain_base_mask", 1, 1, mask_pixel);
    rhi::texture_desc detail_desc;
    detail_desc.type = rhi::texture_type::type_2d_array;
    detail_desc.array_layers = 5;
    std::vector<rhi::texture_subresource_data> detail_upload;
    for (u32 layer = 0; layer < detail_desc.array_layers; ++layer)
        detail_upload.push_back({0, layer, detail_pixels[layer], 4, 4});
    auto const terrain_color = backend.create_texture(detail_desc, detail_upload);
    u8 const flat_normal[4] = {0, 255, 128, 128};
    u8 const raised_normal[4] = {0, 140, 128, 255};
    for (u32 layer = 0; layer < detail_desc.array_layers; ++layer)
        detail_upload[layer].data = layer == 3 ? raised_normal : flat_normal;
    auto const terrain_bump = backend.create_texture(detail_desc, detail_upload);
    check(terrain_color != RHI_INVALID_HANDLE && terrain_bump != RHI_INVALID_HANDLE, "created terrain color and bump layers");
    vulkan::terrain_detail_textures const terrain_layers{terrain_color, terrain_bump};
    level.shaders[0].shader = "def_shaders\\def_impl";
    level.shaders[0].texture = "terrain_base";
    auto terrain = scene.upload_level(level, {
        {"terrain_base", terrain_base},
        {"terrain_base_mask", terrain_mask},
        {"lmap1", tex_lmap1},
        {"lmap2", tex_lmap2}
    }, std::span(&terrain_layers, 1));
    check(terrain.opaque_batches == 1 && terrain.alpha_test_batches == 0 && terrain.terrain_batches == 1,
        "terrain uses the opaque mask-blended draw with zero base alpha");
    check(backend.begin_frame(), "terrain begin_frame");
    scene.render_direct(cam, light, {}, {}, &terrain, {});
    check(backend.end_frame() && backend.present(), "present terrain");
    read_rgb(backend.capture_frame(), 64, 128, r, g, b);
    check(b > 180 && r < 30 && g < 30, "terrain rendered the layer selected by the alpha mask channel");
    scene.destroy_level(terrain);

    // At close range the terrain UVs can be nearly constant across a pixel quad.
    level.shaders[0].terrain_detail_scale = 1.0f;
    for (auto& vertex : level.geom.vertex_buffers[0])
    {
        vertex.uv[0] *= 0.0001f;
        vertex.uv[1] *= 0.0001f;
    }
    auto terrain_close = scene.upload_level(level, {{"terrain_base_mask", terrain_mask}}, std::span(&terrain_layers, 1));
    auto terrain_light = light;
    terrain_light.exposure = 1.0f;
    terrain_light.ambient_color[0] = terrain_light.ambient_color[1] = terrain_light.ambient_color[2] = 0.0f;
    terrain_light.sun_direction[1] = -1.0f;
    terrain_light.sun_direction[2] = 0.0f;
    check(backend.begin_frame(), "close terrain begin_frame");
    scene.render_direct(cam, terrain_light, {}, {}, &terrain_close, {});
    check(backend.end_frame() && backend.present(), "present close terrain");
    read_rgb(backend.capture_frame(), 64, 128, r, g, b);
    check(b > 150 && r < 30 && g < 30, "terrain bump remains lit by its authored tangent when UV derivatives are small");
    scene.destroy_level(terrain_close);

    u8 const empty_mask_pixel[] = {0, 0, 0, 0};
    auto const empty_mask = textures.create_rgba8_2d("terrain_empty_mask", 1, 1, empty_mask_pixel);
    auto unpainted = scene.upload_level(level, {
        {"terrain_base_mask", empty_mask},
        {"lmap1", tex_lmap1},
        {"lmap2", tex_lmap2}
    }, std::span(&terrain_layers, 1));
    check(backend.begin_frame(), "primary terrain detail begin_frame");
    scene.render_direct(cam, light, {}, {}, &unpainted, {});
    check(backend.end_frame() && backend.present(), "present primary terrain detail");
    read_rgb(backend.capture_frame(), 64, 128, r, g, b);
    check(g > 180 && r < 30 && b < 30, "unpainted mask pixels use the authored primary detail");
    scene.destroy_level(unpainted);
    backend.destroy_texture(terrain_bump);
    backend.destroy_texture(terrain_color);

    // A floor below the camera blocks direct light from a lamp under the receiver.
    vulkan::vk_lru_shadow_atlas atlas;
    check(atlas.initialize(backend, textures, compiler), "initialize local shadow atlas");
    vulkan::scene_vertex const floor_vertices[] = {
        {{-4.0f, -0.65f, -3.0f}}, {{0.0f, -0.65f, -3.0f}},
        {{0.0f, -0.65f, 0.5f}}, {{-4.0f, -0.65f, 0.5f}}
    };
    u16 const floor_indices[] = {0, 1, 2, 0, 2, 3};
    vulkan::gpu_level_batch floor;
    floor.vb = backend.create_buffer(rhi::buffer_type::vertex, sizeof(floor_vertices), floor_vertices);
    floor.ib = backend.create_buffer(rhi::buffer_type::index, sizeof(floor_indices), floor_indices);
    floor.index_count = 6;
    floor.bbox_min[0] = -4.0f;
    floor.bbox_min[1] = floor.bbox_max[1] = -0.65f;
    floor.bbox_min[2] = -3.0f;
    floor.bbox_max[2] = 0.5f;
    auto shadow_geometry = gpu_lvl;
    shadow_geometry.batches.push_back(floor);

    float overlay_view[16];
    float overlay_projection[16];
    vulkan::vk_scene_renderer::set_look_at_lh_vk(overlay_view, cam.position, cam.target, cam.up);
    vulkan::vk_scene_renderer::apply_camera_projection(cam, overlay_projection);
    auto overlay_model = inst;
    vulkan::vk_scene_renderer::set_translation(overlay_model.world, -1.5f, 0.0f, 0.0f);

    // A narrow window opens onto a gap before an opposing overhang. Only
    // downward rays fit through the window, and the far endpoint is roofed.
    {
        auto sample = [](bool window, bool roof, float outdoors = 0.f)
        {
            return vulkan::sample_hud_daylight({}, 0.08f,
                [=](vulkan::hud_point const& origin, vulkan::hud_point const& dir, float range)
                {
                    if (dir[1] >= 0.8f)
                    {
                        bool const in_gap = origin[2] < -0.35f && origin[2] > -0.7f;
                        return vulkan::sky_probe_ray{roof && !in_gap ? 2.f : range};
                    }
                    if (window && dir[2] < -0.9f && dir[1] < -0.1f && dir[1] > -0.35f)
                        return vulkan::sky_probe_ray{std::min(range, -1.1f / dir[2])};
                    return vulkan::sky_probe_ray{std::min(range, 0.3f)};
                }, outdoors);
        };
        auto const sealed = sample(false, true);
        auto const open = sample(true, false);
        auto const window = sample(true, true);
        check(sealed.bounce == 0.f && sealed.directional == vulkan::hud_light_cube{},
            "no reflected sky in a sealed room");
        check(window.directional[5] > window.directional[4] && window.bounce > 0.f
            && window.bounce <= 0.5f * open.bounce,
            "a close window admits directional light and reflects less sky than outdoors");
        auto const under_branch = sample(true, true, 1.f);
        check(under_branch.directional == vulkan::hud_light_cube{} && under_branch.bounce > sealed.bounce
            && under_branch.bounce < open.bounce,
            "an outdoor obstruction reduces diffuse light without creating window lighting");
        auto const porch = vulkan::sample_hud_daylight({}, 0.08f,
            [](vulkan::hud_point const&, vulkan::hud_point const& dir, float range)
            {
                return vulkan::sky_probe_ray{dir[1] >= 0.8f && dir[0] > 0.f ? range : 0.3f};
            });
        check(porch.bounce > 0.f && porch.bounce < open.bounce,
            "partial sky visibility under eaves yields intermediate reflected light");

        auto const canopy_trace = [](vulkan::hud_point const&, vulkan::hud_point const&, float range)
        {
            return vulkan::sky_probe_ray{range, 0.65f};
        };
        auto const canopy_sky = vulkan::sample_overhead_sky({}, 15.f, canopy_trace);
        auto const canopy = vulkan::sample_hud_daylight({}, 0.08f, canopy_trace);
        check(canopy_sky.openness == 1.f && canopy_sky.visible_light < canopy_sky.openness
            && canopy.bounce > window.bounce && canopy.bounce < open.bounce,
            "a translucent canopy attenuates daylight without enclosing the camera");

        std::array<std::vector<u8>, 6> dark_faces;
        for (auto& face : dark_faces)
            face = {4, 4, 4, 255};
        auto const dark_env = textures.create_cubemap_rgba8("dark HUD environment", 1, dark_faces);
        check(dark_env.handle != RHI_INVALID_HANDLE, "create a dim environment map for HUD daylight");

        auto render_dynamic_model = [&](float sky_bounce, bool hud)
        {
            auto model = overlay_model;
            model.has_hemi_cube = true;
            model.sun_factor = 0.f;
            model.sky_bounce = sky_bounce;
            // Faces on the back of the hand see very little of the window.
            std::fill_n(model.hemi_cube, 6, 1.f / 255.f);
            vulkan::scene_lighting sky;
            sky.exposure = 1.f;
            sky.srgb_output = true;
            sky.direct_swapchain = true;
            sky.ambient_color[0] = 0.01f;
            sky.hemi_color[0] = 1.5f;
            sky.env0_bindless_slot = dark_env.bindless_slot;
            check(backend.begin_frame(), "HUD daylight begin_frame");
            if (hud)
                scene.render_overlay_models(overlay_view, overlay_projection, sky, {model});
            else
                scene.render_direct(cam, sky, {}, {}, nullptr, {model});
            check(backend.end_frame() && backend.present(), "present HUD daylight");
            read_rgb(backend.capture_frame(), 64, 128, r, g, b);
            return r;
        };
        auto const dark = render_dynamic_model(sealed.bounce, true);
        auto const indoors = render_dynamic_model(window.bounce, true);
        auto const in_tree_shade = render_dynamic_model(canopy.bounce, true);
        auto const outdoors = render_dynamic_model(open.bounce, true);
        check(indoors > dark + 8 && in_tree_shade > indoors && outdoors > in_tree_shade,
            "reflected daylight lights both HUD models and stays brighter outdoors");
        auto const shaded_npc = render_dynamic_model(0.f, false);
        check(render_dynamic_model(0.12f, false) > shaded_npc + 15,
            "reflected sky illuminates world models under a canopy");
    }

    auto render_lamp = [&](u32 type, float height, bool shadows, bool overlay = false, float virtual_size = 0.0f)
    {
        vulkan::scene_lighting lamp_lighting;
        lamp_lighting.exposure = 1.0f;
        for (u32 axis = 0; axis < 3; ++axis)
        {
            lamp_lighting.sun_color[axis] = 0.0f;
            lamp_lighting.ambient_color[axis] = 0.02f;
        }
        vulkan::scene_dynamic_light lamp;
        lamp.type = type;
        lamp.position[0] = -1.5f;
        lamp.position[1] = height;
        lamp.position[2] = -2.0f;
        lamp.direction[1] = -height;
        lamp.direction[2] = 2.0f;
        lamp.range = 8.0f;
        lamp.virtual_size = virtual_size;
        lamp.color[0] = lamp.color[1] = lamp.color[2] = 3.0f;
        lamp.casts_shadow = shadows;
        lamp_lighting.dynamic_lights.push_back(lamp);

        check(backend.begin_frame(), "local light begin_frame");
        backend.end_render_pass();
        auto const faces = scene.render_local_shadows(atlas, lamp_lighting, &shadow_geometry, {});
        check((faces != 0) == shadows, "render depth faces only for shadow-casting lights");
        check(lamp_lighting.local_shadows[0].tile_size == (shadows ? 512u : 0u),
            "a single local lamp has a higher-resolution shadow map when enabled");
        backend.begin_presentation_pass(false);
        if (overlay)
            scene.render_overlay_models(overlay_view, overlay_projection, lamp_lighting, {overlay_model});
        else
            scene.render_direct(cam, lamp_lighting, {}, {}, &gpu_lvl, {});
        check(backend.end_frame() && backend.present(), "present local light");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        return overlay ? r : g;
    };

    for (u32 const type : {1u, 2u})
    {
        auto const unoccluded = render_lamp(type, -2.0f, false);
        auto const blocked = render_lamp(type, -2.0f, true);
        auto const same_side = render_lamp(type, 2.0f, true);
        check(unoccluded > 100 && blocked < unoccluded / 4 && same_side > unoccluded * 3 / 4,
            "floor blocks point and spot lamps below it, while lamps on the receiver side still light it");

        auto const overlay_unoccluded = render_lamp(type, -2.0f, false, true);
        auto const overlay_blocked = render_lamp(type, -2.0f, true, true);
        auto const overlay_same_side = render_lamp(type, 2.0f, true, true);
        check(overlay_unoccluded > 100 && overlay_blocked < overlay_unoccluded / 4
            && overlay_same_side > overlay_unoccluded * 3 / 4,
            "first-person overlay models receive the world shadow atlas for point and spot lamps");
    }

    // A flashlight projects the edge of a moving OGF onto the green wall beyond 12 m.
    {
        vulkan::scene_lighting flashlight;
        flashlight.exposure = 1.0f;
        std::fill_n(flashlight.sun_color, 3, 0.0f);
        std::fill_n(flashlight.ambient_color, 3, 0.02f);
        auto& spot = flashlight.dynamic_lights.emplace_back();
        spot.type = 2;
        spot.position[0] = -1.5f;
        spot.position[2] = -13.0f;
        spot.direction[1] = 0.0f;
        spot.direction[2] = 1.0f;
        spot.cone_rad = 1.2f;
        spot.range = 24.0f;
        spot.casts_shadow = true;
        std::fill_n(spot.color, 3, 3.0f);
        auto blocker = inst;
        vulkan::vk_scene_renderer::set_translation(blocker.world, -2.5f, 0.0f, -6.5f);
        auto render_flashlight = [&]()
        {
            check(backend.begin_frame(), "flashlight begin_frame");
            backend.end_render_pass();
            auto const faces = scene.render_local_shadows(atlas, flashlight, &gpu_lvl, {blocker});
            check(flashlight.local_shadow_mask == 1, "flashlight retains its shadow");
            backend.begin_presentation_pass(false);
            scene.render_direct(cam, flashlight, {}, {}, &gpu_lvl, {});
            check(backend.end_frame() && backend.present(), "present flashlight");
            return faces;
        };
        check(render_flashlight() > 0, "flashlight builds a shadow map");
        check(render_flashlight() == 0, "unchanged flashlight and casters reuse the map");
        auto const edge = backend.capture_frame();
        read_rgb(edge, 42, 128, r, g, b);
        int const dark = g;
        read_rgb(edge, 85, 128, r, g, b);
        int const lit = g;
        check(lit - dark > 100, "flashlight keeps a distinct shadow and lit region");
        u32 transition_pixels = 0;
        for (u32 x = 43; x < 85; ++x)
        {
            read_rgb(edge, x, 128, r, g, b);
            if (g > dark + 10 && g < lit - 10)
                ++transition_pixels;
        }
        check(transition_pixels >= 4 && transition_pixels <= 10, "filtered flashlight edge beyond 12 m");
        spot.direction[0] += 0.003f;
        check(render_flashlight() > 0, "small flashlight rotations update shadows immediately");
        spot.position[0] += 0.002f;
        check(render_flashlight() > 0, "small flashlight translations update shadows immediately");
        blocker.world[3] += 0.002f;
        check(render_flashlight() > 0, "small caster movements update flashlight shadows immediately");
        blocker.world[3] += 0.25f;
        check(render_flashlight() > 0, "moving caster updates over cached static depth");
        read_rgb(backend.capture_frame(), 70, 128, r, g, b);
        check(g < dark + 10, "newly occluded wall darkens in the same frame");
        check(render_flashlight() == 0, "settled caster reuses updated depth");
    }

    // virtual_size pushes the shadow near plane past an enclosing lamp fixture (ray crosses floor at z ~= 0.22m).
    {
        auto const fixture_blocked = render_lamp(1, -0.73f, true, false, 0.0f);
        auto const fixture_cleared = render_lamp(1, -0.73f, true, false, 0.30f);
        check(fixture_blocked < 40 && fixture_cleared > 100,
            "virtual_size prevents an adjacent lamp fixture from self-shadowing local lights");
    }

    vulkan::scene_lighting crowded_lighting;
    vulkan::scene_dynamic_light point;
    point.position[0] = -1.5f;
    point.position[1] = -2.0f;
    point.position[2] = -2.0f;
    point.range = 8.0f;
    point.casts_shadow = true;
    crowded_lighting.dynamic_lights.assign(vulkan::k_max_local_shadow_lights, point);
    check(backend.begin_frame(), "begin packed local shadow frame");
    backend.end_render_pass();
    scene.render_local_shadows(atlas, crowded_lighting, &shadow_geometry, {});
    backend.begin_presentation_pass(false);
    check(backend.end_frame() && backend.present(), "present packed local shadow frame");
    check(crowded_lighting.local_shadow_mask == (1u << vulkan::k_max_local_shadow_lights) - 1u,
        "every point lamp keeps its shadow when the atlas is crowded");
    check(crowded_lighting.local_shadows[0].tile_size == 512
        && crowded_lighting.local_shadows[vulkan::k_max_local_shadow_lights - 1].tile_size == 256,
        "prioritize higher-resolution local shadows within the available space");

    // A lower-ranked surface lamp must not turn into an unshadowed fill when the
    // basement already uses the full shadow budget. Keep authored fills after it.
    {
        auto overflow = crowded_lighting;
        overflow.exposure = 1.0f;
        for (u32 axis = 0; axis < 3; ++axis)
            overflow.sun_color[axis] = overflow.ambient_color[axis] = 0.0f;
        auto surface = point;
        surface.color[1] = 3.0f;
        overflow.dynamic_lights.push_back(surface);
        auto fill = point;
        fill.casts_shadow = false;
        fill.position[0] = 50.0f;
        overflow.dynamic_lights.push_back(fill);
        check(backend.begin_frame(), "begin overflow lamp frame");
        backend.end_render_pass();
        scene.render_local_shadows(atlas, overflow, &shadow_geometry, {});
        backend.begin_presentation_pass(false);
        scene.render_direct(cam, overflow, {}, {}, &gpu_lvl, {});
        check(backend.end_frame() && backend.present(), "present overflow lamp frame");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        check(g < 40, "a lamp beyond the shadow budget cannot shine through a floor");
        check(overflow.dynamic_lights.size() == vulkan::k_max_local_shadow_lights + 1
            && !overflow.dynamic_lights.back().casts_shadow,
            "shadow budget preserves later unshadowed fills");
    }

    {
        // Verify light slots >= 16 (up to k_max_scene_lights = 32) illuminate geometry via the 32-bit mask.
        vulkan::scene_lighting many_lights;
        many_lights.sun_color[0] = many_lights.sun_color[1] = many_lights.sun_color[2] = 0.0f;
        many_lights.ambient_color[0] = many_lights.ambient_color[1] = many_lights.ambient_color[2] = 0.0f;
        vulkan::scene_dynamic_light distant_fill;
        distant_fill.position[0] = 50.0f;
        distant_fill.position[1] = 50.0f;
        distant_fill.position[2] = 50.0f;
        distant_fill.range = 2.0f;
        distant_fill.color[0] = 0.1f;
        distant_fill.color[1] = 0.1f;
        distant_fill.color[2] = 0.1f;
        distant_fill.type = 1;
        many_lights.dynamic_lights.assign(20, distant_fill);
        vulkan::scene_dynamic_light high_slot_lamp;
        high_slot_lamp.position[0] = -1.5f;
        high_slot_lamp.position[1] = 2.0f;
        high_slot_lamp.position[2] = -2.0f;
        high_slot_lamp.range = 8.0f;
        high_slot_lamp.color[0] = 3.0f;
        high_slot_lamp.color[1] = 3.0f;
        high_slot_lamp.color[2] = 3.0f;
        high_slot_lamp.type = 1;
        many_lights.dynamic_lights.push_back(high_slot_lamp);
        check(backend.begin_frame(), "begin 32-light slot frame");
        scene.render_direct(cam, many_lights, {}, {}, &gpu_lvl, {});
        check(backend.end_frame() && backend.present(), "present 32-light slot frame");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        check(g > 100, "light in slot 20 (>= 16) illuminates geometry via 32-bit light mask");
    }

    {
        // 9 point lights (54 faces): 4 lights (24 faces = 3 full 512 rows) + 5 lights (30 faces <= 32 256 slots).
        vulkan::scene_lighting nine_lights;
        nine_lights.dynamic_lights.assign(9, point);
        check(backend.begin_frame(), "begin 9-light packed local shadow frame");
        backend.end_render_pass();
        scene.render_local_shadows(atlas, nine_lights, &shadow_geometry, {});
        backend.begin_presentation_pass(false);
        check(backend.end_frame() && backend.present(), "present 9-light packed local shadow frame");
        u32 large_count = 0;
        for (u32 i = 0; i < 9; ++i)
            large_count += (nine_lights.local_shadows[i].tile_size == 512) ? 1u : 0u;
        check(large_count == 4u, "prefix packing fills full 512 rows for 9 point lights (4 large + 5 small)");
    }

    {
        // 11 point lights (66 faces): 3 lights (18 faces = 2 full 512 rows + 2 on row 3)
        // + 8 lights (48 faces packed into 2 full 256 rows + right-hand slots of partial 512 row).
        vulkan::scene_lighting eleven_lights;
        eleven_lights.dynamic_lights.assign(11, point);
        check(backend.begin_frame(), "begin 11-light packed local shadow frame");
        backend.end_render_pass();
        scene.render_local_shadows(atlas, eleven_lights, &shadow_geometry, {});
        backend.begin_presentation_pass(false);
        check(backend.end_frame() && backend.present(), "present 11-light packed local shadow frame");
        check(eleven_lights.local_shadow_mask == (1u << 11) - 1u,
            "all 11 point lights keep local shadows with partial-row packing");
        u32 large_count = 0;
        constexpr u32 csz = 256;
        constexpr u32 acells = vulkan::k_scene_shadow_atlas_extent / csz;
        std::array<bool, acells * acells> used = {};
        for (u32 i = 0; i < 11; ++i)
        {
            auto const& sh = eleven_lights.local_shadows[i];
            large_count += (sh.tile_size == 512) ? 1u : 0u;
            u32 const cpt = sh.tile_size / csz;
            u32 const cols = acells / cpt;
            for (u32 f = sh.first_tile; f < sh.first_tile + 6; ++f)
            {
                u32 const l = (f % cols) * cpt;
                u32 const t = sh.atlas_y / csz + (f / cols) * cpt;
                check(t >= acells / 2 && t + cpt <= acells, "11-light tiles stay in lower atlas half");
                for (u32 y = t; y < t + cpt; ++y)
                    for (u32 x = l; x < l + cpt; ++x)
                    {
                        check(!used[y * acells + x], "partial-row 11-light tiles never overlap");
                        used[y * acells + x] = true;
                    }
            }
        }
        check(large_count == 3u, "partial-row packing gives 3 large + 8 small for 11 point lights");
    }

    constexpr u32 cell_size = 256;
    constexpr u32 atlas_cells = vulkan::k_scene_shadow_atlas_extent / cell_size;
    std::array<bool, atlas_cells * atlas_cells> used_cells = {};
    for (u32 si = 0; si < vulkan::k_max_local_shadow_lights; ++si)
    {
        auto const& shadow = crowded_lighting.local_shadows[si];
        u32 const cells_per_tile = shadow.tile_size / cell_size;
        check(cells_per_tile == 1 || cells_per_tile == 2, "each local shadow has a supported tile size");
        u32 const columns = atlas_cells / cells_per_tile;
        for (u32 face = shadow.first_tile; face < shadow.first_tile + 6; ++face)
        {
            u32 const left = (face % columns) * cells_per_tile;
            u32 const top = shadow.atlas_y / cell_size + (face / columns) * cells_per_tile;
            check(top >= atlas_cells / 2 && top + cells_per_tile <= atlas_cells,
                "local shadow tiles stay within the lower half of the atlas");
            for (u32 y = top; y < top + cells_per_tile; ++y)
            {
                for (u32 x = left; x < left + cells_per_tile; ++x)
                {
                    check(!used_cells[y * atlas_cells + x], "shadow faces never share atlas space");
                    used_cells[y * atlas_cells + x] = true;
                }
            }
        }
    }

    shadow_geometry.batches.back().pass = vulkan::scene_material_pass::sun_shadow_only;
    check(render_lamp(1, -2.0f, true) > 100, "invisible sun occluders do not block indoor lamps");
    backend.destroy_buffer(floor.vb);
    backend.destroy_buffer(floor.ib);
    atlas.shutdown();

    // Edge-preserving skybox deblocking smooths subtle 4x4 BC1-like blocks while preserving sharp bright stars.
    {
        constexpr u32 k_face = 128;
        std::array<std::vector<u8>, 6> blocky_faces;
        for (int f = 0; f < 6; ++f)
        {
            blocky_faces[f].resize(k_face * k_face * 4);
            for (u32 y = 0; y < k_face; ++y)
            {
                for (u32 x = 0; x < k_face; ++x)
                {
                    u8 const v = (((x / 4u) + (y / 4u)) & 1u) ? 136u : 120u;
                    size_t const off = (size_t(y) * k_face + x) * 4;
                    blocky_faces[f][off + 0] = v;
                    blocky_faces[f][off + 1] = v;
                    blocky_faces[f][off + 2] = v;
                    blocky_faces[f][off + 3] = 255u;
                }
            }
        }
        // Sharp bright star at center of +Z face (face 4, looking from (0,0,-5) toward (0,0,0))
        for (u32 y = 63; y <= 64; ++y)
        {
            for (u32 x = 63; x <= 64; ++x)
            {
                size_t const off = (size_t(y) * k_face + x) * 4;
                blocky_faces[4][off + 0] = 255u;
                blocky_faces[4][off + 1] = 255u;
                blocky_faces[4][off + 2] = 255u;
            }
        }
        auto sky_blocky = textures.create_cubemap_rgba8("sky_blocky_deblock", k_face, blocky_faces);
        vulkan::scene_lighting sky_light = light;
        sky_light.sky_blend = 0.0f;
        sky_light.exposure = 0.0f;

        auto render_sky_metrics = [&](float deblock_val, u8& out_star_peak)
        {
            sky_light.sky_deblock = deblock_val;
            check(backend.begin_frame(), "sky deblock begin_frame");
            scene.render_direct(cam, sky_light, sky_blocky, {}, nullptr, {});
            check(backend.end_frame() && backend.present(), "sky deblock present");
            auto cap = backend.capture_frame();

            // Measure step energy in blocky cloud patch away from the center star
            double diff_sum = 0.0;
            u32 count = 0;
            for (u32 y = 40; y < 96; ++y)
            {
                for (u32 x = 40; x < 96; ++x)
                {
                    u8 r0, g0, b0, r1, g1, b1;
                    read_rgb(cap, x, y, r0, g0, b0);
                    read_rgb(cap, x + 1, y, r1, g1, b1);
                    diff_sum += std::abs(int(r1) - int(r0));
                    ++count;
                }
            }
            out_star_peak = 0;
            for (u32 y = 0; y < 128; ++y)
            {
                for (u32 x = 96; x < 160; ++x)
                {
                    u8 sr, sg, sb;
                    read_rgb(cap, x, y, sr, sg, sb);
                    out_star_peak = std::max(out_star_peak, sr);
                }
            }
            return diff_sum / double(count);
        };

        u8 raw_star = 0, deblocked_star = 0;
        double const raw_step = render_sky_metrics(0.0f, raw_star);
        double const deblocked_step = render_sky_metrics(1.0f, deblocked_star);
        check(raw_step > 0.5 && deblocked_step < raw_step * 0.60,
            "skybox deblocking substantially reduces 4x4 block-edge stepping");
        check(raw_star > 220 && deblocked_star > 220,
            "skybox deblocking preserves sharp bright stars");
    }

    // Level-scoped textures (e.g. $level$/lmap#*_1) must be evicted on level unload without dropping global textures.
    {
        std::vector<u8> dds_bytes(128 + 4, 0);
        dds_bytes[0] = 'D'; dds_bytes[1] = 'D'; dds_bytes[2] = 'S'; dds_bytes[3] = ' ';
        auto write_u32 = [&](size_t off, u32 val) { std::memcpy(dds_bytes.data() + off, &val, sizeof(val)); };
        write_u32(4, 124);         // dwSize
        write_u32(8, 0x1007);      // DDSD_CAPS | HEIGHT | WIDTH | PIXELFORMAT
        write_u32(12, 1);          // dwHeight
        write_u32(16, 1);          // dwWidth
        write_u32(28, 1);          // dwMipMapCount
        write_u32(76, 32);         // ddspf.dwSize
        write_u32(80, 0x41);       // DDPF_RGB | DDPF_ALPHAPIXELS
        write_u32(88, 32);         // dwRGBBitCount
        write_u32(92, 0x00ff0000); // R
        write_u32(96, 0x0000ff00); // G
        write_u32(100, 0x000000ff);// B
        write_u32(104, 0xff000000);// A
        write_u32(108, 0x1000);    // DDSCAPS_TEXTURE
        dds_bytes[128] = 255; dds_bytes[129] = 200; dds_bytes[130] = 100; dds_bytes[131] = 255;

        auto const global_tex = textures.load_dds_memory("global/wall_test", dds_bytes.data(), dds_bytes.size(), {}, false);
        auto const level_tex1 = textures.load_dds_memory("lmap#1_1", dds_bytes.data(), dds_bytes.size(), {}, true);
        vulkan::managed_texture found;
        check(textures.find_level_scoped("lmap#1_1", found) && found.handle == level_tex1.handle,
            "level-scoped texture is tracked and cached");
        check(!textures.find_level_scoped("global/wall_test", found),
            "global texture is not marked level-scoped");

        textures.evict_level_scoped();
        check(!textures.find_cached("lmap#1_1", found) && !textures.find_level_scoped("lmap#1_1", found),
            "evict_level_scoped removes level lightmaps from texture cache");
        check(textures.find_cached("global/wall_test", found) && found.handle == global_tex.handle,
            "evict_level_scoped preserves global textures");

        dds_bytes[128] = 20; dds_bytes[129] = 30; dds_bytes[130] = 40; dds_bytes[131] = 255;
        auto const level_tex2 = textures.load_dds_memory("lmap#1_1", dds_bytes.data(), dds_bytes.size(), {}, true);
        check(level_tex2.handle != RHI_INVALID_HANDLE && level_tex2.handle != level_tex1.handle,
            "loading lmap#1_1 after level eviction uploads a fresh texture instead of reusing the prior level");
        textures.evict_level_scoped();
    }

    // Coplanar static level wallmarks and ground decals (e.g. Rostok wm_graz* / decail_*) must
    // receive wmark_shift + negative depth bias so they never Z-fight with underlying asphalt.
    {
        vulkan::level_data wm_lvl;
        wm_lvl.shaders.push_back({"levels\\bar_asfalt/terrain\\terrain_bar", "levels\\bar_asfalt", "terrain\\terrain_bar", "", ""});
        wm_lvl.shaders.push_back({"effects\\wallmarkblend/wm\\wm_graz1", "effects\\wallmarkblend", "wm\\wm_graz1", "", ""});
        wm_lvl.shaders.push_back({"def_shaders\\def_aref/lfo\\lfo_new_details\\decail_kamni", "def_shaders\\def_aref", "lfo\\lfo_new_details\\decail_kamni", "", ""});

        auto make_quad = [](float z_pos)
        {
            std::vector<vulkan::scene_vertex> q(4);
            float const coords[4][2] = {{-3.0f, +1.5f}, {-0.5f, +1.5f}, {-0.5f, -1.5f}, {-3.0f, -1.5f}};
            float const uvs[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
            for (int i = 0; i < 4; ++i)
            {
                q[i].pos[0] = coords[i][0]; q[i].pos[1] = coords[i][1]; q[i].pos[2] = z_pos;
                q[i].normal[0] = 0.0f; q[i].normal[1] = 0.0f; q[i].normal[2] = -1.0f;
                q[i].uv[0] = uvs[i][0]; q[i].uv[1] = uvs[i][1];
                q[i].color[0] = q[i].color[1] = q[i].color[2] = q[i].color[3] = 1.0f;
                q[i].baked_hemi = 1.0f;
            }
            return q;
        };
        // Asphalt at z=0.0, wallmark 2 mm behind (simulating coplanar/triangulation mismatch), decal at z=0.0.
        auto vb0 = make_quad(0.0f);
        auto vb1 = make_quad(0.002f);
        auto vb2 = make_quad(0.0f);
        wm_lvl.geom.vertex_buffers = {vb0, vb1, vb2};
        wm_lvl.geom.index_buffers = {{0, 1, 2, 0, 2, 3}};
        for (u32 i = 0; i < 3; ++i)
        {
            vulkan::level_visual_entry ve;
            ve.index = i;
            ve.shader_id = i;
            ve.has_geom = true;
            ve.vb_id = i;
            ve.v_count = 4;
            ve.ib_id = 0;
            ve.i_count = 6;
            wm_lvl.visuals.push_back(ve);
        }

        u8 const decal_px[4] = {0, 0, 235, 255};
        auto tex_decal = textures.create_rgba8_2d("lfo\\lfo_new_details\\decail_kamni", 1, 1, decal_px);
        auto gpu_wm = scene.upload_level(wm_lvl, {
            {"terrain\\terrain_bar", tex_green},
            {"wm\\wm_graz1", tex_red},
            {"lfo\\lfo_new_details\\decail_kamni", tex_decal}
        });
        check(gpu_wm.batches.size() == 3, "uploaded asphalt + wallmark + decal level batches");
        bool saw_asphalt = false, saw_wallmark = false, saw_decal = false;
        for (auto const& batch : gpu_wm.batches)
        {
            if (batch.diffuse_tex == tex_green.handle) { check(batch.decal_bias_mode == 0, "asphalt has no decal bias"); saw_asphalt = true; }
            if (batch.diffuse_tex == tex_red.handle)   { check(batch.decal_bias_mode == 2, "wallmarkblend uses full wmark_shift bias"); saw_wallmark = true; }
            if (batch.diffuse_tex == tex_decal.handle) { check(batch.decal_bias_mode == 1, "def_aref decail uses surface decal bias"); saw_decal = true; }
        }
        check(saw_asphalt && saw_wallmark && saw_decal, "classified all three surface types");

        // Verify direct render draws wallmark cleanly on top of coplanar/slightly-closer asphalt.
        check(backend.begin_frame(), "wallmark z-bias begin_frame");
        scene.render_direct(cam, light, {}, {}, &gpu_wm, {});
        check(backend.end_frame() && backend.present(), "wallmark z-bias present");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        check(r > 180 && g < 110 && b < 40, "coplanar wallmark renders cleanly on top of asphalt without Z-fighting");

        // Verify bucketed secondary path enables hardware depth bias on decal/wallmark draws only.
        std::array<std::vector<vulkan::secondary_draw_cmd>, vulkan::vk_secondary_recorder::BUCKET_COUNT> buckets;
        check(backend.begin_frame(), "wallmark buckets begin_frame");
        scene.build_frame_buckets(cam, light, {}, {}, &gpu_wm, {}, buckets);
        check(backend.end_frame() && backend.present(), "wallmark buckets present");
        u32 biased_solid = 0, biased_trans = 0;
        for (auto const& cmd : buckets[static_cast<size_t>(vulkan::render_bucket::static_geom)])
        {
            if (cmd.depth_bias_enable)
            {
                check(cmd.depth_bias_constant < 0.0f && cmd.depth_bias_slope < 0.0f, "solid decal bucket uses negative depth bias");
                ++biased_solid;
            }
        }
        for (auto const& cmd : buckets[static_cast<size_t>(vulkan::render_bucket::particles)])
        {
            if (cmd.depth_bias_enable)
            {
                check(cmd.depth_bias_constant < 0.0f && cmd.depth_bias_slope < 0.0f, "transparent wallmark bucket uses negative depth bias");
                ++biased_trans;
            }
        }
        check(biased_solid == 1 && biased_trans == 1, "bucketed path emits depth bias for both def_aref decal and wallmarkblend");

        scene.destroy_level(gpu_wm);

        // A ground overlay whose lower mips carry less than 200/255
        // coverage must still be visible over asphalt when stepping back.
        wm_lvl.visuals.erase(wm_lvl.visuals.begin() + 1);
        wm_lvl.shaders[2].texture = "lfo\\lfo_new_details\\decail_glass";
        for (auto& vertex : wm_lvl.geom.vertex_buffers[2])
            for (float& uv : vertex.uv)
                uv *= 12.f;
        rhi::texture_desc desc;
        desc.width = desc.height = 4;
        desc.mip_levels = 3;
        std::array<std::array<u8, 4>, 16> base;
        std::array<std::array<u8, 4>, 4> mid;
        base.fill({0, 0, 235, 255});
        mid.fill({0, 0, 235, 150});
        u8 const far_pixel[] = {0, 0, 235, 107};
        vulkan::managed_texture overlay;
        overlay.handle = backend.create_texture(desc, {{0, 0, base.data(), sizeof(base), 16},
            {1, 0, mid.data(), sizeof(mid), 8}, {2, 0, far_pixel, 4, 4}});
        check(overlay.handle != RHI_INVALID_HANDLE, "create decal mip chain");
        auto ground = scene.upload_level(wm_lvl, {{"terrain\\terrain_bar", tex_green}, {wm_lvl.shaders[2].texture, overlay}});
        check(ground.transparent_batches == 1 && ground.opaque_batches == 1, "ground cutout uses coverage blending");
        auto eye = cam;
        eye.position[0] = eye.target[0] = -1.75f;
        auto sunlight = light;
        sunlight.exposure = 1.f;
        std::fill_n(sunlight.ambient_color, 3, 1.f);
        vulkan::vk_secondary_recorder decal_recorder;
        check(decal_recorder.initialize(backend), "initialize decal recorder");
        for (bool secondary : {false, true})
        {
            for (float distance : {5.f, 45.f})
            {
                eye.position[2] = -distance;
                check(backend.begin_frame(), "decal mip begin_frame");
                if (secondary)
                {
                    backend.end_render_pass();
                    backend.begin_presentation_pass_secondary(false);
                    for (auto& bucket : buckets)
                        bucket.clear();
                    scene.build_frame_buckets(eye, sunlight, {}, {}, &ground, {}, buckets);
                    std::vector<VkCommandBuffer> commands;
                    decal_recorder.record_buckets_parallel(backend, vulkan::secondary_pass_inheritance::from_backend(backend),
                        buckets, commands);
                    backend.execute_secondary_commands(commands);
                }
                else
                    scene.render_direct(eye, sunlight, {}, {}, &ground, {});
                check(backend.end_frame() && backend.present(), "decal mip present");
                read_rgb(backend.capture_frame(), 128, 128, r, g, b);
                // Subtract the neutral lighting contribution using the unused red channel.
                check(b > r + 35 && (distance < 10.f ? g < r + 20 : g > r + 35),
                    "near decal is solid and distant decal preserves both layers");
            }
        }
        decal_recorder.shutdown();
        scene.destroy_level(ground);
        backend.destroy_texture(overlay.handle);
    }

    // l07_military (Lukash entryway): a 2x2 m def_aref decail_kamni quad placed 1 mm above a
    // recessed 0.8x0.8 m floor cutout sits 26 mm below the surrounding linoleum floor. Lifting
    // it to floor_max_y + 1 mm keeps the full dirt patch visible at both far and close distances,
    // without lifting decals covered by furniture or resting on an intact lower floor.
    {
        auto push_quad_xz = [](std::vector<vulkan::scene_vertex>& vb, std::vector<u16>& ib,
            float x0, float z0, float x1, float z1, float y)
        {
            u16 const base = static_cast<u16>(vb.size());
            float const xs[4] = {x0, x1, x1, x0};
            float const zs[4] = {z0, z0, z1, z1};
            float const us[4] = {0.0f, 1.0f, 1.0f, 0.0f};
            float const vs[4] = {0.0f, 0.0f, 1.0f, 1.0f};
            for (int i = 0; i < 4; ++i)
            {
                vulkan::scene_vertex vert;
                vert.pos[0] = xs[i];
                vert.pos[1] = y;
                vert.pos[2] = zs[i];
                vert.normal[0] = 0.0f;
                vert.normal[1] = 1.0f;
                vert.normal[2] = 0.0f;
                vert.uv[0] = us[i];
                vert.uv[1] = vs[i];
                vert.color[0] = vert.color[1] = vert.color[2] = vert.color[3] = 1.0f;
                vert.baked_hemi = 1.0f;
                vb.push_back(vert);
            }
            // Clockwise winding in XZ gives upward-facing (+Y) front faces in LH coordinates.
            ib.insert(ib.end(), {base, static_cast<u16>(base + 2), static_cast<u16>(base + 1),
                                 base, static_cast<u16>(base + 3), static_cast<u16>(base + 2)});
        };
        auto add_vis = [](vulkan::level_data& lvl, u32 shader_id, u32 vb_id, u32 ib_id,
            std::vector<vulkan::scene_vertex> const& vb, std::vector<u16> const& ib)
        {
            vulkan::level_visual_entry ve;
            ve.index = static_cast<u32>(lvl.visuals.size());
            ve.shader_id = shader_id;
            ve.has_geom = true;
            ve.vb_id = vb_id;
            ve.v_count = static_cast<u32>(vb.size());
            ve.ib_id = ib_id;
            ve.i_count = static_cast<u32>(ib.size());
            ve.bbox_min[0] = ve.bbox_min[1] = ve.bbox_min[2] = 1e30f;
            ve.bbox_max[0] = ve.bbox_max[1] = ve.bbox_max[2] = -1e30f;
            for (auto const& vert : vb)
            {
                for (int k = 0; k < 3; ++k)
                {
                    ve.bbox_min[k] = std::min(ve.bbox_min[k], vert.pos[k]);
                    ve.bbox_max[k] = std::max(ve.bbox_max[k], vert.pos[k]);
                }
            }
            lvl.visuals.push_back(ve);
        };

        float const floor_y = -7.3628f;
        float const hole_y = -7.3898f;
        float const decal_buried_y = -7.3888f;
        float const decal_top_y = floor_y + 0.001f;

        vulkan::level_data recessed_lvl;
        recessed_lvl.shaders.push_back({"default/floor\\floor_linoleum_02", "default", "floor\\floor_linoleum_02", "", ""});
        recessed_lvl.shaders.push_back({"default/crete\\crete_walls_02", "default", "crete\\crete_walls_02", "", ""});
        recessed_lvl.shaders.push_back({"def_shaders\\def_aref/lfo\\lfo_new_details\\decail_kamni", "def_shaders\\def_aref", "lfo\\lfo_new_details\\decail_kamni", "", ""});
        recessed_lvl.shaders.push_back({"default/prop\\prop_mebel", "default", "prop\\prop_mebel", "", ""});
        recessed_lvl.shaders.push_back({"default/floor\\floor_tile_01", "default", "floor\\floor_tile_01", "", ""});

        // Visual 0: surrounding floor at y=-7.3628 with 0.8x0.8 m cutout at [-0.4, 0.4] x [-0.4, 0.4].
        std::vector<vulkan::scene_vertex> floor_vb;
        std::vector<u16> floor_ib;
        push_quad_xz(floor_vb, floor_ib, -2.0f, -2.0f, -0.4f,  2.0f, floor_y);
        push_quad_xz(floor_vb, floor_ib,  0.4f, -2.0f,  6.0f,  2.0f, floor_y);
        push_quad_xz(floor_vb, floor_ib, -0.4f, -2.0f,  0.4f, -0.4f, floor_y);
        push_quad_xz(floor_vb, floor_ib, -0.4f,  0.4f,  0.4f,  2.0f, floor_y);
        recessed_lvl.geom.vertex_buffers.push_back(floor_vb);
        recessed_lvl.geom.index_buffers.push_back(floor_ib);
        add_vis(recessed_lvl, 0, 0, 0, floor_vb, floor_ib);

        // Visual 1: recessed concrete cutout bottom at y=-7.3898.
        std::vector<vulkan::scene_vertex> hole_vb;
        std::vector<u16> hole_ib;
        push_quad_xz(hole_vb, hole_ib, -0.4f, -0.4f, 0.4f, 0.4f, hole_y);
        recessed_lvl.geom.vertex_buffers.push_back(hole_vb);
        recessed_lvl.geom.index_buffers.push_back(hole_ib);
        add_vis(recessed_lvl, 1, 1, 1, hole_vb, hole_ib);

        // Visual 2: decail_kamni with Quad 0 buried over cutout and Quad 1 already on top of floor.
        std::vector<vulkan::scene_vertex> decal_vb;
        std::vector<u16> decal_ib;
        push_quad_xz(decal_vb, decal_ib, -1.0f, -1.0f, 1.0f, 1.0f, decal_buried_y);
        push_quad_xz(decal_vb, decal_ib,  3.0f, -1.0f, 5.0f, 1.0f, decal_top_y);
        recessed_lvl.geom.vertex_buffers.push_back(decal_vb);
        recessed_lvl.geom.index_buffers.push_back(decal_ib);
        add_vis(recessed_lvl, 2, 2, 2, decal_vb, decal_ib);

        // Negative guard A: decal under prop_mebel must NOT be lifted.
        std::vector<vulkan::scene_vertex> prop_vb;
        std::vector<u16> prop_ib;
        push_quad_xz(prop_vb, prop_ib, 10.0f, -1.0f, 12.0f, 1.0f, 0.020f);
        recessed_lvl.geom.vertex_buffers.push_back(prop_vb);
        recessed_lvl.geom.index_buffers.push_back(prop_ib);
        add_vis(recessed_lvl, 3, 3, 3, prop_vb, prop_ib);

        std::vector<vulkan::scene_vertex> under_prop_vb;
        std::vector<u16> under_prop_ib;
        push_quad_xz(under_prop_vb, under_prop_ib, 10.0f, -1.0f, 12.0f, 1.0f, 0.0f);
        recessed_lvl.geom.vertex_buffers.push_back(under_prop_vb);
        recessed_lvl.geom.index_buffers.push_back(under_prop_ib);
        add_vis(recessed_lvl, 2, 4, 4, under_prop_vb, under_prop_ib);

        // Negative guard B: decal on intact lower floor beneath raised floor_tile_01 must NOT be lifted.
        std::vector<vulkan::scene_vertex> intact_base_vb;
        std::vector<u16> intact_base_ib;
        push_quad_xz(intact_base_vb, intact_base_ib, 20.0f, -1.0f, 22.0f, 1.0f, -0.001f);
        recessed_lvl.geom.vertex_buffers.push_back(intact_base_vb);
        recessed_lvl.geom.index_buffers.push_back(intact_base_ib);
        add_vis(recessed_lvl, 0, 5, 5, intact_base_vb, intact_base_ib);

        std::vector<vulkan::scene_vertex> raised_slab_vb;
        std::vector<u16> raised_slab_ib;
        push_quad_xz(raised_slab_vb, raised_slab_ib, 20.0f, -1.0f, 22.0f, 1.0f, 0.020f);
        recessed_lvl.geom.vertex_buffers.push_back(raised_slab_vb);
        recessed_lvl.geom.index_buffers.push_back(raised_slab_ib);
        add_vis(recessed_lvl, 4, 6, 6, raised_slab_vb, raised_slab_ib);

        std::vector<vulkan::scene_vertex> on_intact_vb;
        std::vector<u16> on_intact_ib;
        push_quad_xz(on_intact_vb, on_intact_ib, 20.0f, -1.0f, 22.0f, 1.0f, 0.0f);
        recessed_lvl.geom.vertex_buffers.push_back(on_intact_vb);
        recessed_lvl.geom.index_buffers.push_back(on_intact_ib);
        add_vis(recessed_lvl, 2, 7, 7, on_intact_vb, on_intact_ib);

        vulkan::lift_recessed_floor_decals(recessed_lvl);
        for (int i = 0; i < 4; ++i)
            check(std::abs(recessed_lvl.geom.vertex_buffers[2][i].pos[1] - decal_top_y) < 1e-4f,
                "buried decal quad over recessed floor cutout is lifted to floor + 1 mm");
        for (int i = 4; i < 8; ++i)
            check(std::abs(recessed_lvl.geom.vertex_buffers[2][i].pos[1] - decal_top_y) < 1e-4f,
                "already-raised sibling decal quad remains at floor + 1 mm");
        check(std::abs(recessed_lvl.visuals[2].bbox_min[1] - decal_top_y) < 1e-4f
            && std::abs(recessed_lvl.visuals[2].bbox_max[1] - decal_top_y) < 1e-4f,
            "lifted decal visual bbox Y is recomputed");
        for (int i = 0; i < 4; ++i)
            check(std::abs(recessed_lvl.geom.vertex_buffers[4][i].pos[1] - 0.0f) < 1e-4f,
                "decal covered by prop_mebel is not lifted");
        for (int i = 0; i < 4; ++i)
            check(std::abs(recessed_lvl.geom.vertex_buffers[7][i].pos[1] - 0.0f) < 1e-4f,
                "decal resting on intact lower floor under raised slab is not lifted");

        // Idempotence check.
        vulkan::lift_recessed_floor_decals(recessed_lvl);
        for (int i = 0; i < 8; ++i)
            check(std::abs(recessed_lvl.geom.vertex_buffers[2][i].pos[1] - decal_top_y) < 1e-4f,
                "lift_recessed_floor_decals is idempotent");

        // End-to-end render check: outer ring of Quad 0 (at x = -0.75, z = 0.0, over floor_linoleum_02)
        // must show the blue decal texture cleanly at both far (8 m) and close (2 m) distances.
        u8 const blue_cutout_px[4 * 4] = {
            0, 0, 235, 255,   0, 0, 235, 255,
            0, 0, 235, 255,   0, 0, 235, 255,
        };
        auto tex_blue_decal = textures.create_rgba8_2d("lfo\\lfo_new_details\\decail_kamni", 2, 2, blue_cutout_px);
        auto gpu_recessed = scene.upload_level(recessed_lvl, {
            {"floor\\floor_linoleum_02", tex_green},
            {"crete\\crete_walls_02", tex_green},
            {"lfo\\lfo_new_details\\decail_kamni", tex_blue_decal},
            {"prop\\prop_mebel", tex_green},
            {"floor\\floor_tile_01", tex_green},
        });
        vulkan::scene_lighting neutral_light;
        neutral_light.exposure = 1.0f;
        neutral_light.sun_color[0] = neutral_light.sun_color[1] = neutral_light.sun_color[2] = 0.0f;
        neutral_light.ambient_color[0] = neutral_light.ambient_color[1] = neutral_light.ambient_color[2] = 1.0f;
        for (float dist : {8.0f, 2.0f})
        {
            vulkan::scene_camera dcam;
            dcam.position[0] = -0.75f;
            dcam.position[1] = floor_y + dist * 0.6f;
            dcam.position[2] = -dist * 0.8f;
            dcam.target[0] = -0.75f;
            dcam.target[1] = floor_y;
            dcam.target[2] = 0.0f;
            dcam.up[0] = 0.0f; dcam.up[1] = 1.0f; dcam.up[2] = 0.0f;
            dcam.fov_y_rad = 1.04719755f;
            dcam.aspect = 1.0f;
            dcam.near_plane = 0.2f;
            dcam.far_plane = 100.0f;
            check(backend.begin_frame(), "recessed decal render begin_frame");
            scene.render_direct(dcam, neutral_light, {}, {}, &gpu_recessed, {});
            check(backend.end_frame() && backend.present(), "recessed decal render present");
            read_rgb(backend.capture_frame(), 128, 128, r, g, b);
            check(b > g + 60, "lifted decal outer ring renders cleanly over floor at both far and close range");
        }
        scene.destroy_level(gpu_recessed);
    }

    // Round 13: Clustered Forward+ Light Culling (32x18x16 compute -> r32_uint texture) +
    // GPU-driven Shadow Frustum Culling + vkCmdDrawIndexedIndirectCount.
    {
        vulkan::scene_lighting cluster_light;
        cluster_light.exposure = 1.0f;
        cluster_light.sun_color[0] = cluster_light.sun_color[1] = cluster_light.sun_color[2] = 0.0f;
        cluster_light.ambient_color[0] = cluster_light.ambient_color[1] = cluster_light.ambient_color[2] = 0.0f;

        vulkan::scene_dynamic_light near_lamp;
        near_lamp.position[0] = -1.5f;
        near_lamp.position[1] = 0.0f;
        near_lamp.position[2] = -2.0f;
        near_lamp.range = 6.0f;
        near_lamp.color[0] = 0.0f;
        near_lamp.color[1] = 3.0f;
        near_lamp.color[2] = 0.0f;
        near_lamp.type = 1;
        cluster_light.dynamic_lights.push_back(near_lamp);

        check(backend.begin_frame(), "cluster near begin_frame");
        backend.end_render_pass();
        scene.update_light_clusters(cam, cluster_light, 256u, 256u);
        check(scene.active_light_cluster_texture() != RHI_INVALID_HANDLE, "cluster texture allocated");
        backend.begin_presentation_pass(false);
        scene.render_direct(cam, cluster_light, {}, {}, &gpu_lvl, {});
        check(backend.end_frame() && backend.present(), "cluster near present");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        check(g > 100 && r < 40, "clustered light culling illuminates geometry inside cluster frustum");

        vulkan::scene_lighting far_light = cluster_light;
        far_light.dynamic_lights[0].position[0] = 60.0f;
        far_light.dynamic_lights[0].position[1] = 0.0f;
        far_light.dynamic_lights[0].position[2] = 60.0f;
        far_light.dynamic_lights[0].range = 2.0f;
        check(backend.begin_frame(), "cluster far begin_frame");
        backend.end_render_pass();
        scene.update_light_clusters(cam, far_light, 256u, 256u);
        backend.begin_presentation_pass(false);
        scene.render_direct(cam, far_light, {}, {}, &gpu_lvl, {});
        check(backend.end_frame() && backend.present(), "cluster far present");
        read_rgb(backend.capture_frame(), 64, 128, r, g, b);
        check(g < 30, "clustered light culling excludes distant lights outside view frustum");

        // GPU shadow frustum culling + vkCmdDrawIndexedIndirectCount regression check.
        vulkan::level_data sh_lvl;
        sh_lvl.shaders.push_back({"default/wall", "default", "wall", "", ""});
        auto make_quad_z = [](float minx, float maxx, float z_pos)
        {
            std::vector<vulkan::scene_vertex> q(4);
            float const xs[4] = {minx, maxx, maxx, minx};
            float const ys[4] = {+1.5f, +1.5f, -1.5f, -1.5f};
            for (int i = 0; i < 4; ++i)
            {
                q[i].pos[0] = xs[i]; q[i].pos[1] = ys[i]; q[i].pos[2] = z_pos;
                q[i].normal[0] = 0.0f; q[i].normal[1] = 0.0f; q[i].normal[2] = -1.0f;
                q[i].color[0] = q[i].color[1] = q[i].color[2] = q[i].color[3] = 1.0f;
                q[i].baked_hemi = 1.0f;
            }
            return q;
        };
        sh_lvl.geom.vertex_buffers = {
            make_quad_z(-3.0f, -0.5f, 0.0f),   // receiver at z=0
            make_quad_z(-2.2f, -1.3f, -2.0f),  // 90 cm occluder at z=-2
            make_quad_z(80.0f, 82.0f, 80.0f)   // outside shadow frustum
        };
        for (auto& vertex : sh_lvl.geom.vertex_buffers[1])
            vertex.pos[1] *= 0.3f;
        sh_lvl.geom.index_buffers = {{0, 1, 2, 0, 2, 3}};
        for (u32 i = 0; i < 3; ++i)
        {
            vulkan::level_visual_entry ve;
            ve.index = i;
            ve.shader_id = 0;
            ve.has_geom = true;
            ve.vb_id = i;
            ve.v_count = 4;
            ve.ib_id = 0;
            ve.i_count = 6;
            auto const& vb = sh_lvl.geom.vertex_buffers[i];
            ve.bbox_min[0] = vb[0].pos[0]; ve.bbox_min[1] = vb[2].pos[1]; ve.bbox_min[2] = vb[0].pos[2];
            ve.bbox_max[0] = vb[1].pos[0]; ve.bbox_max[1] = vb[0].pos[1]; ve.bbox_max[2] = vb[0].pos[2];
            sh_lvl.visuals.push_back(ve);
        }
        auto gpu_sh_lvl = scene.upload_level(sh_lvl, {{"wall", tex_green}});
        check(gpu_sh_lvl.mega_vb != RHI_INVALID_HANDLE && gpu_sh_lvl.mega_ib != RHI_INVALID_HANDLE,
            "opaque level geometry packed into mega buffers");
        check(gpu_sh_lvl.gpu_shadow_meta_buf != RHI_INVALID_HANDLE && gpu_sh_lvl.gpu_shadow_meta_count == 3u,
            "GPU shadow metadata uploaded for all 3 static opaque batches");

        auto const medium = vulkan::sun_cascade_settings::from_options(1, false, 100.0f, 160.0f);
        check(medium.distance == 100.0f && !medium.far_half_res && medium.far_small_aref,
            "medium quality honors configured distance with shadow optimization off");
        check(vulkan::sun_cascade_settings::from_options(0, false, 100.0f, 240.0f).distance == 120.0f,
            "low quality retains the configured far cascade width");
        check(vulkan::sun_cascade_settings::from_options(1, true, 100.0f, 160.0f).distance == 55.0f,
            "explicit shadow optimization keeps the reduced distance");
        float lv[16] = {}, lp[16] = {};
        float const sun_eye[3] = {-1.75f, 0.0f, -10.0f};
        float const sun_tgt[3] = {-1.75f, 0.0f, 0.0f};
        vulkan::vk_scene_renderer::set_look_at_lh_vk(lv, sun_eye, sun_tgt, cam.up);
        float const half = medium.far_half_extent();
        std::vector<vulkan::vk_shadow_caster_draw> draws;
        scene.collect_shadow_casters(&gpu_sh_lvl, {}, sun_tgt, half, draws, true, lv, half, 40.0f);
        check(draws.size() == 2, "CPU far cascade keeps sub-meter casters with optimization off");
        scene.set_optimize_flags(0, 0, true);
        scene.collect_shadow_casters(&gpu_sh_lvl, {}, sun_tgt, half, draws, true, lv, half, 40.0f);
        check(draws.size() == 1, "optimized CPU far cascade culls sub-meter casters");
        scene.set_optimize_flags(0, 0, false);

        if (backend.supports_draw_indirect_count())
        {
            vulkan::vk_lru_shadow_atlas gpu_shadow_atlas;
            check(gpu_shadow_atlas.initialize(backend, textures, compiler), "initialize GPU shadow indirect test atlas");

            vulkan::vk_scene_renderer::set_ortho_lh_vk(lp, -half, half, -half, half, 1.0f, 40.0f);

            check(backend.begin_frame(), "gpu shadow cull begin_frame");
            backend.end_render_pass();
            auto indirect_args = scene.dispatch_gpu_shadow_cull(gpu_sh_lvl, lv, half, 40.0f, 1u, true);
            check(indirect_args.valid(), "dispatch_gpu_shadow_cull produced valid indirect args");

            auto atlas_tex = gpu_shadow_atlas.acquire_atlas_extent(vulkan::k_scene_shadow_atlas_extent);
            auto tile = gpu_shadow_atlas.allocate_or_touch_tile(0xABCDEF01ull, vulkan::vk_shadow_tile_tier::high,
                vulkan::k_scene_shadow_atlas_extent, true);
            gpu_shadow_atlas.begin_shadow_atlas_pass(vulkan::k_scene_shadow_atlas_extent, true);
            gpu_shadow_atlas.render_tile_indirect_opaque(tile, lv, lp,
                indirect_args.vb, indirect_args.ib, indirect_args.vertex_stride, indirect_args.position_offset,
                indirect_args.indirect_buf, indirect_args.count_buf, indirect_args.max_draw_count, true);
            gpu_shadow_atlas.end_shadow_atlas_pass();

            check(!tile.dirty || atlas_tex != RHI_INVALID_HANDLE, "indirect shadow pass completed");
            backend.begin_presentation_pass(false);
            scene.render_direct(cam, light, {}, {}, &gpu_lvl, {});
            check(backend.end_frame() && backend.present(), "gpu shadow cull present");

            // Move the eye above the receiver while keeping the same cached far tile.
            auto sun = light;
            sun.exposure = 1.0f;
            std::fill_n(sun.ambient_color, 3, 0.02f);
            sun.shadow_atlas_tex = atlas_tex;
            sun.shadow_atlas_sampler = gpu_shadow_atlas.comparison_sampler();
            vulkan::vk_scene_renderer::set_translation(sun.sun_shadow_vp, 10.0f, 0.0f, 0.0f);
            sun.sun_shadow_params[2] = 0.5f;
            sun.sun_shadow_params[3] = 1.0f / vulkan::k_scene_shadow_atlas_extent;
            vulkan::vk_taa_renderer::mul_mat4(lp, lv, sun.sun_shadow_vp1);
            sun.sun_shadow_params1[0] = tile.uv_offset[0];
            sun.sun_shadow_params1[1] = tile.uv_offset[1];
            sun.sun_shadow_params1[2] = tile.uv_scale[0];
            sun.sun_shadow_params1[3] = 1.0f / medium.distance;
            auto roof_sample = [&](float distance)
            {
                auto eye = cam;
                eye.position[0] = eye.target[0] = -1.75f;
                eye.position[1] = 18.0f;
                eye.position[2] = -std::sqrt(distance * distance - 18.0f * 18.0f);
                eye.fov_y_rad = 0.04f;
                check(backend.begin_frame(), "rooftop begin_frame");
                scene.render_direct(eye, sun, {}, {}, &gpu_lvl, {});
                check(backend.end_frame() && backend.present(), "rooftop present");
                read_rgb(backend.capture_frame(), 128, 128, r, g, b);
                return int(g);
            };
            int const shaded = roof_sample(70.0f);
            int const middle = roof_sample(87.5f);
            int const outside = roof_sample(101.0f);
            check(shaded + 10 < middle && middle + 10 < outside,
                "distant GPU shadows fade with camera distance inside a cached tile");
            std::copy_n(sun.sun_shadow_vp1, 16, sun.sun_shadow_vp);
            std::copy_n(sun.sun_shadow_params1, 3, sun.sun_shadow_params);
            check(std::abs(roof_sample(87.5f) - middle) <= 2 && std::abs(roof_sample(101.0f) - outside) <= 2,
                "near projection overlapping distant geometry cannot bypass the outer fade");
            gpu_shadow_atlas.shutdown();
        }
        scene.destroy_level(gpu_sh_lvl);
    }

    // Distant tree foliage softening (mip bias compensation + adaptive cutoff) and 4x MSAA Alpha-to-Coverage.
    {
        vulkan::level_data foliage_lvl;
        foliage_lvl.shaders.push_back({"flora\\leaf_wave/lfo\\lfo_trees\\test_leaf", "flora\\leaf_wave", "lfo\\lfo_trees\\test_leaf", "", ""});
        std::vector<vulkan::scene_vertex> fvb(4);
        float const coords[4][2] = {{-2.0f, 2.0f}, {2.0f, 2.0f}, {2.0f, -2.0f}, {-2.0f, -2.0f}};
        float const uvs[4][2] = {{0.0f, 0.0f}, {16.0f, 0.0f}, {16.0f, 16.0f}, {0.0f, 16.0f}};
        for (int i = 0; i < 4; ++i)
        {
            fvb[i].pos[0] = coords[i][0]; fvb[i].pos[1] = coords[i][1]; fvb[i].pos[2] = 0.0f;
            fvb[i].normal[0] = 0.0f; fvb[i].normal[1] = 0.0f; fvb[i].normal[2] = -1.0f;
            fvb[i].uv[0] = uvs[i][0]; fvb[i].uv[1] = uvs[i][1];
            fvb[i].color[0] = fvb[i].color[1] = fvb[i].color[2] = fvb[i].color[3] = 1.0f;
            fvb[i].baked_hemi = 1.0f;
        }
        foliage_lvl.geom.vertex_buffers = {fvb};
        foliage_lvl.geom.index_buffers = {{0, 1, 2, 0, 2, 3}};
        vulkan::level_visual_entry fve;
        fve.index = 0;
        fve.shader_id = 0;
        fve.has_geom = true;
        fve.has_tree_xform = true;
        fve.vb_id = 0;
        fve.v_count = 4;
        fve.ib_id = 0;
        fve.i_count = 6;
        fve.bbox_min[0] = -2.0f; fve.bbox_min[1] = -2.0f; fve.bbox_min[2] = -0.1f;
        fve.bbox_max[0] =  2.0f; fve.bbox_max[1] =  2.0f; fve.bbox_max[2] =  0.1f;
        foliage_lvl.visuals.push_back(fve);

        // Mip 0: sharp alternating 255/0 alpha; mips 1..2: averaged ~165/255 alpha (below 200/255 hard cutout).
        std::array<std::array<u8, 4>, 16> mip0;
        for (size_t i = 0; i < mip0.size(); ++i)
            mip0[i] = ((i + i / 4) & 1) ? std::array<u8, 4>{20, 180, 20, 255} : std::array<u8, 4>{20, 180, 20, 0};
        std::array<std::array<u8, 4>, 4> mip1;
        mip1.fill({20, 180, 20, 165});
        u8 const mip2[4] = {20, 180, 20, 165};
        rhi::texture_desc fdesc;
        fdesc.width = fdesc.height = 4;
        fdesc.mip_levels = 3;
        vulkan::managed_texture leaf_tex;
        leaf_tex.handle = backend.create_texture(fdesc, {
            {0, 0, mip0.data(), sizeof(mip0), 16},
            {1, 0, mip1.data(), sizeof(mip1), 8},
            {2, 0, mip2, 4, 4},
        });
        leaf_tex.width = leaf_tex.height = 4;
        leaf_tex.has_cutout_alpha = true;
        check(leaf_tex.handle != RHI_INVALID_HANDLE, "create mipmapped tree foliage texture");

        auto gpu_foliage = scene.upload_level(foliage_lvl, {{"lfo\\lfo_trees\\test_leaf", leaf_tex}});
        check(gpu_foliage.alpha_test_batches == 1, "tree leaf batch classified as alpha_test");

        textures.set_scene_filtering(16.0f, -0.5f);
        vulkan::scene_lighting leaf_light;
        leaf_light.exposure = 1.0f;
        leaf_light.sun_color[0] = leaf_light.sun_color[1] = leaf_light.sun_color[2] = 0.0f;
        leaf_light.ambient_color[0] = leaf_light.ambient_color[1] = leaf_light.ambient_color[2] = 1.0f;

        vulkan::scene_camera far_cam = cam;
        far_cam.position[0] = far_cam.target[0] = 0.0f;
        far_cam.position[1] = far_cam.target[1] = 0.0f;
        far_cam.position[2] = -45.0f;
        far_cam.target[2] = 0.0f;
        far_cam.fov_y_rad = 0.35f;

        check(backend.begin_frame(), "distant foliage begin_frame");
        scene.render_direct(far_cam, leaf_light, {}, {}, &gpu_foliage, {});
        check(backend.end_frame() && backend.present(), "distant foliage present");
        read_rgb(backend.capture_frame(), 128, 128, r, g, b);
        check(g > r + 40 && g > b + 40, "distant tree foliage preserves lower-mip leaf coverage under negative LOD bias");

        // Verify 4x MSAA Alpha-to-Coverage produces intermediate sky-vs-foliage blending on fractional alpha (0.50).
        if (backend.supports_samples(rhi::format::r16g16b16a16_float, 4)
            && backend.supports_samples(rhi::format::d32_float, 4))
        {
            u8 const half_leaf[4] = {20, 220, 20, 128};
            rhi::texture_desc hdesc;
            hdesc.width = hdesc.height = 1;
            hdesc.mip_levels = 1;
            vulkan::managed_texture half_tex;
            half_tex.handle = backend.create_texture(hdesc, {{0, 0, half_leaf, 4, 4}});
            half_tex.width = half_tex.height = 1;
            half_tex.has_cutout_alpha = true;
            auto gpu_half = scene.upload_level(foliage_lvl, {{"lfo\\lfo_trees\\test_leaf", half_tex}});

            vulkan::vk_render_target_pair msaa_rt;
            check(msaa_rt.create(backend, 256, 256, true, rhi::format::r16g16b16a16_float, 4), "create 4x MSAA foliage RT");
            vulkan::vk_postprocess_stack pp_a2c;
            check(pp_a2c.initialize(backend, textures, compiler), "init postprocess for A2C readback");

            vulkan::scene_camera mid_cam = far_cam;
            mid_cam.position[2] = -25.0f;
            check(backend.begin_frame(), "A2C foliage begin_frame");
            backend.end_render_pass();
            msaa_rt.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
            scene.render_direct(mid_cam, leaf_light, {}, {}, &gpu_half, {});
            msaa_rt.end_pass_for_sampling();
            backend.begin_presentation_pass();
            vulkan::vk_r4_combine2_params c2;
            c2.bloom_scale = 0.0f;
            c2.distort_scale = 0.0f;
            pp_a2c.render_r4_combine2(msaa_rt.color_handle(), RHI_INVALID_HANDLE, c2, 256, 256);
            check(backend.end_frame() && backend.present(), "A2C foliage present");
            u8 sr = 0, sg = 0, sb = 0;
            auto const a2c_frame = backend.capture_frame();
            read_rgb(a2c_frame, 10, 10, sr, sg, sb);
            read_rgb(a2c_frame, 128, 128, r, g, b);
            // Center pixel must blend the green leaf over the blue-grey neutral skybox
            // (neither pure sky nor pure opaque leaf cutout).
            check(r > 40 && b > 40 && b < sb - 15 && g > b + 10,
                "4x MSAA alpha_to_coverage blends fractional leaf alpha with sky instead of 1-bit cutout");

            pp_a2c.shutdown();
            msaa_rt.destroy();
            scene.destroy_level(gpu_half);
            backend.destroy_texture(half_tex.handle);
        }

        textures.set_scene_filtering(8.0f, -0.5f);
        scene.destroy_level(gpu_foliage);
        backend.destroy_texture(leaf_tex.handle);
    }

    scene.destroy_ogf(gpu_ogf);
    scene.destroy_level(gpu_lvl);
    scene.shutdown();
    textures.shutdown();
    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0,
        "zero live Vulkan device allocations after scene shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_vk_level_ogf_scene_contract\n");
    return 0;
}
