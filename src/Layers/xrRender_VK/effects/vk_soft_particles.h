#pragma once

#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"

#include <cstdint>
#include <vector>

namespace xray::render::vulkan
{

enum class vk_soft_particle_blend : u8
{
    alpha = 0,
    additive = 1
};

struct vk_soft_particle_vertex
{
    float pos[3];
    float color[4];
    float uv[2];
};

struct vk_soft_particle_params
{
    float world[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float near_plane = 0.1f;
    float far_plane = 100.0f;
    float softness_distance = 0.5f;
    bool perspective = true;
    vk_soft_particle_blend blend = vk_soft_particle_blend::alpha;
};

class XRAY_RENDER_VK_API vk_soft_particles
{
public:
    vk_soft_particles() = default;
    ~vk_soft_particles();

    vk_soft_particles(vk_soft_particles const&) = delete;
    vk_soft_particles& operator=(vk_soft_particles const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    // Draws soft particle quads inside the active color pass, fading intersections smoothly against scene_depth_tex (which must be in depth_read state).
    void draw(
        std::vector<vk_soft_particle_vertex> const& vertices,
        std::vector<u16> const& indices,
        float const view[16],
        float const projection[16],
        rhi::rhi_texture_handle sprite_tex,
        rhi::rhi_texture_handle scene_depth_tex,
        vk_soft_particle_params const& params,
        u32 viewport_w,
        u32 viewport_h);

private:
    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ps = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_forward_cb = RHI_INVALID_HANDLE;
    std::vector<vk_soft_particle_vertex> m_scratch_verts;
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
