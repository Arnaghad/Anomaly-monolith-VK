#pragma once

#include "rhi/rhi_types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace xray::render::vulkan
{

struct scene_vertex
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float normal[3] = {0.0f, 1.0f, 0.0f};
    float uv[2] = {0.0f, 0.0f};
    float lmap_uv[2] = {0.0f, 0.0f};
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float baked_hemi = 0.70f;
    u32 packed_tangent = 0;
    u32 packed_binormal = 0;
};
static_assert(sizeof(scene_vertex) == 68);

struct iff_chunk_view
{
    u32 id = 0;
    bool compressed = false;
    u8 const* data = nullptr;
    size_t size = 0;
};

class XRAY_RENDER_VK_API iff_reader
{
public:
    iff_reader() = default;
    iff_reader(u8 const* data, size_t size) : m_data(data), m_size(size) {}

    bool next_chunk(iff_chunk_view& out);
    bool find_chunk(u32 chunk_id, iff_chunk_view& out) const;
    static std::string read_cstr(u8 const* ptr, size_t max_bytes, size_t& cursor);

private:
    u8 const* m_data = nullptr;
    size_t m_size = 0;
    size_t m_cursor = 0;
};

struct level_shader_entry
{
    std::string raw;
    std::string shader;
    std::string texture;
    std::string lmap1;
    std::string lmap2;
    float terrain_detail_scale = 0.0f;
    std::array<std::string, 5> terrain_details; // RGBA channels followed by the primary detail
    u8 tessellation_method = 0; // matches X-Ray CBlender_Compile::NO_TESS(0)/TESS_PN(1)/TESS_HM(2)/TESS_PN_HM(3)
};

struct level_visual_entry
{
    u32 index = 0;
    u8 type = 0;
    u16 shader_id = 0;
    float bbox_min[3] = {};
    float bbox_max[3] = {};
    float bsphere_center[3] = {};
    float bsphere_radius = 0.0f;

    bool has_geom = false;
    u32 vb_id = 0;
    u32 v_base = 0;
    u32 v_count = 0;
    u32 ib_id = 0;
    u32 i_base = 0;
    u32 i_count = 0;

    bool has_swi_container = false;
    u32 swi_id = 0;
    u32 swi_num_tris = 0;
    u32 swi_offset = 0;

    bool has_tree_xform = false;
    float tree_xform[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
    float tree_scale[5] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    float tree_bias[5]  = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    std::vector<u32> children;
};

struct level_portal
{
    u16 sector_front = 0xffffu;
    u16 sector_back = 0xffffu;
    std::vector<std::array<float, 3>> vertices;
};

struct level_sector
{
    u32 index = 0;
    std::vector<u16> portal_ids;
    u32 root_visual_id = 0xffffffffu;
};

struct level_hom_triangle
{
    float v[3][3] = {};
    float plane_n[3] = {};
    float plane_d = 0.0f;
    u32 flags = 0;
};

struct level_light
{
    u32 controller = 0;
    u32 type = 0;
    float diffuse[4] = {};
    float position[3] = {};
    float direction[3] = {};
    float range = 0.0f;
};

struct level_swi_record
{
    u32 offset = 0;
    u16 num_tris = 0;
    u16 num_verts = 0;
};

struct level_geometry
{
    std::vector<std::vector<scene_vertex>> vertex_buffers;
    std::vector<std::vector<u16>> index_buffers;
    std::vector<std::vector<level_swi_record>> swis;
};

struct level_data
{
    u16 xrlc_version = 0;
    u16 xrlc_quality = 0;
    std::vector<level_shader_entry> shaders;
    std::vector<level_visual_entry> visuals;
    std::vector<level_portal> portals;
    std::vector<level_sector> sectors;
    std::vector<level_light> lights;
    std::vector<level_hom_triangle> hom_triangles;
    level_geometry geom;
};

XRAY_RENDER_VK_API bool parse_level_file_bytes(u8 const* data, size_t size, level_data& out);
XRAY_RENDER_VK_API bool parse_level_geom_bytes(u8 const* data, size_t size, level_geometry& out);
XRAY_RENDER_VK_API bool parse_level_hom_bytes(u8 const* data, size_t size, std::vector<level_hom_triangle>& out);
XRAY_RENDER_VK_API void correct_cordon_fence_lightmaps(level_data& level);
XRAY_RENDER_VK_API void lift_recessed_floor_decals(level_data& level);
XRAY_RENDER_VK_API bool load_level_directory(std::filesystem::path const& level_dir, level_data& out);
XRAY_RENDER_VK_API std::vector<u32> compute_visible_sectors(level_data const& level, u32 start_sector = 0);

} // namespace xray::render::vulkan
