#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace xray::render::vulkan
{
using hud_light_cube = std::array<float, 6>; // +X, -X, +Y, -Y, +Z, -Z
using hud_point = std::array<float, 3>;

struct hud_daylight_sample
{
    hud_light_cube directional{};
    float bounce = 0.f;
};

struct sky_probe_ray
{
    float distance;
    float transmission = 1.f;
};

struct overhead_sky_sample
{
    float openness = 0.f;
    float visible_light = 0.f;
};

template<class Trace>
overhead_sky_sample sample_overhead_sky(hud_point const& origin, float range, Trace&& trace)
{
    // Sample the upper hemisphere around the zenith. A single vertical ray
    // switches abruptly between full shade and full sky at eaves and doorways.
    constexpr hud_point sky_directions[] =
    {
        {0.f, 1.f, 0.f},
        { 0.6f, 0.8f, 0.f}, {-0.6f, 0.8f, 0.f}, {0.f, 0.8f,  0.6f}, {0.f, 0.8f, -0.6f},
        { 0.424264f, 0.8f,  0.424264f}, {-0.424264f, 0.8f,  0.424264f},
        { 0.424264f, 0.8f, -0.424264f}, {-0.424264f, 0.8f, -0.424264f}
    };
    overhead_sky_sample sample;
    for (auto const& dir : sky_directions)
    {
        auto const ray = trace(origin, dir, range);
        if (ray.distance >= range)
        {
            sample.openness += 1.f;
            sample.visible_light += ray.transmission;
        }
    }
    float const inv_count = 1.f / float(std::size(sky_directions));
    sample.openness *= inv_count;
    sample.visible_light *= inv_count;
    return sample;
}

// A window can face a fence or another building. Trace a short path to the
// opening, then test sky visibility there instead of requiring a clear horizon.
template<class Trace>
hud_daylight_sample sample_hud_daylight(hud_point const& origin, float sky_scale, Trace&& trace, float outdoors = 0.f)
{
    hud_daylight_sample sample;
    if (sky_scale <= 0.f)
        return sample;

    constexpr hud_point up{0.f, 1.f, 0.f};
    constexpr float sky_range = 15.f;
    auto const sky = sample_overhead_sky(origin, sky_range, trace);
    float const outdoor_bounce = std::min(0.30f, 3.75f * sky_scale);
    // Account for diffuse light reflected by the surroundings outdoors,
    // including where a trunk or branch blocks much of the upper hemisphere.
    float const blocked_fraction = 1.f - sky.openness;
    sample.bounce = outdoor_bounce * (sky.visible_light + 0.30f * outdoors * blocked_fraction);
    float const via_opening = blocked_fraction * (1.f - outdoors);
    if (via_opening <= 0.f)
        return sample;

    constexpr int steps = 24;
    static auto const directions = []
    {
        constexpr float elevations[] = {-0.42f, -0.22f, 0.f, 0.22f, 0.42f, 0.62f};
        std::array<hud_point, steps * std::size(elevations)> result{};
        for (size_t i = 0; i < result.size(); ++i)
        {
            float const angle = (float(i % steps) + 0.5f * float((i / steps) % 2)) * (6.2831853f / steps);
            float const y = elevations[i / steps];
            float const horizontal = std::sqrt(1.f - y * y);
            result[i] = {horizontal * std::cos(angle), y, horizontal * std::sin(angle)};
        }
        return result;
    }();

    float weight = 0.f;
    for (auto const& dir : directions)
    {
        // Check for sky at several points in the gap outside the aperture.
        // Farther points can already be beneath another roof or overhang.
        auto const toward_opening = trace(origin, dir, 5.f);
        float const clear_distance = toward_opening.distance - 0.05f;
        float visible_light = 0.f;
        float last_distance = 0.f;
        for (float distance : {0.45f, 1.1f, 2.2f, 3.5f, 5.f})
        {
            distance = std::min(distance, clear_distance);
            if (distance < 0.25f || distance < last_distance + 0.15f)
                break;
            hud_point const point{origin[0] + distance * dir[0], origin[1] + distance * dir[1],
                origin[2] + distance * dir[2]};
            auto const sky_ray = trace(point, up, sky_range);
            if (sky_ray.distance >= sky_range)
            {
                visible_light = std::min(toward_opening.transmission, sky_ray.transmission);
                break;
            }
            last_distance = distance;
        }
        float const contribution = 0.5f * sky_scale * visible_light;
        weight += contribution;
        sample.directional[dir[0] > 0.f ? 0 : 1] += std::abs(dir[0]) * contribution;
        sample.directional[2] += 0.5f * contribution;
        sample.directional[dir[2] > 0.f ? 4 : 5] += std::abs(dir[2]) * contribution;
    }

    for (float& face : sample.directional)
        face = via_opening * std::min(0.20f, face);
    // Reflected light through an opening is weaker than under open sky.
    float const window_bounce = std::min(0.5f * outdoor_bounce, 0.55f * weight);
    sample.bounce += window_bounce * via_opening;
    return sample;
}
} // namespace xray::render::vulkan
