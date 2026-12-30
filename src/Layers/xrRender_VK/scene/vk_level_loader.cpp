#include "scene/vk_level_loader.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace xray::render::vulkan
{

namespace
{

constexpr u32 k_fsL_HEADER        = 1;
constexpr u32 k_fsL_SHADERS       = 2;
constexpr u32 k_fsL_VISUALS       = 3;
constexpr u32 k_fsL_PORTALS       = 4;
constexpr u32 k_fsL_LIGHT_DYNAMIC = 6;
constexpr u32 k_fsL_SECTORS       = 8;
constexpr u32 k_fsL_VB            = 9;
constexpr u32 k_fsL_IB            = 10;
constexpr u32 k_fsL_SWIS          = 11;

constexpr u32 k_fsP_Portals       = 1;
constexpr u32 k_fsP_Root          = 2;

constexpr u32 k_OGF_HEADER        = 1;
constexpr u32 k_OGF_SWIDATA       = 6;
constexpr u32 k_OGF_CHILDREN_L    = 10;
constexpr u32 k_OGF_TREEDEF2      = 12;
constexpr u32 k_OGF_SWICONTAINER  = 20;
constexpr u32 k_OGF_GCONTAINER    = 21;

#pragma pack(push, 1)
struct d3d9_decl_elem
{
    u16 stream;
    u16 offset;
    u8 type;
    u8 method;
    u8 usage;
    u8 usage_index;
};
static_assert(sizeof(d3d9_decl_elem) == 8);

struct raw_ogf_header
{
    u8 format_version;
    u8 type;
    u16 shader_id;
    float bb_min[3];
    float bb_max[3];
    float bs_c[3];
    float bs_r;
};
static_assert(sizeof(raw_ogf_header) == 44);

struct raw_portal_record
{
    u16 sector_front;
    u16 sector_back;
    float verts[6][3];
    u32 count;
};
static_assert(sizeof(raw_portal_record) == 80);

struct raw_hom_poly
{
    float v1[3];
    float v2[3];
    float v3[3];
    u32 flags;
};
static_assert(sizeof(raw_hom_poly) == 40);

struct raw_d3d_light
{
    u32 type;
    float diffuse[4];
    float specular[4];
    float ambient[4];
    float position[3];
    float direction[3];
    float range;
    float falloff;
    float attenuation0;
    float attenuation1;
    float attenuation2;
    float theta;
    float phi;
};
static_assert(sizeof(raw_d3d_light) == 104);
#pragma pack(pop)

template <typename T>
bool read_pod(u8 const* data, size_t size, size_t& cursor, T& out)
{
    if (cursor + sizeof(T) > size)
        return false;
    std::memcpy(&out, data + cursor, sizeof(T));
    cursor += sizeof(T);
    return true;
}

bool read_bytes_file(std::filesystem::path const& path, std::vector<u8>& out)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    auto const sz = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    out.resize(sz);
    return sz == 0 || bool(f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz)));
}

void split_shader_spec(std::string const& raw, level_shader_entry& entry)
{
    entry.raw = raw;
    auto slash = raw.find('/');
    if (slash == std::string::npos)
    {
        entry.shader = raw;
        return;
    }
    entry.shader = raw.substr(0, slash);
    std::string rest = raw.substr(slash + 1);
    std::vector<std::string> parts;
    std::stringstream ss(rest);
    std::string item;
    while (std::getline(ss, item, ','))
        parts.push_back(item);
    if (!parts.empty()) entry.texture = parts[0];
    if (parts.size() > 1) entry.lmap1 = parts[1];
    if (parts.size() > 2) entry.lmap2 = parts[2];
}

void unpack_d3dcolor(u32 c, float out[4], bool signed_norm) noexcept
{
    // D3DCOLOR is B,G,R,A in little-endian memory layout: 0xAARRGGBB
    float const b = static_cast<float>((c >> 0) & 0xffu) / 255.0f;
    float const g = static_cast<float>((c >> 8) & 0xffu) / 255.0f;
    float const r = static_cast<float>((c >> 16) & 0xffu) / 255.0f;
    float const a = static_cast<float>((c >> 24) & 0xffu) / 255.0f;
    if (signed_norm)
    {
        out[0] = r * 2.0f - 1.0f;
        out[1] = g * 2.0f - 1.0f;
        out[2] = b * 2.0f - 1.0f;
        out[3] = a * 2.0f - 1.0f;
    }
    else
    {
        out[0] = r;
        out[1] = g;
        out[2] = b;
        out[3] = a;
    }
}

u32 decl_type_size(u8 type) noexcept
{
    switch (type)
    {
        case 0: return 4;   // FLOAT1
        case 1: return 8;   // FLOAT2
        case 2: return 12;  // FLOAT3
        case 3: return 16;  // FLOAT4
        case 4: return 4;   // D3DCOLOR
        case 5: return 4;   // UBYTE4
        case 6: return 4;   // SHORT2
        case 7: return 8;   // SHORT4
        case 8: return 4;   // UBYTE4N
        case 9: return 4;   // SHORT2N
        case 10: return 8;  // SHORT4N
        case 11: return 4;  // USHORT2N
        case 12: return 8;  // USHORT4N
        default: return 0;
    }
}

} // namespace

bool iff_reader::next_chunk(iff_chunk_view& out)
{
    if (!m_data || m_cursor + 8 > m_size)
        return false;
    u32 raw_id = 0, sz = 0;
    std::memcpy(&raw_id, m_data + m_cursor, 4);
    std::memcpy(&sz, m_data + m_cursor + 4, 4);
    m_cursor += 8;
    if (m_cursor + sz > m_size)
        return false;
    out.compressed = (raw_id & 0x80000000u) != 0;
    out.id = raw_id & 0x7fffffffu;
    out.data = m_data + m_cursor;
    out.size = sz;
    m_cursor += sz;
    return true;
}

bool iff_reader::find_chunk(u32 chunk_id, iff_chunk_view& out) const
{
    iff_reader scan(m_data, m_size);
    iff_chunk_view ch;
    while (scan.next_chunk(ch))
    {
        if (ch.id == chunk_id)
        {
            out = ch;
            return true;
        }
    }
    return false;
}

std::string iff_reader::read_cstr(u8 const* ptr, size_t max_bytes, size_t& cursor)
{
    std::string s;
    while (cursor < max_bytes)
    {
        char ch = static_cast<char>(ptr[cursor++]);
        if (ch == '\0')
            break;
        s.push_back(ch);
    }
    return s;
}

bool parse_level_geom_bytes(u8 const* data, size_t size, level_geometry& out)
{
    if (!data || size < 8)
        return false;

    out = {};
    iff_reader root(data, size);

    iff_chunk_view vb_chunk;
    if (root.find_chunk(k_fsL_VB, vb_chunk))
    {
        size_t c = 0;
        u32 count = 0;
        if (!read_pod(vb_chunk.data, vb_chunk.size, c, count))
            return false;
        out.vertex_buffers.resize(count);
        for (u32 i = 0; i < count; ++i)
        {
            std::vector<d3d9_decl_elem> decl;
            u32 stride = 0;
            for (;;)
            {
                d3d9_decl_elem el = {};
                if (!read_pod(vb_chunk.data, vb_chunk.size, c, el))
                    return false;
                if (el.stream == 0x00ff && el.type == 17)
                    break;
                decl.push_back(el);
                stride = std::max(stride, static_cast<u32>(el.offset) + decl_type_size(el.type));
            }
            u32 v_count = 0;
            if (!read_pod(vb_chunk.data, vb_chunk.size, c, v_count))
                return false;
            if (stride == 0 || c + size_t(v_count) * stride > vb_chunk.size)
                return false;

            auto& verts = out.vertex_buffers[i];
            verts.resize(v_count);
            u8 const* base = vb_chunk.data + c;
            for (u32 v = 0; v < v_count; ++v)
            {
                u8 const* src = base + size_t(v) * stride;
                scene_vertex& dst = verts[v];
                bool has_short2_uv = false;
                int16_t short2_uv[2] = {};
                float uv_du = 0.0f;
                float uv_dv = 0.0f;
                for (auto const& el : decl)
                {
                    if (el.offset + decl_type_size(el.type) > stride)
                        continue;
                    u8 const* p = src + el.offset;
                    // D3DDECLUSAGE_POSITION = 0, NORMAL = 3, COLOR = 10, TEXCOORD = 5, TANGENT = 6, BINORMAL = 7
                    if (el.usage == 0 && el.type == 2) // POSITION FLOAT3
                    {
                        std::memcpy(dst.pos, p, 12);
                    }
                    else if (el.usage == 0 && el.type == 7) // POSITION SHORT4 (mu)
                    {
                        int16_t s4[4] = {};
                        std::memcpy(s4, p, 8);
                        dst.pos[0] = float(s4[0]) / 1024.0f;
                        dst.pos[1] = float(s4[1]) / 1024.0f;
                        dst.pos[2] = float(s4[2]) / 1024.0f;
                    }
                    else if (el.usage == 3 && el.type == 2) // NORMAL FLOAT3
                    {
                        std::memcpy(dst.normal, p, 12);
                    }
                    else if (el.usage == 3 && el.type == 4) // NORMAL D3DCOLOR
                    {
                        u32 raw = 0;
                        std::memcpy(&raw, p, 4);
                        float tmp[4] = {};
                        unpack_d3dcolor(raw, tmp, true);
                        dst.normal[0] = tmp[0];
                        dst.normal[1] = tmp[1];
                        dst.normal[2] = tmp[2];
                        dst.baked_hemi = float(raw >> 24) / 255.0f;
                    }
                    else if (el.usage == 6 && el.type == 4) // TANGENT D3DCOLOR (w = tc base u frac)
                    {
                        std::memcpy(&dst.packed_tangent, p, 4);
                        uv_du = float(dst.packed_tangent >> 24) / 255.0f;
                    }
                    else if (el.usage == 7 && el.type == 4) // BINORMAL D3DCOLOR (w = tc base v frac)
                    {
                        std::memcpy(&dst.packed_binormal, p, 4);
                        uv_dv = float(dst.packed_binormal >> 24) / 255.0f;
                    }
                    else if (el.usage == 10 && el.type == 4) // COLOR D3DCOLOR
                    {
                        u32 raw = 0;
                        std::memcpy(&raw, p, 4);
                        unpack_d3dcolor(raw, dst.color, false);
                    }
                    else if (el.usage == 5 && el.usage_index == 0)
                    {
                        if (el.type == 1) // FLOAT2
                        {
                            std::memcpy(dst.uv, p, 8);
                        }
                        else if (el.type == 6) // SHORT2
                        {
                            std::memcpy(short2_uv, p, 4);
                            has_short2_uv = true;
                        }
                        else if (el.type == 7) // SHORT4 (tree MU texcoord)
                        {
                            int16_t s4[4] = {};
                            std::memcpy(s4, p, 8);
                            dst.uv[0] = float(s4[0]) / 2048.0f;
                            dst.uv[1] = float(s4[1]) / 2048.0f;
                        }
                    }
                    else if (el.usage == 5 && el.usage_index == 1)
                    {
                        if (el.type == 1)
                        {
                            std::memcpy(dst.lmap_uv, p, 8);
                        }
                        else if (el.type == 6 || el.type == 9)
                        {
                            int16_t s2[2] = {};
                            std::memcpy(s2, p, 4);
                            dst.lmap_uv[0] = float(s2[0]) / 32768.0f;
                            dst.lmap_uv[1] = float(s2[1]) / 32768.0f;
                        }
                    }
                }
                if (has_short2_uv)
                {
                    dst.uv[0] = (float(short2_uv[0]) + uv_du) / 1024.0f;
                    dst.uv[1] = (float(short2_uv[1]) + uv_dv) / 1024.0f;
                }
            }
            c += size_t(v_count) * stride;
        }
    }

    iff_chunk_view ib_chunk;
    if (root.find_chunk(k_fsL_IB, ib_chunk))
    {
        size_t c = 0;
        u32 count = 0;
        if (!read_pod(ib_chunk.data, ib_chunk.size, c, count))
            return false;
        out.index_buffers.resize(count);
        for (u32 i = 0; i < count; ++i)
        {
            u32 i_count = 0;
            if (!read_pod(ib_chunk.data, ib_chunk.size, c, i_count))
                return false;
            if (c + size_t(i_count) * sizeof(u16) > ib_chunk.size)
                return false;
            out.index_buffers[i].resize(i_count);
            if (i_count > 0)
                std::memcpy(out.index_buffers[i].data(), ib_chunk.data + c, size_t(i_count) * sizeof(u16));
            c += size_t(i_count) * sizeof(u16);
        }
    }

    iff_chunk_view swi_chunk;
    if (root.find_chunk(k_fsL_SWIS, swi_chunk))
    {
        size_t c = 0;
        u32 item_count = 0;
        if (read_pod(swi_chunk.data, swi_chunk.size, c, item_count))
        {
            out.swis.resize(item_count);
            for (u32 i = 0; i < item_count; ++i)
            {
                u32 reserved[4] = {};
                u32 rec_count = 0;
                if (!read_pod(swi_chunk.data, swi_chunk.size, c, reserved) || !read_pod(swi_chunk.data, swi_chunk.size, c, rec_count))
                    return false;
                if (c + size_t(rec_count) * 8 > swi_chunk.size)
                    return false;
                out.swis[i].resize(rec_count);
                for (u32 r = 0; r < rec_count; ++r)
                {
                    level_swi_record rec = {};
                    read_pod(swi_chunk.data, swi_chunk.size, c, rec.offset);
                    read_pod(swi_chunk.data, swi_chunk.size, c, rec.num_tris);
                    read_pod(swi_chunk.data, swi_chunk.size, c, rec.num_verts);
                    out.swis[i][r] = rec;
                }
            }
        }
    }

    return !out.vertex_buffers.empty() && !out.index_buffers.empty();
}

bool parse_level_hom_bytes(u8 const* data, size_t size, std::vector<level_hom_triangle>& out)
{
    out.clear();
    if (!data || size < 8)
        return false;
    iff_reader root(data, size);
    iff_chunk_view tris_chunk;
    if (!root.find_chunk(1, tris_chunk))
        return false;
    size_t count = tris_chunk.size / sizeof(raw_hom_poly);
    out.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        raw_hom_poly raw = {};
        std::memcpy(&raw, tris_chunk.data + i * sizeof(raw_hom_poly), sizeof(raw));
        level_hom_triangle tri;
        std::memcpy(tri.v[0], raw.v1, 12);
        std::memcpy(tri.v[1], raw.v2, 12);
        std::memcpy(tri.v[2], raw.v3, 12);
        tri.flags = raw.flags;

        float e1[3] = {tri.v[1][0] - tri.v[0][0], tri.v[1][1] - tri.v[0][1], tri.v[1][2] - tri.v[0][2]};
        float e2[3] = {tri.v[2][0] - tri.v[0][0], tri.v[2][1] - tri.v[0][1], tri.v[2][2] - tri.v[0][2]};
        float nx = e1[1] * e2[2] - e1[2] * e2[1];
        float ny = e1[2] * e2[0] - e1[0] * e2[2];
        float nz = e1[0] * e2[1] - e1[1] * e2[0];
        float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len > 1e-6f)
        {
            tri.plane_n[0] = nx / len;
            tri.plane_n[1] = ny / len;
            tri.plane_n[2] = nz / len;
            tri.plane_d = -(tri.plane_n[0] * tri.v[0][0] + tri.plane_n[1] * tri.v[0][1] + tri.plane_n[2] * tri.v[0][2]);
        }
        out.push_back(tri);
    }
    return true;
}

bool parse_level_file_bytes(u8 const* data, size_t size, level_data& out)
{
    if (!data || size < 8)
        return false;

    out.shaders.clear();
    out.visuals.clear();
    out.portals.clear();
    out.sectors.clear();
    out.lights.clear();

    iff_reader root(data, size);

    iff_chunk_view hdr_chunk;
    if (!root.find_chunk(k_fsL_HEADER, hdr_chunk) || hdr_chunk.size < 4)
        return false;
    std::memcpy(&out.xrlc_version, hdr_chunk.data, 2);
    std::memcpy(&out.xrlc_quality, hdr_chunk.data + 2, 2);

    iff_chunk_view shaders_chunk;
    if (root.find_chunk(k_fsL_SHADERS, shaders_chunk) && shaders_chunk.size >= 4)
    {
        size_t c = 0;
        u32 count = 0;
        read_pod(shaders_chunk.data, shaders_chunk.size, c, count);
        out.shaders.reserve(count);
        for (u32 i = 0; i < count && c < shaders_chunk.size; ++i)
        {
            std::string raw = iff_reader::read_cstr(shaders_chunk.data, shaders_chunk.size, c);
            level_shader_entry entry;
            split_shader_spec(raw, entry);
            out.shaders.push_back(std::move(entry));
        }
    }

    iff_chunk_view visuals_chunk;
    if (root.find_chunk(k_fsL_VISUALS, visuals_chunk))
    {
        iff_reader vis_reader(visuals_chunk.data, visuals_chunk.size);
        iff_chunk_view vch;
        while (vis_reader.next_chunk(vch))
        {
            iff_reader elem(vch.data, vch.size);
            iff_chunk_view oh;
            if (!elem.find_chunk(k_OGF_HEADER, oh) || oh.size < sizeof(raw_ogf_header))
                continue;
            raw_ogf_header h = {};
            std::memcpy(&h, oh.data, sizeof(h));

            level_visual_entry ve;
            ve.index = vch.id;
            ve.type = h.type;
            ve.shader_id = h.shader_id;
            std::memcpy(ve.bbox_min, h.bb_min, 12);
            std::memcpy(ve.bbox_max, h.bb_max, 12);
            std::memcpy(ve.bsphere_center, h.bs_c, 12);
            ve.bsphere_radius = h.bs_r;

            iff_chunk_view gch;
            if (elem.find_chunk(k_OGF_GCONTAINER, gch) && gch.size >= 24)
            {
                ve.has_geom = true;
                size_t gc = 0;
                read_pod(gch.data, gch.size, gc, ve.vb_id);
                read_pod(gch.data, gch.size, gc, ve.v_base);
                read_pod(gch.data, gch.size, gc, ve.v_count);
                read_pod(gch.data, gch.size, gc, ve.ib_id);
                read_pod(gch.data, gch.size, gc, ve.i_base);
                read_pod(gch.data, gch.size, gc, ve.i_count);
            }

            iff_chunk_view swic;
            if (elem.find_chunk(k_OGF_SWICONTAINER, swic) && swic.size >= 4)
            {
                ve.has_swi_container = true;
                std::memcpy(&ve.swi_id, swic.data, 4);
            }

            iff_chunk_view td;
            if (elem.find_chunk(k_OGF_TREEDEF2, td) && td.size >= 64)
            {
                float raw[16] = {};
                std::memcpy(raw, td.data, 64);
                for (int row = 0; row < 4; ++row)
                    for (int col = 0; col < 4; ++col)
                        ve.tree_xform[row * 4 + col] = raw[col * 4 + row];
                ve.has_tree_xform = true;
                if (td.size >= 64 + 40)
                {
                    std::memcpy(ve.tree_scale, td.data + 64, 20);
                    std::memcpy(ve.tree_bias, td.data + 84, 20);
                    for (int k = 0; k < 5; ++k)
                    {
                        ve.tree_scale[k] *= 0.5f;
                        ve.tree_bias[k] *= 0.5f;
                    }
                }
            }

            iff_chunk_view swid;
            if (elem.find_chunk(k_OGF_SWIDATA, swid) && swid.size >= 20)
            {
                size_t sc = 16; // skip reserved[4]
                u32 swi_cnt = 0;
                read_pod(swid.data, swid.size, sc, swi_cnt);
                if (swi_cnt > 0 && sc + 8 <= swid.size)
                {
                    u16 num_tris = 0;
                    read_pod(swid.data, swid.size, sc, ve.swi_offset);
                    read_pod(swid.data, swid.size, sc, num_tris);
                    ve.swi_num_tris = num_tris;
                }
            }

            iff_chunk_view children_l;
            if (elem.find_chunk(k_OGF_CHILDREN_L, children_l) && children_l.size >= 4)
            {
                size_t cc = 0;
                u32 c_count = 0;
                read_pod(children_l.data, children_l.size, cc, c_count);
                ve.children.reserve(c_count);
                for (u32 ci = 0; ci < c_count; ++ci)
                {
                    u32 cid = 0;
                    if (!read_pod(children_l.data, children_l.size, cc, cid))
                        break;
                    ve.children.push_back(cid);
                }
            }

            if (out.visuals.size() <= ve.index)
                out.visuals.resize(ve.index + 1);
            out.visuals[ve.index] = std::move(ve);
        }
    }

    iff_chunk_view portals_chunk;
    if (root.find_chunk(k_fsL_PORTALS, portals_chunk))
    {
        size_t count = portals_chunk.size / sizeof(raw_portal_record);
        out.portals.reserve(count);
        for (size_t i = 0; i < count; ++i)
        {
            raw_portal_record raw = {};
            std::memcpy(&raw, portals_chunk.data + i * sizeof(raw_portal_record), sizeof(raw));
            level_portal p;
            p.sector_front = raw.sector_front;
            p.sector_back = raw.sector_back;
            u32 n = std::min<u32>(raw.count, 6);
            p.vertices.resize(n);
            for (u32 k = 0; k < n; ++k)
                p.vertices[k] = {raw.verts[k][0], raw.verts[k][1], raw.verts[k][2]};
            out.portals.push_back(std::move(p));
        }
    }

    iff_chunk_view sectors_chunk;
    if (root.find_chunk(k_fsL_SECTORS, sectors_chunk))
    {
        iff_reader sec_reader(sectors_chunk.data, sectors_chunk.size);
        iff_chunk_view sch;
        while (sec_reader.next_chunk(sch))
        {
            iff_reader se(sch.data, sch.size);
            level_sector sec;
            sec.index = sch.id;
            iff_chunk_view sp;
            if (se.find_chunk(k_fsP_Portals, sp))
            {
                size_t p_count = sp.size / sizeof(u16);
                sec.portal_ids.resize(p_count);
                if (p_count > 0)
                    std::memcpy(sec.portal_ids.data(), sp.data, p_count * sizeof(u16));
            }
            iff_chunk_view sr;
            if (se.find_chunk(k_fsP_Root, sr) && sr.size >= 4)
                std::memcpy(&sec.root_visual_id, sr.data, 4);
            if (out.sectors.size() <= sec.index)
                out.sectors.resize(sec.index + 1);
            out.sectors[sec.index] = std::move(sec);
        }
    }

    iff_chunk_view lights_chunk;
    if (root.find_chunk(k_fsL_LIGHT_DYNAMIC, lights_chunk))
    {
        constexpr size_t elem_sz = 4 + sizeof(raw_d3d_light);
        size_t count = lights_chunk.size / elem_sz;
        out.lights.reserve(count);
        for (size_t i = 0; i < count; ++i)
        {
            u8 const* base = lights_chunk.data + i * elem_sz;
            u32 ctrl = 0;
            raw_d3d_light dl = {};
            std::memcpy(&ctrl, base, 4);
            std::memcpy(&dl, base + 4, sizeof(dl));
            level_light ll;
            ll.controller = ctrl;
            ll.type = dl.type;
            std::memcpy(ll.diffuse, dl.diffuse, 16);
            std::memcpy(ll.position, dl.position, 12);
            std::memcpy(ll.direction, dl.direction, 12);
            ll.range = dl.range;
            out.lights.push_back(ll);
        }
    }

    return !out.visuals.empty();
}

void correct_cordon_fence_lightmaps(level_data& level)
{
    // Rookie Village's solid fence panels share lmap#6 with the rails and houses.
    // The top edge samples black texels on both the 3- and 17-texel-high charts.
    // Inset only the upper vertices of full panels, leaving the bottom UVs fixed.
    constexpr float texel = 1.0f / 1024.0f;
    for (auto const& v : level.visuals)
    {
        if (!v.has_geom || v.shader_id >= level.shaders.size() ||
            v.vb_id >= level.geom.vertex_buffers.size() || v.ib_id >= level.geom.index_buffers.size())
            continue;
        auto const& material = level.shaders[v.shader_id];
        if (material.lmap2 != "lmap#6_2" ||
            (material.texture != "wood\\wood_veranda_01" && material.texture != "wood\\wood_veranda_02"))
            continue;

        auto& vb = level.geom.vertex_buffers[v.vb_id];
        auto const& ib = level.geom.index_buffers[v.ib_id];
        if (size_t(v.v_base) + v.v_count > vb.size() || size_t(v.i_base) + v.i_count > ib.size())
            continue;

        // Both triangles and adjacent panels may reference the same top corner.
        std::vector<float> inset(v.v_count, 0.0f);
        for (size_t j = v.i_base; j + 2 < size_t(v.i_base) + v.i_count; j += 3)
        {
            auto const* tri = ib.data() + j;
            if (std::max({tri[0], tri[1], tri[2]}) >= v.v_count)
                continue;
            auto const& a = vb[v.v_base + tri[0]];
            auto const& b = vb[v.v_base + tri[1]];
            auto const& c = vb[v.v_base + tri[2]];
            auto const [bottom, top] = std::minmax({a.pos[1], b.pos[1], c.pos[1]});
            auto const [left, right] = std::minmax({a.lmap_uv[0], b.lmap_uv[0], c.lmap_uv[0]});
            if (top - bottom < 1.6f || top - bottom > 1.8f || right - left < 5.0f * texel)
                continue;
            auto const [lo, hi] = std::minmax({a.lmap_uv[1], b.lmap_uv[1], c.lmap_uv[1]});
            float const shift = std::min(2.0f * texel, (hi - lo) * 0.45f);
            for (int k = 0; k < 3; ++k)
            {
                auto const& corner = vb[v.v_base + tri[k]];
                if (corner.pos[1] > top - 0.1f && corner.lmap_uv[1] > lo + texel)
                    inset[tri[k]] = std::max(inset[tri[k]], shift);
            }
        }
        for (size_t j = 0; j < inset.size(); ++j)
            vb[v.v_base + j].lmap_uv[1] -= inset[j];
    }
}

namespace
{

std::string normalize_material_token(std::string const& s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
    {
        if (c == '\\')
            out.push_back('/');
        else
            out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool contains_any_token(std::string const& s, std::initializer_list<char const*> tokens)
{
    for (char const* tok : tokens)
    {
        if (s.find(tok) != std::string::npos)
            return true;
    }
    return false;
}

bool resolve_visual_indices(level_data const& level, level_visual_entry const& v, u32& out_offset, u32& out_count)
{
    if (!v.has_geom || v.i_count == 0
        || v.vb_id >= level.geom.vertex_buffers.size()
        || v.ib_id >= level.geom.index_buffers.size())
        return false;

    auto const& vb = level.geom.vertex_buffers[v.vb_id];
    auto const& ib = level.geom.index_buffers[v.ib_id];
    if (size_t(v.v_base) + v.v_count > vb.size())
        return false;

    u64 index_offset = v.i_base;
    u32 index_count = v.i_count;
    if (v.has_swi_container && v.swi_id < level.geom.swis.size() && !level.geom.swis[v.swi_id].empty())
    {
        auto const& rec = level.geom.swis[v.swi_id][0];
        index_offset += rec.offset;
        index_count = u32(rec.num_tris) * 3u;
    }
    else if (v.swi_num_tris > 0)
    {
        index_offset += v.swi_offset;
        index_count = v.swi_num_tris * 3u;
    }

    if (index_count < 3 || index_offset + index_count > ib.size())
        return false;

    out_offset = static_cast<u32>(index_offset);
    out_count = index_count;
    return true;
}

bool tri_barycentric_xz(float px, float pz,
    float ax, float az, float bx, float bz, float cx, float cz,
    float& out_w0, float& out_w1, float& out_w2)
{
    float const v0x = cx - ax;
    float const v0z = cz - az;
    float const v1x = bx - ax;
    float const v1z = bz - az;
    float const v2x = px - ax;
    float const v2z = pz - az;

    float const d00 = v0x * v0x + v0z * v0z;
    float const d01 = v0x * v1x + v0z * v1z;
    float const d11 = v1x * v1x + v1z * v1z;
    float const d20 = v2x * v0x + v2z * v0z;
    float const d21 = v2x * v1x + v2z * v1z;
    float const denom = d00 * d11 - d01 * d01;
    if (std::fabs(denom) < 1e-8f)
        return false;

    float const inv = 1.0f / denom;
    float const u = (d11 * d20 - d01 * d21) * inv;
    float const v = (d00 * d21 - d01 * d20) * inv;
    out_w0 = 1.0f - u - v;
    out_w1 = v;
    out_w2 = u;
    return out_w0 >= -1e-4f && out_w1 >= -1e-4f && out_w2 >= -1e-4f;
}

std::int64_t cell_key(int cx, int cz) noexcept
{
    return (static_cast<std::int64_t>(cx) << 32) ^ static_cast<u32>(cz);
}

} // namespace

void lift_recessed_floor_decals(level_data& level)
{
    if (level.shaders.empty() || level.visuals.empty())
        return;

    // 0: ignore, 1: solid_other, 2: solid_floor, 3: decal_candidate
    std::vector<u8> shader_kind(level.shaders.size(), 0);
    for (size_t si = 0; si < level.shaders.size(); ++si)
    {
        std::string const sh = normalize_material_token(level.shaders[si].shader);
        std::string const tx = normalize_material_token(level.shaders[si].texture);

        bool const is_wm = sh.find("wallmark") != std::string::npos;
        bool const is_aref_decal = (sh.find("aref") != std::string::npos || sh.find("cutout") != std::string::npos)
            && (tx.find("decal") != std::string::npos || tx.find("decail") != std::string::npos);
        if (is_wm || is_aref_decal)
        {
            shader_kind[si] = 3;
            continue;
        }

        if (contains_any_token(sh, {"aref", "wallmark", "trans", "water", "fake", "nodraw", "clip", "ghost", "decal", "portal", "_hom", "editor/", "ed/"})
            || contains_any_token(tx, {"decal", "decail", "wm/"})
            || tx.starts_with("ed/") || tx.starts_with("editor/"))
        {
            shader_kind[si] = 0;
            continue;
        }

        if (tx.starts_with("floor/") || tx.starts_with("crete/"))
            shader_kind[si] = 2;
        else
            shader_kind[si] = 1;
    }

    constexpr float k_cell_size = 2.0f;
    struct decal_entry
    {
        u32 vi = 0;
        u32 i_offset = 0;
        u32 i_count = 0;
    };
    std::vector<decal_entry> decal_visuals;
    std::unordered_set<std::int64_t> decal_cells;
    float dec_minx = 1e30f, dec_maxx = -1e30f;
    float dec_minz = 1e30f, dec_maxz = -1e30f;

    for (u32 vi = 0; vi < level.visuals.size(); ++vi)
    {
        auto const& v = level.visuals[vi];
        if (!v.has_geom || v.has_tree_xform || v.shader_id >= shader_kind.size() || shader_kind[v.shader_id] != 3)
            continue;
        u32 i_off = 0, i_cnt = 0;
        if (!resolve_visual_indices(level, v, i_off, i_cnt))
            continue;

        auto const& vb = level.geom.vertex_buffers[v.vb_id];
        auto const& ib = level.geom.index_buffers[v.ib_id];
        bool has_horiz = false;
        for (u32 t = 0; t + 2 < i_cnt; t += 3)
        {
            u16 const i0 = ib[i_off + t];
            u16 const i1 = ib[i_off + t + 1];
            u16 const i2 = ib[i_off + t + 2];
            if (std::max({i0, i1, i2}) >= v.v_count)
                continue;
            auto const& a = vb[v.v_base + i0];
            auto const& b = vb[v.v_base + i1];
            auto const& c = vb[v.v_base + i2];
            if (a.normal[1] < 0.95f || b.normal[1] < 0.95f || c.normal[1] < 0.95f)
                continue;
            auto const [ymin, ymax] = std::minmax({a.pos[1], b.pos[1], c.pos[1]});
            if (ymax - ymin > 0.01f)
                continue;

            has_horiz = true;
            auto const [xmin, xmax] = std::minmax({a.pos[0], b.pos[0], c.pos[0]});
            auto const [zmin, zmax] = std::minmax({a.pos[2], b.pos[2], c.pos[2]});
            dec_minx = std::min(dec_minx, xmin);
            dec_maxx = std::max(dec_maxx, xmax);
            dec_minz = std::min(dec_minz, zmin);
            dec_maxz = std::max(dec_maxz, zmax);

            int const cx0 = static_cast<int>(std::floor(xmin / k_cell_size));
            int const cx1 = static_cast<int>(std::floor(xmax / k_cell_size));
            int const cz0 = static_cast<int>(std::floor(zmin / k_cell_size));
            int const cz1 = static_cast<int>(std::floor(zmax / k_cell_size));
            for (int cx = cx0; cx <= cx1; ++cx)
                for (int cz = cz0; cz <= cz1; ++cz)
                    decal_cells.insert(cell_key(cx, cz));
        }
        if (has_horiz)
            decal_visuals.push_back({vi, i_off, i_cnt});
    }

    if (decal_cells.empty())
        return;

    struct solid_tri
    {
        float x0, y0, z0;
        float x1, y1, z1;
        float x2, y2, z2;
        float minx, maxx, minz, maxz;
        bool is_floor;
    };
    std::vector<solid_tri> solids;
    std::unordered_map<std::int64_t, std::vector<u32>> grid;

    for (u32 vi = 0; vi < level.visuals.size(); ++vi)
    {
        auto const& v = level.visuals[vi];
        if (!v.has_geom || v.has_tree_xform || v.shader_id >= shader_kind.size())
            continue;
        u8 const kind = shader_kind[v.shader_id];
        if (kind != 1 && kind != 2)
            continue;
        if (v.bbox_min[0] <= v.bbox_max[0] && v.bbox_min[2] <= v.bbox_max[2])
        {
            if (v.bbox_max[0] < dec_minx || v.bbox_min[0] > dec_maxx
                || v.bbox_max[2] < dec_minz || v.bbox_min[2] > dec_maxz)
                continue;
        }
        u32 i_off = 0, i_cnt = 0;
        if (!resolve_visual_indices(level, v, i_off, i_cnt))
            continue;

        bool const is_floor = (kind == 2);
        auto const& vb = level.geom.vertex_buffers[v.vb_id];
        auto const& ib = level.geom.index_buffers[v.ib_id];
        for (u32 t = 0; t + 2 < i_cnt; t += 3)
        {
            u16 const i0 = ib[i_off + t];
            u16 const i1 = ib[i_off + t + 1];
            u16 const i2 = ib[i_off + t + 2];
            if (std::max({i0, i1, i2}) >= v.v_count)
                continue;
            auto const& a = vb[v.v_base + i0];
            auto const& b = vb[v.v_base + i1];
            auto const& c = vb[v.v_base + i2];
            if (a.normal[1] < 0.95f || b.normal[1] < 0.95f || c.normal[1] < 0.95f)
                continue;
            auto const [ymin, ymax] = std::minmax({a.pos[1], b.pos[1], c.pos[1]});
            if (ymax - ymin > 0.01f)
                continue;

            auto const [xmin, xmax] = std::minmax({a.pos[0], b.pos[0], c.pos[0]});
            auto const [zmin, zmax] = std::minmax({a.pos[2], b.pos[2], c.pos[2]});
            int const cx0 = static_cast<int>(std::floor(xmin / k_cell_size));
            int const cx1 = static_cast<int>(std::floor(xmax / k_cell_size));
            int const cz0 = static_cast<int>(std::floor(zmin / k_cell_size));
            int const cz1 = static_cast<int>(std::floor(zmax / k_cell_size));

            bool touches = false;
            for (int cx = cx0; cx <= cx1 && !touches; ++cx)
                for (int cz = cz0; cz <= cz1 && !touches; ++cz)
                    if (decal_cells.contains(cell_key(cx, cz)))
                        touches = true;
            if (!touches)
                continue;

            u32 const tri_idx = static_cast<u32>(solids.size());
            solids.push_back({
                a.pos[0], a.pos[1], a.pos[2],
                b.pos[0], b.pos[1], b.pos[2],
                c.pos[0], c.pos[1], c.pos[2],
                xmin, xmax, zmin, zmax, is_floor
            });
            for (int cx = cx0; cx <= cx1; ++cx)
            {
                for (int cz = cz0; cz <= cz1; ++cz)
                {
                    std::int64_t const key = cell_key(cx, cz);
                    if (decal_cells.contains(key))
                        grid[key].push_back(tri_idx);
                }
            }
        }
    }

    if (solids.empty())
        return;

    for (auto const& de : decal_visuals)
    {
        auto& v = level.visuals[de.vi];
        bool aliased = false;
        for (u32 oj = 0; oj < level.visuals.size(); ++oj)
        {
            if (oj == de.vi)
                continue;
            auto const& o = level.visuals[oj];
            if (!o.has_geom || o.vb_id != v.vb_id)
                continue;
            if (o.v_base < v.v_base + v.v_count && v.v_base < o.v_base + o.v_count)
            {
                aliased = true;
                break;
            }
        }
        if (aliased)
            continue;

        auto& vb = level.geom.vertex_buffers[v.vb_id];
        auto const& ib = level.geom.index_buffers[v.ib_id];
        u32 const nt = de.i_count / 3;

        std::vector<u8> is_horiz(nt, 0);
        std::vector<u8> non_horiz_vert(v.v_count, 0);
        std::vector<int> parent(v.v_count);
        for (u32 i = 0; i < v.v_count; ++i)
            parent[i] = static_cast<int>(i);

        auto find_root = [&](int x)
        {
            int r = x;
            while (parent[r] != r)
                r = parent[r];
            while (parent[x] != r)
            {
                int const next = parent[x];
                parent[x] = r;
                x = next;
            }
            return r;
        };
        auto unite = [&](int a, int b)
        {
            a = find_root(a);
            b = find_root(b);
            if (a != b)
                parent[a] = b;
        };

        for (u32 ti = 0; ti < nt; ++ti)
        {
            u16 const i0 = ib[de.i_offset + ti * 3];
            u16 const i1 = ib[de.i_offset + ti * 3 + 1];
            u16 const i2 = ib[de.i_offset + ti * 3 + 2];
            if (std::max({i0, i1, i2}) >= v.v_count)
                continue;
            auto const& a = vb[v.v_base + i0];
            auto const& b = vb[v.v_base + i1];
            auto const& c = vb[v.v_base + i2];
            auto const [ymin, ymax] = std::minmax({a.pos[1], b.pos[1], c.pos[1]});
            bool const horiz = a.normal[1] >= 0.95f && b.normal[1] >= 0.95f && c.normal[1] >= 0.95f
                && (ymax - ymin <= 0.01f);
            if (horiz)
            {
                is_horiz[ti] = 1;
                unite(i0, i1);
                unite(i1, i2);
            }
            else
            {
                non_horiz_vert[i0] = 1;
                non_horiz_vert[i1] = 1;
                non_horiz_vert[i2] = 1;
            }
        }

        std::unordered_map<int, std::vector<u32>> comps;
        for (u32 ti = 0; ti < nt; ++ti)
        {
            if (is_horiz[ti])
                comps[find_root(ib[de.i_offset + ti * 3])].push_back(ti);
        }

        bool modified = false;
        for (auto const& [root, tris] : comps)
        {
            (void)root;
            std::vector<u16> comp_verts;
            comp_verts.reserve(tris.size() * 3);
            bool shares_non_horiz = false;
            float comp_ymin = 1e30f, comp_ymax = -1e30f;

            for (u32 ti : tris)
            {
                for (int k = 0; k < 3; ++k)
                {
                    u16 const lv = ib[de.i_offset + ti * 3 + k];
                    if (non_horiz_vert[lv])
                    {
                        shares_non_horiz = true;
                        break;
                    }
                    comp_verts.push_back(lv);
                    float const vy = vb[v.v_base + lv].pos[1];
                    comp_ymin = std::min(comp_ymin, vy);
                    comp_ymax = std::max(comp_ymax, vy);
                }
                if (shares_non_horiz)
                    break;
            }
            if (shares_non_horiz || comp_verts.empty() || comp_ymax - comp_ymin > 0.01f)
                continue;

            std::sort(comp_verts.begin(), comp_verts.end());
            comp_verts.erase(std::unique(comp_verts.begin(), comp_verts.end()), comp_verts.end());

            float const dy = 0.5f * (comp_ymin + comp_ymax);
            int total_samples = 0;
            int above_floor = 0;
            int below_support = 0;
            float floor_ymin = 1e30f, floor_ymax = -1e30f;

            for (u32 ti : tris)
            {
                auto const& a = vb[v.v_base + ib[de.i_offset + ti * 3]];
                auto const& b = vb[v.v_base + ib[de.i_offset + ti * 3 + 1]];
                auto const& c = vb[v.v_base + ib[de.i_offset + ti * 3 + 2]];
                for (int i = 1; i <= 3; ++i)
                {
                    for (int j = 1; j <= 4 - i; ++j)
                    {
                        float const u = static_cast<float>(i) / 5.0f;
                        float const vb_w = static_cast<float>(j) / 5.0f;
                        float const w = 1.0f - u - vb_w;
                        if (w <= 0.05f)
                            continue;
                        ++total_samples;

                        float const px = u * a.pos[0] + vb_w * b.pos[0] + w * c.pos[0];
                        float const pz = u * a.pos[2] + vb_w * b.pos[2] + w * c.pos[2];
                        auto const it = grid.find(cell_key(
                            static_cast<int>(std::floor(px / k_cell_size)),
                            static_cast<int>(std::floor(pz / k_cell_size))));
                        if (it == grid.end())
                            continue;

                        float best_above_gap = 1e30f;
                        bool best_above_is_floor = false;
                        float best_above_y = 0.0f;
                        bool hit_below = false;

                        for (u32 si : it->second)
                        {
                            auto const& ft = solids[si];
                            if (px < ft.minx || px > ft.maxx || pz < ft.minz || pz > ft.maxz)
                                continue;
                            float w0 = 0.0f, w1 = 0.0f, w2 = 0.0f;
                            if (!tri_barycentric_xz(px, pz, ft.x0, ft.z0, ft.x1, ft.z1, ft.x2, ft.z2, w0, w1, w2))
                                continue;
                            float const fy = w0 * ft.y0 + w1 * ft.y1 + w2 * ft.y2;
                            float const gap = fy - dy;
                            if (gap > 0.004f && gap < 0.045f && gap < best_above_gap)
                            {
                                best_above_gap = gap;
                                best_above_is_floor = ft.is_floor;
                                best_above_y = fy;
                            }
                            else if (gap <= 0.004f && gap >= -0.008f)
                            {
                                hit_below = true;
                            }
                        }

                        if (best_above_gap < 1e29f && best_above_is_floor)
                        {
                            ++above_floor;
                            floor_ymin = std::min(floor_ymin, best_above_y);
                            floor_ymax = std::max(floor_ymax, best_above_y);
                        }
                        if (hit_below)
                            ++below_support;
                    }
                }
            }

            if (total_samples > 0
                && above_floor * 2 >= total_samples
                && (floor_ymax - floor_ymin) <= 0.005f
                && below_support * 2 < total_samples)
            {
                float const target_y = floor_ymax + 0.001f;
                for (u16 lv : comp_verts)
                    vb[v.v_base + lv].pos[1] = target_y;
                modified = true;
            }
        }

        if (modified)
        {
            float bmin_y = 1e30f, bmax_y = -1e30f;
            for (u32 k = 0; k < de.i_count; ++k)
            {
                u16 const lv = ib[de.i_offset + k];
                if (lv >= v.v_count)
                    continue;
                float const vy = vb[v.v_base + lv].pos[1];
                bmin_y = std::min(bmin_y, vy);
                bmax_y = std::max(bmax_y, vy);
            }
            if (bmin_y <= bmax_y)
            {
                v.bbox_min[1] = bmin_y;
                v.bbox_max[1] = bmax_y;
            }
        }
    }
}

bool load_level_directory(std::filesystem::path const& level_dir, level_data& out)
{
    std::vector<u8> level_bytes, geom_bytes, hom_bytes;
    if (!read_bytes_file(level_dir / "level", level_bytes))
        return false;
    if (!parse_level_file_bytes(level_bytes.data(), level_bytes.size(), out))
        return false;

    if (read_bytes_file(level_dir / "level.geom", geom_bytes))
        parse_level_geom_bytes(geom_bytes.data(), geom_bytes.size(), out.geom);

    if (read_bytes_file(level_dir / "level.hom", hom_bytes))
        parse_level_hom_bytes(hom_bytes.data(), hom_bytes.size(), out.hom_triangles);

    return true;
}

std::vector<u32> compute_visible_sectors(level_data const& level, u32 start_sector)
{
    std::vector<u32> visible;
    if (level.sectors.empty() || start_sector >= level.sectors.size())
        return visible;

    std::vector<bool> visited(level.sectors.size(), false);
    std::queue<u32> q;
    visited[start_sector] = true;
    q.push(start_sector);

    while (!q.empty())
    {
        u32 cur = q.front();
        q.pop();
        visible.push_back(cur);

        for (u16 pid : level.sectors[cur].portal_ids)
        {
            if (pid >= level.portals.size())
                continue;
            auto const& p = level.portals[pid];
            u32 next_sec = (p.sector_front == cur) ? p.sector_back : p.sector_front;
            if (next_sec < level.sectors.size() && !visited[next_sec])
            {
                visited[next_sec] = true;
                q.push(next_sec);
            }
        }
    }
    return visible;
}

} // namespace xray::render::vulkan
