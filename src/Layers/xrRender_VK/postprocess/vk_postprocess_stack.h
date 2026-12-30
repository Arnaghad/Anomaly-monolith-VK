#pragma once

#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"

#include <cstdint>

namespace xray::render::vulkan
{

struct vk_pip_params
{
    float center_u = 0.5f;
    float center_v = 0.5f;
    float radius_u = 0.28f;
    float radius_v = 0.28f;
    float reticle_tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct vk_sss_params
{
    float ao_radius = 0.43f; // maximum separation in view space
    float ao_bias = 0.015f; // minimum recess depth in view space
    float ao_strength = 0.85f;
    float ao_falloff = 0.65f; // GTAO distance falloff start fraction of ao_radius
    u32 ssao_quality = 2; // 1=low, 2=medium, 3=high
    u32 ssao_mode = 1;    // 1=SSDO/default, 2=HDAO, 3=HBAO, 4=GTAO
    u32 frame_index = 0;  // temporal rotation index for GTAO when TAA is active
    float wetness = 0.0f;
    float puddle_level = 0.0f;
    float ssr_intensity = 0.35f;
    float fog_near = 0.0f;
    float fog_far = 0.0f;
    float inv_projection[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
};

struct vk_ppe_params
{
    float color_base[3] = {1.0f, 1.0f, 1.0f};
    float color_gray[3] = {0.3f, 0.59f, 0.11f};
    float color_add[3]  = {0.0f, 0.0f, 0.0f};
    float gray = 0.0f;
    float duality_h = 0.0f;
    float duality_v = 0.0f;
    float noise_intensity = 0.0f;
    float time = 0.0f;
};

enum class vk_nvg_mode : u8
{
    off = 0,
    gen1_green,
    gen2_green,
    gen3_green,
    white_phosphor
};

struct vk_nvg_params
{
    vk_nvg_mode mode = vk_nvg_mode::off;
    float gain = 1.6f;
    float vignette_radius = 0.72f;
    u32 tube_count = 2;
    float noise_amount = 0.05f;
    float time = 0.0f;
};

struct vk_r4_combine2_params
{
    float img_exposure = 1.0f;
    float img_gamma = 1.0f;
    float img_saturation = 1.0f;
    float img_cg[3] = {0.0f, 0.0f, 0.0f};
    float bloom_scale = 1.0f;
    float distort_scale = 0.05f;
    bool apply_ppe = false;
    vk_ppe_params ppe;
    bool apply_edge_aa = false;
    u32 edge_aa_quality = 2; // 1=low, 2=medium, 3=high, 4=ultra
    bool srgb_output = false;
    bool hdr10_enabled = false;
    bool hdr10_st2084_output = false;
    int hdr10_tonemapper = 0; // 0..8
    int hdr10_colorspace = 2; // 0=Rec.709, 1=DCI-P3, 2=Rec.2020
    float hdr10_whitepoint_nits = 400.0f;
    float hdr10_exposure = 0.8f;
    float hdr10_contrast = 0.0f;
    float hdr10_contrast_midgray = 0.5f;
    float hdr10_saturation = 0.1f;
    float hdr10_brightness = 0.0f;
    float hdr10_gamma = 1.1f;
};

struct vk_dof_params
{
    float near_dist = -1.25f;
    float focus_dist = 0.0f;
    float far_dist = 600.0f;
    float sky_dist = 30.0f;
    float kernel_radius = 0.25f;
    float inv_projection[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
};

struct vk_mblur_params
{
    float inv_view_proj[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float prev_view_proj[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float intensity = 0.0f;
    u32 sample_count = 8;
};

struct vk_sunshafts_params
{
    float sun_screen_uv[2] = {0.5f, 0.5f};
    float sun_visibility = 0.0f;
    float sun_color[3] = {1.0f, 0.95f, 0.85f};
    float intensity = 0.0f;
    float length = 1.0f;
    float radius = 1.0f;
    u32 mode = 2;    // 0=off, 1=volumetric, 2=screen_space, 3=combined
    u32 quality = 2; // 1=low, 2=medium, 3=high
    bool scatter_only = false;
    bool additive = false;
    float inv_projection[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
};

struct vk_volumetric_light_item
{
    float position[3] = {0.0f, 0.0f, 0.0f};
    float range = 1.0f;
    float color[3] = {1.0f, 1.0f, 1.0f};
    u32 type = 2; // 1=point, 2=spot
    float direction[3] = {0.0f, -1.0f, 0.0f};
    float cos_half_cone = 0.5f;
    float intensity = 1.0f;
    float distance_scale = 1.0f;
    float quality = 1.0f;
};

struct vk_volumetric_lights_params
{
    float inv_view_proj[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float camera_pos[3] = {0.0f, 0.0f, 0.0f};
    float global_intensity = 1.0f;
    float fog_far = 150.0f;
    vk_volumetric_light_item const* lights = nullptr;
    u32 light_count = 0;
    bool scatter_only = false;
    bool additive = false;
};

struct vk_volumetric_smoke_box
{
    float center[3] = {0.0f, 0.0f, 0.0f};
    float radius = 1.0f;
    float half_extents[3] = {1.0f, 1.0f, 1.0f};
    float density = 0.65f;
    float color[3] = {0.72f, 0.74f, 0.78f};
    bool is_fire = false;
};

struct vk_volumetric_smoke_params
{
    float inv_view_proj[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float camera_pos[3] = {0.0f, 0.0f, 0.0f};
    float time = 0.0f;
    float ambient_color[3] = {0.35f, 0.35f, 0.38f};
    float fog_far = 150.0f;
    vk_volumetric_smoke_box const* boxes = nullptr;
    u32 box_count = 0;
};

class XRAY_RENDER_VK_API vk_render_target_pair
{
public:
    vk_render_target_pair() = default;
    ~vk_render_target_pair();

    vk_render_target_pair(vk_render_target_pair const&) = delete;
    vk_render_target_pair& operator=(vk_render_target_pair const&) = delete;

    bool create(vulkan_backend& backend, u32 width, u32 height, bool with_depth = true,
        rhi::format color_format = rhi::format::r8g8b8a8_unorm, u32 samples = 1);
    void destroy() noexcept;

    void begin_pass(float clear_r = 0.0f, float clear_g = 0.0f, float clear_b = 0.0f, float clear_a = 1.0f);
    void begin_pass_secondary(float clear_r = 0.0f, float clear_g = 0.0f, float clear_b = 0.0f, float clear_a = 1.0f,
        bool resolve_depth = false);
    bool begin_pass_secondary_inline(float clear_r = 0.0f, float clear_g = 0.0f, float clear_b = 0.0f, float clear_a = 1.0f);
    void begin_pass_merged_inline(float clear_r = 0.0f, float clear_g = 0.0f, float clear_b = 0.0f, float clear_a = 1.0f);
    void transition_depth_for_sampling();
    void begin_pass_preserve();
    void begin_color_only_preserve();
    void begin_pass_with_read_only_depth(rhi::rhi_texture_handle external_depth,
        float clear_r = 0.0f, float clear_g = 0.0f, float clear_b = 0.0f, float clear_a = 1.0f);
    void begin_pass_with_cleared_depth(rhi::rhi_texture_handle external_depth, bool preserve_color);
    void end_pass_for_sampling();

    rhi::rhi_texture_handle color_handle() const noexcept { return m_color; }
    rhi::rhi_texture_handle depth_handle() const noexcept { return m_depth; }
    u32 width() const noexcept { return m_width; }
    u32 height() const noexcept { return m_height; }
    u32 samples() const noexcept { return m_samples; }

private:
    vulkan_backend* m_backend = nullptr;
    rhi::rhi_texture_handle m_color = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle m_depth = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle m_msaa_color = RHI_INVALID_HANDLE;
    rhi::rhi_texture_handle m_msaa_depth = RHI_INVALID_HANDLE;
    u32 m_width = 0;
    u32 m_height = 0;
    u32 m_samples = 1;
};

class XRAY_RENDER_VK_API vk_postprocess_stack
{
public:
    vk_postprocess_stack() = default;
    ~vk_postprocess_stack();

    vk_postprocess_stack(vk_postprocess_stack const&) = delete;
    vk_postprocess_stack& operator=(vk_postprocess_stack const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    void composite_menu(rhi::rhi_texture_handle color, rhi::rhi_texture_handle distortion,
        bool srgb_output, u32 width, u32 height);

    void composite_pip_scope(
        rhi::rhi_texture_handle main_scene_tex,
        rhi::rhi_texture_handle pip_scope_tex,
        vk_pip_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_ssao(
        rhi::rhi_texture_handle depth_tex,
        vk_sss_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_ao_bilateral_blur(
        rhi::rhi_texture_handle ao_tex,
        rhi::rhi_texture_handle depth_tex,
        vk_sss_params const& params,
        bool horizontal,
        u32 viewport_w,
        u32 viewport_h);

    void render_sss_wetness_ssr(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle ao_mask_tex,
        vk_sss_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_ppe(
        rhi::rhi_texture_handle scene_color_tex,
        vk_ppe_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_beef_nvg(
        rhi::rhi_texture_handle scene_color_tex,
        vk_nvg_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_bloom_extract(
        rhi::rhi_texture_handle scene_color_tex,
        float threshold,
        float scale,
        u32 src_w,
        u32 src_h,
        u32 out_w,
        u32 out_h);

    void render_bloom_blur(
        rhi::rhi_texture_handle src_tex,
        bool horizontal,
        float kernel_g,
        u32 out_w,
        u32 out_h);

    void render_luminance_downsample(
        rhi::rhi_texture_handle scene_hdr,
        float prev_tm_scale,
        u32 dst_w,
        u32 dst_h);

    void render_r4_combine2(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle bloom_tex,
        vk_r4_combine2_params const& params,
        u32 viewport_w,
        u32 viewport_h,
        rhi::rhi_texture_handle distort_tex = RHI_INVALID_HANDLE,
        rhi::rhi_texture_handle depth_tex = RHI_INVALID_HANDLE);

    void render_dof(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle depth_tex,
        vk_dof_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_motion_blur(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle depth_tex,
        vk_mblur_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_sunshafts(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle depth_tex,
        vk_sunshafts_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_volumetric_lights(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle depth_tex,
        vk_volumetric_lights_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void render_volumetric_smoke(
        rhi::rhi_texture_handle scene_color_tex,
        rhi::rhi_texture_handle depth_tex,
        vk_volumetric_smoke_params const& params,
        u32 viewport_w,
        u32 viewport_h);

    void composite_volumetric_additive(
        rhi::rhi_texture_handle vol_tex,
        u32 viewport_w,
        u32 viewport_h);

private:
    void draw_fullscreen(
        rhi::rhi_shader_handle ps,
        rhi::rhi_buffer_handle cb,
        rhi::rhi_texture_handle tex0,
        rhi::rhi_texture_handle tex2,
        rhi::rhi_sampler_handle sampler,
        u32 viewport_w,
        u32 viewport_h,
        rhi::rhi_texture_handle tex3 = RHI_INVALID_HANDLE,
        rhi::rhi_texture_handle tex4 = RHI_INVALID_HANDLE,
        bool additive = false);

    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_fs_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_menu_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_pip_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ssao_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_gtao_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ao_blur_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_sss_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ppe_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_nvg_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_bloom_extract_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_bloom_blur_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_lum_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_r4_combine2_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_r4_combine2_hdr10_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_dof_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_mblur_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_sunshafts_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_vol_lights_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_vol_smoke_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_vol_composite_ps = RHI_INVALID_HANDLE;

    rhi::rhi_buffer_handle m_pp_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_se_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_temporal_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_scene_cb = RHI_INVALID_HANDLE;

    bool m_initialized = false;
};

} // namespace xray::render::vulkan
