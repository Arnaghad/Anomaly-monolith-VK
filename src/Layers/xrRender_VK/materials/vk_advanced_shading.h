#pragma once

#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"

#include <cstdint>
#include <vector>

namespace xray::render::vulkan
{

enum class vk_shading_profile : u32
{
    pom_standard = 0,
    skin_sss = 1,
    organic_mutant_sss = 2,
    anisotropic_brdf = 3
};

struct vk_advanced_vertex
{
    float pos[3];
    float normal[3];
    float tangent[4]; // xyz + w handedness (+1 or -1)
    float uv[2];
};

struct vk_advanced_mesh
{
    rhi::rhi_buffer_handle vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
    u32 index_count = 0;
};

struct vk_advanced_material_params
{
    float world[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float light_dir[3] = {0.4f, 0.8f, -0.45f}; // direction *towards* light source
    float ambient = 0.08f;
    float light_color[3] = {1.0f, 0.96f, 0.90f};
    float light_intensity = 1.6f;
    float camera_pos[3] = {0.0f, 0.0f, -3.0f};

    float roughness_x = 0.32f;
    float roughness_y = 0.32f;
    float f0 = 0.04f;
    float spec_strength = 1.0f;

    float uv_scale[2] = {1.0f, 1.0f};
    float normal_strength = 1.0f;
    float pom_height_scale = 0.05f;
    u32 pom_steps = 8;
    u32 pom_binary_steps = 4;
    bool pom_enabled = true;
    bool anomaly_bump_packing = true; // true: X-Ray *_bump (A=Nx, B=Ny, G=Nz, R=gloss) + *_bump# (A=height, RGB=error_corr)

    float sss_strength = 0.85f;
    float sss_curvature = 0.65f;
    float sss_wrap_width = 0.45f;
    float sss_radius = 0.5f;

    float aniso_angle_rad = 0.0f;
    float aniso_strength = 1.0f;

    vk_shading_profile profile = vk_shading_profile::pom_standard;
    rhi::rhi_texture_handle albedo_tex = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle bump_tex = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle bump_sharp_tex = RHI_INVALID_HANDLE;
};

class XRAY_RENDER_VK_API vk_advanced_shading
{
public:
    vk_advanced_shading() = default;
    ~vk_advanced_shading();

    vk_advanced_shading(vk_advanced_shading const&) = delete;
    vk_advanced_shading& operator=(vk_advanced_shading const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    vk_advanced_mesh upload_mesh(
        std::vector<vk_advanced_vertex> const& vertices,
        std::vector<u16> const& indices);
    void destroy_mesh(vk_advanced_mesh& mesh) noexcept;

    void draw(
        vk_advanced_mesh const& mesh,
        float const view[16],
        float const projection[16],
        vk_advanced_material_params const& params,
        u32 viewport_w,
        u32 viewport_h,
        u32 first_index = 0,
        u32 index_count_override = 0);

private:
    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ps = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_obj_cb = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle m_default_flat_bump = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle m_default_flat_height = RHI_INVALID_HANDLE;
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
