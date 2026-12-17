#pragma once

#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"

#include <array>
#include <cstdint>

namespace xray::render::vulkan
{

struct vk_taa_settings
{
    bool enabled = true;
    float history_weight = 0.88f;
    float depth_tolerance = 0.02f;
    u32 reset_serial = 0;
    bool use_history_mask = false;
};

struct vk_taa_frame_context
{
    float jitter_x = 0.0f;
    float jitter_y = 0.0f;
    float base_view[16] = {};
    float base_projection[16] = {};
    float jittered_projection[16] = {};
    temporal_constants constants = {};
    bool history_reset = true;
    u32 sequence_index = 0;
};

class XRAY_RENDER_VK_API vk_taa_renderer
{
public:
    vk_taa_renderer() = default;
    ~vk_taa_renderer();

    vk_taa_renderer(vk_taa_renderer const&) = delete;
    vk_taa_renderer& operator=(vk_taa_renderer const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    // Generates Halton(2,3) jitter for the frame and populates temporal_constants.
    vk_taa_frame_context begin_frame(
        u32 width,
        u32 height,
        u32 frame_index,
        float const view[16],
        float const projection[16],
        vk_taa_settings const& settings = {});

    // Resolves current scene_color + scene_depth against ping-pong history and returns the resolved color texture handle.
    // Both scene_color and scene_depth must be outside any active render pass and in shader_resource/depth_read state.
    rhi::rhi_texture_handle resolve(
        vk_taa_frame_context const& ctx,
        rhi::rhi_texture_handle scene_color,
        rhi::rhi_texture_handle scene_depth);

    // Blits a resolved TAA texture into the currently active render pass (e.g., presentation pass).
    void blit_to_current_pass(
        rhi::rhi_texture_handle resolved_color,
        u32 viewport_w,
        u32 viewport_h,
        bool srgb_output = false);

    void invalidate() noexcept { m_history_valid = false; }

    static float halton(u32 index, u32 base) noexcept;
    static void apply_jitter(float const base_proj[16], float jitter_x, float jitter_y, float out_proj[16]) noexcept;
    static void mul_mat4(float const a[16], float const b[16], float out[16]) noexcept;
    static bool invert_mat4(float const m[16], float out[16]) noexcept;

private:
    bool ensure_history_targets(u32 width, u32 height);
    void release_history_targets() noexcept;

    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_fs_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_taa_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_blit_ps = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_temporal_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_blit_cb = RHI_INVALID_HANDLE;

    std::array<rhi::rhi_texture_handle, 2> m_history_color = {RHI_INVALID_HANDLE, RHI_INVALID_HANDLE};
    std::array<rhi::rhi_texture_handle, 2> m_history_depth = {RHI_INVALID_HANDLE, RHI_INVALID_HANDLE};

    std::array<float, 16> m_prev_view = {};
    std::array<float, 16> m_prev_proj = {};
    std::array<float, 16> m_prev_vp = {};

    u32 m_width = 0;
    u32 m_height = 0;
    u32 m_last_frame = 0;
    u32 m_sequence = 0;
    u32 m_ping_pong = 0;
    u32 m_reset_serial = 0;
    bool m_history_valid = false;
    bool m_targets_initialized = false;
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
