#include "effects/vk_environment_weather.h"

#include <algorithm>
#include <cmath>

namespace xray::render::vulkan
{

namespace
{

float lerpf(float a, float b, float t) noexcept
{
    return a + (b - a) * t;
}

void normalize3(float v[3]) noexcept
{
    float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len > 1e-6f)
    {
        v[0] /= len;
        v[1] /= len;
        v[2] /= len;
    }
}

void cross3(float const a[3], float const b[3], float out[3]) noexcept
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

} // namespace

vk_weather_cycle::vk_weather_cycle()
{
    load_default_24h_preset();
}

void vk_weather_cycle::clear()
{
    m_keyframes.clear();
}

void vk_weather_cycle::load_default_24h_preset()
{
    m_keyframes.clear();
    m_keyframes.push_back({ 0.0f,  {-0.2f, -0.4f, 0.8f}, {0.10f, 0.14f, 0.28f}, {0.06f, 0.08f, 0.14f}, {0.05f, 0.06f, 0.10f}, 140.0f, 0.65f, {3.0f, 0.0f, 1.5f}, "sky_storm_night"});
    m_keyframes.push_back({ 6.0f,  { 0.7f, -0.3f, 0.5f}, {0.95f, 0.55f, 0.35f}, {0.22f, 0.18f, 0.20f}, {0.55f, 0.45f, 0.42f}, 220.0f, 0.05f, {1.2f, 0.0f, 0.4f}, "sky_dawn"});
    m_keyframes.push_back({12.0f,  {-0.3f, -0.9f, 0.3f}, {1.00f, 0.96f, 0.90f}, {0.32f, 0.34f, 0.38f}, {0.65f, 0.72f, 0.80f}, 300.0f, 0.00f, {1.0f, 0.0f, 0.3f}, "sky_day"});
    m_keyframes.push_back({19.0f,  {-0.8f, -0.25f, 0.4f}, {0.92f, 0.42f, 0.22f}, {0.20f, 0.14f, 0.16f}, {0.48f, 0.32f, 0.28f}, 200.0f, 0.35f, {2.5f, 0.0f, 1.0f}, "sky_sunset"});
}

void vk_weather_cycle::add_keyframe(weather_keyframe kf)
{
    kf.hour = std::fmod(kf.hour, 24.0f);
    if (kf.hour < 0.0f)
        kf.hour += 24.0f;
    m_keyframes.push_back(std::move(kf));
    std::sort(m_keyframes.begin(), m_keyframes.end(), [](auto const& a, auto const& b)
    {
        return a.hour < b.hour;
    });
}

weather_state vk_weather_cycle::evaluate(float hour_0_to_24) const
{
    weather_state out;
    out.wetness = m_wetness;
    out.thunder_flash = m_thunder_flash;
    if (m_keyframes.empty())
        return out;

    float h = std::fmod(hour_0_to_24, 24.0f);
    if (h < 0.0f)
        h += 24.0f;

    size_t idx0 = m_keyframes.size() - 1;
    size_t idx1 = 0;
    for (size_t i = 0; i < m_keyframes.size(); ++i)
    {
        if (m_keyframes[i].hour <= h)
            idx0 = i;
    }
    idx1 = (idx0 + 1) % m_keyframes.size();

    auto const& a = m_keyframes[idx0];
    auto const& b = m_keyframes[idx1];
    float span = b.hour - a.hour;
    if (span <= 0.0f)
        span += 24.0f;
    float delta = h - a.hour;
    if (delta < 0.0f)
        delta += 24.0f;
    float const t = (m_keyframes.size() == 1 || span < 1e-5f) ? 0.0f : std::clamp(delta / span, 0.0f, 1.0f);

    for (int i = 0; i < 3; ++i)
    {
        out.sun_direction[i] = lerpf(a.sun_direction[i], b.sun_direction[i], t);
        out.sun_color[i]     = lerpf(a.sun_color[i], b.sun_color[i], t);
        out.ambient_color[i] = lerpf(a.ambient_color[i], b.ambient_color[i], t);
        out.fog_color[i]     = lerpf(a.fog_color[i], b.fog_color[i], t);
        out.wind_velocity[i] = lerpf(a.wind_velocity[i], b.wind_velocity[i], t);
    }
    normalize3(out.sun_direction);
    out.fog_distance = lerpf(a.fog_distance, b.fog_distance, t);
    out.rain_density = lerpf(a.rain_density, b.rain_density, t);
    out.sky_blend = t;
    out.sky0_name = a.sky_texture;
    out.sky1_name = b.sky_texture;
    return out;
}

void vk_weather_cycle::step_environment(float hour_0_to_24, float dt)
{
    auto const ws = evaluate(hour_0_to_24);
    if (ws.rain_density > 0.05f)
        m_wetness = std::min(1.0f, m_wetness + dt * 0.25f * ws.rain_density);
    else
        m_wetness = std::max(0.0f, m_wetness - dt * 0.05f);

    m_thunder_flash = std::max(0.0f, m_thunder_flash - dt * 2.5f);
}

void vk_weather_effects_renderer::render_rain(
    vk_effects_renderer& renderer,
    scene_camera const& camera,
    weather_state const& weather,
    float time_sec,
    rhi::rhi_texture_handle rain_tex) const
{
    if (weather.rain_density <= 0.01f)
        return;

    u32 const drop_count = static_cast<u32>(std::clamp(weather.rain_density, 0.0f, 1.0f) * 64.0f);
    std::vector<scene_vertex> verts;
    verts.reserve(drop_count * 6);

    float fwd[3] = {
        camera.target[0] - camera.position[0],
        camera.target[1] - camera.position[1],
        camera.target[2] - camera.position[2]
    };
    normalize3(fwd);
    float right[3] = {};
    cross3(camera.up, fwd, right);
    normalize3(right);

    for (u32 i = 0; i < drop_count; ++i)
    {
        float const rx = std::sin(float(i) * 12.9898f) * 3.5f;
        float const rz = 2.0f + std::abs(std::cos(float(i) * 78.233f)) * 4.0f;
        float const ry_cycle = std::fmod(float(i) * 0.71f - time_sec * 6.0f, 4.0f);
        float const ry = (ry_cycle < -2.0f ? ry_cycle + 4.0f : ry_cycle);

        float const cx = camera.position[0] + fwd[0] * rz + right[0] * rx;
        float const cy = camera.position[1] + ry;
        float const cz = camera.position[2] + fwd[2] * rz + right[2] * rx;

        float const hw = 0.03f;
        float const hh = 0.35f;
        float const slant_x = weather.wind_velocity[0] * 0.04f;

        auto mk = [&](float dx, float dy, float u, float v)
        {
            scene_vertex sv;
            sv.pos[0] = cx + right[0] * dx;
            sv.pos[1] = cy + dy;
            sv.pos[2] = cz + right[2] * dx;
            sv.uv[0] = u;
            sv.uv[1] = v;
            sv.color[0] = 0.75f; sv.color[1] = 0.85f; sv.color[2] = 1.0f;
            sv.color[3] = 0.55f * weather.rain_density;
            return sv;
        };

        scene_vertex const tl = mk(-hw + slant_x, +hh, 0.0f, 0.0f);
        scene_vertex const tr = mk(+hw + slant_x, +hh, 1.0f, 0.0f);
        scene_vertex const br = mk(+hw, -hh, 1.0f, 1.0f);
        scene_vertex const bl = mk(-hw, -hh, 0.0f, 1.0f);
        verts.push_back(tl); verts.push_back(tr); verts.push_back(br);
        verts.push_back(tl); verts.push_back(br); verts.push_back(bl);
    }

    renderer.draw_3d_quads(camera, verts.data(), verts.size(), rain_tex, false);
}

void vk_weather_effects_renderer::render_thunderbolt(
    vk_effects_renderer& renderer,
    scene_camera const& camera,
    float const bolt_start[3],
    float const bolt_end[3],
    float intensity,
    rhi::rhi_texture_handle bolt_tex) const
{
    if (intensity <= 0.01f)
        return;

    constexpr int k_segments = 6;
    std::vector<scene_vertex> verts;
    verts.reserve(k_segments * 6);

    float prev[3] = {bolt_start[0], bolt_start[1], bolt_start[2]};
    for (int s = 1; s <= k_segments; ++s)
    {
        float const f = float(s) / float(k_segments);
        float jitter = (s < k_segments) ? std::sin(float(s) * 4.3f) * 0.35f : 0.0f;
        float curr[3] = {
            lerpf(bolt_start[0], bolt_end[0], f) + jitter,
            lerpf(bolt_start[1], bolt_end[1], f),
            lerpf(bolt_start[2], bolt_end[2], f)
        };

        float const hw = 0.12f * intensity;
        auto mk = [&](float const p[3], float dx, float u, float v)
        {
            scene_vertex sv;
            sv.pos[0] = p[0] + dx; sv.pos[1] = p[1]; sv.pos[2] = p[2];
            sv.uv[0] = u; sv.uv[1] = v;
            sv.color[0] = 0.85f; sv.color[1] = 0.92f; sv.color[2] = 1.0f; sv.color[3] = intensity;
            return sv;
        };

        scene_vertex const tl = mk(prev, -hw, 0.0f, 0.0f);
        scene_vertex const tr = mk(prev, +hw, 1.0f, 0.0f);
        scene_vertex const br = mk(curr, +hw, 1.0f, 1.0f);
        scene_vertex const bl = mk(curr, -hw, 0.0f, 1.0f);
        verts.push_back(tl); verts.push_back(tr); verts.push_back(br);
        verts.push_back(tl); verts.push_back(br); verts.push_back(bl);
        prev[0] = curr[0]; prev[1] = curr[1]; prev[2] = curr[2];
    }

    renderer.draw_3d_quads(camera, verts.data(), verts.size(), bolt_tex, true);
}

void vk_weather_effects_renderer::render_lens_flare(
    vk_effects_renderer& renderer,
    scene_camera const& camera,
    weather_state const& weather,
    rhi::rhi_texture_handle flare_tex,
    float sun_radius) const
{
    float const sun_dist = std::clamp(camera.far_plane * 0.85f, 80.0f, 350.0f);
    float sun_pos[3] = {
        camera.position[0] - weather.sun_direction[0] * sun_dist,
        camera.position[1] - weather.sun_direction[1] * sun_dist,
        camera.position[2] - weather.sun_direction[2] * sun_dist
    };

    float fwd[3] = {
        camera.target[0] - camera.position[0],
        camera.target[1] - camera.position[1],
        camera.target[2] - camera.position[2]
    };
    normalize3(fwd);
    float right[3] = {};
    cross3(camera.up, fwd, right);
    normalize3(right);
    float up[3] = {};
    cross3(fwd, right, up);

    float const hs = sun_dist * std::clamp(sun_radius, 0.045f, 0.14f);
    auto mk = [&](float sx, float sy, float u, float v)
    {
        scene_vertex sv;
        sv.pos[0] = sun_pos[0] + right[0] * sx * hs + up[0] * sy * hs;
        sv.pos[1] = sun_pos[1] + right[1] * sx * hs + up[1] * sy * hs;
        sv.pos[2] = sun_pos[2] + right[2] * sx * hs + up[2] * sy * hs;
        sv.uv[0] = u; sv.uv[1] = v;
        sv.color[0] = weather.sun_color[0];
        sv.color[1] = weather.sun_color[1];
        sv.color[2] = weather.sun_color[2];
        sv.color[3] = 0.85f;
        return sv;
    };

    scene_vertex const verts[6] = {
        mk(-1.0f, +1.0f, 0.0f, 0.0f),
        mk(+1.0f, +1.0f, 1.0f, 0.0f),
        mk(+1.0f, -1.0f, 1.0f, 1.0f),
        mk(-1.0f, +1.0f, 0.0f, 0.0f),
        mk(+1.0f, -1.0f, 1.0f, 1.0f),
        mk(-1.0f, -1.0f, 0.0f, 1.0f)
    };
    renderer.draw_3d_quads(camera, verts, 6, flare_tex, true, 0.0f, 0.0f, false, true);
}

} // namespace xray::render::vulkan
