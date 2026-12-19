#pragma once

#include "rhi/shader_compiler.h"
#include "scene/vk_level_loader.h"
#include "scene/vk_scene_renderer.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace xray::render::vulkan
{

// Match the weapon's screen projection while keeping the depth range
// and temporal jitter of the scene pass where the sprites are drawn.
XRAY_RENDER_VK_API scene_camera hud_particle_camera(scene_camera const& world, float const (&hud_proj)[16]) noexcept;

struct vk_particle
{
    float position[3] = {0.0f, 0.0f, 0.0f};
    float velocity[3] = {0.0f, 1.0f, 0.0f};
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float size = 0.5f;
    float age = 0.0f;
    float lifetime = 1.0f;
};

enum class vk_fx_blend_mode : u8
{
    alpha = 0,
    additive = 1,
    mul_2x = 2,
    distort = 3
};

struct vk_wallmark_decal
{
    bool is_bone_attached = false;
    bool mul_2x = false;
    u32 entity_id = 0;
    u16 bone_id = 0;
    float position[3] = {};
    float normal[3] = {0.0f, 0.0f, -1.0f};
    float local_pos[3] = {};
    float local_normal[3] = {0.0f, 0.0f, -1.0f};
    float radius = 0.5f;
    float rotation = 0.0f;
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float remaining_life = 30.0f;
    float total_life = 30.0f;
    rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE;
};

class XRAY_RENDER_VK_API vk_effects_renderer
{
public:
    vk_effects_renderer() = default;
    ~vk_effects_renderer();

    vk_effects_renderer(vk_effects_renderer const&) = delete;
    vk_effects_renderer& operator=(vk_effects_renderer const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    void draw_3d_quads(
        scene_camera const& camera,
        scene_vertex const* vertices,
        size_t vertex_count,
        rhi::rhi_texture_handle texture,
        bool additive,
        float depth_bias_constant = 0.0f,
        float depth_bias_slope = 0.0f,
        bool depth_write = false,
        bool circular_sun = false);

    void draw_3d_quads_ex(
        scene_camera const& camera,
        scene_vertex const* vertices,
        size_t vertex_count,
        rhi::rhi_texture_handle texture,
        vk_fx_blend_mode blend_mode,
        float depth_bias_constant = 0.0f,
        float depth_bias_slope = 0.0f,
        bool depth_write = false,
        bool circular_sun = false);

private:
    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ps = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_object_cb = RHI_INVALID_HANDLE;
    rhi::vertex_input_layout m_layout;
    bool m_initialized = false;
};

class XRAY_RENDER_VK_API vk_particle_system
{
public:
    void spawn(vk_particle const& p) { m_particles.push_back(p); }
    void update(float dt);
    void clear() { m_particles.clear(); }
    void set_additive(bool v) noexcept { m_additive = v; }
    void set_texture(rhi::rhi_texture_handle h) noexcept { m_texture = h; }
    size_t count() const noexcept { return m_particles.size(); }

    void render(vk_effects_renderer& renderer, scene_camera const& camera) const;

private:
    std::vector<vk_particle> m_particles;
    rhi::rhi_texture_handle m_texture = RHI_INVALID_HANDLE;
    bool m_additive = true;
};

class XRAY_RENDER_VK_API vk_wallmark_system
{
public:
    void add_static_wallmark(
        float const pos[3],
        float const normal[3],
        float radius,
        float const color[4],
        rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE,
        float lifetime = 30.0f,
        float rotation = 0.0f,
        bool mul_2x = false);

    void add_npc_bone_wallmark(
        u32 entity_id,
        u16 bone_id,
        float const local_pos[3],
        float const local_normal[3],
        float radius,
        float const color[4],
        rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE,
        float lifetime = 30.0f);

    void update_npc_bones(u32 entity_id, std::vector<std::array<float, 16>> const& bone_worlds);
    void step(float dt);
    void clear();

    std::vector<vk_wallmark_decal> const& decals() const noexcept { return m_decals; }
    void render(vk_effects_renderer& renderer, scene_camera const& camera) const;

private:
    std::vector<vk_wallmark_decal> m_decals;
    std::unordered_map<u32, std::vector<std::array<float, 16>>> m_npc_bones;
};

} // namespace xray::render::vulkan
