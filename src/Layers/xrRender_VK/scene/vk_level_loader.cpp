#include "scene/vk_level_loader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <queue>
#include <sstream>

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
