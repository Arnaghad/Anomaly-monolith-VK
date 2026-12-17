#pragma once

#include <algorithm>
#include <cmath>

namespace xray::camera_clip {

struct vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct viewport_clip_frustum {
    vec3 eye{};
    vec3 right{1.0f, 0.0f, 0.0f};
    vec3 up{0.0f, 1.0f, 0.0f};
    vec3 dir{0.0f, 0.0f, 1.0f};
    float tan_hx = 1.0f;
    float tan_hy = 1.0f;
    float z_max = 0.2f;
    float z_min = 0.01f;
    float margin = 0.015f;
    float m_x = 0.0f;
    float m_y = 0.0f;
};

constexpr float kDefaultMinViewportNear = 0.01f;
constexpr float kDefaultNearPlaneMargin = 0.015f;
constexpr float kDefaultEyeWallMargin = 0.04f;

inline viewport_clip_frustum make_viewport_clip_frustum(
    vec3 eye,
    vec3 right,
    vec3 up,
    vec3 dir,
    float fov_y_deg,
    float aspect_h_over_w,
    float z_max,
    float z_min = kDefaultMinViewportNear,
    float margin = kDefaultNearPlaneMargin) noexcept
{
    viewport_clip_frustum f{};
    f.eye = eye;
    f.right = right;
    f.up = up;
    f.dir = dir;

    const float clamped_fov_deg = std::clamp(fov_y_deg, 1.0f, 175.0f);
    const float clamped_aspect = std::max(0.05f, aspect_h_over_w);
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

    f.tan_hy = std::tan(clamped_fov_deg * 0.5f * kDegToRad);
    f.tan_hx = f.tan_hy / clamped_aspect;
    f.z_min = std::max(0.005f, z_min);
    f.z_max = std::max(f.z_min, z_max);
    f.margin = std::max(0.0f, margin);
    f.m_x = f.margin * std::sqrt(1.0f + f.tan_hx * f.tan_hx);
    f.m_y = f.margin * std::sqrt(1.0f + f.tan_hy * f.tan_hy);
    return f;
}

inline void compute_query_aabb(
    const viewport_clip_frustum& f,
    vec3& out_center,
    vec3& out_half_extents) noexcept
{
    const float z_far = f.z_max + f.margin;
    const float hx_far = z_far * f.tan_hx + f.m_x;
    const float hy_far = z_far * f.tan_hy + f.m_y;

    auto to_world = [&](float cx, float cy, float cz) noexcept -> vec3 {
        return {
            f.eye.x + f.right.x * cx + f.up.x * cy + f.dir.x * cz,
            f.eye.y + f.right.y * cx + f.up.y * cy + f.dir.y * cz,
            f.eye.z + f.right.z * cx + f.up.z * cy + f.dir.z * cz,
        };
    };

    const vec3 corners[8] = {
        to_world(-f.m_x,   -f.m_y,   0.0f),
        to_world( f.m_x,   -f.m_y,   0.0f),
        to_world(-f.m_x,    f.m_y,   0.0f),
        to_world( f.m_x,    f.m_y,   0.0f),
        to_world(-hx_far,  -hy_far,  z_far),
        to_world( hx_far,  -hy_far,  z_far),
        to_world(-hx_far,   hy_far,  z_far),
        to_world( hx_far,   hy_far,  z_far),
    };

    vec3 mn = corners[0];
    vec3 mx = corners[0];
    for (int i = 1; i < 8; ++i) {
        mn.x = std::min(mn.x, corners[i].x);
        mn.y = std::min(mn.y, corners[i].y);
        mn.z = std::min(mn.z, corners[i].z);
        mx.x = std::max(mx.x, corners[i].x);
        mx.y = std::max(mx.y, corners[i].y);
        mx.z = std::max(mx.z, corners[i].z);
    }

    out_center = {
        0.5f * (mn.x + mx.x),
        0.5f * (mn.y + mx.y),
        0.5f * (mn.z + mx.z),
    };
    out_half_extents = {
        0.5f * (mx.x - mn.x) + 1e-3f,
        0.5f * (mx.y - mn.y) + 1e-3f,
        0.5f * (mx.z - mn.z) + 1e-3f,
    };
}

inline float compute_query_radius(const viewport_clip_frustum& f) noexcept
{
    const float z_far = f.z_max + f.margin;
    const float hx_far = z_far * f.tan_hx + f.m_x;
    const float hy_far = z_far * f.tan_hy + f.m_y;
    return std::sqrt(z_far * z_far + hx_far * hx_far + hy_far * hy_far);
}

namespace detail {

template <typename EvalFn>
inline int clip_poly_le(
    const vec3* in_pts,
    int in_count,
    vec3* out_pts,
    EvalFn&& eval) noexcept
{
    if (in_count <= 0) {
        return 0;
    }

    int out_count = 0;
    vec3 prev = in_pts[in_count - 1];
    float d_prev = eval(prev);
    bool in_prev = (d_prev <= 0.0f);

    for (int i = 0; i < in_count; ++i) {
        const vec3 curr = in_pts[i];
        const float d_curr = eval(curr);
        const bool in_curr = (d_curr <= 0.0f);

        if (in_prev != in_curr) {
            const float denom = d_prev - d_curr;
            const float t = (std::abs(denom) > 1e-12f)
                ? std::clamp(d_prev / denom, 0.0f, 1.0f)
                : 0.0f;
            if (out_count < 16) {
                out_pts[out_count++] = {
                    prev.x + (curr.x - prev.x) * t,
                    prev.y + (curr.y - prev.y) * t,
                    prev.z + (curr.z - prev.z) * t,
                };
            }
        }

        if (in_curr && out_count < 16) {
            out_pts[out_count++] = curr;
        }

        prev = curr;
        d_prev = d_curr;
        in_prev = in_curr;
    }

    return out_count;
}

} // namespace detail

// Computes the largest safe near-plane distance <= current_z_near such that
// no point on triangle (v0, v1, v2) lies inside the margin-padded frustum [0, z_near].
inline float clip_triangle_safe_near(
    const viewport_clip_frustum& f,
    vec3 v0,
    vec3 v1,
    vec3 v2,
    float current_z_near) noexcept
{
    if (current_z_near <= f.z_min) {
        return f.z_min;
    }

    auto to_cam = [&](vec3 p) noexcept -> vec3 {
        const float dx = p.x - f.eye.x;
        const float dy = p.y - f.eye.y;
        const float dz = p.z - f.eye.z;
        return {
            dx * f.right.x + dy * f.right.y + dz * f.right.z,
            dx * f.up.x    + dy * f.up.y    + dz * f.up.z,
            dx * f.dir.x   + dy * f.dir.y   + dz * f.dir.z,
        };
    };

    vec3 poly_a[16];
    vec3 poly_b[16];
    poly_a[0] = to_cam(v0);
    poly_a[1] = to_cam(v1);
    poly_a[2] = to_cam(v2);

    const float z_limit = current_z_near + f.margin;
    if (poly_a[0].z >= z_limit && poly_a[1].z >= z_limit && poly_a[2].z >= z_limit) {
        return current_z_near;
    }
    if (poly_a[0].z <= 0.0f && poly_a[1].z <= 0.0f && poly_a[2].z <= 0.0f) {
        return current_z_near;
    }

    int n = 3;
    n = detail::clip_poly_le(poly_a, n, poly_b, [](vec3 p) noexcept { return -p.z; });
    if (n == 0) return current_z_near;

    n = detail::clip_poly_le(poly_b, n, poly_a, [z_limit](vec3 p) noexcept { return p.z - z_limit; });
    if (n == 0) return current_z_near;

    n = detail::clip_poly_le(poly_a, n, poly_b, [&](vec3 p) noexcept { return  p.x - p.z * f.tan_hx - f.m_x; });
    if (n == 0) return current_z_near;

    n = detail::clip_poly_le(poly_b, n, poly_a, [&](vec3 p) noexcept { return -p.x - p.z * f.tan_hx - f.m_x; });
    if (n == 0) return current_z_near;

    n = detail::clip_poly_le(poly_a, n, poly_b, [&](vec3 p) noexcept { return  p.y - p.z * f.tan_hy - f.m_y; });
    if (n == 0) return current_z_near;

    n = detail::clip_poly_le(poly_b, n, poly_a, [&](vec3 p) noexcept { return -p.y - p.z * f.tan_hy - f.m_y; });
    if (n == 0) return current_z_near;

    float min_z = poly_a[0].z;
    for (int i = 1; i < n; ++i) {
        min_z = std::min(min_z, poly_a[i].z);
    }

    const float safe_near = std::max(f.z_min, min_z - f.margin);
    return std::min(current_z_near, safe_near);
}

// Extracts z_near from X-Ray's left-handed D3D projection matrix where
// _33 = zf / (zf - zn) and _43 = -zn * zf / (zf - zn).
inline float extract_projection_near_plane(float m33, float m43, float fallback_near) noexcept
{
    if (std::isfinite(m33) && std::isfinite(m43) && std::abs(m33) > 1e-4f) {
        const float zn = -m43 / m33;
        if (std::isfinite(zn) && zn > 1e-3f) {
            return zn;
        }
    }
    return fallback_near;
}

} // namespace xray::camera_clip
