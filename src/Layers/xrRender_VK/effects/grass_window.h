#pragma once

#include <algorithm>
#include <cmath>

namespace xray::render::vulkan
{

// Keep the cached disk larger than the disk drawn by the compute shader.
// The nearest-instance budget can shrink the former in dense patches.
struct grass_window
{
    static constexpr float max_travel = 10.0f;
    float center[3] = {};
    float last_x = 0, last_z = 0;
    float spacing = 0, height = 0, radius = -1;
    float coverage = 0, visible_radius = 0;

    float travel_limit() const noexcept { return std::min(max_travel, coverage * 0.2f); }

    template<class Rebuild>
    bool update(float const camera[3], float new_spacing, float new_height, float requested, Rebuild rebuild)
    {
        float const new_radius = requested <= 1.0f ? 0.0f : std::clamp(requested, 10.0f, 250.0f);
        float const step = std::hypot(camera[0] - last_x, camera[2] - last_z);
        last_x = camera[0];
        last_z = camera[2];
        float offset = std::hypot(camera[0] - center[0], camera[2] - center[2]);
        bool const reset = new_radius != radius || spacing != new_spacing || height != new_height;
        bool const refresh = reset || (radius > 0.0f
            && (offset > travel_limit() || std::abs(camera[1] - center[1]) > max_travel));
        if (refresh)
        {
            std::copy_n(camera, 3, center);
            offset = 0.0f;
            spacing = new_spacing;
            height = new_height;
            radius = new_radius;
            coverage = rebuild(radius);
        }

        // A recenter can move the budget boundary by several metres. Follow
        // it at walking speed, never exposing the edge of the cached disk.
        float const target = std::min(radius, coverage - travel_limit());
        visible_radius = reset ? target : std::clamp(target, visible_radius - step, visible_radius + step);
        visible_radius = std::max(0.0f, std::min(visible_radius, coverage - offset));
        return refresh;
    }
};

} // namespace xray::render::vulkan
