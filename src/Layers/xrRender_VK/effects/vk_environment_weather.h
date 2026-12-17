#pragma once

#include "effects/vk_particles_wallmarks.h"
#include "scene/vk_scene_renderer.h"

#include <string>
#include <vector>

namespace xray::render::vulkan
{

struct weather_keyframe
{
    float hour = 12.0f; // [0..24)
    float sun_direction[3] = {-0.4f, -0.8f, 0.4f};
    float sun_color[3]     = {1.0f, 0.95f, 0.85f};
    float ambient_color[3] = {0.25f, 0.28f, 0.35f};
    float fog_color[3]     = {0.55f, 0.62f, 0.72f};
    float fog_distance     = 250.0f;
    float rain_density     = 0.0f;
    float wind_velocity[3] = {1.5f, 0.0f, 0.5f};
    std::string sky_texture = "sky_day";
};

struct weather_state
{
    float sun_direction[3] = {-0.4f, -0.8f, 0.4f};
    float sun_color[3]     = {1.0f, 0.95f, 0.85f};
    float ambient_color[3] = {0.25f, 0.28f, 0.35f};
    float fog_color[3]     = {0.55f, 0.62f, 0.72f};
    float fog_distance     = 250.0f;
    float rain_density     = 0.0f;
    float wind_velocity[3] = {1.5f, 0.0f, 0.5f};
    float sky_blend        = 0.0f;
    float wetness          = 0.0f;
    float thunder_flash    = 0.0f;
    std::string sky0_name;
    std::string sky1_name;
};

class XRAY_RENDER_VK_API vk_weather_cycle
{
public:
    vk_weather_cycle();

    void clear();
    void load_default_24h_preset();
    void add_keyframe(weather_keyframe kf);

    weather_state evaluate(float hour_0_to_24) const;
    void step_environment(float hour_0_to_24, float dt);

    float wetness() const noexcept { return m_wetness; }
    float thunder_flash() const noexcept { return m_thunder_flash; }
    void trigger_thunderbolt(float intensity = 1.0f) noexcept { m_thunder_flash = intensity; }

private:
    std::vector<weather_keyframe> m_keyframes;
    float m_wetness = 0.0f;
    float m_thunder_flash = 0.0f;
};

class XRAY_RENDER_VK_API vk_weather_effects_renderer
{
public:
    void render_rain(
        vk_effects_renderer& renderer,
        scene_camera const& camera,
        weather_state const& weather,
        float time_sec,
        rhi::rhi_texture_handle rain_tex = RHI_INVALID_HANDLE) const;

    void render_thunderbolt(
        vk_effects_renderer& renderer,
        scene_camera const& camera,
        float const bolt_start[3],
        float const bolt_end[3],
        float intensity,
        rhi::rhi_texture_handle bolt_tex = RHI_INVALID_HANDLE) const;

    void render_lens_flare(
        vk_effects_renderer& renderer,
        scene_camera const& camera,
        weather_state const& weather,
        rhi::rhi_texture_handle flare_tex = RHI_INVALID_HANDLE,
        float sun_radius = 0.08f) const;
};

} // namespace xray::render::vulkan
