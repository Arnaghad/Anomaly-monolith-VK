#pragma once

#include "scene/vk_level_loader.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace xray::render::vulkan
{

static constexpr u32 k_max_ogf_bones = 128;

struct ogf_skeletal_vertex
{
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float normal[3] = {0.0f, 1.0f, 0.0f};
    float tangent[3] = {1.0f, 0.0f, 0.0f};
    float binormal[3] = {0.0f, 0.0f, 1.0f};
    float uv[2] = {0.0f, 0.0f};
    u32 bones[4] = {0, 0, 0, 0};
    float weights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(ogf_skeletal_vertex) == 88);

struct ogf_bone_desc
{
    std::string name;
    std::string parent_name;
    u16 id = 0;
    u16 parent_id = 0xFFFFu;
};

struct ogf_swi_lod
{
    u32 offset = 0;
    u16 num_tris = 0;
    u16 num_verts = 0;
};

struct ogf_submesh
{
    u8 type = 0;
    u8 link_count = 0; // 0 = rigid/static, 1..4 = 1L..4L skeletal
    std::string texture;
    std::string shader;
    float bbox_min[3] = {};
    float bbox_max[3] = {};
    float bsphere_center[3] = {};
    float bsphere_radius = 0.0f;
    std::vector<scene_vertex> vertices;
    std::vector<ogf_skeletal_vertex> skeletal_vertices;
    std::vector<u16> indices;
    std::vector<u16> raw_indices;
    std::vector<ogf_swi_lod> swi_lods;
};

struct ogf_model
{
    u8 format_version = 0;
    u8 root_type = 0;
    float bbox_min[3] = {};
    float bbox_max[3] = {};
    float bsphere_center[3] = {};
    float bsphere_radius = 0.0f;
    std::vector<ogf_bone_desc> bones;
    u16 max_bone_index = 0;
    std::vector<ogf_submesh> meshes;
};

XRAY_RENDER_VK_API bool parse_ogf_v4(u8 const* data, size_t size, ogf_model& out);
XRAY_RENDER_VK_API bool match_bar_guard_door(ogf_model& model);
XRAY_RENDER_VK_API bool load_ogf_v4_file(std::filesystem::path const& path, ogf_model& out);

} // namespace xray::render::vulkan
