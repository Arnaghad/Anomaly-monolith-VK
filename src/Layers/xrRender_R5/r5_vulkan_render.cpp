#include "stdafx.h"
#include "r5_vulkan_render.h"
#include "r5_level_materials.h"

#include "../../Include/xrRender/DebugRender.h"
#include "../../Include/xrRender/DrawUtils.h"
#include "../../Include/xrRender/Kinematics.h"
#include "../../xrCDB/ISpatial.h"
#include "../../xrCDB/xrCDB.h"
#include "../../xrEngine/CustomHUD.h"
#include "../../xrEngine/Environment.h"
#include "../../xrEngine/GameFont.h"
#include "../../xrEngine/GameMtlLib.h"
#include "../../xrEngine/IGame_Level.h"
#include "../../xrEngine/IGame_Persistent.h"
#include "../../xrEngine/IRenderable.h"
#include "../../xrEngine/xrLevel.h"
#include "../../xrEngine/XR_IOConsole.h"
#include "../../xrEngine/xr_efflensflare.h"
#include "../../xrEngine/xr_object.h"
#include "../xrRender_common/FBasicVisual.h"
#include "../../xrEngine/Fmesh.h"
#include "../xrRender_common/HOM.h"
#include "../xrRender_common/ModelPool.h"
#include "../xrRender_common/ParticleEffect.h"
#include "../xrRender_common/ParticleGroup.h"
#include "../xrRender_common/PSLibrary.h"
#include "../xrRender_common/xrRender_console.h"
#include "../xrRender_VK/factories/vk_factories.h"
#include "../xrRender_VK/factories/vk_game_scene.h"
#include "../xrRender_VK/factories/vk_render_context.h"
#include "../xrRender_VK/scene/vk_hud_daylight.h"
#include "../xrRender_VK/vulkan/vulkan_runtime_probe.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

extern float ps_r2_lt_smooth;
extern int ps_r__detail_radius;
extern float ps_r2_gloss_factor;
extern float OLES_SUN_LIMIT_27_01_07; // r2_sun_far
extern ENGINE_API double g_r5_mt_par_ms;
extern ENGINE_API double g_r5_mt_fmt_ms;
extern ENGINE_API double g_r5_mt_gc_ms;
extern ENGINE_API double g_r5_prev_mt_par_ms;
extern ENGINE_API double g_r5_prev_mt_fmt_ms;
extern ENGINE_API double g_r5_prev_mt_gc_ms;
extern ENGINE_API u32 g_r5_mt_par_count;
extern ENGINE_API char g_r5_hot_ucl[256];
extern ENGINE_API char g_r5_hot_shd[256];
extern ENGINE_API char g_r5_hot_stk[200];
extern ENGINE_API char g_r5_hot_lua[300];

namespace
{
namespace vk = xray::render::vulkan;

void to_vk_matrix(Fmatrix const& m, float (&out)[16]) noexcept
{
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            out[row * 4 + col] = m.m[col][row];
}

void to_vk_projection(Fmatrix const& m, float (&out)[16]) noexcept
{
    to_vk_matrix(m, out);
    // Flip projection Y row for Vulkan top-down NDC.
    out[4] = -out[4];
    out[5] = -out[5];
    out[6] = -out[6];
    out[7] = -out[7];
}

class vkRenderTarget : public IRender_Target
{
public:
    void set_blur(float f) override { m_blur = f; }
    void set_gray(float f) override { m_gray = f; }
    void set_duality_h(float f) override { m_duality_h = f; }
    void set_duality_v(float f) override { m_duality_v = f; }
    void set_noise(float f) override { m_noise = f; }
    void set_noise_scale(float f) override { m_noise_scale = f; }
    void set_noise_fps(float f) override { m_noise_fps = f; }
    void set_color_base(u32 c) override { m_color_base = c; }
    void set_color_gray(u32 c) override { m_color_gray = c; }
    void set_color_add(const Fvector& c) override { m_color_add = c; }
    u32 get_width() override
    {
        u32 const w = vk::vk_render_context::instance().committed_width.load(std::memory_order_acquire);
        return w > 0 ? w : Device.dwWidth;
    }
    u32 get_height() override
    {
        u32 const h = vk::vk_render_context::instance().committed_height.load(std::memory_order_acquire);
        return h > 0 ? h : Device.dwHeight;
    }
    void set_cm_imfluence(float) override {}
    void set_cm_interpolate(float) override {}
    void set_cm_textures(const shared_str&, const shared_str&) override {}

    bool need_pp() const noexcept
    {
        if (m_gray > 0.001f || m_duality_h > 0.001f || m_duality_v > 0.001f || m_noise > 0.001f)
            return true;
        int const rb = std::abs(int(color_get_R(m_color_base)) - 0x7f);
        int const gb = std::abs(int(color_get_G(m_color_base)) - 0x7f);
        int const bb = std::abs(int(color_get_B(m_color_base)) - 0x7f);
        if (rb > 2 || gb > 2 || bb > 2)
            return true;
        int const ra = std::abs(int(m_color_add.x * 255.f));
        int const ga = std::abs(int(m_color_add.y * 255.f));
        int const ba = std::abs(int(m_color_add.z * 255.f));
        return ra > 2 || ga > 2 || ba > 2;
    }

    vk::vk_ppe_params build_ppe_params(float time_sec) const noexcept
    {
        vk::vk_ppe_params p;
        p.color_base[0] = float(color_get_R(m_color_base)) / 127.0f;
        p.color_base[1] = float(color_get_G(m_color_base)) / 127.0f;
        p.color_base[2] = float(color_get_B(m_color_base)) / 127.0f;
        p.color_gray[0] = float(color_get_R(m_color_gray)) / 127.0f;
        p.color_gray[1] = float(color_get_G(m_color_gray)) / 127.0f;
        p.color_gray[2] = float(color_get_B(m_color_gray)) / 127.0f;
        p.color_add[0] = m_color_add.x;
        p.color_add[1] = m_color_add.y;
        p.color_add[2] = m_color_add.z;
        p.gray = m_gray;
        p.duality_h = m_duality_h * 0.5f;
        p.duality_v = m_duality_v * 0.5f;
        p.noise_intensity = m_noise;
        p.time = time_sec;
        return p;
    }

private:
    float m_blur = 0.f;
    float m_gray = 0.f;
    float m_duality_h = 0.f;
    float m_duality_v = 0.f;
    float m_noise = 0.f;
    float m_noise_scale = 1.f;
    float m_noise_fps = 1.f;
    u32 m_color_base = color_rgba(127, 127, 127, 255);
    u32 m_color_gray = color_rgba(127, 127, 127, 255);
    Fvector m_color_add{0.f, 0.f, 0.f};
};

class vkLight : public IRender_Light
{
public:
    void set_type(LT type) override { m_type = type; }
    void set_active(bool a) override { m_active = a; }
    bool get_active() override { return m_active; }
    void set_shadow(bool b) override { m_shadow = b; }
    void set_ignore_object(IRenderable const* object) override { m_shadow_ignore = object; }
    void set_volumetric(bool b) override { m_volumetric = b; }
    void set_volumetric_quality(float q) override { m_volumetric_quality = q; }
    void set_volumetric_intensity(float i) override { m_volumetric_intensity = i; }
    void set_volumetric_distance(float d) override { m_volumetric_distance = d; }
    void set_position(const Fvector& P, const float eps = EPS) override
    {
        if (m_pos.similar(P, eps))
            return;
        m_pos = P;
    }
    const Fvector& get_position() const override { return m_pos; }
    void set_rotation(const Fvector& D, const Fvector& R, const float = EPS) override
    {
        m_dir = D;
        m_right = R;
    }
    const Fvector& get_rotation() const override { return m_dir; }
    const Fvector& get_right() const override { return m_right; }
    void set_cone(float angle) override
    {
        if (fsimilar(m_cone, angle))
            return;
        m_cone = angle;
    }
    const float& get_cone() const override { return m_cone; }
    void set_range(float R) override
    {
        // Match R4 light::set_range() 10% deadband so per-frame jitter (e.g. campfires) does not strobe attenuation/shadows.
        float const eps = _max(m_range * 0.1f, EPS_L);
        if (fsimilar(m_range, R, eps))
            return;
        m_range = R;
    }
    void set_virtual_size(float sz) override { m_virtual_size = sz; }
    void set_texture(LPCSTR) override {}
    void set_color(const Fcolor& C) override { m_color = C; }
    void set_color(float r, float g, float b) override { m_color.set(r, g, b, 1.f); }
    void set_hud_mode(bool b) override { m_hud = b; }
    bool get_hud_mode() override { return m_hud; }
    void set_ortho(bool b) override { m_ortho = b; }
    bool get_ortho() override { return m_ortho; }
    void set_is_playerlight(bool b) override { m_playerlight = b; }
    bool get_is_playerlight() override { return m_playerlight; }

    LT get_type() const { return m_type; }
    float get_range() const { return m_range; }
    float get_virtual_size() const { return m_virtual_size; }
    Fcolor const& get_color() const { return m_color; }
    bool casts_shadow() const { return m_shadow; }
    bool is_volumetric() const { return m_volumetric; }
    float volumetric_quality() const { return m_volumetric_quality; }
    float volumetric_intensity() const { return m_volumetric_intensity; }
    float volumetric_distance() const { return m_volumetric_distance; }
    IRenderable const* shadow_ignore() const { return m_shadow_ignore; }
    bool is_playerlight() const { return m_playerlight; }

private:
    LT m_type = POINT;
    bool m_active = false;
    bool m_hud = false;
    bool m_ortho = false;
    bool m_playerlight = false;
    bool m_shadow = true;
    bool m_volumetric = false;
    float m_volumetric_quality = 1.0f;
    float m_volumetric_intensity = 1.0f;
    float m_volumetric_distance = 1.0f;
    IRenderable const* m_shadow_ignore = nullptr;
    Fvector m_pos{0.f, 0.f, 0.f};
    Fvector m_dir{0.f, 0.f, 1.f};
    Fvector m_right{1.f, 0.f, 0.f};
    float m_cone = deg2rad(60.f);
    float m_range = 8.f;
    float m_virtual_size = 0.1f;
    Fcolor m_color{1.f, 1.f, 1.f, 1.f};
};

class vkGlow : public IRender_Glow
{
public:
    void set_active(bool a) override { m_active = a; }
    bool get_active() override { return m_active; }
    void set_position(const Fvector&, const float = EPS_L) override {}
    void set_direction(const Fvector&) override {}
    void set_radius(float) override {}
    void set_texture(LPCSTR) override {}
    void set_color(const Fcolor&) override {}
    void set_color(float, float, float) override {}

private:
    bool m_active = false;
};

// The exposure meter looks for solid shelter. Lighting probes additionally
// account for trees and the partial transmission of their CFORM foliage.
enum class sky_probe_geometry { lighting, shelter };

vk::sky_probe_ray trace_diffuse_sky(CDB::MODEL* model, xrXRC& collider, Fvector const& origin,
    Fvector const& direction, float range, sky_probe_geometry geometry = sky_probe_geometry::lighting,
    bool exact_distance = true)
{
    auto const proxy_transmission = [geometry](CDB::RESULT const& hit)
    {
        if (geometry == sky_probe_geometry::shelter)
        {
            auto const& material = *GMLib.GetMaterialByIdx(hit.material);
            bool const tree = std::strcmp(material.m_Name.c_str(), "materials\\tree_trunk") == 0;
            return material.Flags.test(SGameMtl::flPassable) || tree ? 1.f : 0.f;
        }
        if (!hit.suppress_shadows)
            return 0.f;
        auto const& material = *GMLib.GetMaterialByIdx(hit.material);
        return material.Flags.test(SGameMtl::flPassable) ? material.fVisTransparencyFactor : 0.f;
    };

    vk::sky_probe_ray ray{range};
    collider.ray_options(exact_distance ? CDB::OPT_ONLYNEAREST : CDB::OPT_ONLYFIRST);
    collider.ray_query(model, origin, direction, range);
    if (!collider.r_count())
        return ray;
    auto const& nearest = *collider.r_begin();
    if (proxy_transmission(nearest) <= 0.f)
        return {nearest.range};

    // A solid surface can sit behind a proxy. Take the nearest blocker and
    // use the lowest transmission to avoid counting both sides of a canopy.
    collider.ray_options(0);
    collider.ray_query(model, origin, direction, range);
    for (u32 i = 0; i < collider.r_count(); ++i)
    {
        auto const& hit = collider.r_begin()[i];
        if (proxy_transmission(hit) <= 0.f)
            ray.distance = std::min(ray.distance, hit.range);
    }
    if (geometry == sky_probe_geometry::lighting)
    {
        float const foliage_range = std::min(ray.distance, 8.f);
        for (u32 i = 0; i < collider.r_count(); ++i)
        {
            auto const& hit = collider.r_begin()[i];
            if (hit.range < foliage_range)
                ray.transmission = std::min(ray.transmission, proxy_transmission(hit));
        }
    }
    return ray;
}

class vkROS : public IRender_ObjectSpecific
{
public:
    void force_mode(u32) override {}
    float get_luminocity() override { return std::clamp(m_hemi_cube[2] * 0.6f + m_sun * 0.4f, 0.04f, 1.0f); }
    float get_luminocity_hemi() override { return m_hemi; }
    float* get_luminocity_hemi_cube() override { return m_hemi_cube; }

    float hemi() const noexcept { return m_hemi; }
    float sun() const noexcept { return m_sun; }
    float const* hemi_cube() const noexcept { return m_hemi_cube; }
    float sky_bounce() const noexcept { return m_sky_bounce; }

    void update(Fvector const& center, Fvector const& sun_dir, CDB::MODEL* static_model, xrXRC& xrc,
        u32 frame, u32 now_ms, float dt)
    {
        float const sky_scale = std::max(ps_r2_dhemi_sky_scale, 0.0f);
        constexpr float min_hemi = 1.0f / 255.0f;

        if (m_initialized && static_model != m_last_model)
        {
            m_initialized = false;
            m_valid_rays = 0u;
            m_ray_cursor = 0u;
            std::fill_n(m_ray_sampled, 26u, false);
        }

        if (!static_model)
        {
            static float const k_open_cube[6] = {0.54f, 0.54f, 0.81f, min_hemi, 0.54f, 0.54f};
            std::copy_n(k_open_cube, 6, m_target_hemi_cube);
            std::copy_n(k_open_cube, 6, m_hemi_cube);
            m_target_hemi = std::max(min_hemi, sky_scale);
            m_hemi = m_target_hemi;
            m_target_sun = (sun_dir.y < -0.02f) ? 1.0f : 0.0f;
            m_sun = m_target_sun;
            m_sky_bounce = m_target_sky_bounce = 0.f;
            m_last_pos = center;
            m_last_sun_dir = sun_dir;
            m_last_sky_scale = sky_scale;
            m_last_model = nullptr;
            m_last_smooth_frame = frame;
            m_next_sample_time = now_ms;
            m_initialized = true;
            return;
        }

        // Exact 26-direction hemisphere table from LightTrack.cpp (hdir).
        static Fvector const k_hdir[26] = {
            {-0.26287f, 0.52573f,  0.80902f},
            { 0.27639f, 0.44721f,  0.85065f},
            {-0.95106f, 0.00000f,  0.30902f},
            {-0.95106f, 0.00000f, -0.30902f},
            { 0.58779f, 0.00000f, -0.80902f},
            { 0.58779f, 0.00000f,  0.80902f},
            {-0.00000f, 0.00000f,  1.00000f},
            { 0.52573f, 0.85065f,  0.00000f},
            {-0.26287f, 0.52573f, -0.80902f},
            {-0.42533f, 0.85065f,  0.30902f},
            { 0.95106f, 0.00000f,  0.30902f},
            { 0.95106f, 0.00000f, -0.30902f},
            { 0.00000f, 1.00000f,  0.00000f},
            {-0.58779f, 0.00000f,  0.80902f},
            {-0.72361f, 0.44721f,  0.52573f},
            {-0.72361f, 0.44721f, -0.52573f},
            {-0.58779f, 0.00000f, -0.80902f},
            { 0.16246f, 0.85065f, -0.50000f},
            { 0.89443f, 0.44721f,  0.00000f},
            {-0.85065f, 0.52573f, -0.00000f},
            { 0.16246f, 0.85065f,  0.50000f},
            { 0.68819f, 0.52573f, -0.50000f},
            { 0.27639f, 0.44721f, -0.85065f},
            { 0.00000f, 0.00000f, -1.00000f},
            {-0.42533f, 0.85065f, -0.30902f},
            { 0.68819f, 0.52573f,  0.50000f},
        };

        auto ray_blocked = [&](Fvector const& dir, float range) -> bool
        {
            xrc.ray_options(CDB::OPT_ONLYFIRST);
            xrc.ray_query(static_model, center, dir, range);
            return xrc.r_count() != 0;
        };

        auto sample_hemi_ray = [&](u32 index)
        {
            Fvector dir = k_hdir[index];
            dir.normalize();
            constexpr float sky_range = 50.f;
            auto const ray = trace_diffuse_sky(static_model, xrc, center, dir, sky_range,
                sky_probe_geometry::lighting, false);
            m_ray_light[index] = ray.distance >= sky_range ? ray.transmission : 0.f;
        };

        bool const moved = !m_initialized || m_last_pos.distance_to_sqr(center) > (0.15f * 0.15f);
        bool const due = s32(now_ms - m_next_sample_time) >= 0;
        bool const sky_scale_changed = !m_initialized || std::abs(sky_scale - m_last_sky_scale) > 1e-4f;
        bool const need_hemi_rays = !m_initialized || moved || (due && m_valid_rays < 26u);
        bool const sun_changed = !m_initialized || m_last_sun_dir.distance_to_sqr(sun_dir) > (0.01f * 0.01f);
        bool const need_sun_ray = !m_initialized || moved || (due && sun_changed);

        if (need_hemi_rays || need_sun_ray || sky_scale_changed)
        {
            if (need_hemi_rays)
            {
                if (!m_initialized)
                {
                    static constexpr u32 k_init_indices[6] = {0u, 4u, 8u, 13u, 17u, 22u};
                    for (u32 idx : k_init_indices)
                    {
                        sample_hemi_ray(idx);
                        m_ray_sampled[idx] = true;
                    }
                    m_valid_rays = 6u;
                    m_ray_cursor = 1u;
                }
                else if (moved)
                {
                    u32 constexpr rays_to_cast = 8u;
                    for (u32 i = 0; i < rays_to_cast; ++i)
                    {
                        u32 const sample = m_ray_cursor % 26u;
                        m_ray_cursor = (sample + 1u) % 26u;
                        sample_hemi_ray(sample);
                        if (!m_ray_sampled[sample])
                        {
                            m_ray_sampled[sample] = true;
                            ++m_valid_rays;
                        }
                    }
                }
                else
                {
                    u32 const budget = static_cast<u32>(std::clamp(ps_r2_dhemi_count, 4, 26));
                    u32 cast_count = 0u;
                    for (u32 checked = 0; checked < 26u && cast_count < budget && m_valid_rays < 26u; ++checked)
                    {
                        u32 const sample = m_ray_cursor % 26u;
                        m_ray_cursor = (sample + 1u) % 26u;
                        if (m_ray_sampled[sample])
                            continue;
                        sample_hemi_ray(sample);
                        m_ray_sampled[sample] = true;
                        ++m_valid_rays;
                        ++cast_count;
                    }
                }
            }

            if (need_sun_ray)
            {
                float target_sun = 0.0f;
                if (sun_dir.y < -0.02f)
                {
                    Fvector inv_sun{-sun_dir.x, -sun_dir.y, -sun_dir.z};
                    if (inv_sun.square_magnitude() > 1e-6f)
                    {
                        inv_sun.normalize();
                        target_sun = ray_blocked(inv_sun, 200.0f) ? 0.0f : 1.0f;
                    }
                }
                m_target_sun = target_sun;
                m_last_sun_dir = sun_dir;
            }

            if (need_hemi_rays || sky_scale_changed)
            {
                float cube[6] = {};
                float visible_weight = 0.f;
                float upper_weight = 0.f;
                float upper_light = 0.f;
                u32 const denom = std::max(m_valid_rays, 1u);
                float const norm_scale = 26.0f / static_cast<float>(denom);
                for (u32 s = 0; s < 26u; ++s)
                {
                    if (!m_ray_sampled[s])
                        continue;
                    Fvector const& dir = k_hdir[s];
                    upper_weight += dir.y;
                    float const light = m_ray_light[s];
                    upper_light += dir.y * light;
                    visible_weight += light;
                    float const value = sky_scale * norm_scale * light;
                    cube[dir.x > 0.f ? 0 : 1] += std::abs(dir.x) * value;
                    cube[dir.y > 0.f ? 2 : 3] += std::abs(dir.y) * value;
                    cube[dir.z > 0.f ? 4 : 5] += std::abs(dir.z) * value;
                }
                for (u32 f = 0; f < 6u; ++f)
                    m_target_hemi_cube[f] = std::clamp(cube[f], min_hemi, 1.0f);
                m_target_hemi = std::max(min_hemi, visible_weight / static_cast<float>(denom) * sky_scale);
                // The same diffuse response applies across the canopy edge.
                m_target_sky_bounce = std::min(0.18f, 2.25f * sky_scale) * upper_light
                    / std::max(upper_weight, 1e-4f);
                m_last_sky_scale = sky_scale;
            }

            m_last_model = static_model;
            if (!m_initialized || moved)
                m_last_pos = center;
            if (need_hemi_rays || need_sun_ray)
            {
                u32 const stagger = static_cast<u32>((reinterpret_cast<uintptr_t>(this) >> 4) % 51u);
                m_next_sample_time = now_ms + (m_valid_rays < 26u ? 25u : 250u) + stagger;
            }
        }

        if (!m_initialized)
        {
            m_hemi = m_target_hemi;
            m_sun = m_target_sun;
            m_sky_bounce = m_target_sky_bounce;
            std::copy_n(m_target_hemi_cube, 6, m_hemi_cube);
            m_last_smooth_frame = frame;
            m_initialized = true;
        }
        else if (m_last_smooth_frame != frame)
        {
            float const alpha = std::clamp(dt * ps_r2_lt_smooth, 0.02f, 1.0f);
            m_hemi = std::lerp(m_hemi, m_target_hemi, alpha);
            m_sun = std::lerp(m_sun, m_target_sun, alpha);
            m_sky_bounce = std::lerp(m_sky_bounce, m_target_sky_bounce, alpha);
            for (u32 f = 0; f < 6u; ++f)
                m_hemi_cube[f] = std::lerp(m_hemi_cube[f], m_target_hemi_cube[f], alpha);
            m_last_smooth_frame = frame;
        }
    }

private:
    float m_hemi = 0.08f;
    float m_sun = 1.0f;
    float m_hemi_cube[6] = {0.54f, 0.54f, 0.81f, 1.0f / 255.0f, 0.54f, 0.54f};
    float m_target_hemi = 0.08f;
    float m_target_sun = 1.0f;
    float m_target_hemi_cube[6] = {0.54f, 0.54f, 0.81f, 1.0f / 255.0f, 0.54f, 0.54f};
    float m_sky_bounce = 0.f;
    float m_target_sky_bounce = 0.f;
    float m_ray_light[26] = {};
    bool m_ray_sampled[26] = {};
    u32 m_valid_rays = 0;
    u32 m_ray_cursor = 0;
    Fvector m_last_pos{0.f, 0.f, 0.f};
    Fvector m_last_sun_dir{0.f, 0.f, 0.f};
    float m_last_sky_scale = -1.f;
    CDB::MODEL const* m_last_model = nullptr;
    u32 m_next_sample_time = 0;
    u32 m_last_smooth_frame = u32(-1);
    bool m_initialized = false;
};

class vkSector : public IRender_Sector
{
public:
    iRender_Visual* m_root = nullptr;
};

class vkPortal : public IRender_Portal
{
public:
    Fplane P{};
    vkSector* pFace = nullptr;
    vkSector* pBack = nullptr;

    void Setup(Fvector const* V, int vcnt, vkSector* face, vkSector* back)
    {
        pFace = face;
        pBack = back;
        Fvector N{0.f, 0.f, 0.f};
        Fvector T{};
        FPU::m64r();
        u32 cnt = 0;
        for (int i = 2; i < vcnt; ++i)
        {
            T.mknormal_non_normalized(V[0], V[i - 1], V[i]);
            float m = T.magnitude();
            if (m > EPS_S)
            {
                N.add(T.div(m));
                ++cnt;
            }
        }
        R_ASSERT2(cnt, "Invalid portal detected");
        N.div(float(cnt));
        P.build(V[0], N);
        FPU::m24r();
    }

    vkSector* getSectorFacing(const Fvector& V) const
    {
        return P.classify(V) > 0 ? pFace : pBack;
    }
};

class vkDebugRender : public IDebugRender
{
public:
    void Render() override {}
    void add_lines(Fvector const*, u32 const&, u16 const*, u32 const&, u32 const&, bool = false) override {}
    void NextSceneMode() override {}
    void ZEnable(bool) override {}
    void OnFrameEnd() override {}
    void SetShader(const debug_shader&) override {}
    void CacheSetXformWorld(const Fmatrix&) override {}
    void CacheSetCullMode(CullMode) override {}
    void SetAmbient(u32) override {}
    void SetDebugShader(dbgShaderHandle) override {}
    void DestroyDebugShader(dbgShaderHandle) override {}
    void dbg_DrawTRI(Fmatrix&, Fvector&, Fvector&, Fvector&, u32) override {}
};

class vkDrawUtils : public CDUInterface
{
public:
    void __stdcall DrawCross(const Fvector&, float, float, float, float, float, float, u32, BOOL = false) override {}
    void __stdcall DrawCross(const Fvector&, float, u32, BOOL = false) override {}
    void __stdcall DrawFlag(const Fvector&, float, float, float, float, u32, BOOL) override {}
    void __stdcall DrawRomboid(const Fvector&, float, u32) override {}
    void __stdcall DrawJoint(const Fvector&, float, u32) override {}
    void __stdcall DrawSpotLight(const Fvector&, const Fvector&, float, float, u32) override {}
    void __stdcall DrawDirectionalLight(const Fvector&, const Fvector&, float, float, u32) override {}
    void __stdcall DrawPointLight(const Fvector&, float, u32) override {}
    void __stdcall DrawSound(const Fvector&, float, u32) override {}
    void __stdcall DrawLineSphere(const Fvector&, float, u32, BOOL) override {}
    void __stdcall dbgDrawPlacement(const Fvector&, int, u32, LPCSTR = 0, u32 = 0xffffffff) override {}
    void __stdcall dbgDrawVert(const Fvector&, u32, LPCSTR = 0) override {}
    void __stdcall dbgDrawEdge(const Fvector&, const Fvector&, u32, LPCSTR = 0) override {}
    void __stdcall dbgDrawFace(const Fvector&, const Fvector&, const Fvector&, u32, LPCSTR = 0) override {}
    void __stdcall DrawFace(const Fvector&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawLine(const Fvector&, const Fvector&, u32) override {}
    void __stdcall DrawLink(const Fvector&, const Fvector&, float, u32) override {}
    void __stdcall DrawFaceNormal(const Fvector&, const Fvector&, const Fvector&, float, u32) override {}
    void __stdcall DrawFaceNormal(const Fvector*, float, u32) override {}
    void __stdcall DrawFaceNormal(const Fvector&, const Fvector&, float, u32) override {}
    void __stdcall DrawSelectionBox(const Fvector&, const Fvector&, u32* = 0) override {}
    void __stdcall DrawSelectionBoxB(const Fbox&, u32* = 0) override {}
    void __stdcall DrawIdentSphere(BOOL, BOOL, u32, u32) override {}
    void __stdcall DrawIdentSpherePart(BOOL, BOOL, u32, u32) override {}
    void __stdcall DrawIdentCone(BOOL, BOOL, u32, u32) override {}
    void __stdcall DrawIdentCylinder(BOOL, BOOL, u32, u32) override {}
    void __stdcall DrawIdentBox(BOOL, BOOL, u32, u32) override {}
    void __stdcall DrawBox(const Fvector&, const Fvector&, BOOL, BOOL, u32, u32) override {}
    void __stdcall DrawAABB(const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawAABB(const Fmatrix&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawOBB(const Fmatrix&, const Fobb&, u32, u32) override {}
    void __stdcall DrawSphere(const Fmatrix&, const Fvector&, float, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawSphere(const Fmatrix&, const Fsphere&, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawCylinder(const Fmatrix&, const Fvector&, const Fvector&, float, float, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawCone(const Fmatrix&, const Fvector&, const Fvector&, float, float, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawPlane(const Fvector&, const Fvector2&, const Fvector&, u32, u32, BOOL, BOOL, BOOL) override {}
    void __stdcall DrawPlane(const Fvector&, const Fvector&, const Fvector2&, u32, u32, BOOL, BOOL, BOOL) override {}
    void __stdcall DrawRectangle(const Fvector&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void __stdcall DrawGrid() override {}
    void __stdcall DrawPivot(const Fvector&, float = 5.f) override {}
    void __stdcall DrawAxis(const Fmatrix&) override {}
    void __stdcall DrawObjectAxis(const Fmatrix&, float, BOOL) override {}
    void __stdcall DrawSelectionRect(const Ivector2&, const Ivector2&) override {}
    void __stdcall DrawIndexedPrimitive(int, u32, const Fvector&, const Fvector*, const u32&, const u32*, const u32&, const u32&, float = 1.0f) override {}
    void __stdcall OutText(const Fvector&, LPCSTR, u32 = 0xFF000000, u32 = 0xFF909090) override {}
    void __stdcall OnDeviceDestroy() override {}
};

class vkRender : public IRender_interface, public pureFrame
{
public:
    GenerationLevel get_generation() override { return GENERATION_R2; }
    bool is_sun_static() override { return false; }
    DWORD get_dx_level() override { return 0x000b0000; }

    void _BCL OnFrame() override
    {
        if (m_level_loaded && ps_r2_ls_flags.test(R2FLAG_EXP_MT_CALC))
        {
            Device.seqParallel.insert(Device.seqParallel.begin(),
                fastdelegate::FastDelegate0<>(&m_hom, &CHOM::MT_RENDER));
        }
    }

    void create() override
    {
        if (m_models)
            return;
        m_models = xr_new<CModelPool>();
        m_ps_library.OnCreate();
        auto& ctx = vk::vk_render_context::instance();
        ctx.particles_library = &m_ps_library;
        m_scene = std::make_unique<vk::vk_game_scene>(ctx);
        View = &ViewBase;
        m_xform.identity();
        m_has_xform = true;
        m_no_render_thread_cli = (Core.Params && strstr(Core.Params, "-no-render-thread") != nullptr);
        ctx.should_use_async_capture = [this]() -> bool { return can_use_async_render(); };
        ctx.acquire_async_ui_list = [this]() -> vk::vk_ui_command_list* { return acquire_async_ui_list(); };
        ctx.commit_async_frame = [this]() { dispatch_captured_snapshot(); };
        ctx.abort_async_frame = [this]() { abort_current_capture(); };
        Device.seqFrame.Add(this, REG_PRIORITY_HIGH + 0x12345678);
    }

    void destroy() override
    {
        Device.seqFrame.Remove(this);
        auto& ctx = vk::vk_render_context::instance();
        ctx.flush_render_thread();
        ctx.should_use_async_capture = {};
        ctx.acquire_async_ui_list = {};
        ctx.commit_async_frame = {};
        ctx.abort_async_frame = {};
        level_Unload();
        m_dynamic_lights.clear();
        m_particle_visuals.clear();
        if (ctx.initialized)
        {
            ctx.backend.reset_async_luminance();
            ctx.taa.invalidate();
            ctx.shadow_atlas.reset_tiles();
            if (m_hud_depth != RHI_INVALID_HANDLE)
                ctx.backend.destroy_texture(m_hud_depth);
            if (m_clouds_vb != RHI_INVALID_HANDLE)
                ctx.backend.destroy_buffer(m_clouds_vb);
            if (m_clouds_ib != RHI_INVALID_HANDLE)
                ctx.backend.destroy_buffer(m_clouds_ib);
        }
        m_hud_depth = RHI_INVALID_HANDLE;
        m_hud_depth_w = m_hud_depth_h = 0;
        m_clouds_vb = m_clouds_ib = RHI_INVALID_HANDLE;
        m_clouds_vert_count = m_clouds_index_count = 0;
        m_capture_clouds_vert_count = m_capture_clouds_index_count = 0;
        m_snapshots[0].clear();
        m_snapshots[1].clear();
        m_write_slot = 0;
        m_was_async_prev_frame = false;
        m_last_rt_wait_ms = 0.0;
        m_last_metrics = {};
        m_scene_rt.destroy();
        m_scene_pipelines_warmed = false;
        m_distort_rt.destroy();
        m_pda_rt.destroy();
        m_ao_rt.destroy();
        m_ao_blur_rt.destroy();
        m_pp_rt.destroy();
        m_pp_rt2.destroy();
        m_vol_rt.destroy();
        m_bloom_rt0.destroy();
        m_bloom_rt1.destroy();
        m_lum_rt.destroy();
        m_lum_rgba.clear();
        m_tm_initialized = false;
        m_has_prev_world_vp = false;
        m_menu_color.destroy();
        m_menu_distortion.destroy();
        m_scene.reset();
        ctx.particles_library = nullptr;
        m_ps_library.OnDestroy();
        xr_delete(m_models);
    }

    void reset_begin() override
    {
        vk::vk_render_context::instance().flush_render_thread();
        if (m_scene)
            m_scene->invalidate_capture_skin_cache();
        m_was_async_prev_frame = false;
    }
    void reset_end() override
    {
        if (vk::vk_render_context::instance().initialized)
            vk::vk_render_context::instance().taa.invalidate();
    }

    void level_Load(IReader* fs) override
    {
        if (!fs || m_level_loaded || g_dedicated_server)
            return;
        vk::vk_render_context::instance().flush_render_thread();

        if (g_pGamePersistent)
            g_pGamePersistent->LoadTitle();

        if (IReader* chunk = fs->open_chunk(fsL_VISUALS))
        {
            u32 index = 0;
            ogf_header H{};
            while (IReader* vchunk = chunk->open_chunk(index))
            {
                vchunk->r_chunk_safe(OGF_HEADER, &H, sizeof(H));
                iRender_Visual* V = m_models->Instance_Create(H.type);
                V->Load(nullptr, vchunk, 0);
                m_visuals.push_back(V);
                vchunk->close();
                ++index;
            }
            chunk->close();
        }

        if (g_pGamePersistent)
            g_pGamePersistent->LoadTitle();
        load_sectors(*fs);
        m_hom.Load();

        if (g_pGamePersistent)
            g_pGamePersistent->LoadTitle();
        auto parsed = vk::vk_game_scene::read_level(*fs);
        if (g_pGameLevel && g_pGameLevel->name() == "l01_escape")
            vk::correct_cordon_fence_lightmaps(parsed);
        vk::lift_recessed_floor_decals(parsed);
        if (IReader* library = FS.r_open("$game_data$", "shaders.xr"))
        {
            vk::read_terrain_materials(*library, parsed);
            FS.r_close(library);
        }
        m_level_lights.clear();
        for (auto const& ll : parsed.lights)
        {
            if (ll.type == 3 || ll.range <= 0.1f)
                continue;
            float const max_c = std::max({ll.diffuse[0], ll.diffuse[1], ll.diffuse[2]});
            if (max_c <= 0.01f)
                continue;
            vk::scene_dynamic_light dl;
            std::copy_n(ll.position, 3, dl.position);
            std::copy_n(ll.direction, 3, dl.direction);
            std::copy_n(ll.diffuse, 3, dl.color);
            dl.range = ll.range;
            dl.type = (ll.type == 2) ? 2u : 1u;
            dl.casts_shadow = true;
            m_level_lights.push_back(dl);
        }

        if (g_pGamePersistent)
            g_pGamePersistent->LoadTitle();
        u32 const batches = m_scene->upload_level(parsed, g_pGameLevel ? g_pGameLevel->name() : shared_str{});
        auto const& summary = m_scene->level_summary();

        if (g_pGamePersistent)
            g_pGamePersistent->LoadTitle();
        if (IReader* det = FS.r_open("$level$", "level.details"))
        {
            vk::grass_level_data details;
            if (vk::parse_level_details_bytes(static_cast<u8 const*>(det->pointer()), static_cast<size_t>(det->length()), details))
                m_scene->set_level_details(std::move(details));
            FS.r_close(det);
        }

        {
            auto& ctx = vk::vk_render_context::instance();
            ctx.backend.begin_upload_batch();
            for (char const* weather_tex : {"fx\\fx_rain", "fx\\fx_sun", "fx\\fx_sun_day", "fx\\fx_sun_morning"})
                m_scene->load_texture(weather_tex);
            ctx.backend.end_upload_batch();
        }

        m_fog_volumes.clear();
        string_path fog_vol_fn;
        if (FS.exist(fog_vol_fn, "$level$", "level.fog_vol"))
        {
            if (IReader* fog_reader = FS.r_open(fog_vol_fn))
            {
                if (fog_reader->elapsed() >= static_cast<int>(sizeof(u16)))
                {
                    u16 const version = fog_reader->r_u16();
                    if (version == 3 && fog_reader->elapsed() >= static_cast<int>(sizeof(u32)))
                    {
                        u32 const cnt = std::min<u32>(fog_reader->r_u32(), 256u);
                        m_fog_volumes.reserve(cnt);
                        for (u32 i = 0; i < cnt && !fog_reader->eof(); ++i)
                        {
                            xr_string profile;
                            fog_reader->r_string(profile);
                            if (fog_reader->elapsed() < static_cast<int>(sizeof(Fmatrix) + sizeof(u32)))
                                break;
                            Fmatrix xform;
                            fog_reader->r(&xform, sizeof(xform));
                            u32 const obst_cnt = fog_reader->r_u32();
                            for (u32 o = 0; o < obst_cnt && fog_reader->elapsed() >= static_cast<int>(sizeof(Fmatrix)); ++o)
                            {
                                Fmatrix obst;
                                fog_reader->r(&obst, sizeof(obst));
                            }

                            Fbox box;
                            box.min.set(-0.5f, -0.5f, -0.5f);
                            box.max.set(0.5f, 0.5f, 0.5f);
                            box.xform(xform);
                            Fvector center{}, half_ext{};
                            box.getcenter(center);
                            box.getradius(half_ext);

                            vk::vk_volumetric_smoke_box sb{};
                            sb.center[0] = center.x;
                            sb.center[1] = center.y;
                            sb.center[2] = center.z;
                            sb.half_extents[0] = std::max(0.25f, half_ext.x);
                            sb.half_extents[1] = std::max(0.25f, half_ext.y);
                            sb.half_extents[2] = std::max(0.25f, half_ext.z);
                            sb.radius = std::max(0.5f, box.getradius());
                            sb.density = 0.65f;
                            sb.color[0] = 0.72f;
                            sb.color[1] = 0.75f;
                            sb.color[2] = 0.78f;
                            sb.is_fire = false;

                            string_path prof_fn;
                            if (!profile.empty() && FS.exist(prof_fn, "$game_config$", profile.c_str()))
                            {
                                CInifile ini(prof_fn, TRUE, TRUE, FALSE);
                                if (ini.line_exist("volume", "Type"))
                                {
                                    LPCSTR const t = ini.r_string("volume", "Type");
                                    if (t && _stricmp(t, "Fire") == 0)
                                    {
                                        sb.is_fire = true;
                                        sb.density = 0.85f;
                                        sb.color[0] = 1.0f;
                                        sb.color[1] = 0.45f;
                                        sb.color[2] = 0.15f;
                                    }
                                }
                            }
                            m_fog_volumes.push_back(sb);
                        }
                    }
                }
                FS.r_close(fog_reader);
            }
        }
        auto const& grass_summary = m_scene->grass_summary();

        string_path level_path;
        FS.update_path(level_path, "$level$", "");
        Msg("* R5: uploaded %u level batches from %s (opaque=%u, aref=%u, trans=%u, add=%u, skipped=%u, bump=%u, terrain=%u, lights=%zu, grass_models=%u/%zu, grass_slots=%zu)",
            batches, level_path, summary.opaque_batches, summary.alpha_test_batches,
            summary.transparent_batches, summary.additive_batches, summary.skipped_batches,
            summary.bump_mapped_batches, summary.terrain_batches, m_level_lights.size(),
            vk::vk_render_context::instance().grass.model_count(), grass_summary.models.size(), grass_summary.slots.size());
        if (!summary.sample_skipped_shaders.empty())
        {
            std::string samples;
            for (size_t i = 0; i < summary.sample_skipped_shaders.size(); ++i)
            {
                if (i) samples += ", ";
                samples += summary.sample_skipped_shaders[i];
            }
            Msg("* R5: skipped shader samples: %s", samples.c_str());
        }
        FlushLog();
        m_level_loaded = true;
        m_first_gameplay_frame = true;
    }

    void level_Unload() override
    {
        vk::vk_render_context::instance().flush_render_thread();
        {
            std::lock_guard<std::mutex> lock(m_pending_wallmarks_mutex);
            m_pending_wallmarks.clear();
        }
        m_snapshots[0].clear();
        m_snapshots[1].clear();
        m_was_async_prev_frame = false;
        if (!m_level_loaded)
            return;

        Device.remove_from_seq_parallel(fastdelegate::FastDelegate0<>(&m_hom, &CHOM::MT_RENDER));
        m_hom.Unload();

        xr_delete(m_rm_portals);
        m_last_sector = nullptr;
        for (vkSector* s : m_sectors)
            xr_delete(s);
        m_sectors.clear();
        for (vkPortal* p : m_portals)
            xr_delete(p);
        m_portals.clear();

        for (iRender_Visual* v : m_visuals)
        {
            if (v)
            {
                v->Release();
                xr_delete(v);
            }
        }
        m_visuals.clear();

        if (m_scene)
            m_scene->unload();
        m_level_lights.clear();
        m_fog_volumes.clear();
        m_has_prev_world_vp = false;
        m_particle_visuals.clear();
        m_lst_shadow_renderables.clear();
        m_visible_renderables.clear();
        m_shadow_renderables_seen.clear();
        m_fallback_ros.clear();
        m_hud_daylight = {};
        m_exposure_probe_valid = false;
        m_tm_initialized = false;
        auto& ctx_unload = vk::vk_render_context::instance();
        if (ctx_unload.initialized)
            ctx_unload.backend.reset_async_luminance();
        m_current_object = nullptr;
        m_inc3_logged = false;
        if (m_models)
            m_models->ClearPool(TRUE);

        m_level_loaded = false;
    }

    HRESULT shader_compile(LPCSTR, DWORD const*, UINT, LPCSTR, LPCSTR, DWORD, void*&) override
    {
        return E_FAIL;
    }

    LPCSTR getShaderPath() override { return "r3\\"; }

    IRender_Sector* getSector(int id) override
    {
        if (id < 0 || id >= int(m_sectors.size()))
            return nullptr;
        return m_sectors[id];
    }

    IRenderVisual* getVisual(int id) override
    {
        if (id < 0 || id >= int(m_visuals.size()))
            return nullptr;
        return m_visuals[id];
    }

    IRender_Sector* detectSector(const Fvector& P) override
    {
        Fvector dir{0.f, -1.f, 0.f};
        m_sectors_xrc.ray_options(CDB::OPT_ONLYNEAREST);
        IRender_Sector* S = detectSector(P, dir);
        if (!S)
        {
            dir.set(0.f, 1.f, 0.f);
            S = detectSector(P, dir);
        }
        return S;
    }

    IRender_Target* getTarget() override { return &m_target; }

    void set_Transform(Fmatrix* M) override
    {
        m_xform = M ? *M : Fidentity;
        m_has_xform = true;
    }

    void set_HUD(BOOL V) override { m_hud_mode = (V != FALSE); }
    BOOL get_HUD() override { return m_hud_mode ? TRUE : FALSE; }
    void set_UI3D(BOOL V) override { m_ui3d_mode = (V != FALSE); }
    BOOL get_UI3D() override { return m_ui3d_mode ? TRUE : FALSE; }
    void set_CamAttached(BOOL V) override { m_cam_attached = (V != FALSE); }
    BOOL get_CamAttached() override { return m_cam_attached ? TRUE : FALSE; }
    void set_CustomFOV(float V) override { m_custom_fov = V; }
    float get_CustomFOV() override { return m_custom_fov; }
    void set_Invisible(BOOL V) override { m_invisible = (V != FALSE); }
    void flush() override {}
    void set_Object(IRenderable* O) override { m_current_object = O; }
    void add_Occluder(Fbox2&) override {}

    void add_Visual(IRenderVisual* V) override
    {
        if (!V || !m_scene || m_invisible || !m_has_xform)
            return;
        u32 const vtype = V->getType();
        if (vtype == MT_PARTICLE_EFFECT || vtype == MT_PARTICLE_GROUP)
        {
            if (!m_hud_mode && !m_ui3d_mode && !m_cam_attached)
                m_particle_visuals.push_back(static_cast<iRender_Visual*>(V));
            return;
        }
        if (m_ui3d_mode)
        {
            m_scene->submit_ui3d(*V, m_xform);
            return;
        }

        CDB::MODEL* static_model = g_pGameLevel ? g_pGameLevel->ObjectSpace.GetStaticModel() : nullptr;
        Fvector sun_dir{0.f, -1.f, 0.f};
        if (g_pGamePersistent && g_pGamePersistent->Environment().CurrentEnv)
            sun_dir = g_pGamePersistent->Environment().CurrentEnv->sun_dir;

        if (m_hud_mode || m_cam_attached)
        {
            float hemi = -1.0f;
            float sun = -1.0f;
            float const* hemi_cube = nullptr;
            if (g_pGameLevel)
            {
                if (CObject* view_entity = g_pGameLevel->CurrentViewEntity())
                {
                    if (auto* ros = static_cast<vkROS*>(view_entity->ROS()))
                    {
                        Fvector org = Device.vCameraPosition;
                        org.y += 0.1f;
                        ros->update(org, sun_dir, static_model, m_ros_xrc, Device.dwFrame, Device.dwTimeGlobal, Device.fTimeDelta);
                        hemi = ros->hemi();
                        sun = ros->sun();
                        hemi_cube = ros->hemi_cube();
                    }
                }
            }
            vk::hud_light_cube combined{};
            float sky_bounce = 0.f;
            if (m_hud_mode && !m_cam_attached && static_model && hemi_cube)
            {
                auto const& daylight = hud_daylight(static_model);
                for (size_t face = 0; face < combined.size(); ++face)
                    combined[face] = std::max(hemi_cube[face], daylight.directional[face]);
                hemi_cube = combined.data();
                sky_bounce = daylight.bounce;
            }
            m_scene->submit_hud(*V, m_xform, m_cam_attached, hemi, sun, hemi_cube, sky_bounce);
            return;
        }

        auto const& vis = static_cast<iRender_Visual*>(V)->vis;
        Fvector center;
        m_xform.transform_tiny(center, vis.sphere.P);
        if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
            center.set(m_xform.c.x, m_xform.c.y + 0.5f, m_xform.c.z);
        else
            center.y += 0.3f * std::clamp(vis.sphere.R, 0.1f, 2.0f);

        vkROS* ros = nullptr;
        if (m_current_object)
            ros = static_cast<vkROS*>(m_current_object->renderable_ROS());
        if (!ros)
            ros = &m_fallback_ros[V];
        ros->update(center, sun_dir, static_model, m_ros_xrc, Device.dwFrame, Device.dwTimeGlobal, Device.fTimeDelta);
        m_scene->submit(*V, m_xform, ros->hemi(), ros->sun(), ros->hemi_cube(), m_current_object, ros->sky_bounce());
    }

    void add_Geometry(IRenderVisual*) override {}
    void add_StaticWallmark(const wm_shader& S, const Fvector& P, float sz, CDB::TRI* pTri, Fvector* pVerts) override
    {
        xray::render::rhi::rhi_texture_handle tex = RHI_INVALID_HANDLE;
        char const* tex_name = nullptr;
        if (S && S->inited())
        {
            auto const* ui_sh = static_cast<vkUIShader const*>(&(*S));
            tex = ui_sh->texture_handle();
            if (ui_sh->texture_name() && ui_sh->texture_name()[0])
                tex_name = ui_sh->texture_name();
        }
        float const rot = ::Random.randF(0.0f, PI_MUL_2);
        add_wallmark_impl(tex, tex_name, P, sz, pTri, pVerts, 30.0f, rot);
    }
    void add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float sz, CDB::TRI* pTri, Fvector* pVerts, float ttl = 0.f, bool = false, bool random_rotation = true) override
    {
        xray::render::rhi::rhi_texture_handle tex = RHI_INVALID_HANDLE;
        if (pArray && !pArray->empty())
            tex = static_cast<vkWallMarkArrayImpl*>(pArray)->pick_random_texture();
        float const life = (ttl > 0.0f) ? ttl : 30.0f;
        float const rot = random_rotation ? ::Random.randF(0.0f, PI_MUL_2) : 0.0f;
        add_wallmark_impl(tex, nullptr, P, sz, pTri, pVerts, life, rot);
    }
    void add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float sz, CDB::TRI* pTri, Fvector* pVerts, float ttl, bool, float rotation) override
    {
        xray::render::rhi::rhi_texture_handle tex = RHI_INVALID_HANDLE;
        if (pArray && !pArray->empty())
            tex = static_cast<vkWallMarkArrayImpl*>(pArray)->pick_random_texture();
        float const life = (ttl > 0.0f) ? ttl : 30.0f;
        add_wallmark_impl(tex, nullptr, P, sz, pTri, pVerts, life, rotation);
    }
    void clear_static_wallmarks() override
    {
        auto& ctx = vk::vk_render_context::instance();
        if (!ctx.initialized)
            return;
        if (ctx.render_thread.is_running())
        {
            std::lock_guard<std::mutex> lock(m_pending_wallmarks_mutex);
            pending_wallmark_op op;
            op.is_clear = true;
            m_pending_wallmarks.push_back(std::move(op));
        }
        else
        {
            ctx.wallmarks.clear();
        }
    }
    void add_SkeletonWallmark(const Fmatrix*, IKinematics*, IWallMarkArray*, const Fvector&, const Fvector&, float, float = 0.f, bool = false) override {}

    IRender_ObjectSpecific* ros_create(IRenderable*) override { return xr_new<vkROS>(); }
    void ros_destroy(IRender_ObjectSpecific*& p) override { xr_delete(p); }
    IRender_Light* light_create() override
    {
        vkLight* l = xr_new<vkLight>();
        m_dynamic_lights.push_back(l);
        return l;
    }
    void light_destroy(IRender_Light* p_) override
    {
        auto it = std::find(m_dynamic_lights.begin(), m_dynamic_lights.end(), static_cast<vkLight*>(p_));
        if (it != m_dynamic_lights.end())
            m_dynamic_lights.erase(it);
    }
    IRender_Glow* glow_create() override { return xr_new<vkGlow>(); }

    IRenderVisual* model_CreateParticles(LPCSTR name) override
    {
        if (!m_models || !name || !*name)
            return nullptr;
        if (PS::CPEDef* SE = m_ps_library.FindPED(name))
            return m_models->CreatePE(SE);
        if (PS::CPGDef* SG = m_ps_library.FindPGD(name))
            return m_models->CreatePG(SG);
        R_ASSERT3(false, "Particle effect or group doesn't exist", name);
        return nullptr;
    }

    void enqueue_visual_preload(LPCSTR raw_name)
    {
        if (!m_scene || !raw_name || !*raw_name)
            return;
        string_path low_name;
        if (xr_strlen(raw_name) >= sizeof(low_name))
            return;
        xr_strcpy(low_name, raw_name);
        strlwr(low_name);
        if (strext(low_name))
            *strext(low_name) = 0;
        if (low_name[0])
            m_scene->enqueue_model_preload(low_name);
    }

    IRenderVisual* model_Create(LPCSTR name, IReader* data = 0) override
    {
        IRenderVisual* V = m_models ? m_models->Create(name, data) : nullptr;
        if (V && m_scene)
        {
            u32 const vtype = V->getType();
            if (vtype != MT_PARTICLE_EFFECT && vtype != MT_PARTICLE_GROUP)
            {
                auto const dbg = V->getDebugName();
                if (*dbg && **dbg)
                    m_scene->enqueue_model_preload(*dbg);
                else
                    enqueue_visual_preload(name);
            }
        }
        return V;
    }

    IRenderVisual* model_CreateChild(LPCSTR name, IReader* data) override
    {
        return m_models ? m_models->CreateChild(name, data) : nullptr;
    }

    IRenderVisual* model_Duplicate(IRenderVisual* V) override
    {
        return m_models ? m_models->Instance_Duplicate((iRender_Visual*)V) : nullptr;
    }

    void model_Delete(IRenderVisual*& V, BOOL bDiscard = FALSE) override
    {
        if (m_scene && V)
            m_scene->erase_capture_skin_visual(reinterpret_cast<uintptr_t>(V));
        if (V)
            m_fallback_ros.erase(V);
        if (!m_models)
        {
            V = nullptr;
            return;
        }
        iRender_Visual* pVisual = (iRender_Visual*)V;
        m_models->Delete(pVisual, bDiscard);
        V = nullptr;
    }

    void model_Logging(BOOL bEnable) override
    {
        if (m_models)
            m_models->Logging(bEnable);
    }

    void models_Prefetch() override
    {
        if (m_models)
            m_models->Prefetch();
    }

    void models_PrefetchOne(LPCSTR name, bool assert = true) override
    {
        if (m_models)
            m_models->Prefetch_One(name, assert);
        enqueue_visual_preload(name);
    }

    void models_Clear(BOOL b_complete) override
    {
        if (m_models)
            m_models->ClearPool(b_complete);
    }

    bool models_Exists(LPCSTR name, bool no_prefetch = false) override
    {
        return m_models ? m_models->Exists(name, no_prefetch) : false;
    }

    Fvector GetSunPosition() override
    {
        if (g_pGamePersistent && g_pGamePersistent->Environment().CurrentEnv)
            return g_pGamePersistent->Environment().CurrentEnv->sun_dir;
        return {0.f, -1.f, 0.f};
    }
    Fcolor GetSunColor() override
    {
        if (g_pGamePersistent && g_pGamePersistent->Environment().CurrentEnv)
        {
            auto const& c = g_pGamePersistent->Environment().CurrentEnv->sun_color;
            return {c.x, c.y, c.z, 1.f};
        }
        return {1.f, 1.f, 1.f, 1.f};
    }
    float GetSunIntensity() override
    {
        auto const c = GetSunColor();
        return std::max({c.r, c.g, c.b});
    }
    bool IsSun() override { return GetSunIntensity() > 0.01f; }

    void TakeScreenshot(LPCSTR, Fvector2, iEncoding = eIE_A8R8G8B8) override {}

    BOOL occ_visible(vis_data& V) override { return m_level_loaded ? m_hom.visible(V) : TRUE; }
    BOOL occ_visible(Fbox& B) override { return m_level_loaded ? m_hom.visible(B) : TRUE; }
    BOOL occ_visible(sPoly& P) override { return m_level_loaded ? m_hom.visible(P) : TRUE; }

    void Calculate() override
    {
        if (Device.m_SecondViewport.IsSVPFrame())
            return;

        auto const calc_t0 = std::chrono::steady_clock::now();
        ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);
        View = &ViewBase;

        if (m_scene)
            m_scene->clear_submissions();
        m_particle_visuals.clear();
        m_visible_renderables.clear();

        if (!g_pGameLevel || !m_level_loaded)
            return;

        if (IRender_Sector* detected = detectSector(Device.vCameraPosition))
            m_last_sector = detected;
        if (!ps_r2_ls_flags.test(R2FLAG_EXP_MT_CALC))
        {
            m_hom.Enable();
            m_hom.Render(ViewBase);
        }

        if (g_hud)
            g_hud->Render_First();

        g_SpatialSpace->q_frustum(m_lst_renderables, ISpatial_DB::O_ORDERED, STYPE_RENDERABLE, ViewBase);
        for (ISpatial* spatial : m_lst_renderables)
        {
            spatial->spatial_updatesector();
            IRenderable* renderable = spatial->dcast_Renderable();
            if (!renderable)
                continue;

            if (auto* vis = (iRender_Visual*)renderable->renderable.visual)
            {
                vis_data v_copy = vis->vis;
                v_copy.box.xform(renderable->renderable.xform);
                float d2 = 0.0f;
                Fvector const& cp = Device.vCameraPosition;
                if (cp.x < v_copy.box.min.x) { float const d = v_copy.box.min.x - cp.x; d2 += d * d; }
                else if (cp.x > v_copy.box.max.x) { float const d = cp.x - v_copy.box.max.x; d2 += d * d; }
                if (cp.y < v_copy.box.min.y) { float const d = v_copy.box.min.y - cp.y; d2 += d * d; }
                else if (cp.y > v_copy.box.max.y) { float const d = cp.y - v_copy.box.max.y; d2 += d * d; }
                if (cp.z < v_copy.box.min.z) { float const d = v_copy.box.min.z - cp.z; d2 += d * d; }
                else if (cp.z > v_copy.box.max.z) { float const d = cp.z - v_copy.box.max.z; d2 += d * d; }
                if (d2 >= 36.0f)
                {
                    v_copy.box.grow(0.15f);
                    BOOL const visible = m_hom.visible(v_copy);
                    vis->vis.marker = v_copy.marker;
                    vis->vis.accept_frame = v_copy.accept_frame;
                    vis->vis.hom_frame = v_copy.hom_frame;
                    vis->vis.hom_tested = v_copy.hom_tested;
                    if (!visible)
                        continue;
                }
            }

            m_visible_renderables.push_back(renderable);
            set_Object(renderable);
            renderable->renderable_Render();
            set_Object(nullptr);
        }

        if (g_hud)
            g_hud->Render_Last();
        if (m_visible_renderables.size() > 1)
            std::sort(m_visible_renderables.begin(), m_visible_renderables.end());
        m_last_calc_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - calc_t0).count();
    }

    void Render() override
    {
        auto& ctx = vk::vk_render_context::instance();
        if (!ctx.initialized || Device.m_SecondViewport.IsSVPFrame())
            return;

        bool const pp_ui = g_pGamePersistent && g_pGamePersistent->OnRenderPPUI_query();
        bool const world_active = m_level_loaded && m_scene && g_pGameLevel && g_pGameLevel->bReady && g_pGamePersistent;

        if (pp_ui || !world_active)
        {
            if (ctx.async_capture_active)
            {
                if (!ctx.abort_async_capture_and_begin_sync())
                    return;
            }
            if (!ctx.in_frame.load(std::memory_order_acquire))
                return;

            ctx.backend.set_vsync(psDeviceFlags.test(rsVSync) != 0);
            ctx.backend.set_hdr10_enabled(ps_r4_hdr10_on != 0);
            ctx.textures.set_texture_lod(psTextureLOD);

            if (pp_ui)
            {
                ctx.taa.invalidate();
                u32 const width = ctx.ui.viewport_width();
                u32 const height = ctx.ui.viewport_height();
                if (m_menu_color.width() != width || m_menu_color.height() != height
                    || m_menu_distortion.width() != width || m_menu_distortion.height() != height)
                {
                    if (!m_menu_color.create(ctx.backend, width, height, false)
                        || !m_menu_distortion.create(ctx.backend, width, height, false))
                    {
                        Msg("! R5: failed to allocate Vulkan menu render targets (%ux%u)", width, height);
                        return;
                    }
                }

                auto* ui_render = static_cast<vkUIRender*>(xrRender_VK_GetUIRender());
                ctx.backend.end_render_pass();
                ctx.ui.set_linearize_colors(false);

                m_menu_color.begin_pass();
                g_pGamePersistent->OnRenderPPUI_main();
                ui_render->reset_draw_state();
                m_menu_color.end_pass_for_sampling();

                constexpr float neutral = 127.0f / 255.0f;
                m_menu_distortion.begin_pass(neutral, neutral, 0.0f, neutral);
                g_pGamePersistent->OnRenderPPUI_PP();
                ui_render->reset_draw_state();
                m_menu_distortion.end_pass_for_sampling();

                ctx.backend.begin_presentation_pass();
                ctx.postprocess.composite_menu(m_menu_color.color_handle(), m_menu_distortion.color_handle(),
                    ctx.srgb_output(), width, height);
                ctx.ui.set_linearize_colors(ctx.srgb_output());
                ui_render->reset_draw_state();

                ctx.current_frame_kind = world_active
                    ? vk::vk_render_context::frame_kind::pause_menu
                    : vk::vk_render_context::frame_kind::main_menu;
            }
            m_was_async_prev_frame = false;
            return;
        }

        using clk = std::chrono::steady_clock;
        static auto s_prev_end = clk::now();
        auto const t_start = clk::now();
        double const gap_ms = std::chrono::duration<double, std::milli>(t_start - s_prev_end).count();

        if (ctx.async_capture_active)
        {
            if (!m_was_async_prev_frame)
            {
                if (m_scene)
                    m_scene->invalidate_capture_skin_cache();
                m_was_async_prev_frame = true;
            }
            auto& snap = m_snapshots[m_write_slot];
            capture_world_snapshot(snap);
            auto const t_cap = clk::now();
            double const cap_ms = std::chrono::duration<double, std::milli>(t_cap - t_start).count();

            vk_render_frame_metrics metrics_copy{};
            {
                std::lock_guard<std::mutex> lock(m_metrics_mutex);
                metrics_copy = m_last_metrics;
            }
            double const tot_ms = cap_ms;
            double const frame_ms = gap_ms + tot_ms;
            emit_probe_and_hud(metrics_copy, frame_ms, gap_ms, tot_ms, cap_ms, m_last_rt_wait_ms, snap.w, snap.h);
            s_prev_end = clk::now();
            return;
        }

        if (!ctx.in_frame.load(std::memory_order_acquire))
            return;
        m_was_async_prev_frame = false;
        m_scene->sync_uploaded_models_from_render_thread();

        auto& snap = m_snapshots[0];
        snap.ui_list.clear();
        capture_world_snapshot(snap);
        auto const t_cap = clk::now();
        double const cap_ms = std::chrono::duration<double, std::milli>(t_cap - t_start).count();
        try
        {
            execute_world_snapshot(snap, false);
        }
        catch (std::exception const& e)
        {
            Msg("! R5: Vulkan render error: %s", e.what());
            FlushLog();
        }
        auto const t_exec = clk::now();

        vk_render_frame_metrics metrics_copy{};
        {
            std::lock_guard<std::mutex> lock(m_metrics_mutex);
            metrics_copy = m_last_metrics;
        }
        double const tot_ms = std::chrono::duration<double, std::milli>(t_exec - t_start).count();
        double const frame_ms = gap_ms + tot_ms;
        emit_probe_and_hud(metrics_copy, frame_ms, gap_ms, tot_ms, cap_ms, 0.0, snap.w, snap.h);
        s_prev_end = clk::now();
    }

    void RenderUI3DDirect() override
    {
        if (!m_scene)
            return;
        auto& ctx = vk::vk_render_context::instance();
        vk::scene_lighting lighting;
        fill_scene_lighting(lighting, true);

        float view_mat[16]{};
        float proj_ui3d[16]{};
        to_vk_matrix(Device.mView, view_mat);
        to_vk_projection(Device.mProject3DIcons._11 != 0.f ? Device.mProject3DIcons : Device.mProject, proj_ui3d);
        if (ctx.async_capture_active)
        {
            auto& snap = m_snapshots[m_write_slot];
            u32 const batch_idx = static_cast<u32>(snap.ui3d_batches.size());
            snap.ui3d_batches.emplace_back();
            m_scene->capture_ui3d_snapshot(snap.ui3d_batches.back(), view_mat, proj_ui3d, lighting);
            ctx.ui.record_ui3d_marker(batch_idx);
            return;
        }
        m_scene->render_ui3d_direct(view_mat, proj_ui3d, lighting);
    }

    bool GetUI3DIconAtlasInfo(u32&, u32&, float&) override { return false; }
    bool BeginUI3DIconAtlas() override { return false; }

    void Screenshot(ScreenshotMode = SM_NORMAL, LPCSTR = 0) override {}
    void Screenshot(ScreenshotMode, CMemoryWriter&) override {}
    void ScreenshotAsyncBegin() override {}
    void ScreenshotAsyncEnd(CMemoryWriter&) override {}

    void rmNear() override {}
    void rmFar() override {}
    void rmNormal() override {}
    u32 memory_usage() override { return 0; }
    u32 active_phase() override { return 0; }
    void RenderToTarget(RRT target) override
    {
        if (target != rtPDA)
            return;
        auto& ctx = vk::vk_render_context::instance();
        if (!ctx.async_capture_active)
            return;
        auto& snap = m_snapshots[m_write_slot];
        snap.pda_ui_list = std::move(snap.ui_list);
        snap.ui_list.clear();
        snap.has_pda_ui = !snap.pda_ui_list.draws.empty();
        for (auto& d : snap.pda_ui_list.draws)
            d.linearize_colors = false;
        if (g_pGamePersistent)
        {
            snap.pda_params[0] = g_pGamePersistent->pda_shader_data.pda_display_factor;
            snap.pda_params[1] = g_pGamePersistent->pda_shader_data.pda_psy_influence;
            snap.pda_params[2] = g_pGamePersistent->pda_shader_data.pda_displaybrightness;
        }
        else
        {
            snap.pda_params[0] = 0.0f;
            snap.pda_params[1] = 0.0f;
            snap.pda_params[2] = 1.0f;
        }
        snap.pda_params[3] = Device.fTimeGlobal;
    }

protected:
    void ScreenshotImpl(ScreenshotMode, LPCSTR, CMemoryWriter*) override {}

private:
#pragma pack(push, 4)
    struct portal_record
    {
        u16 sector_front;
        u16 sector_back;
        svector<Fvector, 6> vertices;
    };
#pragma pack(pop)

    void load_sectors(IReader& fs)
    {
        u32 const size = fs.find_chunk(fsL_PORTALS);
        R_ASSERT(0 == size % sizeof(portal_record));
        u32 const count = size / sizeof(portal_record);
        m_portals.resize(count);
        for (u32 c = 0; c < count; ++c)
            m_portals[c] = xr_new<vkPortal>();

        IReader* S = fs.open_chunk(fsL_SECTORS);
        if (S)
        {
            for (u32 i = 0; ; ++i)
            {
                IReader* P = S->open_chunk(i);
                if (!P)
                    break;
                vkSector* sector = xr_new<vkSector>();
                if (P->find_chunk(fsP_Root))
                {
                    u32 const root_id = P->r_u32();
                    if (root_id < m_visuals.size())
                        sector->m_root = m_visuals[root_id];
                }
                m_sectors.push_back(sector);
                P->close();
            }
            S->close();
        }

        if (count)
        {
            CDB::Collector CL;
            fs.find_chunk(fsL_PORTALS);
            for (u32 i = 0; i < count; ++i)
            {
                portal_record P{};
                fs.r(&P, sizeof(P));
                m_portals[i]->Setup(P.vertices.begin(), P.vertices.size(),
                    static_cast<vkSector*>(getSector(P.sector_front)),
                    static_cast<vkSector*>(getSector(P.sector_back)));
                for (u32 j = 2; j < P.vertices.size(); ++j)
                    CL.add_face_packed_D(P.vertices[0], P.vertices[j - 1], P.vertices[j], i);
            }
            if (CL.getTS() < 2)
            {
                Fvector v1{-20000.f, -20000.f, -20000.f};
                Fvector v2{-20001.f, -20001.f, -20001.f};
                Fvector v3{-20002.f, -20002.f, -20002.f};
                CL.add_face_packed_D(v1, v2, v3, 0);
            }
            m_rm_portals = xr_new<CDB::MODEL>();
            m_rm_portals->build(CL.getV(), int(CL.getVS()), CL.getT(), int(CL.getTS()));
        }
        m_last_sector = nullptr;
    }

    IRender_Sector* detectSector(const Fvector& P, Fvector& dir)
    {
        int id1 = -1;
        float range1 = 500.f;
        if (m_rm_portals)
        {
            m_sectors_xrc.ray_query(m_rm_portals, P, dir, range1);
            if (m_sectors_xrc.r_count())
            {
                CDB::RESULT* RP1 = m_sectors_xrc.r_begin();
                id1 = RP1->id;
                range1 = RP1->range;
            }
        }

        int id2 = -1;
        float range2 = range1;
        if (g_pGameLevel)
        {
            m_sectors_xrc.ray_query(g_pGameLevel->ObjectSpace.GetStaticModel(), P, dir, range2);
            if (m_sectors_xrc.r_count())
            {
                CDB::RESULT* RP2 = m_sectors_xrc.r_begin();
                id2 = RP2->id;
                range2 = RP2->range;
            }
        }

        int ID = -1;
        if (id1 >= 0)
            ID = (id2 >= 0 && range1 > range2 + EPS) ? id2 : id1;
        else if (id2 >= 0)
            ID = id2;
        else
            return nullptr;

        if (ID == id1 && m_rm_portals)
        {
            CDB::TRI* pTri = m_rm_portals->get_tris() + ID;
            return m_portals[pTri->dummy]->getSectorFacing(P);
        }
        CDB::TRI* pTri = g_pGameLevel->ObjectSpace.GetStaticTris() + ID;
        return getSector(pTri->sector);
    }

    float camera_open_air(CDB::MODEL* model, Fvector const& eye)
    {
        if (!model)
            return 1.f;

        Fvector const origin{eye.x, eye.y + 0.5f, eye.z};
        if (!m_exposure_probe_valid || m_exposure_probe_pos.distance_to_sqr(origin) > 0.15f * 0.15f)
        {
            auto const trace_roof = [&](vk::hud_point const& start, vk::hud_point const& dir, float range)
            {
                return trace_diffuse_sky(model, m_grass_xrc, Fvector{start[0], start[1], start[2]},
                    Fvector{dir[0], dir[1], dir[2]}, range, sky_probe_geometry::shelter);
            };
            float const sky_visibility = vk::sample_overhead_sky(
                {origin.x, origin.y, origin.z}, 40.f, trace_roof).openness;
            // Blend through overhangs and doorways as more sky becomes visible.
            float const transition = std::clamp((sky_visibility - 0.15f) / 0.45f, 0.f, 1.f);
            m_exposure_open_air = transition * transition * (3.f - 2.f * transition);
            m_exposure_probe_pos = origin;
            m_exposure_probe_valid = true;
        }
        return m_exposure_open_air;
    }

    void update_adaptive_exposure_inputs(CEnvDescriptorMixer const* weather, bool& out_has_weather, float& out_l_weather) const noexcept
    {
        out_has_weather = false;
        out_l_weather = 0.30f;
        if (weather)
        {
            float const outdoors = 0.75f;
            float const amb_l = (weather->ambient.x + weather->ambient.y + weather->ambient.z) * (2.0f * ps_r2_sun_lumscale_amb / 3.0f);
            float const hemi_raw = (weather->hemi_color.x + weather->hemi_color.y + weather->hemi_color.z) * (4.0f * ps_r2_sun_lumscale_hemi / 3.0f) * 0.65f;
            float const hemi_l = hemi_raw * hemi_raw;
            float const sun_l = (weather->sun_color.x + weather->sun_color.y + weather->sun_color.z) * (ps_r2_sun_lumscale / 3.0f);
            float const sky_l = (weather->sky_color.x + weather->sky_color.y + weather->sky_color.z) / 3.0f * 0.80f;
            float const sky_frac = outdoors * 0.30f;
            float const scene_l = (amb_l + hemi_l * std::lerp(0.12f, 0.60f, outdoors)
                + sun_l * (0.38f * outdoors)) * 0.245f;
            out_l_weather = std::max(0.05f, scene_l * (1.0f - sky_frac) + sky_l * sky_frac);
            out_has_weather = true;
        }
    }

    void update_adaptive_exposure_from_inputs(bool has_weather, float L_weather, float time_delta,
        float middlegray_in, float lowlum_in, float tm_amount_in, float adapt_in, bool tonemap_enabled)
    {
        auto& ctx = vk::vk_render_context::instance();
        u32 lum_w = 0, lum_h = 0;
        float lum_tag = 0.0f;
        bool has_screen = false;
        float L_screen = 0.30f;
        if (ctx.initialized && ctx.backend.try_read_async_luminance(m_lum_rgba, lum_w, lum_h, lum_tag)
            && lum_w > 0 && lum_h > 0 && m_lum_rgba.size() >= size_t(lum_w) * lum_h * 4)
        {
            double sum = 0.0;
            double wsum = 0.0;
            for (u32 y = 0; y < lum_h; ++y)
            {
                float const ny = (float(y) + 0.5f) / float(lum_h) * 2.0f - 1.0f;
                for (u32 x = 0; x < lum_w; ++x)
                {
                    float const nx = (float(x) + 0.5f) / float(lum_w) * 2.0f - 1.0f;
                    float const w = (std::abs(nx) <= 0.5f && std::abs(ny) <= 0.5f) ? 1.5f : 0.75f;
                    size_t const idx = (size_t(y) * lum_w + x) * 4;
                    float const log2_hdr = (float(m_lum_rgba[idx]) / 255.0f) * 6.0f - 6.0f;
                    sum += double(log2_hdr) * double(w);
                    wsum += double(w);
                }
            }
            float const log_hdr = (wsum > 0.0) ? std::exp2(static_cast<float>(sum / wsum)) : 0.125f;
            L_screen = std::max(0.03f, log_hdr * 2.4f);
            has_screen = true;
        }

        float const L_hdr = (has_screen && has_weather)
            ? std::lerp(L_weather, L_screen, 0.45f)
            : (has_screen ? L_screen : L_weather);
        float const middlegray = std::clamp(middlegray_in, 0.25f, 3.0f);
        float const lowlum = std::max(lowlum_in, 0.05f);
        float const max_scale = 2.0f;
        float const target = std::clamp((-lowlum + std::sqrt(lowlum * lowlum + 4.0f * L_hdr * middlegray)) / (2.0f * L_hdr), 0.35f, max_scale);
        float const tm_amount = tonemap_enabled ? std::clamp(tm_amount_in, 0.0f, 1.0f) : 0.0f;
        float const final_target = std::lerp(1.0f, target, tm_amount);
        if (!m_tm_initialized)
        {
            m_tm_scale = final_target;
            m_tm_initialized = true;
        }
        else
        {
            float const adapt_rate = std::clamp(adapt_in, 0.2f, 10.0f) * 0.25f;
            float const alpha = 1.0f - std::exp(-std::clamp(time_delta, 0.0f, 0.2f) * adapt_rate);
            m_tm_scale = std::lerp(m_tm_scale, final_target, alpha);
        }
    }

    vk::hud_daylight_sample const& hud_daylight(CDB::MODEL* model)
    {
        auto& state = m_hud_daylight;
        if (state.initialized && state.frame == Device.dwFrame)
            return state.current;

        auto const& eye = Device.vCameraPosition;
        // The probe uses static geometry and world axes. Turning in place
        // changes the surface normals, not the incoming daylight.
        float const movement_sq = state.eye.distance_to_sqr(eye);
        bool const reset = !state.initialized || movement_sq > 4.f || state.frame + 1u != Device.dwFrame;
        if (reset || state.sky_scale != ps_r2_dhemi_sky_scale ||
            (movement_sq > 0.05f * 0.05f && s32(Device.dwTimeGlobal - state.next_sample) >= 0))
        {
            auto trace = [&](vk::hud_point const& start, vk::hud_point const& dir, float range)
            {
                return trace_diffuse_sky(model, m_ros_xrc, Fvector{start[0], start[1], start[2]},
                    Fvector{dir[0], dir[1], dir[2]}, range);
            };
            state.target = vk::sample_hud_daylight(
                {eye.x, eye.y - 0.12f, eye.z}, ps_r2_dhemi_sky_scale, trace, camera_open_air(model, eye));
            state.eye = eye;
            state.sky_scale = ps_r2_dhemi_sky_scale;
            state.next_sample = Device.dwTimeGlobal + 80u;
        }
        float const alpha = (reset || ps_r2_lt_smooth <= 0.f) ? 1.f : 1.f - std::exp(-Device.fTimeDelta * ps_r2_lt_smooth);
        for (size_t i = 0; i < state.current.directional.size(); ++i)
            state.current.directional[i] = std::lerp(state.current.directional[i], state.target.directional[i], alpha);
        state.current.bounce = std::lerp(state.current.bounce, state.target.bounce, alpha);
        state.frame = Device.dwFrame;
        state.initialized = true;
        return state.current;
    }

    // Ambient bulbs can be authored without shadows. Probe below the bulb down
    // to camera elevation, independently of view angle. A solid floor calls for
    // a shadow map so openings can still admit light into the room below.
    bool has_floor_below_light(CDB::MODEL* model, vk::scene_dynamic_light const& light, float camera_y)
    {
        float const drop = std::min(light.position[1] - camera_y, light.range);
        float const clearance = std::max(0.06f, light.virtual_size);
        if (drop <= clearance)
            return false;

        Fvector const origin{light.position[0], light.position[1], light.position[2]};
        Fvector const down{0.f, -1.f, 0.f};
        m_light_xrc.ray_options(0);
        m_light_xrc.ray_query(model, origin, down, drop);
        for (u32 hit = 0; hit < m_light_xrc.r_count(); ++hit)
        {
            auto const& result = m_light_xrc.r_begin()[hit];
            if (result.range <= clearance || result.suppress_shadows)
                continue;
            auto const* material = GMLib.GetMaterialByIdx(result.material);
            if (!material->Flags.test(SGameMtl::flPassable | SGameMtl::flTransparent)
                && material->fVisTransparencyFactor <= 0.f)
                return true;
        }
        return false;
    }

    void fill_scene_lighting(vk::scene_lighting& lighting, bool for_hud,
        vk::scene_lighting const* world_lighting = nullptr,
        std::array<int8_t, vk::k_max_scene_lights>* out_hud_world_map = nullptr)
    {
        auto& ctx = vk::vk_render_context::instance();
        lighting.continual_time_ms = Device.dwTimeContinual;
        lighting.srgb_output = ctx.committed_srgb_output.load(std::memory_order_acquire);
        lighting.direct_swapchain = for_hud && lighting.srgb_output;
        lighting.exposure = m_tm_initialized ? m_tm_scale : std::clamp(ps_r2_tonemap_middlegray, 0.35f, 2.0f);
        if (!for_hud && g_pGameLevel && g_pGameLevel->name() == "l05_bar")
        {
            // Voronin's underground room has stray baked skylight.
            lighting.sky_occluder = {{222.25f, -3.2f, 126.2f}, {6.45f, 2.8f, 4.3f}};

            // 100 Rads: terrain is at y=0, the ceiling at y=-0.018 m.
            // Cut roots between those planes, leaving the outdoor blades intact.
            lighting.grass_exclusion = {{128.05f, -0.505f, 20.58f}, {12.60f, 0.5f, 11.78f}};
        }
        lighting.sky_deblock = std::clamp(ps_r5_sky_deblock, 0.0f, 3.0f);
        lighting.fog_skyblend = for_hud ? 0.0f : 1.0f;
        lighting.specular_strength = 0.15f;
        lighting.hemi_factor = 0.55f;
        lighting.tree_light_scale = ps_r__Tree_SBC;
        lighting.enable_grass_shadow = (psDeviceFlags2.test(rsGrassShadow) != 0);
        lighting.enable_detail_bump = (ps_r2_ls_flags.test(R2FLAG_DETAIL_BUMP) != 0);
        lighting.enable_steep_parallax = (ps_r2_ls_flags.test(R2FLAG_STEEP_PARALLAX) != 0);
        lighting.gloss_scale = std::clamp(ps_r2_gloss_factor * 0.25f, 0.0f, 3.0f);
        lighting.local_shadow_quality = std::clamp(ps_r2_ls_squality, 0.5f, 1.0f);
        lighting.sun_cascades = vk::sun_cascade_settings::from_options(ps_r_sun_quality,
            psDeviceFlags2.test(rsOptShadowGeom) != 0, OLES_SUN_LIMIT_27_01_07, ps_ssfx_shadow_cascades.z);
        lighting.clouds_vb = m_clouds_vb;
        lighting.clouds_ib = m_clouds_ib;
        lighting.clouds_index_count = m_clouds_index_count;

        if (g_pGamePersistent)
        {
            auto const& env = g_pGamePersistent->Environment();
            if (auto const* weather = env.CurrentEnv)
            {
                std::copy_n(&weather->sky_color.x, 3, lighting.sky_tint);
                lighting.sky_rotation = weather->sky_rotation;
                std::copy_n(&weather->clouds_color.x, 4, lighting.clouds_color);
                lighting.clouds_time = Device.fTimeGlobal;
                std::copy_n(&weather->sun_dir.x, 3, lighting.sun_direction);
                lighting.sun_color[0] = std::max(0.0f, weather->sun_color.x * ps_r2_sun_lumscale * ps_r2_sun_lumscale_color.x);
                lighting.sun_color[1] = std::max(0.0f, weather->sun_color.y * ps_r2_sun_lumscale * ps_r2_sun_lumscale_color.y);
                lighting.sun_color[2] = std::max(0.0f, weather->sun_color.z * ps_r2_sun_lumscale * ps_r2_sun_lumscale_color.z);
                lighting.ambient_color[0] = std::max(0.001f, weather->ambient.x * 2.0f * ps_r2_sun_lumscale_amb);
                lighting.ambient_color[1] = std::max(0.001f, weather->ambient.y * 2.0f * ps_r2_sun_lumscale_amb);
                lighting.ambient_color[2] = std::max(0.001f, weather->ambient.z * 2.0f * ps_r2_sun_lumscale_amb);
                lighting.hemi_color[0] = std::max(0.0f, weather->hemi_color.x * 4.0f * ps_r2_sun_lumscale_hemi);
                lighting.hemi_color[1] = std::max(0.0f, weather->hemi_color.y * 4.0f * ps_r2_sun_lumscale_hemi);
                lighting.hemi_color[2] = std::max(0.0f, weather->hemi_color.z * 4.0f * ps_r2_sun_lumscale_hemi);
                std::copy_n(&weather->fog_color.x, 3, lighting.fog_color);
                lighting.fog_near = weather->fog_near;
                lighting.fog_far = weather->fog_far;
                // CEnvDescriptorMixer already folds fog_density into the start and end distances.
                lighting.fog_density = !for_hud && weather->fog_far > weather->fog_near ? 1.0f : 0.0f;
                lighting.sky_blend = weather->weight;
            }
        }

        if (for_hud && g_pGameLevel)
        {
            if (CObject* view_entity = g_pGameLevel->CurrentViewEntity())
            {
                if (auto* ros = view_entity->ROS())
                    lighting.hemi_factor = std::clamp(ros->get_luminocity_hemi_cube()[2], 0.02f, 1.0f);
            }
        }

        struct ranked_light
        {
            float score = 0.0f;
            int src_world_idx = -1;
            vk::scene_dynamic_light light;
            vk::scene_local_shadow shadow;
        };
        std::vector<ranked_light> candidates;
        candidates.reserve(m_dynamic_lights.size() + (for_hud ? 0 : m_level_lights.size()));

        Fvector const& cam_pos = Device.vCameraPosition;
        Fvector const& cam_dir = Device.vCameraDirection;
        float const slight_fade = std::clamp(ps_r2_slight_fade, 0.2f, 1.0f);
        auto push_candidate = [&](vk::scene_dynamic_light dl, vk::scene_local_shadow shadow = {}, bool player_light = false, int src_world_idx = -1)
        {
            if (dl.range <= 0.1f)
                return;
            float const max_c = std::max({dl.color[0], dl.color[1], dl.color[2]});
            if (max_c <= 0.01f)
                return;
            float const dx = dl.position[0] - cam_pos.x;
            float const dy = dl.position[1] - cam_pos.y;
            float const dz = dl.position[2] - cam_pos.z;
            float const dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            float const max_dist = dl.range + 45.0f * slight_fade;
            if (dist > max_dist)
                return;
            float const fade_start = dl.range + 25.0f * slight_fade;
            if (dist > fade_start && max_dist > fade_start)
            {
                float const fade = std::clamp(1.0f - (dist - fade_start) / (max_dist - fade_start), 0.0f, 1.0f);
                dl.color[0] *= fade;
                dl.color[1] *= fade;
                dl.color[2] *= fade;
            }
            Fvector center{dl.position[0], dl.position[1], dl.position[2]};
            bool core_occluded = false;
            if (!for_hud)
            {
                if (!ViewBase.testSphere_dirty(center, dl.range + 0.5f))
                    return;
                if (m_level_loaded)
                {
                    if (dist > dl.range + 10.0f)
                    {
                        Fbox3 light_box;
                        light_box.set(center, center);
                        light_box.grow(dl.range + 0.5f);
                        if (!m_hom.visible(light_box))
                            return;
                    }
                    if (dist > 1.5f)
                    {
                        Fbox3 core_box;
                        core_box.set(center, center);
                        core_box.grow(0.65f);
                        core_occluded = !m_hom.visible(core_box);
                    }
                }
            }
            // Rank by volume-edge proximity + distance, strongly demoting bulb-occluded
            // lights (e.g. surface lamps above a basement ceiling) while keeping nearby
            // small-range lights (e.g. hearth embers) stable across sharp camera turns.
            float view_penalty = 0.0f;
            if (!for_hud && dist > 1e-3f)
            {
                float const cos_view = (dx * cam_dir.x + dy * cam_dir.y + dz * cam_dir.z) / dist;
                float const view_weight = (dist > dl.range + 2.0f) ? 0.45f : 0.08f;
                view_penalty = (1.0f - cos_view) * view_weight;
            }
            float const edge_dist = std::max(0.0f, dist - dl.range);
            float dim_penalty = 0.0f;
            if (!for_hud && !player_light && max_c < 0.30f && dist > dl.range + 2.0f)
                dim_penalty = (0.30f - max_c) * 20.0f;
            float const score = edge_dist * 0.55f + dist * 0.25f + view_penalty
                + dim_penalty
                + (core_occluded ? 15.0f : 0.0f)
                - (player_light ? 5.0f : 0.0f);
            candidates.push_back({score, src_world_idx, dl, shadow});
        };

        if (world_lighting)
        {
            // The first-person models receive world shadows from the same atlas as the scene.
            lighting.shadow_atlas_tex = world_lighting->shadow_atlas_tex;
            lighting.shadow_atlas_sampler = world_lighting->shadow_atlas_sampler;
            lighting.sun_shadow_params[3] = world_lighting->sun_shadow_params[3];
            for (size_t i = 0; i < world_lighting->dynamic_lights.size(); ++i)
            {
                vk::scene_local_shadow const shadow = (world_lighting->local_shadow_mask & (1u << i))
                    ? world_lighting->local_shadows[i]
                    : vk::scene_local_shadow{};
                push_candidate(world_lighting->dynamic_lights[i], shadow, false, static_cast<int>(i));
            }
        }

        for (vkLight* l : m_dynamic_lights)
        {
            if (!l || !l->get_active())
                continue;
            bool const hud_light = l->get_hud_mode();
            if ((!for_hud && hud_light) || (world_lighting && !hud_light))
                continue;
            if (l->get_type() == IRender_Light::DIRECT)
                continue;
            vk::scene_dynamic_light dl;
            auto const& pos = l->get_position();
            auto const& dir = l->get_rotation();
            auto const& col = l->get_color();
            dl.position[0] = pos.x; dl.position[1] = pos.y; dl.position[2] = pos.z;
            dl.direction[0] = dir.x; dl.direction[1] = dir.y; dl.direction[2] = dir.z;
            dl.color[0] = col.r; dl.color[1] = col.g; dl.color[2] = col.b;
            dl.range = l->get_range();
            dl.type = (l->get_type() == IRender_Light::SPOT) ? 2u : 1u;
            dl.cone_rad = l->get_cone();
            dl.virtual_size = l->get_virtual_size();
            dl.casts_shadow = l->casts_shadow();
            dl.shadow_ignore = l->shadow_ignore();
            push_candidate(dl, {}, l->is_playerlight());
        }

        if (!for_hud && ps_r2_ls_flags.test(R2FLAG_R1LIGHTS))
        {
            for (auto const& dl : m_level_lights)
                push_candidate(dl);
        }

        std::stable_sort(candidates.begin(), candidates.end(),
            [](ranked_light const& a, ranked_light const& b) { return a.score < b.score; });

        lighting.dynamic_lights.clear();
        size_t const keep = std::min<size_t>(candidates.size(), vk::k_max_scene_lights);
        lighting.dynamic_lights.reserve(keep);
        if (out_hud_world_map)
            out_hud_world_map->fill(-1);
        auto* static_model = !for_hud && m_level_loaded && g_pGameLevel
            ? g_pGameLevel->ObjectSpace.GetStaticModel() : nullptr;
        for (size_t i = 0; i < keep; ++i)
        {
            auto const& candidate = candidates[i];
            auto& light = lighting.dynamic_lights.emplace_back(candidate.light);
            if (out_hud_world_map)
                (*out_hud_world_map)[i] = static_cast<int8_t>(candidate.src_world_idx);
            if (static_model && !light.casts_shadow && has_floor_below_light(static_model, light, cam_pos.y))
                light.casts_shadow = true;
            if (candidate.shadow.tile_size != 0)
            {
                lighting.local_shadows[i] = candidate.shadow;
                lighting.local_shadow_mask |= 1u << i;
            }
        }
    }

    struct pending_wallmark_op
    {
        bool is_clear = false;
        xray::render::rhi::rhi_texture_handle tex = RHI_INVALID_HANDLE;
        std::string tex_name;
        float pos[3] = {};
        float normal[3] = {};
        float radius = 0.0f;
        float lifetime = 30.0f;
        float rotation = 0.0f;
    };

    void add_wallmark_impl(
        xray::render::rhi::rhi_texture_handle tex,
        char const* tex_name,
        const Fvector& P, float sz, CDB::TRI* pTri, Fvector* pVerts,
        float lifetime, float rotation)
    {
        auto& ctx = vk::vk_render_context::instance();
        if (!ctx.initialized || sz <= 0.0f)
            return;
        Fvector n{0.f, 1.f, 0.f};
        if (pTri && pVerts)
        {
            Fvector e1, e2;
            e1.sub(pVerts[pTri->verts[1]], pVerts[pTri->verts[0]]);
            e2.sub(pVerts[pTri->verts[2]], pVerts[pTri->verts[0]]);
            n.crossproduct(e1, e2);
            float const mag = n.magnitude();
            if (mag > EPS_S)
                n.div(mag);
            else
                n.set(0.f, 1.f, 0.f);
        }
        if (ctx.render_thread.is_running())
        {
            std::lock_guard<std::mutex> lock(m_pending_wallmarks_mutex);
            pending_wallmark_op op;
            op.is_clear = false;
            op.tex = tex;
            if (tex_name && tex_name[0])
                op.tex_name = tex_name;
            op.pos[0] = P.x; op.pos[1] = P.y; op.pos[2] = P.z;
            op.normal[0] = n.x; op.normal[1] = n.y; op.normal[2] = n.z;
            op.radius = sz;
            op.lifetime = lifetime;
            op.rotation = rotation;
            m_pending_wallmarks.push_back(std::move(op));
            return;
        }
        if (tex != RHI_INVALID_HANDLE)
        {
            VkImageView view = VK_NULL_HANDLE;
            VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (!ctx.backend.get_texture_vk(tex, view, layout))
                tex = RHI_INVALID_HANDLE;
        }
        if (tex == RHI_INVALID_HANDLE && tex_name && tex_name[0])
            tex = ctx.load_vfs_dds(tex_name).handle;
        float const pos_arr[3] = {P.x, P.y, P.z};
        float const nrm_arr[3] = {n.x, n.y, n.z};
        if (tex != RHI_INVALID_HANDLE)
        {
            float const white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            ctx.wallmarks.add_static_wallmark(pos_arr, nrm_arr, sz, white, tex, lifetime, rotation, true);
        }
        else
        {
            float const scorch[4] = {0.14f, 0.13f, 0.12f, 0.78f};
            ctx.wallmarks.add_static_wallmark(pos_arr, nrm_arr, sz, scorch, RHI_INVALID_HANDLE, lifetime, rotation, false);
        }
    }

    void drain_pending_wallmarks(vk::vk_render_context& ctx)
    {
        std::vector<pending_wallmark_op> ops;
        {
            std::lock_guard<std::mutex> lock(m_pending_wallmarks_mutex);
            if (m_pending_wallmarks.empty())
                return;
            ops.swap(m_pending_wallmarks);
        }
        for (auto const& op : ops)
        {
            if (op.is_clear)
            {
                ctx.wallmarks.clear();
                continue;
            }
            auto tex = op.tex;
            if (tex != RHI_INVALID_HANDLE)
            {
                VkImageView view = VK_NULL_HANDLE;
                VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
                if (!ctx.backend.get_texture_vk(tex, view, layout))
                    tex = RHI_INVALID_HANDLE;
            }
            if (tex == RHI_INVALID_HANDLE && !op.tex_name.empty())
                tex = ctx.load_vfs_dds(op.tex_name).handle;
            if (tex != RHI_INVALID_HANDLE)
            {
                float const white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                ctx.wallmarks.add_static_wallmark(op.pos, op.normal, op.radius, white, tex, op.lifetime, op.rotation, true);
            }
            else
            {
                float const scorch[4] = {0.14f, 0.13f, 0.12f, 0.78f};
                ctx.wallmarks.add_static_wallmark(op.pos, op.normal, op.radius, scorch, RHI_INVALID_HANDLE, op.lifetime, op.rotation, false);
            }
        }
    }

    static bool str_contains_ci(char const* haystack, char const* needle) noexcept
    {
        if (!haystack || !needle || !needle[0])
            return false;
        size_t const nlen = std::strlen(needle);
        for (char const* p = haystack; *p; ++p)
        {
            size_t i = 0;
            while (i < nlen && p[i]
                && std::tolower(static_cast<unsigned char>(p[i])) == std::tolower(static_cast<unsigned char>(needle[i])))
            {
                ++i;
            }
            if (i == nlen)
                return true;
        }
        return false;
    }

    struct snap_particle_batch
    {
        std::string tex_name;
        xray::render::rhi::rhi_texture_handle resolved_tex = RHI_INVALID_HANDLE;
        bool additive = false;
        bool is_distort = false;
        bool hud = false;
        std::vector<vk::scene_vertex> verts;
    };

    struct vk_render_frame_metrics
    {
        u64 frame_seq = 0;
        u32 w = 0;
        u32 h = 0;
        u32 msaa = 1;
        double gpu_ms = 0.0;
        double g[12] = {};
        double beg_ms = 0.0;
        double wf_ms = 0.0;
        double acq_ms = 0.0;
        double wi_ms = 0.0;
        double end_ms = 0.0;
        double rt_tot_ms = 0.0;
        double rt_prep_ms = 0.0;
        double rt_sun_ms = 0.0;
        double rt_loc_ms = 0.0;
        double rt_sec_ms = 0.0;
        double rt_ext_ms = 0.0;
        double rt_pp_ms = 0.0;
        double rt_hud_ms = 0.0;
        double rt_ui_ms = 0.0;
        double off_sh_ms = 0.0;
        vk::vk_game_scene::prep_profile prep_prof = {};
        vk::vk_game_scene::frame_counts counts = {};
        u32 shadow_casters = 0;
        u32 local_shadow_faces = 0;
        u32 workers = 0;
        u32 particle_draws = 0;
        u32 ui_draws = 0;
        uint64_t desc_written = 0;
        uint64_t sync_up = 0;
        uint64_t pre_up = 0;
        uint64_t caps = 0;
        uint64_t vka_live = 0;
        uint64_t vka_tot = 0;
        vk::vulkan_backend::swapchain_info sc = {};
        char merged_label[16] = {};
        bool use_taa = false;
    };

    struct vk_world_frame_snapshot
    {
        vk::vk_scene_snapshot scene;
        vk::vk_ui_command_list ui_list;
        vk::vk_ui_command_list pda_ui_list;
        bool has_pda_ui = false;
        float pda_params[4] = {0.0f, 0.0f, 1.0f, 0.0f};
        std::vector<vk::vk_ui3d_snapshot_batch> ui3d_batches;

        vk::scene_camera camera;
        vk::scene_lighting world_lighting;
        vk::scene_lighting hud_lighting;
        std::array<int8_t, vk::k_max_scene_lights> hud_to_world_light = {};
        float view_mat[16] = {};
        float proj_hud[16] = {};
        float proj_cam[16] = {};
        float grass_view[16] = {};
        float world_proj[16] = {};
        float grass_vp[16] = {};
        float inv_world_proj[16] = {};
        float inv_world_vp[16] = {};
        bool has_inv_proj = false;
        bool has_inv_vp = false;

        IRenderable const* actor_ignore = nullptr;
        std::vector<snap_particle_batch> particle_batches;
        u32 total_particles = 0;

        bool weather_valid = false;
        vk::weather_state ws = {};
        bool render_rain = false;
        bool render_flare = false;
        std::string flare_tex_name;
        float sun_radius = 0.075f;

        bool has_weather_exp = false;
        float l_weather = 0.30f;
        float tm_middlegray = 1.0f;
        float tm_low_lum = 0.05f;
        float tm_amount = 1.0f;
        float tm_adaptation = 1.0f;
        bool tonemap_enabled = true;

        bool clouds_update = false;
        std::vector<vk::scene_vertex> clouds_verts;
        std::vector<u16> clouds_indices;

        bool vol_lights_active = false;
        std::array<vk::vk_volumetric_light_item, 8> vol_items = {};
        vk::vk_volumetric_lights_params vol_vp = {};

        bool sunshafts_active = false;
        vk::vk_sunshafts_params ssp = {};

        bool smoke_active = false;
        std::array<vk::vk_volumetric_smoke_box, 8> smoke_boxes = {};
        u32 smoke_count = 0;

        bool mblur_enabled = false;
        float mblur_intensity = 0.0f;

        bool dof_active = false;
        vk::vk_dof_params dof = {};

        float bloom_threshold = 0.0f;
        float bloom_kernel_scale = 0.0f;
        float bloom_kernel_g = 0.0f;

        vk::vk_sss_params sss = {};
        vk::vk_r4_combine2_params c2 = {};

        u32 w = 1280;
        u32 h = 720;
        u32 frame_index = 0;
        float time_global = 0.0f;
        float time_delta = 0.0f;
        bool vsync = false;
        bool hdr10_on = false;
        int texture_lod = 0;
        float anisotropy = 8.0f;
        float mipbias = 0.0f;
        float geometry_lod = 1.0f;
        int opt_static = 0;
        int opt_dynamic = 0;
        bool opt_shadow_geom = false;
        u32 desired_msaa = 1;
        bool use_ssao = false;
        bool use_ao_blur = false;
        bool use_taa = false;
        bool use_soft_particles = false;
        bool sun_enabled = true;
        float sun_near = 20.0f;
        double off_sh_ms = 0.0;
        bool valid_world = false;

        void clear_world() noexcept
        {
            scene.clear();
            ui3d_batches.clear();
            world_lighting = {};
            hud_lighting = {};
            hud_to_world_light.fill(-1);
            particle_batches.clear();
            total_particles = 0;
            weather_valid = false;
            render_rain = false;
            render_flare = false;
            flare_tex_name.clear();
            clouds_update = false;
            clouds_verts.clear();
            clouds_indices.clear();
            vol_lights_active = false;
            sunshafts_active = false;
            smoke_active = false;
            smoke_count = 0;
            mblur_enabled = false;
            dof_active = false;
            valid_world = false;
        }

        void clear() noexcept
        {
            clear_world();
            ui_list.clear();
            pda_ui_list.clear();
            has_pda_ui = false;
            pda_params[0] = 0.0f;
            pda_params[1] = 0.0f;
            pda_params[2] = 1.0f;
            pda_params[3] = 0.0f;
        }
    };

    bool can_use_async_render() const noexcept
    {
        return !m_no_render_thread_cli
            && ps_r5_render_thread != 0
            && m_level_loaded
            && m_scene != nullptr
            && g_pGameLevel != nullptr
            && g_pGameLevel->bReady
            && g_pGamePersistent != nullptr
            && !g_pGamePersistent->OnRenderPPUI_query()
            && Device.dwPrecacheFrame == 0
            && !load_screen_renderer.b_registered
            && !Device.m_SecondViewport.IsSVPFrame()
            && g_loading_events.empty();
    }

    vk::vk_ui_command_list* acquire_async_ui_list() noexcept
    {
        auto& snap = m_snapshots[m_write_slot];
        snap.clear();
        return &snap.ui_list;
    }

    void abort_current_capture() noexcept
    {
        m_snapshots[m_write_slot].valid_world = false;
        m_was_async_prev_frame = false;
    }

    void dispatch_captured_snapshot()
    {
        auto& ctx = vk::vk_render_context::instance();
        u32 const slot = m_write_slot;
        m_write_slot ^= 1u;

        m_last_rt_wait_ms = ctx.render_thread.wait_idle();
        if (m_scene)
            m_scene->sync_uploaded_models_from_render_thread();

        double unused_wait = 0.0;
        try
        {
            ctx.render_thread.submit_frame([this, &ctx, slot]()
            {
                auto& snap = m_snapshots[slot];
                if (snap.valid_world)
                    execute_world_snapshot(snap, true);
                else
                    execute_ui_only_frame(ctx, snap.ui_list);
            }, &unused_wait);
        }
        catch (std::exception const& e)
        {
            Msg("! R5: Vulkan render error: %s", e.what());
            FlushLog();
        }
    }

    void execute_ui_only_frame(vk::vk_render_context& ctx, vk::vk_ui_command_list const& ui_list)
    {
        if (ui_list.draws.empty())
            return;
        if (!ctx.begin_frame())
            return;
        ctx.backend.begin_presentation_pass(false);
        ctx.ui.replay(ui_list);
        ctx.end_frame_and_present();
    }

    void capture_particles_to_snapshot(vk_world_frame_snapshot& snap, vk::scene_camera const& camera)
    {
        if (m_particle_visuals.empty() || !m_scene)
            return;

        Fvector fwd;
        fwd.sub(Fvector{camera.target[0], camera.target[1], camera.target[2]},
            Fvector{camera.position[0], camera.position[1], camera.position[2]});
        if (fwd.square_magnitude() < 1e-6f)
            fwd.set(0.f, 0.f, 1.f);
        else
            fwd.normalize();
        Fvector cam_up{camera.up[0], camera.up[1], camera.up[2]};
        Fvector right;
        right.crossproduct(cam_up, fwd);
        if (right.square_magnitude() < 1e-6f)
            right.set(1.f, 0.f, 0.f);
        else
            right.normalize();
        Fvector up;
        up.crossproduct(fwd, right);

        auto emit_effect = [&](PS::CParticleEffect* pe)
        {
            if (!pe || !pe->m_Def || !pe->m_Def->m_Flags.is(PS::CPEDef::dfSprite))
                return;
            PAPI::Particle* parts = nullptr;
            u32 p_cnt = 0;
            PAPI::ParticleManager()->GetParticles(pe->GetHandleEffect(), parts, p_cnt);
            if (!parts || p_cnt == 0)
                return;

            char const* tex_name = *pe->m_Def->m_TextureName ? *pe->m_Def->m_TextureName : "";
            char const* sh_name = *pe->m_Def->m_ShaderName ? *pe->m_Def->m_ShaderName : "";
            if (!tex_name[0])
                return;
            bool const is_distort = str_contains_ci(sh_name, "distort") || str_contains_ci(tex_name, "pfx_dist");
            bool const additive = !is_distort && (str_contains_ci(sh_name, "add") || str_contains_ci(sh_name, "light"));

            // A first-person shot and an NPC shot can share the same atlas.
            bool const hud = pe->GetHudMode() != FALSE;
            auto it = std::find_if(snap.particle_batches.begin(), snap.particle_batches.end(),
                [&](snap_particle_batch const& b)
                {
                    return b.hud == hud && b.is_distort == is_distort && b.additive == additive && b.tex_name == tex_name;
                });
            if (it == snap.particle_batches.end())
            {
                snap.particle_batches.push_back({tex_name, RHI_INVALID_HANDLE, additive, is_distort, hud, {}});
                it = std::prev(snap.particle_batches.end());
            }
            std::vector<vk::scene_vertex>* out_verts = &it->verts;

            bool const has_xform = pe->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM);
            bool const framed = pe->m_Def->m_Flags.is(PS::CPEDef::dfFramed);
            out_verts->reserve(out_verts->size() + size_t(p_cnt) * 6u);
            for (u32 i = 0; i < p_cnt; ++i)
            {
                auto const& m = parts[i];
                Fvector p{m.pos.x, m.pos.y, m.pos.z};
                if (has_xform)
                    pe->m_XFORM.transform_tiny(p);

                Fvector2 lt{0.f, 0.f}, rb{1.f, 1.f};
                if (framed)
                    pe->m_Def->m_Frame.CalculateTC(iFloor(float(m.frame) / 255.f), lt, rb);

                float const hx = m.size.x * 0.5f;
                float const hy = m.size.y * 0.5f;
                float const sa = std::sin(m.rot.x);
                float const ca = std::cos(m.rot.x);

                Fvector rx_v, ry_v;
                rx_v.mad(Fvector().mul(right, ca), up, sa).mul(hx);
                ry_v.mad(Fvector().mul(up, ca), right, -sa).mul(hy);

                auto mk = [&](float sx, float sy, float u, float v)
                {
                    vk::scene_vertex sv{};
                    sv.pos[0] = p.x + rx_v.x * sx + ry_v.x * sy;
                    sv.pos[1] = p.y + rx_v.y * sx + ry_v.y * sy;
                    sv.pos[2] = p.z + rx_v.z * sx + ry_v.z * sy;
                    sv.uv[0] = u;
                    sv.uv[1] = v;
                    sv.color[0] = std::clamp(m.colorR, 0.f, 2.f);
                    sv.color[1] = std::clamp(m.colorG, 0.f, 2.f);
                    sv.color[2] = std::clamp(m.colorB, 0.f, 2.f);
                    sv.color[3] = std::clamp(m.colorA, 0.f, 1.f);
                    return sv;
                };

                vk::scene_vertex const tl = mk(-1.f, +1.f, lt.x, lt.y);
                vk::scene_vertex const tr = mk(+1.f, +1.f, rb.x, lt.y);
                vk::scene_vertex const br = mk(+1.f, -1.f, rb.x, rb.y);
                vk::scene_vertex const bl = mk(-1.f, -1.f, lt.x, rb.y);
                out_verts->push_back(tl); out_verts->push_back(tr); out_verts->push_back(br);
                out_verts->push_back(tl); out_verts->push_back(br); out_verts->push_back(bl);
            }
            snap.total_particles += p_cnt;
        };

        xr_vector<iRender_Visual*> children;
        for (iRender_Visual* vis : m_particle_visuals)
        {
            if (!vis)
                continue;
            if (vis->Type == MT_PARTICLE_EFFECT)
            {
                emit_effect(static_cast<PS::CParticleEffect*>(vis));
            }
            else if (vis->Type == MT_PARTICLE_GROUP)
            {
                auto* pg = static_cast<PS::CParticleGroup*>(vis);
                for (auto& item : pg->items)
                {
                    children.clear();
                    item.GetVisuals(children);
                    for (iRender_Visual* child : children)
                    {
                        if (child && child->Type == MT_PARTICLE_EFFECT)
                            emit_effect(static_cast<PS::CParticleEffect*>(child));
                    }
                }
            }
        }
    }

    void capture_weather_to_snapshot(vk_world_frame_snapshot& snap, CEnvDescriptorMixer const* weather)
    {
        if (!weather || !m_scene || !g_pGameLevel)
            return;

        snap.weather_valid = true;
        snap.ws.rain_density = weather->rain_density;
        snap.ws.wind_velocity[0] = std::cos(weather->wind_direction) * weather->wind_velocity;
        snap.ws.wind_velocity[2] = std::sin(weather->wind_direction) * weather->wind_velocity;
        std::copy_n(&weather->sun_dir.x, 3, snap.ws.sun_direction);
        std::copy_n(&weather->sun_color.x, 3, snap.ws.sun_color);

        CDB::MODEL* static_model = g_pGameLevel->ObjectSpace.GetStaticModel();
        if (snap.ws.rain_density > 0.02f)
        {
            bool under_roof = false;
            if (static_model)
            {
                m_grass_xrc.ray_options(CDB::OPT_ONLYFIRST);
                Fvector const org{snap.camera.position[0], snap.camera.position[1] + 0.5f, snap.camera.position[2]};
                Fvector const up{0.f, 1.f, 0.f};
                m_grass_xrc.ray_query(static_model, org, up, 25.0f);
                for (u32 hit = 0; hit < m_grass_xrc.r_count(); ++hit)
                {
                    if (!GMLib.GetMaterialByIdx(m_grass_xrc.r_begin()[hit].material)->Flags.test(SGameMtl::flPassable))
                    {
                        under_roof = true;
                        break;
                    }
                }
            }
            snap.render_rain = !under_roof;
        }

        float const sun_luma = std::max({snap.ws.sun_color[0], snap.ws.sun_color[1], snap.ws.sun_color[2]});
        if (ps_r2_anomaly_flags.test(R2_AN_FLAG_FLARES) && snap.ws.sun_direction[1] < -0.04f && sun_luma > 0.15f)
        {
            bool sun_blocked = false;
            if (static_model)
            {
                Fvector dir{-snap.ws.sun_direction[0], -snap.ws.sun_direction[1], -snap.ws.sun_direction[2]};
                if (dir.square_magnitude() > 1e-6f)
                {
                    dir.normalize();
                    m_grass_xrc.ray_options(CDB::OPT_ONLYFIRST);
                    Fvector const org{snap.camera.position[0], snap.camera.position[1], snap.camera.position[2]};
                    m_grass_xrc.ray_query(static_model, org, dir, 200.0f);
                    for (u32 hit = 0; hit < m_grass_xrc.r_count(); ++hit)
                    {
                        if (!GMLib.GetMaterialByIdx(m_grass_xrc.r_begin()[hit].material)->Flags.test(SGameMtl::flPassable))
                        {
                            sun_blocked = true;
                            break;
                        }
                    }
                }
            }
            if (!sun_blocked)
            {
                snap.render_flare = true;
                snap.sun_radius = 0.075f;
                CLensFlareDescriptor const* lf = (g_pGamePersistent && g_pGamePersistent->Environment().eff_LensFlare)
                    ? g_pGamePersistent->Environment().eff_LensFlare->CurrentDescriptor()
                    : nullptr;
                if (lf && lf->m_Flags.is(CLensFlareDescriptor::flSource) && lf->m_Source.texture.size())
                {
                    snap.flare_tex_name = *lf->m_Source.texture;
                    if (lf->m_Source.fRadius > 0.0f)
                        snap.sun_radius = std::clamp(lf->m_Source.fRadius * 0.35f, 0.055f, 0.10f);
                }
            }
        }
    }

    void capture_world_snapshot(vk_world_frame_snapshot& snap)
    {
        auto& ctx = vk::vk_render_context::instance();
        snap.clear_world();
        snap.valid_world = true;

        snap.vsync = (psDeviceFlags.test(rsVSync) != 0);
        snap.hdr10_on = (ps_r4_hdr10_on != 0);
        snap.texture_lod = psTextureLOD;
        snap.anisotropy = static_cast<float>(ps_r__tf_Anisotropic);
        snap.mipbias = ps_r__tf_Mipbias;
        snap.geometry_lod = ps_r__LOD;
        snap.opt_static = opt_static;
        snap.opt_dynamic = opt_dynamic;
        snap.opt_shadow_geom = (psDeviceFlags2.test(rsOptShadowGeom) != 0);
        snap.desired_msaa = (ps_r3_msaa == 1) ? 2u : (ps_r3_msaa == 2) ? 4u : (ps_r3_msaa >= 3) ? 8u : 1u;
        snap.w = std::max(1u, ctx.committed_width.load(std::memory_order_acquire));
        snap.h = std::max(1u, ctx.committed_height.load(std::memory_order_acquire));
        snap.frame_index = Device.dwFrame;
        snap.time_global = Device.fTimeGlobal;
        snap.time_delta = Device.fTimeDelta;
        snap.use_ssao = (ps_r_ssao != 0 && ps_r_ssao_mode != 0);
        snap.use_ao_blur = snap.use_ssao && (ps_r_ssao_mode == 4u || ps_r2_ls_flags_ext.test(R2FLAGEXT_SSAO_BLUR) != 0);
        snap.use_taa = (ps_r2_ls_flags.test(R2FLAG_AA) != 0);
        snap.use_soft_particles = (ps_r2_ls_flags.test(R2FLAG_SOFT_PARTICLES) != 0);
        snap.sun_enabled = (ps_r2_ls_flags.test(R2FLAG_SUN) != 0);
        snap.sun_near = ps_r2_sun_near;

        auto const& environment = g_pGamePersistent->Environment();
        auto const* weather = environment.CurrentEnv;
        auto const* sky0 = environment.Current[0] ? *environment.Current[0]->sky_texture_name : nullptr;
        auto const* sky1 = environment.Current[1] ? *environment.Current[1]->sky_texture_name : nullptr;
        auto const* env0 = environment.Current[0] ? *environment.Current[0]->sky_texture_env_name : nullptr;
        auto const* env1 = environment.Current[1] ? *environment.Current[1]->sky_texture_env_name : nullptr;
        auto const* clouds0 = environment.Current[0] ? *environment.Current[0]->clouds_texture_name : nullptr;
        auto const* clouds1 = environment.Current[1] ? *environment.Current[1]->clouds_texture_name : nullptr;

        auto const& cverts = environment.clouds_verts();
        auto const& cinds = environment.clouds_indices();
        if (!cverts.empty() && !cinds.empty()
            && (m_capture_clouds_vert_count != cverts.size() || m_capture_clouds_index_count != cinds.size()))
        {
            snap.clouds_update = true;
            snap.clouds_verts.resize(cverts.size());
            for (size_t i = 0; i < cverts.size(); ++i)
            {
                snap.clouds_verts[i].pos[0] = cverts[i].x;
                snap.clouds_verts[i].pos[1] = cverts[i].y;
                snap.clouds_verts[i].pos[2] = cverts[i].z;
            }
            snap.clouds_indices.assign(cinds.begin(), cinds.end());
            m_capture_clouds_vert_count = static_cast<u32>(cverts.size());
            m_capture_clouds_index_count = static_cast<u32>(cinds.size());
        }

        Fvector const target = Fvector().add(Device.vCameraPosition, Device.vCameraDirection);
        std::copy_n(&Device.vCameraPosition.x, 3, snap.camera.position);
        std::copy_n(&target.x, 3, snap.camera.target);
        std::copy_n(&Device.vCameraTop.x, 3, snap.camera.up);
        snap.camera.aspect = std::abs(Device.mProject._22 / std::max(1e-4f, std::abs(Device.mProject._11)));
        snap.camera.fov_y_rad = 2.0f * std::atan(1.0f / std::max(1e-4f, std::abs(Device.mProject._22)));
        float const proj_near = (std::abs(Device.mProject._33) > 1e-4f)
            ? (-Device.mProject._43 / Device.mProject._33)
            : VIEWPORT_NEAR;
        snap.camera.near_plane = (std::isfinite(proj_near) && proj_near > 1e-3f) ? proj_near : VIEWPORT_NEAR;
        if (weather)
            snap.camera.far_plane = weather->far_plane;

        float const cam_dir[3]{Device.vCameraDirection.x, Device.vCameraDirection.y, Device.vCameraDirection.z};

        update_adaptive_exposure_inputs(weather, snap.has_weather_exp, snap.l_weather);
        snap.tm_middlegray = ps_r2_tonemap_middlegray;
        snap.tm_low_lum = ps_r2_tonemap_low_lum;
        snap.tm_amount = ps_r2_tonemap_amount;
        snap.tm_adaptation = ps_r2_tonemap_adaptation;
        snap.tonemap_enabled = (ps_r2_ls_flags.test(R2FLAG_TONEMAP) != 0);

        fill_scene_lighting(snap.world_lighting, false);
        snap.world_lighting.enable_soft_water = (ps_r2_ls_flags.test(R2FLAG_SOFT_WATER) != 0);
        snap.world_lighting.enable_tessellation = (ps_r2_ls_flags_ext.test(R2FLAGEXT_ENABLE_TESSELLATION) != 0);
        fill_scene_lighting(snap.hud_lighting, true, &snap.world_lighting, &snap.hud_to_world_light);

        to_vk_matrix(Device.mView, snap.view_mat);
        to_vk_projection(Device.mProjectHud._11 != 0.f ? Device.mProjectHud : Device.mProject, snap.proj_hud);
        to_vk_projection(Device.mProject, snap.proj_cam);

        vk::vk_scene_renderer::set_look_at_lh_vk(snap.grass_view, snap.camera.position, snap.camera.target, snap.camera.up);
        vk::vk_scene_renderer::apply_camera_projection(snap.camera, snap.world_proj);
        vk::vk_taa_renderer::mul_mat4(snap.world_proj, snap.grass_view, snap.grass_vp);
        snap.has_inv_proj = vk::vk_taa_renderer::invert_mat4(snap.world_proj, snap.inv_world_proj);
        snap.has_inv_vp = vk::vk_taa_renderer::invert_mat4(snap.grass_vp, snap.inv_world_vp);

        float const wind_strength = weather ? std::clamp(weather->wind_velocity * 0.08f, 0.1f, 1.2f) : 0.25f;
        vk::vk_game_scene::grass_snap_fn snap_y;
        if (CDB::MODEL* static_model = g_pGameLevel->ObjectSpace.GetStaticModel())
        {
            snap_y = [static_model](float x, float z, float y_base, float y_height, float& out_y) -> bool
            {
                thread_local xrXRC tls_grass_xrc;
                tls_grass_xrc.ray_options(CDB::OPT_CULL);
                constexpr float margin = 0.21f;
                Fvector const org{x, y_base + y_height + margin, z};
                Fvector const dir{0.f, -1.f, 0.f};
                float const range = y_height + 2.0f * margin;
                tls_grass_xrc.ray_query(static_model, org, dir, range);
                float nearest = range;
                for (u32 hit = 0; hit < tls_grass_xrc.r_count(); ++hit)
                {
                    auto const& result = tls_grass_xrc.r_begin()[hit];
                    if (result.range < nearest && !GMLib.GetMaterialByIdx(result.material)->Flags.test(SGameMtl::flPassable))
                        nearest = result.range;
                }
                out_y = org.y - nearest;
                return nearest < range;
            };
        }

        vk::vk_game_scene::occ_visible_fn occ_visible = [&](float const mn[3], float const mx[3]) -> bool
        {
            Fbox box;
            box.min.set(mn[0], mn[1], mn[2]);
            box.max.set(mx[0], mx[1], mx[2]);
            box.grow(0.15f);
            return m_hom.visible(box) != FALSE;
        };

        auto const t_off0 = std::chrono::steady_clock::now();
        snap.actor_ignore = ps_actor_shadow_flags.test(RFLAG_ACTOR_SHADOW)
            ? nullptr
            : (g_pGameLevel ? g_pGameLevel->CurrentViewEntity() : nullptr);
        collect_off_frustum_shadow_casters(snap.world_lighting, snap.camera, snap.sun_near, snap.sun_enabled, snap.actor_ignore);
        snap.off_sh_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_off0).count();

        m_hom.MT_SYNC();
        m_scene->capture_scene_snapshot(snap.scene, ViewBase, sky0, sky1, snap.camera.position, snap.time_global,
            wind_strength, snap_y, ps_current_detail_density, ps_current_detail_height,
            env0, env1, clouds0, clouds1, occ_visible, snap.grass_vp, static_cast<float>(ps_r__detail_radius), opt_static);
        // Precache rotates the view. Include the first frame with the restored player camera too.
        bool const precaching = Device.dwPrecacheFrame != 0;
        snap.scene.require_world_models = precaching || m_first_gameplay_frame;
        m_first_gameplay_frame = precaching;

        capture_particles_to_snapshot(snap, snap.camera);
        capture_weather_to_snapshot(snap, weather);

        // Postprocess params
        snap.sss.ssao_quality = std::clamp<u32>(ps_r_ssao, 1u, 3u);
        snap.sss.ssao_mode = std::clamp<u32>(ps_r_ssao_mode, 1u, 4u);
        snap.sss.ao_strength = (snap.sss.ssao_mode == 4u) ? 0.52f : 0.42f;
        snap.sss.frame_index = snap.use_taa ? snap.frame_index : 0u;
        snap.sss.wetness = (weather && ps_r2_ls_flags.test(R3FLAG_DYN_WET_SURF))
            ? std::clamp(weather->m_fWetSurfaces * 0.35f, 0.0f, 0.35f)
            : 0.0f;
        snap.sss.puddle_level = 0.0f;
        snap.sss.ssr_intensity = 0.0f;
        if (snap.world_lighting.fog_density > 0.0f && snap.world_lighting.fog_far > snap.world_lighting.fog_near)
        {
            snap.sss.fog_near = snap.world_lighting.fog_near;
            snap.sss.fog_far = snap.world_lighting.fog_far;
        }
        if (snap.has_inv_proj)
            std::copy_n(snap.inv_world_proj, 16, snap.sss.inv_projection);

        if (snap.has_inv_vp && ps_r2_ls_flags.test(R2FLAG_VOLUMETRIC_LIGHTS))
        {
            struct cand_light
            {
                float dist2;
                vk::vk_volumetric_light_item item;
            };
            std::vector<cand_light> cands;
            for (vkLight* l : m_dynamic_lights)
            {
                if (!l || !l->get_active() || l->get_hud_mode() || !l->is_volumetric())
                    continue;
                if (l->get_type() != IRender_Light::SPOT && l->get_type() != IRender_Light::POINT)
                    continue;
                float const range = l->get_range();
                if (range <= 0.1f)
                    continue;
                Fvector const& p = l->get_position();
                float const dx = p.x - snap.camera.position[0];
                float const dy = p.y - snap.camera.position[1];
                float const dz = p.z - snap.camera.position[2];
                float const d2 = dx * dx + dy * dy + dz * dz;
                float const max_d = range + 45.0f;
                if (d2 > max_d * max_d)
                    continue;

                vk::vk_volumetric_light_item item{};
                item.position[0] = p.x; item.position[1] = p.y; item.position[2] = p.z;
                item.range = range;
                Fcolor const& c = l->get_color();
                item.color[0] = std::max(0.0f, c.r);
                item.color[1] = std::max(0.0f, c.g);
                item.color[2] = std::max(0.0f, c.b);
                item.type = (l->get_type() == IRender_Light::SPOT) ? 2u : 1u;
                Fvector dir = l->get_rotation();
                if (dir.square_magnitude() > 1e-6f)
                    dir.normalize();
                else
                    dir.set(0.0f, -1.0f, 0.0f);
                item.direction[0] = dir.x; item.direction[1] = dir.y; item.direction[2] = dir.z;
                item.cos_half_cone = std::cos(std::clamp(l->get_cone() * 0.5f, 0.05f, 1.5f));
                item.intensity = std::clamp(l->volumetric_intensity(), 0.05f, 4.0f);
                item.distance_scale = std::clamp(l->volumetric_distance(), 0.2f, 2.0f);
                item.quality = std::clamp(l->volumetric_quality(), 0.1f, 1.0f);
                cands.push_back({d2, item});
            }
            if (!cands.empty())
            {
                std::sort(cands.begin(), cands.end(),
                    [](cand_light const& a, cand_light const& b) { return a.dist2 < b.dist2; });
                u32 const n = std::min<u32>(static_cast<u32>(cands.size()), 8u);
                for (u32 i = 0; i < n; ++i)
                    snap.vol_items[i] = cands[i].item;
                std::copy_n(snap.inv_world_vp, 16, snap.vol_vp.inv_view_proj);
                std::copy_n(snap.camera.position, 3, snap.vol_vp.camera_pos);
                snap.vol_vp.global_intensity = std::clamp(ps_ssfx_volumetric.y, 0.1f, 4.0f);
                snap.vol_vp.fog_far = snap.world_lighting.fog_far;
                snap.vol_vp.light_count = n;
                snap.vol_lights_active = true;
            }
        }

        if (snap.has_inv_proj && snap.sun_enabled && weather && ps_sunshafts_mode != 0 && ps_r_sun_shafts != 0
            && weather->m_fSunShaftsIntensity > 0.001f && weather->sun_dir.y < -0.02f)
        {
            float const sx = snap.camera.position[0] - weather->sun_dir.x * 500.0f;
            float const sy = snap.camera.position[1] - weather->sun_dir.y * 500.0f;
            float const sz = snap.camera.position[2] - weather->sun_dir.z * 500.0f;
            float const cx = snap.grass_vp[0] * sx + snap.grass_vp[1] * sy + snap.grass_vp[2] * sz + snap.grass_vp[3];
            float const cy = snap.grass_vp[4] * sx + snap.grass_vp[5] * sy + snap.grass_vp[6] * sz + snap.grass_vp[7];
            float const cw = snap.grass_vp[12] * sx + snap.grass_vp[13] * sy + snap.grass_vp[14] * sz + snap.grass_vp[15];
            float const view_dot = -(cam_dir[0] * weather->sun_dir.x + cam_dir[1] * weather->sun_dir.y + cam_dir[2] * weather->sun_dir.z);
            float const vis = (cw > 0.001f) ? std::clamp((view_dot - 0.05f) / 0.45f, 0.0f, 1.0f) : 0.0f;
            if (vis > 0.001f)
            {
                snap.ssp.sun_screen_uv[0] = (cx / cw) * 0.5f + 0.5f;
                snap.ssp.sun_screen_uv[1] = (cy / cw) * 0.5f + 0.5f;
                snap.ssp.sun_visibility = vis;
                snap.ssp.sun_color[0] = weather->sun_color.x;
                snap.ssp.sun_color[1] = weather->sun_color.y;
                snap.ssp.sun_color[2] = weather->sun_color.z;
                snap.ssp.intensity = weather->m_fSunShaftsIntensity;
                snap.ssp.length = ps_r2_ss_sunshafts_length;
                snap.ssp.radius = ps_r2_ss_sunshafts_radius;
                snap.ssp.mode = ps_sunshafts_mode;
                snap.ssp.quality = std::clamp<u32>(ps_r_sun_shafts, 1u, 3u);
                std::copy_n(snap.inv_world_proj, 16, snap.ssp.inv_projection);
                snap.sunshafts_active = true;
            }
        }

        if (snap.has_inv_vp && ps_r2_ls_flags.test(R3FLAG_VOLUMETRIC_SMOKE) && !m_fog_volumes.empty())
        {
            struct cand_box { float dist2; vk::vk_volumetric_smoke_box box; };
            std::vector<cand_box> cands;
            for (auto const& b : m_fog_volumes)
            {
                float const dx = b.center[0] - snap.camera.position[0];
                float const dy = b.center[1] - snap.camera.position[1];
                float const dz = b.center[2] - snap.camera.position[2];
                float const d2 = dx * dx + dy * dy + dz * dz;
                float const max_d = b.radius + 90.0f;
                if (d2 <= max_d * max_d)
                    cands.push_back({d2, b});
            }
            if (!cands.empty())
            {
                std::sort(cands.begin(), cands.end(),
                    [](cand_box const& a, cand_box const& b) { return a.dist2 < b.dist2; });
                snap.smoke_count = std::min<u32>(static_cast<u32>(cands.size()), 8u);
                for (u32 i = 0; i < snap.smoke_count; ++i)
                    snap.smoke_boxes[i] = cands[i].box;
                snap.smoke_active = true;
            }
        }

        snap.mblur_enabled = (snap.has_inv_vp && ps_r2_anomaly_flags.test(R2_AN_FLAG_MBLUR) && ps_r2_mblur > 0.001f);
        snap.mblur_intensity = std::clamp(ps_r2_mblur, 0.0f, 1.0f);

        if (snap.has_inv_proj && ps_r2_ls_flags.test(R2FLAG_DOF) && ps_r2_dof_kernel_size > 0.01f)
        {
            Fvector3 dof = ps_r2_dof;
            if (g_pGamePersistent)
                g_pGamePersistent->GetCurrentDof(dof);
            bool const dof_effectively_idle =
                (ps_r2_dof_kernel_size <= 0.35f && dof.x <= 0.0f && dof.y <= 0.01f && dof.z >= 400.0f);
            if (!dof_effectively_idle)
            {
                snap.dof.near_dist = dof.x;
                snap.dof.focus_dist = dof.y;
                snap.dof.far_dist = dof.z;
                snap.dof.sky_dist = ps_r2_dof_sky;
                snap.dof.kernel_radius = std::clamp(ps_r2_dof_kernel_size, 0.0f, 2.0f);
                std::copy_n(snap.inv_world_proj, 16, snap.dof.inv_projection);
                snap.dof_active = true;
            }
        }

        snap.bloom_threshold = ps_r2_ls_bloom_threshold;
        snap.bloom_kernel_scale = ps_r2_ls_bloom_kernel_scale;
        snap.bloom_kernel_g = ps_r2_ls_bloom_kernel_g;

        snap.c2.img_exposure = ps_r2_img_exposure;
        snap.c2.img_gamma = ps_r2_img_gamma;
        snap.c2.img_saturation = ps_r2_img_saturation;
        snap.c2.img_cg[0] = ps_r2_img_cg.x;
        snap.c2.img_cg[1] = ps_r2_img_cg.y;
        snap.c2.img_cg[2] = ps_r2_img_cg.z;
        snap.c2.bloom_scale = 1.0f;
        snap.c2.apply_ppe = m_target.need_pp();
        if (snap.c2.apply_ppe)
            snap.c2.ppe = m_target.build_ppe_params(snap.time_global);
        snap.c2.apply_edge_aa = (!snap.use_taa && ps_smaa_quality > 0);
        snap.c2.edge_aa_quality = ps_smaa_quality;
        snap.c2.hdr10_enabled = snap.hdr10_on;
        snap.c2.hdr10_tonemapper = ps_r4_hdr10_tonemapper;
        snap.c2.hdr10_colorspace = ps_r4_hdr10_colorspace;
        snap.c2.hdr10_whitepoint_nits = ps_r4_hdr10_whitepoint_nits;
        snap.c2.hdr10_exposure = ps_r4_hdr10_exposure;
        snap.c2.hdr10_contrast = ps_r4_hdr10_contrast;
        snap.c2.hdr10_contrast_midgray = ps_r4_hdr10_contrast_middle_gray;
        snap.c2.hdr10_saturation = ps_r4_hdr10_saturation;
        snap.c2.hdr10_brightness = ps_r4_hdr10_brightness;
        snap.c2.hdr10_gamma = ps_r4_hdr10_gamma;
    }

    u32 render_particle_batches(vk_world_frame_snapshot const& snap, vk::scene_camera const& hud_camera,
        bool use_soft, u32 viewport_w, u32 viewport_h)
    {
        if (snap.particle_batches.empty() || !m_scene)
            return 0;
        auto& ctx = vk::vk_render_context::instance();

        if (use_soft && m_scene_rt.depth_handle() != RHI_INVALID_HANDLE)
        {
            float world_proj[16], hud_proj[16];
            vk::vk_scene_renderer::apply_camera_projection(snap.camera, world_proj);
            vk::vk_scene_renderer::apply_camera_projection(hud_camera, hud_proj);
            constexpr size_t k_max_quads_per_draw = 16000;
            std::vector<vk::vk_soft_particle_vertex> soft_verts;
            std::vector<u16> soft_indices;
            vk::vk_soft_particle_params sp;
            sp.near_plane = snap.camera.near_plane;
            sp.far_plane = snap.camera.far_plane;
            sp.softness_distance = 0.65f;
            sp.perspective = true;
            for (auto const& b : snap.particle_batches)
            {
                if (b.is_distort || b.verts.size() < 6 || b.resolved_tex == RHI_INVALID_HANDLE)
                    continue;
                sp.blend = b.additive ? vk::vk_soft_particle_blend::additive : vk::vk_soft_particle_blend::alpha;
                size_t const quad_count = b.verts.size() / 6;
                for (size_t base_q = 0; base_q < quad_count; base_q += k_max_quads_per_draw)
                {
                    size_t const chunk_q = std::min(k_max_quads_per_draw, quad_count - base_q);
                    soft_verts.clear();
                    soft_indices.clear();
                    soft_verts.reserve(chunk_q * 4);
                    soft_indices.reserve(chunk_q * 6);
                    for (size_t q = 0; q < chunk_q; ++q)
                    {
                        auto const* src = &b.verts[(base_q + q) * 6];
                        u16 const v0 = static_cast<u16>(soft_verts.size());
                        for (size_t k : {size_t(0), size_t(1), size_t(2), size_t(5)})
                        {
                            vk::vk_soft_particle_vertex sv{};
                            std::copy_n(src[k].pos, 3, sv.pos);
                            std::copy_n(src[k].color, 4, sv.color);
                            std::copy_n(src[k].uv, 2, sv.uv);
                            soft_verts.push_back(sv);
                        }
                        soft_indices.push_back(v0);
                        soft_indices.push_back(static_cast<u16>(v0 + 1));
                        soft_indices.push_back(static_cast<u16>(v0 + 2));
                        soft_indices.push_back(v0);
                        soft_indices.push_back(static_cast<u16>(v0 + 2));
                        soft_indices.push_back(static_cast<u16>(v0 + 3));
                    }
                    ctx.soft_particles.draw(soft_verts, soft_indices, snap.grass_view, b.hud ? hud_proj : world_proj,
                        b.resolved_tex, m_scene_rt.depth_handle(), sp, viewport_w, viewport_h);
                }
            }
        }
        else
        {
            for (auto const& b : snap.particle_batches)
            {
                if (!b.is_distort && !b.verts.empty() && b.resolved_tex != RHI_INVALID_HANDLE)
                    ctx.effects.draw_3d_quads(b.hud ? hud_camera : snap.camera, b.verts.data(), b.verts.size(), b.resolved_tex, b.additive);
            }
        }
        return snap.total_particles;
    }

    void execute_world_snapshot(vk_world_frame_snapshot& snap, bool manage_frame_lifecycle)
    {
        auto& ctx = vk::vk_render_context::instance();
        using clk = std::chrono::steady_clock;
        auto const ms = [](clk::time_point a, clk::time_point b) noexcept -> double
        {
            return std::chrono::duration<double, std::milli>(b - a).count();
        };

        if (manage_frame_lifecycle && !ctx.begin_frame())
            return;
        if (!ctx.initialized || !ctx.in_frame.load(std::memory_order_acquire))
            return;

        auto const t_start = clk::now();
        ctx.backend.set_vsync(snap.vsync);
        ctx.backend.set_hdr10_enabled(snap.hdr10_on);
        ctx.textures.set_texture_lod(snap.texture_lod);

        drain_pending_wallmarks(ctx);
        ctx.wallmarks.step(snap.time_delta);

        if (snap.clouds_update && !snap.clouds_verts.empty() && !snap.clouds_indices.empty())
        {
            if (m_clouds_vb != RHI_INVALID_HANDLE)
                ctx.backend.destroy_buffer(m_clouds_vb);
            if (m_clouds_ib != RHI_INVALID_HANDLE)
                ctx.backend.destroy_buffer(m_clouds_ib);
            m_clouds_vb = ctx.backend.create_buffer(xray::render::rhi::buffer_type::vertex,
                snap.clouds_verts.size() * sizeof(vk::scene_vertex), snap.clouds_verts.data());
            m_clouds_ib = ctx.backend.create_buffer(xray::render::rhi::buffer_type::index,
                snap.clouds_indices.size() * sizeof(u16), snap.clouds_indices.data());
            m_clouds_vert_count = static_cast<u32>(snap.clouds_verts.size());
            m_clouds_index_count = static_cast<u32>(snap.clouds_indices.size());
        }
        snap.world_lighting.clouds_vb = m_clouds_vb;
        snap.world_lighting.clouds_ib = m_clouds_ib;
        snap.world_lighting.clouds_index_count = m_clouds_index_count;
        snap.hud_lighting.clouds_vb = m_clouds_vb;
        snap.hud_lighting.clouds_ib = m_clouds_ib;
        snap.hud_lighting.clouds_index_count = m_clouds_index_count;

        ctx.textures.set_scene_filtering(snap.anisotropy, snap.mipbias);
        ctx.scene.set_geometry_lod(snap.geometry_lod);
        ctx.scene.set_optimize_flags(snap.opt_static, snap.opt_dynamic, snap.opt_shadow_geom);
        m_scene->set_optimize_static(snap.opt_static);

        m_scene->prepare_frame_from_snapshot(snap.scene);

        bool has_distort_particles = false;
        bool has_normal_particles = false;
        for (auto& b : snap.particle_batches)
        {
            if (!b.tex_name.empty())
                b.resolved_tex = m_scene->load_texture(b.tex_name.c_str()).handle;
            if (b.resolved_tex != RHI_INVALID_HANDLE && !b.verts.empty())
            {
                if (b.is_distort)
                    has_distort_particles = true;
                else
                    has_normal_particles = true;
            }
        }
        xray::render::rhi::rhi_texture_handle rain_tex = RHI_INVALID_HANDLE;
        xray::render::rhi::rhi_texture_handle flare_tex = RHI_INVALID_HANDLE;
        if (snap.weather_valid)
        {
            if (snap.render_rain)
                rain_tex = m_scene->load_texture("fx\\fx_rain").handle;
            if (snap.render_flare)
            {
                if (!snap.flare_tex_name.empty())
                    flare_tex = m_scene->load_texture(snap.flare_tex_name.c_str()).handle;
                if (flare_tex == RHI_INVALID_HANDLE)
                    flare_tex = m_scene->load_texture("fx\\fx_sun").handle;
                if (flare_tex == RHI_INVALID_HANDLE)
                    flare_tex = m_scene->load_texture("fx\\fx_sun_day").handle;
                if (flare_tex == RHI_INVALID_HANDLE)
                    flare_tex = m_scene->load_texture("fx\\fx_sun_morning").handle;
                if (flare_tex == RHI_INVALID_HANDLE)
                    flare_tex = ctx.textures.white_texture();
            }
        }

        std::vector<std::vector<vk::ogf_instance>> ui3d_instances(snap.ui3d_batches.size());
        for (size_t i = 0; i < snap.ui3d_batches.size(); ++i)
            m_scene->prepare_ui3d_snapshot_skinning(snap.ui3d_batches[i], ui3d_instances[i]);

        auto const t_prep = clk::now();
        ctx.backend.mark_gpu_stage(1);

        update_adaptive_exposure_from_inputs(snap.has_weather_exp, snap.l_weather, snap.time_delta,
            snap.tm_middlegray, snap.tm_low_lum, snap.tm_amount, snap.tm_adaptation, snap.tonemap_enabled);
        snap.world_lighting.exposure = m_tm_scale;
        snap.hud_lighting.exposure = m_tm_scale;

        m_scene->apply_environment(snap.world_lighting);

        auto const t_sh0 = clk::now();
        u32 const shadow_casters = m_scene->render_sun_shadow(snap.camera, snap.world_lighting, snap.sun_near,
            snap.sun_enabled, snap.actor_ignore);
        auto const t_sh_sun = clk::now();
        ctx.backend.mark_gpu_stage(2);
        u32 const local_shadow_faces = m_scene->render_local_shadows(snap.world_lighting, snap.actor_ignore);
        auto const t_sh1 = clk::now();
        ctx.backend.mark_gpu_stage(3);

        snap.hud_lighting.shadow_atlas_tex = snap.world_lighting.shadow_atlas_tex;
        snap.hud_lighting.shadow_atlas_sampler = snap.world_lighting.shadow_atlas_sampler;
        snap.hud_lighting.sun_shadow_params[3] = snap.world_lighting.sun_shadow_params[3];
        snap.hud_lighting.local_shadow_mask = 0u;
        for (size_t hi = 0; hi < snap.hud_lighting.dynamic_lights.size() && hi < vk::k_max_scene_lights; ++hi)
        {
            int8_t const wi = snap.hud_to_world_light[hi];
            if (wi >= 0 && static_cast<size_t>(wi) < vk::k_max_scene_lights
                && (snap.world_lighting.local_shadow_mask & (1u << wi)))
            {
                snap.hud_lighting.local_shadows[hi] = snap.world_lighting.local_shadows[wi];
                snap.hud_lighting.local_shadow_mask |= (1u << hi);
            }
        }
        m_scene->apply_environment(snap.hud_lighting);

        u32 const w = std::max(1u, ctx.width);
        u32 const h = std::max(1u, ctx.height);
        if (snap.has_pda_ui && snap.pda_params[0] > 0.001f)
        {
            if (m_pda_rt.width() != w || m_pda_rt.height() != h)
                m_pda_rt.create(ctx.backend, w, h, false, xray::render::rhi::format::r8g8b8a8_unorm);
            if (m_pda_rt.color_handle() != RHI_INVALID_HANDLE)
            {
                m_pda_rt.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                ctx.ui.replay(snap.pda_ui_list);
                m_pda_rt.end_pass_for_sampling();
                snap.hud_lighting.pda_screen_tex = m_pda_rt.color_handle();
                std::copy_n(snap.pda_params, 4, snap.hud_lighting.pda_params);
            }
            else
            {
                snap.hud_lighting.pda_screen_tex = RHI_INVALID_HANDLE;
            }
        }
        else
        {
            snap.hud_lighting.pda_screen_tex = RHI_INVALID_HANDLE;
        }
        u32 const ao_w = std::max(1u, w / 2u);
        u32 const ao_h = std::max(1u, h / 2u);
        u32 const bloom_w = std::max(1u, w / 4u);
        u32 const bloom_h = std::max(1u, h / 4u);
        if (m_menu_color.width() > 0 || m_menu_distortion.width() > 0)
        {
            m_menu_color.destroy();
            m_menu_distortion.destroy();
        }
        if (m_scene_rt.width() != w || m_scene_rt.height() != h || m_scene_rt_requested_msaa != snap.desired_msaa)
        {
            m_scene_rt_requested_msaa = snap.desired_msaa;
            m_scene_pipelines_warmed = false;
            if (!m_scene_rt.create(ctx.backend, w, h, true, xray::render::rhi::format::r16g16b16a16_float, snap.desired_msaa))
            {
                Msg("! R5: failed to allocate HDR16F scene render target (%ux%u, msaa=%u)", w, h, snap.desired_msaa);
                ctx.backend.begin_presentation_pass(false);
                m_scene->render_world_only(snap.camera, snap.world_lighting);
                m_scene->render_hud_overlays(snap.view_mat, snap.proj_hud, snap.proj_cam, snap.hud_lighting);
                if (manage_frame_lifecycle)
                {
                    ctx.ui.replay(snap.ui_list, [&](u32 idx)
                    {
                        if (idx < snap.ui3d_batches.size())
                            m_scene->render_ui3d_snapshot(snap.ui3d_batches[idx], ui3d_instances[idx]);
                    });
                    ctx.end_frame_and_present();
                }
                return;
            }
            if (m_scene_rt.samples() < snap.desired_msaa)
            {
                Msg("* R5: MSAA stepped down from %ux to %ux at %ux%u (VRAM budget)",
                    snap.desired_msaa, m_scene_rt.samples(), w, h);
                FlushLog();
            }
        }
        if (snap.use_ssao && (m_ao_rt.width() != ao_w || m_ao_rt.height() != ao_h))
            m_ao_rt.create(ctx.backend, ao_w, ao_h, false, xray::render::rhi::format::r8g8b8a8_unorm);
        if (snap.use_ao_blur && (m_ao_blur_rt.width() != ao_w || m_ao_blur_rt.height() != ao_h))
            m_ao_blur_rt.create(ctx.backend, ao_w, ao_h, false, xray::render::rhi::format::r8g8b8a8_unorm);
        if (m_pp_rt.width() != w || m_pp_rt.height() != h)
            m_pp_rt.create(ctx.backend, w, h, false, xray::render::rhi::format::r16g16b16a16_float);
        if (m_bloom_rt0.width() != bloom_w || m_bloom_rt0.height() != bloom_h)
            m_bloom_rt0.create(ctx.backend, bloom_w, bloom_h, false, xray::render::rhi::format::r16g16b16a16_float);
        if (m_bloom_rt1.width() != bloom_w || m_bloom_rt1.height() != bloom_h)
            m_bloom_rt1.create(ctx.backend, bloom_w, bloom_h, false, xray::render::rhi::format::r16g16b16a16_float);

        vk::vk_taa_frame_context taa_ctx = {};
        if (snap.use_taa)
        {
            float base_view[16]{};
            float base_proj[16]{};
            vk::vk_scene_renderer::set_look_at_lh_vk(base_view, snap.camera.position, snap.camera.target, snap.camera.up);
            vk::vk_scene_renderer::set_perspective_lh_vk(base_proj, snap.camera.fov_y_rad, snap.camera.aspect, snap.camera.near_plane, snap.camera.far_plane);
            vk::vk_taa_settings taa_cfg;
            taa_cfg.enabled = true;
            taa_cfg.history_weight = 0.68f;
            taa_cfg.depth_tolerance = 0.015f;
            taa_cfg.use_history_mask = true;
            snap.world_lighting.taa_history_mask = true;
            taa_ctx = ctx.taa.begin_frame(w, h, snap.frame_index, base_view, base_proj, taa_cfg);
            snap.camera.jitter_x = taa_ctx.jitter_x;
            snap.camera.jitter_y = taa_ctx.jitter_y;
        }
        else
        {
            snap.camera.jitter_x = 0.0f;
            snap.camera.jitter_y = 0.0f;
            snap.world_lighting.taa_history_mask = false;
        }

        xray::render::rhi::rhi_texture_handle const ao_mask =
            (snap.use_ssao && snap.has_inv_proj)
                ? m_ao_rt.color_handle()
                : RHI_INVALID_HANDLE;

        auto run_ssao_passes = [&]()
        {
            if (ao_mask == RHI_INVALID_HANDLE)
                return;
            m_ao_rt.begin_pass(1.0f, 1.0f, 1.0f, 1.0f);
            ctx.postprocess.render_ssao(m_scene_rt.depth_handle(), snap.sss, ao_w, ao_h);
            m_ao_rt.end_pass_for_sampling();

            if (snap.use_ao_blur && m_ao_blur_rt.color_handle() != RHI_INVALID_HANDLE)
            {
                m_ao_blur_rt.begin_pass(1.0f, 1.0f, 1.0f, 1.0f);
                ctx.postprocess.render_ao_bilateral_blur(
                    m_ao_rt.color_handle(), m_scene_rt.depth_handle(), snap.sss, true, ao_w, ao_h);
                m_ao_blur_rt.end_pass_for_sampling();

                m_ao_rt.begin_pass(1.0f, 1.0f, 1.0f, 1.0f);
                ctx.postprocess.render_ao_bilateral_blur(
                    m_ao_blur_rt.color_handle(), m_scene_rt.depth_handle(), snap.sss, false, ao_w, ao_h);
                m_ao_rt.end_pass_for_sampling();
            }
        };

        ctx.scene.update_light_clusters(snap.camera, snap.world_lighting, w, h);

        bool const draw_grass = m_scene->has_visible_grass();
        bool const pre_grass_ao = (ao_mask != RHI_INVALID_HANDLE && draw_grass);
        bool const merged_secondary_inline = !pre_grass_ao
            && m_scene_rt.begin_pass_secondary_inline(0.0f, 0.0f, 0.0f, 1.0f);
        bool const merged_inline_primary = !pre_grass_ao && !merged_secondary_inline && (m_scene_rt.samples() > 1u);
        bool const merged_world_pass = merged_secondary_inline || merged_inline_primary;
        if (merged_inline_primary)
            m_scene_rt.begin_pass_merged_inline(0.0f, 0.0f, 0.0f, 1.0f);
        else if (!merged_world_pass)
            m_scene_rt.begin_pass_secondary(0.0f, 0.0f, 0.0f, 1.0f, pre_grass_ao);
        bool const warmed_now = !m_scene_pipelines_warmed;
        if (warmed_now)
        {
            ctx.scene.prewarm_active_pass_pipelines(snap.world_lighting.enable_tessellation);
            ctx.grass.prewarm_active_pass_pipelines();
            m_scene_pipelines_warmed = true;
        }
        u32 const workers = merged_inline_primary
            ? m_scene->render_world_inline(snap.camera, snap.world_lighting)
            : m_scene->render_world_secondary(snap.camera, snap.world_lighting);
        if (!merged_world_pass)
            ctx.backend.end_render_pass();
        ctx.backend.mark_gpu_stage(4);
        if (warmed_now)
            ctx.backend.save_pipeline_cache();
        auto const t_sec = clk::now();

        if (pre_grass_ao)
        {
            m_scene_rt.transition_depth_for_sampling();
            run_ssao_passes();
        }

        if (!merged_world_pass)
            m_scene_rt.begin_pass_preserve();
        m_scene->render_world_extras(snap.camera, snap.world_lighting);
        auto const hud_particle_cam = vk::hud_particle_camera(snap.camera, snap.proj_hud);
        u32 particle_draws = 0;
        if (!snap.use_soft_particles && has_normal_particles)
            particle_draws = render_particle_batches(snap, hud_particle_cam, false, w, h);
        if (snap.weather_valid)
        {
            if (snap.render_rain)
                ctx.weather_effects.render_rain(ctx.effects, snap.camera, snap.ws, snap.time_global, rain_tex);
            if (snap.render_flare)
                ctx.weather_effects.render_lens_flare(ctx.effects, snap.camera, snap.ws, flare_tex, snap.sun_radius);
        }
        m_scene_rt.end_pass_for_sampling();

        bool const draw_soft_water = snap.world_lighting.enable_soft_water && m_scene->has_visible_water();
        bool const draw_soft_particles = snap.use_soft_particles && has_normal_particles;
        if (draw_soft_water || draw_soft_particles)
        {
            m_scene_rt.begin_color_only_preserve();
            if (draw_soft_water)
                m_scene->render_soft_water(snap.camera, snap.world_lighting, m_scene_rt.depth_handle(), snap.time_global, w, h);
            if (draw_soft_particles)
                particle_draws = render_particle_batches(snap, hud_particle_cam, true, w, h);
            m_scene_rt.end_pass_for_sampling();
        }

        xray::render::rhi::rhi_texture_handle distort_tex = RHI_INVALID_HANDLE;
        if (has_distort_particles)
        {
            if (m_distort_rt.width() != w || m_distort_rt.height() != h)
                m_distort_rt.create(ctx.backend, w, h, false, xray::render::rhi::format::r8g8b8a8_unorm);
            if (m_distort_rt.color_handle() != RHI_INVALID_HANDLE)
            {
                constexpr float k_neutral = 127.0f / 255.0f;
                m_distort_rt.begin_pass_with_read_only_depth(m_scene_rt.depth_handle(), k_neutral, k_neutral, 0.0f, 0.0f);
                for (auto const& db : snap.particle_batches)
                {
                    if (db.is_distort && !db.verts.empty() && db.resolved_tex != RHI_INVALID_HANDLE)
                        ctx.effects.draw_3d_quads_ex(db.hud ? hud_particle_cam : snap.camera, db.verts.data(), db.verts.size(), db.resolved_tex, vk::vk_fx_blend_mode::distort);
                }
                m_distort_rt.end_pass_for_sampling();
                distort_tex = m_distort_rt.color_handle();
            }
        }
        auto const t_ext = clk::now();
        ctx.backend.mark_gpu_stage(5);

        if (!pre_grass_ao)
            run_ssao_passes();
        ctx.backend.mark_gpu_stage(6);

        xray::render::rhi::rhi_texture_handle scene_hdr = m_scene_rt.color_handle();
        if (m_pp_rt.color_handle() != RHI_INVALID_HANDLE)
        {
            m_pp_rt.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
            ctx.postprocess.render_sss_wetness_ssr(scene_hdr, ao_mask, snap.sss, w, h);
            m_pp_rt.end_pass_for_sampling();
            scene_hdr = m_pp_rt.color_handle();
        }
        ctx.backend.mark_gpu_stage(7);

        if (snap.tonemap_enabled && snap.tm_amount > 0.001f)
        {
            if (m_lum_rt.width() != 8u || m_lum_rt.height() != 8u)
                m_lum_rt.create(ctx.backend, 8u, 8u, false, xray::render::rhi::format::r8g8b8a8_unorm);
            if (m_lum_rt.color_handle() != RHI_INVALID_HANDLE)
            {
                m_lum_rt.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                ctx.postprocess.render_luminance_downsample(scene_hdr, snap.world_lighting.exposure, 8u, 8u);
                m_lum_rt.end_pass_for_sampling();
                ctx.backend.record_async_luminance_readback(m_lum_rt.color_handle(), snap.world_lighting.exposure);
            }
        }

        auto next_pp_rt = [&]() -> vk::vk_render_target_pair*
        {
            vk::vk_render_target_pair* dst = (scene_hdr == m_pp_rt.color_handle()) ? &m_pp_rt2 : &m_pp_rt;
            if (dst->width() != w || dst->height() != h)
                dst->create(ctx.backend, w, h, false, xray::render::rhi::format::r16g16b16a16_float);
            return (dst->color_handle() != RHI_INVALID_HANDLE) ? dst : nullptr;
        };

        vk::vk_render_target_pair* cur_hdr_rt = (scene_hdr == m_pp_rt.color_handle())
            ? &m_pp_rt
            : ((scene_hdr == m_pp_rt2.color_handle()) ? &m_pp_rt2 : nullptr);
        if (snap.vol_lights_active || snap.sunshafts_active)
        {
            snap.vol_vp.lights = snap.vol_items.data();
            u32 const vw = std::max(1u, w / 2u);
            u32 const vh = std::max(1u, h / 2u);
            if (cur_hdr_rt != nullptr)
            {
                if (m_vol_rt.width() != vw || m_vol_rt.height() != vh)
                    m_vol_rt.create(ctx.backend, vw, vh, false, xray::render::rhi::format::r16g16b16a16_float);
                if (m_vol_rt.color_handle() != RHI_INVALID_HANDLE)
                {
                    m_vol_rt.begin_pass(0.0f, 0.0f, 0.0f, 0.0f);
                    if (snap.vol_lights_active)
                    {
                        snap.vol_vp.scatter_only = true;
                        snap.vol_vp.additive = false;
                        ctx.postprocess.render_volumetric_lights(scene_hdr, m_scene_rt.depth_handle(), snap.vol_vp, vw, vh);
                    }
                    if (snap.sunshafts_active)
                    {
                        snap.ssp.scatter_only = true;
                        snap.ssp.additive = snap.vol_lights_active;
                        ctx.postprocess.render_sunshafts(scene_hdr, m_scene_rt.depth_handle(), snap.ssp, vw, vh);
                    }
                    m_vol_rt.end_pass_for_sampling();

                    cur_hdr_rt->begin_color_only_preserve();
                    ctx.postprocess.composite_volumetric_additive(m_vol_rt.color_handle(), w, h);
                    cur_hdr_rt->end_pass_for_sampling();
                }
            }
            else
            {
                if (snap.vol_lights_active)
                {
                    if (auto* dst = next_pp_rt())
                    {
                        dst->begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                        ctx.postprocess.render_volumetric_lights(scene_hdr, m_scene_rt.depth_handle(), snap.vol_vp, w, h);
                        dst->end_pass_for_sampling();
                        scene_hdr = dst->color_handle();
                    }
                }
                if (snap.sunshafts_active)
                {
                    if (auto* dst = next_pp_rt())
                    {
                        dst->begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                        ctx.postprocess.render_sunshafts(scene_hdr, m_scene_rt.depth_handle(), snap.ssp, w, h);
                        dst->end_pass_for_sampling();
                        scene_hdr = dst->color_handle();
                    }
                }
            }
        }

        if (snap.smoke_active && snap.smoke_count > 0u)
        {
            if (auto* dst = next_pp_rt())
            {
                vk::vk_volumetric_smoke_params sp{};
                std::copy_n(snap.inv_world_vp, 16, sp.inv_view_proj);
                std::copy_n(snap.camera.position, 3, sp.camera_pos);
                sp.time = snap.time_global;
                std::copy_n(snap.world_lighting.ambient_color, 3, sp.ambient_color);
                sp.fog_far = snap.world_lighting.fog_far;
                sp.boxes = snap.smoke_boxes.data();
                sp.box_count = snap.smoke_count;
                dst->begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                ctx.postprocess.render_volumetric_smoke(scene_hdr, m_scene_rt.depth_handle(), sp, w, h);
                dst->end_pass_for_sampling();
                scene_hdr = dst->color_handle();
            }
        }

        if (snap.mblur_enabled && m_has_prev_world_vp)
        {
            if (auto* dst = next_pp_rt())
            {
                vk::vk_mblur_params mb{};
                std::copy_n(snap.inv_world_vp, 16, mb.inv_view_proj);
                std::copy_n(m_prev_world_vp, 16, mb.prev_view_proj);
                mb.intensity = snap.mblur_intensity;
                mb.sample_count = 8u;
                dst->begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                ctx.postprocess.render_motion_blur(scene_hdr, m_scene_rt.depth_handle(), mb, w, h);
                dst->end_pass_for_sampling();
                scene_hdr = dst->color_handle();
            }
        }
        std::copy_n(snap.grass_vp, 16, m_prev_world_vp);
        m_has_prev_world_vp = true;

        if (snap.dof_active)
        {
            if (auto* dst = next_pp_rt())
            {
                dst->begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
                ctx.postprocess.render_dof(scene_hdr, m_scene_rt.depth_handle(), snap.dof, w, h);
                dst->end_pass_for_sampling();
                scene_hdr = dst->color_handle();
            }
        }

        xray::render::rhi::rhi_texture_handle final_tex = scene_hdr;
        if (snap.use_taa)
        {
            auto const resolved = ctx.taa.resolve(taa_ctx, scene_hdr, m_scene_rt.depth_handle());
            if (resolved != RHI_INVALID_HANDLE)
                final_tex = resolved;
        }
        ctx.backend.mark_gpu_stage(8);

        // Render 3D HUD overlays (arms/weapon/PDA) into the pre-combine2 HDR target so
        // transition fades, injury/hit tints, and other PPE filters affect them uniformly.
        bool hud_rendered_in_hdr = false;
        if (m_scene->has_hud_overlays())
        {
            if (m_hud_depth == RHI_INVALID_HANDLE || m_hud_depth_w != w || m_hud_depth_h != h)
            {
                if (m_hud_depth != RHI_INVALID_HANDLE)
                    ctx.backend.destroy_texture(m_hud_depth);
                xray::render::rhi::texture_desc ddesc;
                ddesc.type = xray::render::rhi::texture_type::type_2d;
                ddesc.width = w;
                ddesc.height = h;
                ddesc.pixel_format = xray::render::rhi::format::d32_float;
                ddesc.usage = xray::render::rhi::texture_usage::depth_stencil;
                ddesc.samples = 1;
                m_hud_depth = ctx.backend.create_texture(ddesc, {});
                m_hud_depth_w = (m_hud_depth != RHI_INVALID_HANDLE) ? w : 0u;
                m_hud_depth_h = (m_hud_depth != RHI_INVALID_HANDLE) ? h : 0u;
            }
            vk::vk_render_target_pair* hud_dst = nullptr;
            bool needs_blit = false;
            if (final_tex == m_pp_rt.color_handle())
                hud_dst = &m_pp_rt;
            else if (final_tex == m_pp_rt2.color_handle())
                hud_dst = &m_pp_rt2;
            else
            {
                if (m_pp_rt.width() != w || m_pp_rt.height() != h)
                    m_pp_rt.create(ctx.backend, w, h, false, xray::render::rhi::format::r16g16b16a16_float);
                hud_dst = &m_pp_rt;
                needs_blit = true;
            }
            if (hud_dst && hud_dst->color_handle() != RHI_INVALID_HANDLE && m_hud_depth != RHI_INVALID_HANDLE)
            {
                hud_dst->begin_pass_with_cleared_depth(m_hud_depth, !needs_blit);
                if (needs_blit)
                    ctx.taa.blit_to_current_pass(final_tex, w, h, false);
                vk::scene_lighting hud_hdr_lighting = snap.hud_lighting;
                hud_hdr_lighting.direct_swapchain = false;
                m_scene->render_hud_overlays(snap.view_mat, snap.proj_hud, snap.proj_cam, hud_hdr_lighting);
                hud_dst->end_pass_for_sampling();
                final_tex = hud_dst->color_handle();
                hud_rendered_in_hdr = true;
            }
        }

        xray::render::rhi::rhi_texture_handle bloom_tex = RHI_INVALID_HANDLE;
        if (m_bloom_rt0.color_handle() != RHI_INVALID_HANDLE
            && m_bloom_rt1.color_handle() != RHI_INVALID_HANDLE
            && snap.bloom_kernel_scale > 0.0005f)
        {
            m_bloom_rt0.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
            ctx.postprocess.render_bloom_extract(final_tex, snap.bloom_threshold,
                snap.bloom_kernel_scale, w, h, bloom_w, bloom_h);
            m_bloom_rt0.end_pass_for_sampling();

            m_bloom_rt1.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
            ctx.postprocess.render_bloom_blur(m_bloom_rt0.color_handle(), true, snap.bloom_kernel_g, bloom_w, bloom_h);
            m_bloom_rt1.end_pass_for_sampling();

            m_bloom_rt0.begin_pass(0.0f, 0.0f, 0.0f, 1.0f);
            ctx.postprocess.render_bloom_blur(m_bloom_rt1.color_handle(), false, snap.bloom_kernel_g, bloom_w, bloom_h);
            m_bloom_rt0.end_pass_for_sampling();
            bloom_tex = m_bloom_rt0.color_handle();
        }
        ctx.backend.mark_gpu_stage(9);

        snap.c2.srgb_output = ctx.srgb_output();
        snap.c2.hdr10_st2084_output = snap.c2.hdr10_enabled && ctx.backend.hdr10_active();
        ctx.backend.begin_presentation_pass(false);
        ctx.postprocess.render_r4_combine2(final_tex, bloom_tex, snap.c2, w, h, distort_tex, m_scene_rt.depth_handle());
        auto const t_pp = clk::now();
        if (!hud_rendered_in_hdr)
            m_scene->render_hud_overlays(snap.view_mat, snap.proj_hud, snap.proj_cam, snap.hud_lighting);
        auto const t_hud = clk::now();

        auto const counts = m_scene->counts();
        ctx.world_batches = counts.batches;
        ctx.world_models = counts.models;
        ctx.world_animated = counts.animated;
        ctx.current_frame_kind = vk::vk_render_context::frame_kind::world;

        if (manage_frame_lifecycle)
        {
            ctx.ui.replay(snap.ui_list, [&](u32 idx)
            {
                if (idx < snap.ui3d_batches.size())
                    m_scene->render_ui3d_snapshot(snap.ui3d_batches[idx], ui3d_instances[idx]);
            });
        }
        auto const t_ui = clk::now();

        static bool const s_parity_probe = (Core.Params && strstr(Core.Params, "-parity-probe") != nullptr);
        bool const need_perf = s_parity_probe || (ps_r5_perf_hud > 0);
        if (need_perf)
        {
            vk_render_frame_metrics m{};
            m.frame_seq = m_metrics_seq + 1u;
            m.w = w;
            m.h = h;
            m.msaa = m_scene_rt_requested_msaa;
            auto const perf = ctx.backend.performance();
            if (!perf.outputs.empty())
            {
                m.gpu_ms = perf.outputs[0].gpu_frame_ns * 1e-6;
                m.desc_written = perf.outputs[0].descriptors_written;
            }
            auto const g = ctx.backend.gpu_stage_deltas_ms();
            std::copy_n(g.data(), 12, m.g);
            auto const bf = ctx.backend.last_begin_frame_timings();
            m.beg_ms = ctx.last_begin_frame_ms;
            m.wf_ms = bf.wait_flight_ms;
            m.acq_ms = bf.acquire_ms;
            m.wi_ms = bf.wait_image_ms + ctx.backend.last_end_wait_image_ms();
            m.end_ms = ctx.last_end_present_ms;
            m.rt_prep_ms = ms(t_start, t_prep);
            m.rt_sun_ms = ms(t_sh0, t_sh_sun);
            m.rt_loc_ms = ms(t_sh_sun, t_sh1);
            m.rt_sec_ms = ms(t_sh1, t_sec);
            m.rt_ext_ms = ms(t_sec, t_ext);
            m.rt_pp_ms = ms(t_ext, t_pp);
            m.rt_hud_ms = ms(t_pp, t_hud);
            m.rt_ui_ms = ms(t_hud, t_ui);
            m.rt_tot_ms = ms(t_start, t_ui);
            m.off_sh_ms = snap.off_sh_ms;
            m.prep_prof = m_scene->last_prep_profile();
            m.counts = counts;
            m.shadow_casters = shadow_casters;
            m.local_shadow_faces = local_shadow_faces;
            m.workers = workers;
            m.particle_draws = particle_draws;
            m.ui_draws = ctx.ui.frame_stats().draw_calls;
            m.sync_up = perf.mid_frame_sync_uploads;
            m.pre_up = perf.async_prepass_uploads;
            m.caps = perf.surface_caps_queries;
            m.vka_live = perf.device_memory.live_allocations;
            m.vka_tot = perf.device_memory.allocations;
            m.sc = ctx.backend.last_swapchain_info();
            m.use_taa = snap.use_taa;
            char const* const merged_label = merged_secondary_inline ? "maint7"
                : (merged_inline_primary ? "inline" : "off");
            std::snprintf(m.merged_label, sizeof(m.merged_label), "%s", merged_label);

            {
                std::lock_guard<std::mutex> lock(m_metrics_mutex);
                m_metrics_seq = m.frame_seq;
                m_last_metrics = m;
            }
        }

        if (!m_inc3_logged)
        {
            char const* const merged_label = merged_secondary_inline ? "maint7"
                : (merged_inline_primary ? "inline" : "off");
            Msg("* R5: Increment 3 active (shadow_casters=%u, local_shadow_faces=%u, secondary_workers=%u, particles=%u, taa=%s, merged_pass=%s)",
                shadow_casters, local_shadow_faces, workers, particle_draws, snap.use_taa ? "on" : "off", merged_label);
            m_inc3_logged = true;
        }

        if (manage_frame_lifecycle)
        {
            if (ctx.end_frame_and_present())
            {
                auto const ui_draws = ctx.ui.frame_stats().draw_calls;
                bool const log_world = !ctx.presented_world
                    || ctx.last_presented_frame != vk::vk_render_context::frame_kind::world
                    || (!ctx.presented_animation && ctx.world_animated > 0);
                bool const log_hud = !ctx.presented_hud && ui_draws > 0;
                if (log_world)
                {
                    Msg("* R5: presented a Vulkan world frame using the native swapchain (%u batches, %u models, %u animated)",
                        ctx.world_batches, ctx.world_models, ctx.world_animated);
                    ctx.presented_world = true;
                    ctx.presented_animation |= (ctx.world_animated > 0);
                }
                if (log_hud)
                {
                    Msg("* R5: composited the gameplay HUD with %u Vulkan UI draws", ui_draws);
                    ctx.presented_hud = true;
                }
                if (log_world || log_hud)
                    FlushLog();
                ctx.last_presented_frame = vk::vk_render_context::frame_kind::world;
            }
        }
        else
        {
            ctx.ui.set_viewport_size(ctx.width, ctx.height);
            ctx.ui.set_linearize_colors(ctx.srgb_output());
            static_cast<vkUIRender*>(xrRender_VK_GetUIRender())->reset_draw_state();
        }
    }

    void emit_probe_and_hud(vk_render_frame_metrics const& m,
        double frame_ms, double gap_ms, double tot_ms, double cap_ms, double rtw_ms,
        u32 snap_w, u32 snap_h)
    {
        auto& ctx = vk::vk_render_context::instance();
        static bool const s_parity_probe = (Core.Params && strstr(Core.Params, "-parity-probe") != nullptr);
        static bool s_probe_hud_applied = false;
        if (!s_probe_hud_applied && Core.Params && strstr(Core.Params, "-probe-hud") != nullptr)
        {
            s_probe_hud_applied = true;
            ps_r5_perf_hud = 1;
        }
        bool const hud_active = (ps_r5_perf_hud > 0);
        if (!s_parity_probe && !hud_active)
            return;

        static u32 s_prof_counter = 0;
        u32 const w = m.w > 0 ? m.w : snap_w;
        u32 const h = m.h > 0 ? m.h : snap_h;
        u32 const msaa = m.msaa > 0 ? m.msaa : m_scene_rt_requested_msaa;

        if (s_parity_probe && (++s_prof_counter % 15u) == 0u)
        {
            double const fps = frame_ms > 0.01 ? (1000.0 / frame_ms) : 0.0;
            Msg("[r5-prof] %ux%u@%ux fps=%.1f gpu=%.2fms frame=%.2fms gap=%.2f(beg=%.2f(f=%.2f,a=%.2f,i=%.2f),end=%.2f,calc=%.2f,rtw=%.2f) rt=%.2f(prep=%.2f,sh_sun(%u)=%.2f,sh_loc(%u)=%.2f,sec(b=%u,m=%u)=%.2f,ext(g=%u)=%.2f,pp=%.2f,hud=%.2f,ui=%.2f) cap=%.2f tot=%.2f dw=%llu sync_up=%llu pre_up=%llu caps=%llu vka=%llu/%llu",
                w, h, msaa, fps, m.gpu_ms, frame_ms,
                gap_ms, m.beg_ms, m.wf_ms, m.acq_ms, m.wi_ms, m.end_ms, m_last_calc_ms, rtw_ms,
                m.rt_tot_ms, m.rt_prep_ms, m.shadow_casters, m.rt_sun_ms,
                m.local_shadow_faces, m.rt_loc_ms, m.counts.batches, m.counts.models, m.rt_sec_ms,
                m.counts.grass_instances, m.rt_ext_ms, m.rt_pp_ms, m.rt_hud_ms, m.rt_ui_ms,
                cap_ms, tot_ms,
                static_cast<unsigned long long>(m.desc_written),
                static_cast<unsigned long long>(m.sync_up),
                static_cast<unsigned long long>(m.pre_up),
                static_cast<unsigned long long>(m.caps),
                static_cast<unsigned long long>(m.vka_live),
                static_cast<unsigned long long>(m.vka_tot));
            Msg("[r5-gpu] prep=%.2f sh_sun=%.2f sh_loc=%.2f sec=%.2f ext=%.2f ao=%.2f sss=%.2f vol=%.2f bloom=%.2f comb_ui=%.2f | prep_cpu(off=%.2f dr=%.2f cull=%.2f upd=%.2f skin=%.2f gr=%.2f)",
                m.g[1], m.g[2], m.g[3], m.g[4], m.g[5], m.g[6], m.g[7], m.g[8], m.g[9], m.g[11],
                m.off_sh_ms, m.prep_prof.drain_ms, m.prep_prof.cull_ms, m.prep_prof.update_ms, m.prep_prof.skin_ms, m.prep_prof.grass_ms);
            if (Device.Statistic)
            {
                auto const* st = Device.Statistic;
                Msg("[r5-eng] fm=%.2f mtw=%.2f igap=%.2f eng=%.2f shed=%.2f updcl=%.2f(a=%u,u=%u) phys=%.2f(col=%.2f,cor=%.2f) ai=%.2f(vis=%.2f,ray=%.2f) anim=%.2f snd=%.2f ray=%.2f(%u) srv=%.2f luagc=%d",
                    Device.m_last_framemove_ms, Device.m_last_mt_wait_ms, Device.m_last_idle_gap_ms,
                    st->EngineTOTAL.result, st->Sheduler.result,
                    st->UpdateClient.result, st->UpdateClient_active, st->UpdateClient_updated,
                    st->Physics.result, st->ph_collision.result, st->ph_core.result,
                    st->AI_Think.result, st->AI_Vis.result, st->AI_Vis_RayTests.result,
                    st->Animation.result, st->Sound.result, st->clRAY.result, st->clRAY.count,
                    st->netServer.result, Device.LuaGCCount);
                Msg("[r5-idle] pre=%.2f fm=%.2f mid=%.2f render=%.2f mtw=%.2f tail=%.2f rtw=%.2f",
                    Device.m_last_pre_ms, Device.m_last_framemove_ms, Device.m_last_mid_ms, Device.m_last_render_ms,
                    Device.m_last_mt_wait_ms, Device.m_last_tail_ms, rtw_ms);
                Msg("[r5-hot] mt(par=%.2f(%u),fmt=%.2f,gc=%.2f) | ucl: %s | shd: %s | stk: %s | lua: %s",
                    ::g_r5_mt_par_ms, ::g_r5_mt_par_count, ::g_r5_mt_fmt_ms, ::g_r5_mt_gc_ms,
                    ::g_r5_hot_ucl, ::g_r5_hot_shd, ::g_r5_hot_stk, ::g_r5_hot_lua);
            }
        }

        // Autonomous probe controller (-probe-surface / -probe-tp / -probe-frames)
        static bool const s_has_probe_surface = (Core.Params && strstr(Core.Params, "-probe-surface") != nullptr);
        static bool s_tp_parsed = false;
        static bool s_has_probe_tp = false;
        static float s_tp_x = 0.0f, s_tp_y = 0.0f, s_tp_z = 0.0f;
        static u32 s_probe_frames = 0;
        if (!s_tp_parsed)
        {
            s_tp_parsed = true;
            if (char const* p = Core.Params ? strstr(Core.Params, "-probe-tp ") : nullptr)
            {
                if (std::sscanf(p + 10, "%f,%f,%f", &s_tp_x, &s_tp_y, &s_tp_z) == 3)
                    s_has_probe_tp = true;
            }
            if (char const* p = Core.Params ? strstr(Core.Params, "-probe-frames ") : nullptr)
            {
                u32 n = 0;
                if (std::sscanf(p + 14, "%u", &n) == 1 && n > 0)
                    s_probe_frames = n;
            }
        }

        if (s_parity_probe && Device.dwPrecacheFrame == 0 && (s_has_probe_surface || s_has_probe_tp || s_probe_frames > 0))
        {
            if (Device.Paused())
                Device.Pause(FALSE, TRUE, TRUE, "r5_probe");
            static u32 s_warmup = 0;
            static bool s_tp_issued = false;
            static u32 s_settle = 0;
            static bool s_quit_sent = false;
            static std::vector<double> s_frames_ms;
            static double s_sum_gpu = 0.0, s_sum_tot = 0.0, s_sum_calc = 0.0, s_sum_fm = 0.0, s_sum_mtw = 0.0;
            static double s_sum_beg = 0.0, s_sum_wf = 0.0, s_sum_acq = 0.0, s_sum_wi = 0.0;
            static double s_sum_rt = 0.0, s_sum_cap = 0.0, s_sum_rtw = 0.0;
            static double s_sum_g[12] = {};

            if (s_warmup < 60u)
            {
                ++s_warmup;
                if (s_warmup == 60u && !s_tp_issued)
                {
                    s_tp_issued = true;
                    Msg("[r5-probe] initial_cam=(%.2f,%.2f,%.2f)",
                        Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z);
                    if (s_has_probe_tp && Console)
                    {
                        char cmd[256];
                        std::snprintf(cmd, sizeof(cmd),
                            "run_string if db.actor then db.actor:set_actor_position(vector():set(%.3f,%.3f,%.3f)) end",
                            s_tp_x, s_tp_y, s_tp_z);
                        Console->Execute(cmd);
                        s_settle = 90u;
                    }
                    else if (s_has_probe_surface && Console)
                    {
                        Console->Execute(
                            "run_string if db.actor then local ap=db.actor:position(); "
                            "printf(\"[r5-probe] actor=%s,%s,%s\",ap.x,ap.y,ap.z); "
                            "if ap.y<-1.0 then local sb=sim_board and sim_board.get_sim_board(); local tp=nil; "
                            "if sb and sb.smarts_by_names then for _,nm in ipairs({\"bar_dolg_general\",\"bar_zastava\",\"bar_arena\"}) do "
                            "local s=sb.smarts_by_names[nm]; if s and s.position and s.position.y>=-1.0 then "
                            "tp=vector():set(s.position.x,s.position.y+0.2,s.position.z); "
                            "printf(\"[r5-probe] tp %s=%s,%s,%s\",nm,tp.x,tp.y,tp.z); break end end end "
                            "if not tp then tp=vector():set(145.0,0.2,65.0); printf(\"[r5-probe] tp fallback\") end "
                            "db.actor:set_actor_position(tp) end end");
                        s_settle = 90u;
                    }
                }
            }
            else if (s_settle > 0u)
            {
                --s_settle;
            }
            else if (s_probe_frames > 0u && !s_quit_sent)
            {
                struct SlowFrameRec
                {
                    u32 idx, sun_n, loc_n, m_n;
                    int luagc;
                    double frame_ms, gpu_ms, fm_ms, mtw_ms, igap_ms, rtw_ms, cap_ms, rt_ms;
                    double beg_ms, wf_ms, acq_ms, wi_ms, end_ms, calc_ms;
                    double tot_ms, prep_ms, sky_ms, upd_ms, dr_ms, skin_ms, gr_ms;
                    double sun_ms, loc_ms, sec_ms, ext_ms;
                    double mt_par, mt_fmt, mt_gc;
                    char up_tag[48];
                    u32 up_kb;
                    double up_ms;
                };
                static std::vector<SlowFrameRec> s_top_slow;
                if (s_frames_ms.capacity() < s_probe_frames)
                    s_frames_ms.reserve(s_probe_frames);
                if (s_top_slow.capacity() < 8)
                    s_top_slow.reserve(8);
                SlowFrameRec rec{};
                rec.idx = static_cast<u32>(s_frames_ms.size());
                rec.frame_ms = frame_ms;
                rec.gpu_ms = m.gpu_ms;
                rec.fm_ms = Device.m_last_framemove_ms;
                rec.mtw_ms = Device.m_last_mt_wait_ms;
                rec.igap_ms = Device.m_last_idle_gap_ms;
                rec.rtw_ms = rtw_ms;
                rec.cap_ms = cap_ms;
                rec.rt_ms = m.rt_tot_ms;
                rec.beg_ms = m.beg_ms;
                rec.wf_ms = m.wf_ms;
                rec.acq_ms = m.acq_ms;
                rec.wi_ms = m.wi_ms;
                rec.end_ms = m.end_ms;
                rec.calc_ms = m_last_calc_ms;
                rec.tot_ms = tot_ms;
                rec.prep_ms = m.rt_prep_ms;
                rec.sky_ms = m.prep_prof.sky_ms;
                rec.upd_ms = m.prep_prof.update_ms;
                rec.dr_ms = m.prep_prof.drain_ms;
                rec.skin_ms = m.prep_prof.skin_ms;
                rec.gr_ms = m.prep_prof.grass_ms;
                rec.sun_ms = m.rt_sun_ms;
                rec.loc_ms = m.rt_loc_ms;
                rec.sec_ms = m.rt_sec_ms;
                rec.ext_ms = m.rt_ext_ms;
                rec.sun_n = m.shadow_casters;
                rec.loc_n = m.local_shadow_faces;
                rec.m_n = m.counts.models;
                rec.luagc = Device.LuaGCCount;
                rec.mt_par = ::g_r5_prev_mt_par_ms;
                rec.mt_fmt = ::g_r5_prev_mt_fmt_ms;
                rec.mt_gc = ::g_r5_prev_mt_gc_ms;
                std::memcpy(rec.up_tag, m.prep_prof.upload_tag, sizeof(rec.up_tag));
                rec.up_tag[sizeof(rec.up_tag) - 1] = '\0';
                rec.up_kb = m.prep_prof.upload_kb;
                rec.up_ms = m.prep_prof.upload_ms;
                if (s_top_slow.size() < 8)
                {
                    s_top_slow.push_back(rec);
                }
                else
                {
                    auto min_it = std::min_element(s_top_slow.begin(), s_top_slow.end(),
                        [](SlowFrameRec const& a, SlowFrameRec const& b) { return a.frame_ms < b.frame_ms; });
                    if (frame_ms > min_it->frame_ms)
                        *min_it = rec;
                }
                s_frames_ms.push_back(frame_ms);
                s_sum_gpu += m.gpu_ms;
                s_sum_tot += tot_ms;
                s_sum_calc += m_last_calc_ms;
                s_sum_fm += Device.m_last_framemove_ms;
                s_sum_mtw += Device.m_last_mt_wait_ms;
                s_sum_beg += m.beg_ms;
                s_sum_wf += m.wf_ms;
                s_sum_acq += m.acq_ms;
                s_sum_wi += m.wi_ms;
                s_sum_rt += m.rt_tot_ms;
                s_sum_cap += cap_ms;
                s_sum_rtw += rtw_ms;
                for (u32 si = 0; si < 12u; ++si)
                    s_sum_g[si] += m.g[si];

                if (s_frames_ms.size() >= s_probe_frames)
                {
                    s_quit_sent = true;
                    double const inv_n = 1.0 / static_cast<double>(s_frames_ms.size());
                    double sum_f = 0.0;
                    for (double v : s_frames_ms)
                        sum_f += v;
                    double const avg_f = sum_f * inv_n;
                    std::sort(s_frames_ms.begin(), s_frames_ms.end());
                    size_t const n = s_frames_ms.size();
                    double const p50 = s_frames_ms[n / 2];
                    double const p90 = s_frames_ms[std::min(n - 1, (n * 90) / 100)];
                    double const p99 = s_frames_ms[std::min(n - 1, (n * 99) / 100)];
                    double const fmax = s_frames_ms.back();
                    double const fps_avg = avg_f > 0.001 ? (1000.0 / avg_f) : 0.0;
                    Msg("[r5-summary] n=%u fps=%.1f paused=%d rthread=%d frame(avg=%.2f,p50=%.2f,p90=%.2f,p99=%.2f,max=%.2f) gpu=%.2f(prep=%.2f,sun=%.2f,loc=%.2f,sec=%.2f,ext=%.2f,ao=%.2f,sss=%.2f,vol=%.2f,blm=%.2f,cmb=%.2f) cpu(tot=%.2f,cap=%.2f,rt=%.2f,rtw=%.2f,calc=%.2f,fm=%.2f,mtw=%.2f,beg=%.2f[f=%.2f,a=%.2f,i=%.2f]) sc=(%u,m=%d) cam=(%.1f,%.1f,%.1f)",
                        static_cast<unsigned>(n), fps_avg, Device.Paused() ? 1 : 0,
                        ctx.async_capture_active ? 1 : 0,
                        avg_f, p50, p90, p99, fmax,
                        s_sum_gpu * inv_n, s_sum_g[1] * inv_n, s_sum_g[2] * inv_n, s_sum_g[3] * inv_n,
                        s_sum_g[4] * inv_n, s_sum_g[5] * inv_n, s_sum_g[6] * inv_n, s_sum_g[7] * inv_n, s_sum_g[8] * inv_n,
                        s_sum_g[9] * inv_n, s_sum_g[11] * inv_n,
                        s_sum_tot * inv_n, s_sum_cap * inv_n, s_sum_rt * inv_n, s_sum_rtw * inv_n,
                        s_sum_calc * inv_n, s_sum_fm * inv_n, s_sum_mtw * inv_n,
                        s_sum_beg * inv_n, s_sum_wf * inv_n, s_sum_acq * inv_n, s_sum_wi * inv_n,
                        m.sc.image_count, m.sc.present_mode,
                        Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z);
                    std::sort(s_top_slow.begin(), s_top_slow.end(),
                        [](SlowFrameRec const& a, SlowFrameRec const& b) { return a.frame_ms > b.frame_ms; });
                    for (u32 si = 0; si < static_cast<u32>(s_top_slow.size()); ++si)
                    {
                        auto const& s = s_top_slow[si];
                        Msg("[r5-slow #%u] f=%u frame=%.2f gpu=%.2f | fm=%.2f mtw=%.2f igap=%.2f rtw=%.2f beg=%.2f(f=%.2f,a=%.2f,i=%.2f) end=%.2f calc=%.2f | cap=%.2f rt=%.2f(prep=%.2f[sky=%.2f,upd=%.2f,dr=%.2f,sk=%.2f,gr=%.2f],sun(%u)=%.2f,loc(%u)=%.2f,sec(m=%u)=%.2f,ext=%.2f) lgc=%d mt(p=%.2f,f=%.2f,g=%.2f) up=%s(%uK,%.2f)",
                            si + 1u, s.idx, s.frame_ms, s.gpu_ms,
                            s.fm_ms, s.mtw_ms, s.igap_ms, s.rtw_ms, s.beg_ms, s.wf_ms, s.acq_ms, s.wi_ms, s.end_ms, s.calc_ms,
                            s.cap_ms, s.rt_ms, s.prep_ms, s.sky_ms, s.upd_ms, s.dr_ms, s.skin_ms, s.gr_ms,
                            s.sun_n, s.sun_ms, s.loc_n, s.loc_ms, s.m_n, s.sec_ms, s.ext_ms, s.luagc,
                            s.mt_par, s.mt_fmt, s.mt_gc,
                            s.up_tag[0] ? s.up_tag : "-", s.up_kb, s.up_ms);
                    }
                    FlushLog();
                    if (Console)
                        Console->Execute("quit");
                }
            }
        }

        if (hud_active && Device.Statistic && Device.Statistic->Font())
        {
            constexpr size_t k_ring_n = 120;
            static std::array<double, k_ring_n> s_frame_ring = {};
            static std::array<double, k_ring_n> s_gpu_ring = {};
            static size_t s_ring_pos = 0;
            static size_t s_ring_fill = 0;
            static u32 s_hud_tick = 0;
            static double s_avg_frame = 0.0, s_p99_frame = 0.0;
            static double s_avg_gpu = 0.0, s_p99_gpu = 0.0;
            static double s_ema_g[12] = {};
            static double s_ema_fm = 0.0, s_ema_calc = 0.0, s_ema_tot = 0.0, s_ema_rt = 0.0, s_ema_mtw = 0.0, s_ema_beg = 0.0, s_ema_wi = 0.0;

            s_frame_ring[s_ring_pos] = frame_ms;
            s_gpu_ring[s_ring_pos] = m.gpu_ms;
            s_ring_pos = (s_ring_pos + 1) % k_ring_n;
            if (s_ring_fill < k_ring_n)
                ++s_ring_fill;

            constexpr double k_alpha = 0.12;
            if (s_hud_tick == 0u)
            {
                std::copy_n(m.g, 12, s_ema_g);
                s_ema_fm = Device.m_last_framemove_ms;
                s_ema_calc = m_last_calc_ms;
                s_ema_tot = tot_ms;
                s_ema_rt = m.rt_tot_ms;
                s_ema_mtw = Device.m_last_mt_wait_ms;
                s_ema_beg = m.beg_ms;
                s_ema_wi = m.wi_ms;
            }
            else
            {
                for (size_t i = 0; i < 12; ++i)
                    s_ema_g[i] += k_alpha * (m.g[i] - s_ema_g[i]);
                s_ema_fm += k_alpha * (Device.m_last_framemove_ms - s_ema_fm);
                s_ema_calc += k_alpha * (m_last_calc_ms - s_ema_calc);
                s_ema_tot += k_alpha * (tot_ms - s_ema_tot);
                s_ema_rt += k_alpha * (m.rt_tot_ms - s_ema_rt);
                s_ema_mtw += k_alpha * (Device.m_last_mt_wait_ms - s_ema_mtw);
                s_ema_beg += k_alpha * (m.beg_ms - s_ema_beg);
                s_ema_wi += k_alpha * (m.wi_ms - s_ema_wi);
            }

            if ((s_hud_tick++ % 15u) == 0u && s_ring_fill > 0u)
            {
                std::array<double, k_ring_n> tmp;
                double sum_f = 0.0, sum_g = 0.0;
                for (size_t i = 0; i < s_ring_fill; ++i)
                {
                    sum_f += s_frame_ring[i];
                    sum_g += s_gpu_ring[i];
                    tmp[i] = s_frame_ring[i];
                }
                std::sort(tmp.begin(), tmp.begin() + s_ring_fill);
                s_avg_frame = sum_f / static_cast<double>(s_ring_fill);
                s_p99_frame = tmp[std::min(s_ring_fill - 1u, (s_ring_fill * 99u) / 100u)];

                for (size_t i = 0; i < s_ring_fill; ++i)
                    tmp[i] = s_gpu_ring[i];
                std::sort(tmp.begin(), tmp.begin() + s_ring_fill);
                s_avg_gpu = sum_g / static_cast<double>(s_ring_fill);
                s_p99_gpu = tmp[std::min(s_ring_fill - 1u, (s_ring_fill * 99u) / 100u)];
            }

            double const fps_avg = s_avg_frame > 0.001 ? (1000.0 / s_avg_frame) : 0.0;
            double const fps_1pct = s_p99_frame > 0.001 ? (1000.0 / s_p99_frame) : 0.0;
            auto* font = Device.Statistic->Font();
            float const prev_h = font->GetHeight();
            font->SetAligment(CGameFont::alLeft);
            font->SetHeightI(0.017f);
            font->SetColor(0xff90ffb0u);
            font->OutSet(16.0f, 16.0f);
            font->OutNext("R5 Perf (%ux%u@%ux)  FPS: %.1f (1%%: %.1f)  Frame: %.2fms (p99 %.2f)  GPU: %.2fms (p99 %.2f)",
                w, h, msaa, fps_avg, fps_1pct, s_avg_frame, s_p99_frame, s_avg_gpu, s_p99_gpu);
            font->SetColor(0xffd8f0ffu);
            font->OutNext("GPU ms: prep=%.2f sun=%.2f loc=%.2f sec=%.2f ext=%.2f ao=%.2f sss=%.2f vol=%.2f blm=%.2f cmb=%.2f",
                s_ema_g[1], s_ema_g[2], s_ema_g[3], s_ema_g[4], s_ema_g[5],
                s_ema_g[6], s_ema_g[7], s_ema_g[8], s_ema_g[9], s_ema_g[11]);
            font->OutNext("CPU ms: fm=%.2f calc=%.2f cap=%.2f rt=%.2f mtw=%.2f beg=%.2f(i=%.2f)",
                s_ema_fm, s_ema_calc, s_ema_tot, s_ema_rt, s_ema_mtw, s_ema_beg, s_ema_wi);
            font->OutNext("RHI: world=%u ogf=%u grass=%u sun=%u loc=%u part=%u wrk=%u dw=%llu sync=%llu pre=%llu vka=%llu/%llu",
                m.counts.batches, m.counts.models, m.counts.grass_instances,
                m.shadow_casters, m.local_shadow_faces, m.particle_draws, m.workers,
                static_cast<unsigned long long>(m.desc_written),
                static_cast<unsigned long long>(m.sync_up),
                static_cast<unsigned long long>(m.pre_up),
                static_cast<unsigned long long>(m.vka_live),
                static_cast<unsigned long long>(m.vka_tot));
            if (ps_r5_perf_hud >= 2)
            {
                if (::g_r5_hot_ucl[0])
                    font->OutNext("UCL: %s", ::g_r5_hot_ucl);
                if (::g_r5_hot_shd[0])
                    font->OutNext("SHD: %s", ::g_r5_hot_shd);
            }
            font->OnRender();
            font->SetHeight(prev_h);
            font->SetColor(0xffffffffu);
        }
    }

    void collect_off_frustum_shadow_casters(
        vk::scene_lighting const& lighting,
        vk::scene_camera const& camera,
        float sun_near,
        bool sun_enabled,
        IRenderable const* actor_ignore)
    {
        if (!m_scene || !g_SpatialSpace)
            return;
        m_scene->clear_shadow_submissions();
        m_shadow_renderables_seen.clear();

        auto query_sphere = [&](Fvector const& center, float radius, bool only_unoptimized = false)
        {
            if (radius <= 0.1f)
                return;
            g_SpatialSpace->q_sphere(m_lst_shadow_renderables, 0, STYPE_RENDERABLE, center, radius);
            for (ISpatial* spatial : m_lst_shadow_renderables)
            {
                IRenderable* renderable = spatial->dcast_Renderable();
                if (!renderable || renderable == actor_ignore)
                    continue;
                if (std::binary_search(m_visible_renderables.begin(), m_visible_renderables.end(), renderable))
                    continue;
                IRenderVisual* visual = renderable->renderable.visual;
                if (!visual)
                    continue;
                if (only_unoptimized && !visual->flags.test(IRenderVisualFlags::eIgnoreOptimization))
                    continue;
                if (!m_shadow_renderables_seen.insert(renderable).second)
                    continue;
                if (CObject* obj = spatial->dcast_CObject(); obj && (!obj->getVisible() || obj->getDestroy()))
                    continue;
                u32 const vtype = visual->getType();
                if (vtype == MT_PARTICLE_EFFECT || vtype == MT_PARTICLE_GROUP)
                    continue;
                Fmatrix const& xf = renderable->renderable.xform;
                if (!std::isfinite(xf.c.x) || !std::isfinite(xf.c.y) || !std::isfinite(xf.c.z))
                    continue;
                m_scene->submit_shadow_caster(*visual, xf, renderable);
            }
        };

        for (auto const& dl : lighting.dynamic_lights)
        {
            if (!dl.casts_shadow || dl.range <= 0.1f || !std::isfinite(dl.range))
                continue;
            Fvector const center{dl.position[0], dl.position[1], dl.position[2]};
            query_sphere(center, dl.range + 2.0f);
        }

        if (sun_enabled)
        {
            float const sun_luma = std::max({lighting.sun_color[0], lighting.sun_color[1], lighting.sun_color[2]});
            float sx = lighting.sun_direction[0], sy = lighting.sun_direction[1], sz = lighting.sun_direction[2];
            float const slen = std::sqrt(sx * sx + sy * sy + sz * sz);
            if (slen > 1e-5f)
                sy /= slen;
            if (sy <= -0.08f && sun_luma >= 0.02f)
            {
                Fvector const eye{camera.position[0], camera.position[1], camera.position[2]};
                if (!lighting.sun_cascades.optimized)
                {
                    // A caster outside the view can still shadow a visible street below the camera.
                    query_sphere(eye, lighting.sun_cascades.far_half_extent());
                    return;
                }
                float fx = camera.target[0] - camera.position[0];
                float fz = camera.target[2] - camera.position[2];
                float const flen = std::sqrt(fx * fx + fz * fz);
                if (flen > 1e-4f)
                {
                    fx /= flen;
                    fz /= flen;
                }
                else
                {
                    fx = 0.0f;
                    fz = 1.0f;
                }
                float const near_half = std::clamp(sun_near, 12.0f, 30.0f);
                Fvector const center{
                    camera.position[0] + fx * (near_half * 0.6f),
                    camera.position[1],
                    camera.position[2] + fz * (near_half * 0.6f)
                };
                query_sphere(center, near_half * 1.4f);
                // Always capture overhead/far eIgnoreOptimization casters (e.g. flying crows)
                // within the far sun cascade so their shadows don't pop or stall.
                query_sphere(eye, lighting.sun_cascades.far_half_extent(), true);
            }
        }
    }

    vkRenderTarget m_target;
    CModelPool* m_models = nullptr;
    CPSLibrary m_ps_library;
    CHOM m_hom;
    xr_vector<iRender_Visual*> m_visuals;
    xr_vector<vkSector*> m_sectors;
    xr_vector<vkPortal*> m_portals;
    CDB::MODEL* m_rm_portals = nullptr;
    xrXRC m_sectors_xrc;
    xrXRC m_grass_xrc;
    struct
    {
        vk::hud_daylight_sample current{}, target{};
        Fvector eye{0.f, 0.f, 0.f};
        float sky_scale = 0.f;
        u32 frame = 0, next_sample = 0;
        bool initialized = false;
    } m_hud_daylight;
    xrXRC m_ros_xrc;
    xrXRC m_light_xrc;
    IRender_Sector* m_last_sector = nullptr;
    IRenderable* m_current_object = nullptr;
    std::unordered_map<IRenderVisual*, vkROS> m_fallback_ros;
    xr_vector<ISpatial*> m_lst_renderables;
    xr_vector<ISpatial*> m_lst_shadow_renderables;
    std::vector<IRenderable const*> m_visible_renderables;
    std::unordered_set<IRenderable const*> m_shadow_renderables_seen;
    xr_vector<iRender_Visual*> m_particle_visuals;
    xr_vector<vkLight*> m_dynamic_lights;
    std::vector<vk::scene_dynamic_light> m_level_lights;
    std::vector<vk::vk_volumetric_smoke_box> m_fog_volumes;
    float m_prev_world_vp[16] = {};
    bool m_has_prev_world_vp = false;
    std::unique_ptr<vk::vk_game_scene> m_scene;
    vk_world_frame_snapshot m_snapshots[2];
    u32 m_write_slot = 0;
    bool m_was_async_prev_frame = false;
    bool m_no_render_thread_cli = false;
    double m_last_rt_wait_ms = 0.0;
    std::mutex m_metrics_mutex;
    u64 m_metrics_seq = 0;
    vk_render_frame_metrics m_last_metrics = {};
    std::mutex m_pending_wallmarks_mutex;
    std::vector<pending_wallmark_op> m_pending_wallmarks;
    u32 m_capture_clouds_vert_count = 0;
    u32 m_capture_clouds_index_count = 0;
    vk::vk_render_target_pair m_scene_rt;
    u32 m_scene_rt_requested_msaa = 1;
    bool m_scene_pipelines_warmed = false;
    vk::vk_render_target_pair m_distort_rt;
    vk::vk_render_target_pair m_pda_rt;
    vk::vk_render_target_pair m_ao_rt;
    vk::vk_render_target_pair m_ao_blur_rt;
    vk::vk_render_target_pair m_pp_rt;
    vk::vk_render_target_pair m_pp_rt2;
    xray::render::rhi::rhi_texture_handle m_hud_depth = RHI_INVALID_HANDLE;
    u32 m_hud_depth_w = 0;
    u32 m_hud_depth_h = 0;
    vk::vk_render_target_pair m_vol_rt;
    vk::vk_render_target_pair m_bloom_rt0;
    vk::vk_render_target_pair m_bloom_rt1;
    vk::vk_render_target_pair m_lum_rt;
    std::vector<u8> m_lum_rgba;
    vk::vk_render_target_pair m_menu_color;
    vk::vk_render_target_pair m_menu_distortion;
    xray::render::rhi::rhi_buffer_handle m_clouds_vb = RHI_INVALID_HANDLE;
    xray::render::rhi::rhi_buffer_handle m_clouds_ib = RHI_INVALID_HANDLE;
    u32 m_clouds_vert_count = 0;
    u32 m_clouds_index_count = 0;
    Fvector m_exposure_probe_pos{0.f, 0.f, 0.f};
    float m_exposure_open_air = 1.f;
    bool m_exposure_probe_valid = false;
    float m_tm_scale = 1.0f;
    bool m_tm_initialized = false;
    bool m_level_loaded = false;
    bool m_first_gameplay_frame = true;
    bool m_inc3_logged = false;
    bool m_hud_mode = false;
    bool m_ui3d_mode = false;
    bool m_cam_attached = false;
    bool m_invisible = false;
    float m_custom_fov = 0.f;
    double m_last_calc_ms = 0.0;
    Fmatrix m_xform = Fidentity;
    bool m_has_xform = false;
};

vkRender& vk_render_instance()
{
    static vkRender instance;
    return instance;
}

vkDebugRender& vk_debug_render_instance()
{
    static vkDebugRender instance;
    return instance;
}

vkDrawUtils& vk_draw_utils_instance()
{
    static vkDrawUtils instance;
    return instance;
}

bool s_r5_connected = false;
const char* const kR5Tokens[] = {"renderer_r5", nullptr};

IRenderFactory* r5_get_factory()
{
    return xrRender_VK_GetFactory();
}

bool r5_connect(xray::render::BackendInterfaces& out)
{
    s_r5_connected = true;
    xray::render::common::SetVisualBackendOps(nullptr);
    out.render = &vk_render_instance();
    out.factory = xrRender_VK_GetFactory();
    out.du = &vk_draw_utils_instance();
    out.ui_render = xrRender_VK_GetUIRender();
    out.debug_render = &vk_debug_render_instance();
    out.visual_ops = nullptr;
    return true;
}

void r5_register_console()
{
    xrRender_initconsole();
}

void r5_disconnect()
{
    if (s_r5_connected)
    {
        if (vk::vk_render_context::instance().initialized)
            vk::vk_render_context::instance().shutdown();
        s_r5_connected = false;
    }
    xray::render::vulkan::release_vulkan_loader();
    xray::render::common::SetVisualBackendOps(nullptr);
}

bool r5_probe_available_ex(
    const xray::pal::native_surface_handle& surface,
    char* out_reason,
    std::size_t out_reason_cap)
{
    std::string reason;
    if (xray::render::vulkan::probe_vulkan_availability(surface, reason))
        return true;
    if (out_reason && out_reason_cap > 0)
    {
        const std::size_t copy_len = std::min(reason.size(), out_reason_cap - 1);
        std::memcpy(out_reason, reason.data(), copy_len);
        out_reason[copy_len] = '\0';
    }
    return false;
}

const xray::render::BackendDescriptor kR5BackendDescriptor = {
    xray::render::BackendId::R5,
    "xrRender_R5",
    "Vulkan 1.4",
    kR5Tokens,
    &SupportsVulkanRendering,
    nullptr,
    &r5_get_factory,
    &r5_connect,
    &r5_register_console,
    &r5_disconnect,
    false,
    &r5_probe_available_ex,
};
} // namespace

const xray::render::BackendDescriptor& xrRender_R5_GetBackendDescriptor()
{
    return kR5BackendDescriptor;
}

void xrRender_R5_Connect()
{
    xray::render::BackendInterfaces ifaces{};
    r5_connect(ifaces);
    xray::render::LockRendererFactory(ifaces.factory, xray::render::BackendId::R5);
    ::Render = ifaces.render;
    ::RenderFactory = ifaces.factory;
    ::DU = ifaces.du;
    UIRender = ifaces.ui_render;
    DRender = ifaces.debug_render;
    r5_register_console();
    Msg("* Renderer R5 initialized: Vulkan");
}

extern "C" bool SupportsVulkanRendering()
{
    std::string reason;
    return xray::render::vulkan::probe_vulkan_availability({}, reason);
}
