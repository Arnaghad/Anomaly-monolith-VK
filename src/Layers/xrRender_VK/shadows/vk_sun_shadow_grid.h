#pragma once

#include <algorithm>
#include <cmath>

namespace xray::render::vulkan
{

// Keep the shadow texels anchored near the viewer as the sun moves. Snapping
// against the world origin alone makes the grid slide by distance * angle.
class sun_shadow_grid
{
public:
    // The light direction is normalized and points down (y < 0).
    void update(float x, float y, float z, float const camera[3]) noexcept
    {
        // Shortest rotation from straight down to the light direction. This
        // avoids switching the up vector abruptly when the sun is overhead.
        float const k = 1.0f / (1.0f - y);
        float const basis[16] = {
            1.0f - x * x * k, x, -x * z * k, 0.0f,
            -x * z * k, z, 1.0f - z * z * k, 0.0f,
            x, y, z, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f
        };
        // Compensate only for rotation. Translation of the camera must still
        // advance the grid in whole texels, even when the sun is moving.
        if (m_basis[15] != 0.0f)
            for (int row = 0; row < 2; ++row)
                for (int i = 0; i < 3; ++i)
                    m_offset[row] += (double(basis[4 * row + i]) - m_basis[4 * row + i]) * camera[i];
        std::copy_n(basis, 16, m_basis);
    }

    void build_view(float const focus[3], float texel, float depth,
        float (&view)[16], float (&center)[3]) const noexcept
    {
        std::copy_n(m_basis, 16, view);
        float snapped[3];
        for (int row = 0; row < 3; ++row)
        {
            auto const* axis = m_basis + row * 4;
            double const p = double(axis[0]) * focus[0] + double(axis[1]) * focus[1] + double(axis[2]) * focus[2];
            snapped[row] = row == 2 ? float(std::floor(p))
                : float(m_offset[row] + std::floor((p - m_offset[row]) / texel) * texel);
            view[4 * row + 3] = -snapped[row];
        }
        view[11] += depth * 0.5f;
        for (int i = 0; i < 3; ++i)
            center[i] = view[i] * snapped[0] + view[4 + i] * snapped[1] + view[8 + i] * snapped[2];
    }

private:
    float m_basis[16] = {};
    double m_offset[2] = {};
};

} // namespace xray::render::vulkan
