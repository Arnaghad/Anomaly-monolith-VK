#include "scene/vk_ogf_loader.h"

#include <cmath>
#include <cstring>
#include <fstream>

namespace xray::render::vulkan
{

namespace
{

constexpr u32 k_OGF_HEADER       = 1;
constexpr u32 k_OGF_TEXTURE      = 2;
constexpr u32 k_OGF_VERTICES     = 3;
constexpr u32 k_OGF_INDICES      = 4;
constexpr u32 k_OGF_SWIDATA      = 6;
constexpr u32 k_OGF_CHILDREN     = 9;
constexpr u32 k_OGF_S_BONE_NAMES = 13;

constexpr u32 k_FVF_1L = 1u * 0x12071980u;
constexpr u32 k_FVF_2L = 2u * 0x12071980u;
constexpr u32 k_FVF_3L = 4u * 0x12071980u;
constexpr u32 k_FVF_4L = 5u * 0x12071980u;

constexpr u32 k_D3DFVF_XYZ      = 0x002;
constexpr u32 k_D3DFVF_NORMAL   = 0x010;
constexpr u32 k_D3DFVF_DIFFUSE  = 0x040;
constexpr u32 k_D3DFVF_SPECULAR = 0x080;
constexpr u32 k_D3DFVF_TEXCOUNT_MASK  = 0xf00;
constexpr u32 k_D3DFVF_TEXCOUNT_SHIFT = 8;

#pragma pack(push, 1)
struct raw_ogf_hdr
{
    u8 format_version;
    u8 type;
    u16 shader_id;
    float bb_min[3];
    float bb_max[3];
    float bs_c[3];
    float bs_r;
};

struct raw_boned_1w
{
    float p[3], n[3], t[3], b[3], u, v;
    u32 matrix;
};
static_assert(sizeof(raw_boned_1w) == 60);

struct raw_boned_2w
{
    u16 m0, m1;
    float p[3], n[3], t[3], b[3], w, u, v;
};
static_assert(sizeof(raw_boned_2w) == 64);

struct raw_boned_3w
{
    u16 m[3];
    float p[3], n[3], t[3], b[3], w[2], u, v;
};
static_assert(sizeof(raw_boned_3w) == 70);

struct raw_boned_4w
{
    u16 m[4];
    float p[3], n[3], t[3], b[3], w[3], u, v;
};
static_assert(sizeof(raw_boned_4w) == 76);
#pragma pack(pop)

bool parse_submesh_recursive(u8 const* data, size_t size, ogf_model& model)
{
    iff_reader reader(data, size);
    iff_chunk_view hdr_ch;
    if (!reader.find_chunk(k_OGF_HEADER, hdr_ch) || hdr_ch.size < sizeof(raw_ogf_hdr))
        return false;

    raw_ogf_hdr h = {};
    std::memcpy(&h, hdr_ch.data, sizeof(h));
    if (h.format_version != 4)
        return false;

    iff_chunk_view children_ch;
    if (reader.find_chunk(k_OGF_CHILDREN, children_ch))
    {
        iff_reader creader(children_ch.data, children_ch.size);
        iff_chunk_view child;
        while (creader.next_chunk(child))
            parse_submesh_recursive(child.data, child.size, model);
        return !model.meshes.empty();
    }

    ogf_submesh mesh;
    mesh.type = h.type;
    std::memcpy(mesh.bbox_min, h.bb_min, 12);
    std::memcpy(mesh.bbox_max, h.bb_max, 12);
    std::memcpy(mesh.bsphere_center, h.bs_c, 12);
    mesh.bsphere_radius = h.bs_r;

    iff_chunk_view tex_ch;
    if (reader.find_chunk(k_OGF_TEXTURE, tex_ch) && tex_ch.size > 0)
    {
        size_t c = 0;
        mesh.texture = iff_reader::read_cstr(tex_ch.data, tex_ch.size, c);
        if (c < tex_ch.size)
            mesh.shader = iff_reader::read_cstr(tex_ch.data, tex_ch.size, c);
    }

    iff_chunk_view verts_ch;
    if (!reader.find_chunk(k_OGF_VERTICES, verts_ch) || verts_ch.size < 8)
        return false;

    u32 fvf = 0, v_count = 0;
    std::memcpy(&fvf, verts_ch.data, 4);
    std::memcpy(&v_count, verts_ch.data + 4, 4);
    u8 const* vptr = verts_ch.data + 8;
    size_t const vrem = verts_ch.size - 8;

    mesh.vertices.resize(v_count);
    auto clamp_bone = [&](u32 raw_id) -> u32
    {
        u32 const b = raw_id < k_max_ogf_bones ? raw_id : (k_max_ogf_bones - 1u);
        if (b > model.max_bone_index)
            model.max_bone_index = static_cast<u16>(b);
        return b;
    };

    if (fvf == k_FVF_1L || fvf == 1)
    {
        if (size_t(v_count) * sizeof(raw_boned_1w) > vrem) return false;
        mesh.link_count = 1;
        mesh.skeletal_vertices.resize(v_count);
        for (u32 i = 0; i < v_count; ++i)
        {
            raw_boned_1w src = {};
            std::memcpy(&src, vptr + i * sizeof(raw_boned_1w), sizeof(src));
            std::memcpy(mesh.vertices[i].pos, src.p, 12);
            std::memcpy(mesh.vertices[i].normal, src.n, 12);
            mesh.vertices[i].uv[0] = src.u;
            mesh.vertices[i].uv[1] = src.v;

            auto& sv = mesh.skeletal_vertices[i];
            std::memcpy(sv.pos, src.p, 12);
            std::memcpy(sv.normal, src.n, 12);
            std::memcpy(sv.tangent, src.t, 12);
            std::memcpy(sv.binormal, src.b, 12);
            sv.uv[0] = src.u;
            sv.uv[1] = src.v;
            sv.bones[0] = clamp_bone(src.matrix);
            sv.weights[0] = 1.0f;
            sv.weights[1] = sv.weights[2] = sv.weights[3] = 0.0f;
        }
    }
    else if (fvf == k_FVF_2L || fvf == 2)
    {
        if (size_t(v_count) * sizeof(raw_boned_2w) > vrem) return false;
        mesh.link_count = 2;
        mesh.skeletal_vertices.resize(v_count);
        for (u32 i = 0; i < v_count; ++i)
        {
            raw_boned_2w src = {};
            std::memcpy(&src, vptr + i * sizeof(raw_boned_2w), sizeof(src));
            std::memcpy(mesh.vertices[i].pos, src.p, 12);
            std::memcpy(mesh.vertices[i].normal, src.n, 12);
            mesh.vertices[i].uv[0] = src.u;
            mesh.vertices[i].uv[1] = src.v;

            auto& sv = mesh.skeletal_vertices[i];
            std::memcpy(sv.pos, src.p, 12);
            std::memcpy(sv.normal, src.n, 12);
            std::memcpy(sv.tangent, src.t, 12);
            std::memcpy(sv.binormal, src.b, 12);
            sv.uv[0] = src.u;
            sv.uv[1] = src.v;
            sv.bones[0] = clamp_bone(src.m0);
            sv.bones[1] = clamp_bone(src.m1);
            float const w1 = src.w < 0.0f ? 0.0f : (src.w > 1.0f ? 1.0f : src.w);
            sv.weights[0] = 1.0f - w1;
            sv.weights[1] = w1;
            sv.weights[2] = sv.weights[3] = 0.0f;
        }
    }
    else if (fvf == k_FVF_3L || fvf == 3)
    {
        if (size_t(v_count) * sizeof(raw_boned_3w) > vrem) return false;
        mesh.link_count = 3;
        mesh.skeletal_vertices.resize(v_count);
        for (u32 i = 0; i < v_count; ++i)
        {
            raw_boned_3w src = {};
            std::memcpy(&src, vptr + i * sizeof(raw_boned_3w), sizeof(src));
            std::memcpy(mesh.vertices[i].pos, src.p, 12);
            std::memcpy(mesh.vertices[i].normal, src.n, 12);
            mesh.vertices[i].uv[0] = src.u;
            mesh.vertices[i].uv[1] = src.v;

            auto& sv = mesh.skeletal_vertices[i];
            std::memcpy(sv.pos, src.p, 12);
            std::memcpy(sv.normal, src.n, 12);
            std::memcpy(sv.tangent, src.t, 12);
            std::memcpy(sv.binormal, src.b, 12);
            sv.uv[0] = src.u;
            sv.uv[1] = src.v;
            sv.bones[0] = clamp_bone(src.m[0]);
            sv.bones[1] = clamp_bone(src.m[1]);
            sv.bones[2] = clamp_bone(src.m[2]);
            sv.weights[0] = src.w[0];
            sv.weights[1] = src.w[1];
            float const rem = 1.0f - src.w[0] - src.w[1];
            sv.weights[2] = rem > 0.0f ? rem : 0.0f;
            sv.weights[3] = 0.0f;
        }
    }
    else if (fvf == k_FVF_4L || fvf == 4)
    {
        if (size_t(v_count) * sizeof(raw_boned_4w) > vrem) return false;
        mesh.link_count = 4;
        mesh.skeletal_vertices.resize(v_count);
        for (u32 i = 0; i < v_count; ++i)
        {
            raw_boned_4w src = {};
            std::memcpy(&src, vptr + i * sizeof(raw_boned_4w), sizeof(src));
            std::memcpy(mesh.vertices[i].pos, src.p, 12);
            std::memcpy(mesh.vertices[i].normal, src.n, 12);
            mesh.vertices[i].uv[0] = src.u;
            mesh.vertices[i].uv[1] = src.v;

            auto& sv = mesh.skeletal_vertices[i];
            std::memcpy(sv.pos, src.p, 12);
            std::memcpy(sv.normal, src.n, 12);
            std::memcpy(sv.tangent, src.t, 12);
            std::memcpy(sv.binormal, src.b, 12);
            sv.uv[0] = src.u;
            sv.uv[1] = src.v;
            for (int k = 0; k < 4; ++k)
                sv.bones[k] = clamp_bone(src.m[k]);
            sv.weights[0] = src.w[0];
            sv.weights[1] = src.w[1];
            sv.weights[2] = src.w[2];
            float const rem = 1.0f - src.w[0] - src.w[1] - src.w[2];
            sv.weights[3] = rem > 0.0f ? rem : 0.0f;
        }
    }
    else
    {
        u32 const tex_count = (fvf & k_D3DFVF_TEXCOUNT_MASK) >> k_D3DFVF_TEXCOUNT_SHIFT;
        size_t stride = 0;
        if (fvf & k_D3DFVF_XYZ) stride += 12;
        if (fvf & k_D3DFVF_NORMAL) stride += 12;
        if (fvf & k_D3DFVF_DIFFUSE) stride += 4;
        if (fvf & k_D3DFVF_SPECULAR) stride += 4;
        stride += size_t(tex_count) * 8;
        if (stride == 0 || size_t(v_count) * stride > vrem)
            return false;

        for (u32 i = 0; i < v_count; ++i)
        {
            u8 const* p = vptr + size_t(i) * stride;
            size_t off = 0;
            if (fvf & k_D3DFVF_XYZ)
            {
                std::memcpy(mesh.vertices[i].pos, p + off, 12);
                off += 12;
            }
            if (fvf & k_D3DFVF_NORMAL)
            {
                std::memcpy(mesh.vertices[i].normal, p + off, 12);
                off += 12;
            }
            if (fvf & k_D3DFVF_DIFFUSE)
            {
                u32 c = 0;
                std::memcpy(&c, p + off, 4);
                mesh.vertices[i].color[2] = float((c >> 0) & 0xffu) / 255.0f;
                mesh.vertices[i].color[1] = float((c >> 8) & 0xffu) / 255.0f;
                mesh.vertices[i].color[0] = float((c >> 16) & 0xffu) / 255.0f;
                mesh.vertices[i].color[3] = float((c >> 24) & 0xffu) / 255.0f;
                off += 4;
            }
            if (fvf & k_D3DFVF_SPECULAR)
                off += 4;
            if (tex_count >= 1)
            {
                std::memcpy(mesh.vertices[i].uv, p + off, 8);
                off += 8;
            }
            if (tex_count >= 2)
                std::memcpy(mesh.vertices[i].lmap_uv, p + off, 8);
        }
    }

    iff_chunk_view idx_ch;
    if (!reader.find_chunk(k_OGF_INDICES, idx_ch) || idx_ch.size < 4)
        return false;
    u32 i_count = 0;
    std::memcpy(&i_count, idx_ch.data, 4);
    if (4 + size_t(i_count) * sizeof(u16) > idx_ch.size)
        return false;
    std::vector<u16> all_indices(i_count);
    if (i_count > 0)
        std::memcpy(all_indices.data(), idx_ch.data + 4, size_t(i_count) * sizeof(u16));
    mesh.raw_indices = all_indices;

    iff_chunk_view swi_ch;
    if (reader.find_chunk(k_OGF_SWIDATA, swi_ch) && swi_ch.size >= 28)
    {
        u32 swi_count = 0;
        std::memcpy(&swi_count, swi_ch.data + 16, 4);
        size_t const max_entries = (swi_ch.size - 20) / 8u;
        u32 const valid_count = swi_count < max_entries ? swi_count : static_cast<u32>(max_entries);
        mesh.swi_lods.reserve(valid_count);
        for (u32 s = 0; s < valid_count; ++s)
        {
            ogf_swi_lod lod = {};
            size_t const off = 20u + size_t(s) * 8u;
            std::memcpy(&lod.offset, swi_ch.data + off, 4);
            std::memcpy(&lod.num_tris, swi_ch.data + off + 4, 2);
            std::memcpy(&lod.num_verts, swi_ch.data + off + 6, 2);
            mesh.swi_lods.push_back(lod);
        }

        u32 swi_off = 0;
        u16 num_tris = 0;
        std::memcpy(&swi_off, swi_ch.data + 20, 4);
        std::memcpy(&num_tris, swi_ch.data + 24, 2);
        if (swi_count > 0 && size_t(swi_off) + size_t(num_tris) * 3 <= all_indices.size())
        {
            mesh.indices.assign(
                all_indices.begin() + swi_off,
                all_indices.begin() + swi_off + size_t(num_tris) * 3);
        }
        else
        {
            mesh.indices = std::move(all_indices);
        }
    }
    else
    {
        mesh.indices = std::move(all_indices);
    }

    model.meshes.push_back(std::move(mesh));
    return true;
}

} // namespace

bool parse_ogf_v4(u8 const* data, size_t size, ogf_model& out)
{
    out = {};
    if (!data || size < 8)
        return false;
    iff_reader root(data, size);
    iff_chunk_view hdr_ch;
    if (!root.find_chunk(k_OGF_HEADER, hdr_ch) || hdr_ch.size < sizeof(raw_ogf_hdr))
        return false;
    raw_ogf_hdr h = {};
    std::memcpy(&h, hdr_ch.data, sizeof(h));
    if (h.format_version != 4)
        return false;

    out.format_version = h.format_version;
    out.root_type = h.type;
    std::memcpy(out.bbox_min, h.bb_min, 12);
    std::memcpy(out.bbox_max, h.bb_max, 12);
    std::memcpy(out.bsphere_center, h.bs_c, 12);
    out.bsphere_radius = h.bs_r;

    iff_chunk_view bones_ch;
    if (root.find_chunk(k_OGF_S_BONE_NAMES, bones_ch) && bones_ch.size >= 4)
    {
        u32 bone_count = 0;
        std::memcpy(&bone_count, bones_ch.data, 4);
        if (bone_count > k_max_ogf_bones)
            return false;
        size_t cursor = 4;
        out.bones.reserve(bone_count);
        for (u32 bi = 0; bi < bone_count && cursor < bones_ch.size; ++bi)
        {
            ogf_bone_desc b;
            b.id = static_cast<u16>(bi);
            b.name = iff_reader::read_cstr(bones_ch.data, bones_ch.size, cursor);
            b.parent_name = iff_reader::read_cstr(bones_ch.data, bones_ch.size, cursor);
            constexpr size_t k_fobb_bytes = 60;
            if (cursor + k_fobb_bytes > bones_ch.size)
                return false;
            cursor += k_fobb_bytes;
            out.bones.push_back(std::move(b));
        }
        for (auto& b : out.bones)
        {
            if (b.parent_name.empty())
                continue;
            for (auto const& cand : out.bones)
            {
                if (cand.name == b.parent_name)
                {
                    b.parent_id = cand.id;
                    break;
                }
            }
        }
    }

    return parse_submesh_recursive(data, size, out);
}

bool match_bar_guard_door(ogf_model& model)
{
    // The closed leaf fills the gap in l05_bar's prop_door7 atlas. Project
    // in bind space so the painted sheet rotates with the hinge.
    for (auto& mesh : model.meshes)
    {
        if (mesh.texture != "mtl\\mtl_pod_green" || mesh.skeletal_vertices.size() != mesh.vertices.size())
            continue;

        bool matched = false;
        for (size_t i = 0; i < mesh.vertices.size(); ++i)
        {
            auto& v = mesh.vertices[i];
            if (std::abs(v.pos[2] - 0.0569f) > 0.0005f || v.normal[2] < 0.7f)
                continue;

            // +Z jambs span V=0.4921..0.6402. U decreases up the gate.
            constexpr float uv_per_meter = 0.1236f;
            auto& skin = mesh.skeletal_vertices[i];
            skin.uv[0] = v.uv[0] = 0.43965f - (v.pos[1] - 0.0073f) * uv_per_meter;
            skin.uv[1] = v.uv[1] = 0.64017f + (v.pos[0] + 0.004f) * uv_per_meter;
            // The plane shares smoothed normals with the narrow folded edges.
            skin.normal[0] = v.normal[0] = 0.f;
            skin.normal[1] = v.normal[1] = 0.f;
            skin.normal[2] = v.normal[2] = 1.f;
            matched = true;
        }
        if (matched)
        {
            mesh.texture = "prop\\prop_door7";
            return true;
        }
    }
    return false;
}

bool load_ogf_v4_file(std::filesystem::path const& path, ogf_model& out)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    auto const sz = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    std::vector<u8> bytes(sz);
    if (sz > 0 && !f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz)))
        return false;
    return parse_ogf_v4(bytes.data(), bytes.size(), out);
}

} // namespace xray::render::vulkan
