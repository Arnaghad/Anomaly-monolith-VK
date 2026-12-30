#pragma once

#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"

#include <cstdint>
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace xray::render::vulkan
{

struct detail_vertex_in
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float u = 0.0f, v = 0.0f;
};
static_assert(sizeof(detail_vertex_in) == 20);

struct detail_model_data
{
    std::string shader;
    std::string texture;
    u32 flags = 0;
    float min_scale = 0.5f;
    float max_scale = 1.5f;
    std::vector<detail_vertex_in> vertices;
    std::vector<u16> indices;
};

struct grass_instance_desc
{
    float pos_scale[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // x, y, z, scale
    float color_hemi[4] = {0.4f, 0.8f, 0.3f, 1.0f}; // r, g, b, hemi
    float wind_phase[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // phase, weight, blade_w, blade_h
    u32 model_id = u32(-1);
    float direct_visibility = 1.0f;
};

struct grass_slot
{
    int x = 0, z = 0;
    float y_base = 0.0f, y_height = 0.0f;
    std::array<u16, 4> model_ids{};
    std::array<u16, 4> palette{};
    float hemi = 1.0f, sun = 1.0f;
};

struct grass_level_data
{
    u32 version = 0;
    int offs_x = 0, offs_z = 0;
    u32 size_x = 0, size_z = 0;
    std::vector<detail_model_data> models;
    std::vector<grass_slot> slots;
};

class XRAY_RENDER_VK_API vk_detail_grass
{
public:
    vk_detail_grass() = default;
    ~vk_detail_grass();

    vk_detail_grass(vk_detail_grass const&) = delete;
    vk_detail_grass& operator=(vk_detail_grass const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    void set_models(std::vector<detail_model_data> const& models, std::vector<rhi::rhi_texture_handle> const& textures);
    void upload_instances(std::vector<grass_instance_desc> const& instances);
    void dispatch_cull_and_wind(
        float const cam_pos[3],
        float max_distance,
        float time_sec,
        float wind_strength,
        bool rotate_blades = false,
        float const* view_proj = nullptr,
        float const* cell_grid = nullptr,
        u32 const* cell_mask_words = nullptr);
    void render(
        scene_camera const& camera,
        scene_lighting const& lighting,
        rhi::rhi_texture_handle grass_texture = RHI_INVALID_HANDLE,
        u32 sky0_slot = 0,
        u32 sky1_slot = 0);
    void prewarm_active_pass_pipelines();

    u32 instance_count() const noexcept { return m_instance_count; }
    u32 vertex_count() const noexcept { return m_vertex_count; }
    u32 model_count() const noexcept { return m_model_count; }
    rhi::rhi_buffer_handle instance_buffer_handle() const noexcept { return m_instance_ssbo; }
    rhi::rhi_buffer_handle expanded_vb_handle() const noexcept { return m_expanded_vb; }
    size_t instance_buffer_capacity_bytes() const noexcept { return m_instance_ssbo_capacity; }
    size_t expanded_vb_capacity_bytes() const noexcept { return m_expanded_vb_capacity; }
    u64 buffer_reallocation_count() const noexcept { return m_buffer_reallocations; }

private:
    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_cull_cs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_grass_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_grass_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_grass_shadow_ps = RHI_INVALID_HANDLE;

    rhi::rhi_buffer_handle m_instance_ssbo = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_expanded_vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_mesh_vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_compute_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_object_cb = RHI_INVALID_HANDLE;

    rhi::vertex_input_layout m_grass_layout;
    struct mesh_range { u32 first, count; rhi::rhi_texture_handle texture; };
    struct draw_range
    {
        u32 first_instance;
        u32 instance_capacity;
        u32 mesh_first_vertex;
        u32 mesh_vertex_count;
        rhi::rhi_texture_handle texture;
    };
    std::vector<std::array<float, 4>> m_mesh_data;
    std::vector<mesh_range> m_meshes;
    std::vector<draw_range> m_draws;
    u32 m_instance_count = 0;
    u32 m_vertex_count = 0;
    u32 m_model_count = 0;
    float m_last_max_distance = 0.0f;
    size_t m_instance_ssbo_capacity = 0;
    size_t m_expanded_vb_capacity = 0;
    u64 m_buffer_reallocations = 0;
    bool m_initialized = false;
};

XRAY_RENDER_VK_API bool parse_detail_model_bytes(u8 const* data, size_t size, detail_model_data& out);
XRAY_RENDER_VK_API bool parse_level_details_bytes(u8 const* data, size_t size, grass_level_data& out);
XRAY_RENDER_VK_API void scatter_grass_slot(grass_slot const& slot, std::vector<detail_model_data> const& models,
    float spacing, float height_scale, std::vector<grass_instance_desc>& result);
XRAY_RENDER_VK_API bool load_level_details_file(std::filesystem::path const& path, grass_level_data& out);

} // namespace xray::render::vulkan
