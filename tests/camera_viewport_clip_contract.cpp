#include "../src/xrGame/camera_viewport_clip.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace xray::camera_clip;

namespace {

int g_failures = 0;

void check(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void test_open_room_preserves_full_near_plane()
{
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        99.0f,
        9.0f / 16.0f,
        0.2f);

    // Wall 1.5m to the right (well outside near plane half-width 0.416m)
    const float zn = clip_triangle_safe_near(
        f,
        {1.5f, -3.0f, -3.0f},
        {1.5f,  3.0f, -3.0f},
        {1.5f,  0.0f,  5.0f},
        f.z_max);

    check(std::abs(zn - 0.2f) < 1e-5f, "open room keeps z_near == 0.2");
}

void test_wide_fov_right_wall_no_clipping()
{
    // Exact screenshot scenario: FOV 99 deg, 16:9 (aspect = 9/16), wall 0.25m to the right
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        99.0f,
        9.0f / 16.0f,
        0.2f);

    // At z_near = 0.2, near-plane right edge would be 0.2 * tan_hx = 0.416m > 0.25m (clips!)
    check(0.2f * f.tan_hx > 0.40f, "FOV 99 at 16:9 has wide near-plane half-width > 0.40m");

    float zn = f.z_max;
    zn = clip_triangle_safe_near(f, {0.25f, -2.0f, -2.0f}, {0.25f, 2.0f, -2.0f}, {0.25f, 2.0f, 4.0f}, zn);
    zn = clip_triangle_safe_near(f, {0.25f, -2.0f, -2.0f}, {0.25f, 2.0f,  4.0f}, {0.25f, -2.0f, 4.0f}, zn);

    const float near_right_x = zn * f.tan_hx;
    check(zn < 0.2f, "wide-FOV right wall shrinks z_near below 0.2");
    check(zn >= f.z_min, "wide-FOV right wall keeps z_near >= z_min");
    check(near_right_x + 0.01f < 0.25f, "adjusted near-plane right edge stays strictly inside right wall");
}

void test_narrow_corridor_both_walls_visible()
{
    // 0.44m wide corridor (walls at x = -0.22 and x = +0.22) at FOV 99 deg
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        99.0f,
        9.0f / 16.0f,
        0.2f);

    float zn = f.z_max;
    zn = clip_triangle_safe_near(f, {-0.22f, -2.0f, -2.0f}, {-0.22f, 2.0f, -2.0f}, {-0.22f, 0.0f, 5.0f}, zn);
    zn = clip_triangle_safe_near(f, { 0.22f, -2.0f, -2.0f}, { 0.22f, 2.0f, -2.0f}, { 0.22f, 0.0f, 5.0f}, zn);

    check(zn * f.tan_hx + 0.01f < 0.22f, "narrow corridor near-plane fits strictly inside both walls");
}

void test_front_wall_distance_and_margin()
{
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        75.0f,
        9.0f / 16.0f,
        0.2f,
        0.01f,
        0.015f);

    const float zn = clip_triangle_safe_near(
        f,
        {-2.0f, -2.0f, 0.08f},
        { 2.0f, -2.0f, 0.08f},
        { 0.0f,  2.0f, 0.08f},
        f.z_max);

    check(std::abs(zn - (0.08f - 0.015f)) < 1e-4f, "front wall at 0.08m shrinks z_near to 0.08 - margin");
}

void test_ceiling_and_floor_close_to_eye()
{
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        99.0f,
        9.0f / 16.0f,
        0.2f);

    const float zn = clip_triangle_safe_near(
        f,
        {-2.0f, 0.14f, -2.0f},
        { 2.0f, 0.14f, -2.0f},
        { 0.0f, 0.14f,  4.0f},
        f.z_max);

    check(zn * f.tan_hy + 0.01f < 0.14f, "low ceiling near-plane top edge stays strictly below ceiling");
}

void test_behind_camera_ignored()
{
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        99.0f,
        9.0f / 16.0f,
        0.2f);

    const float zn = clip_triangle_safe_near(
        f,
        {-2.0f, -2.0f, -0.05f},
        { 2.0f, -2.0f, -0.05f},
        { 0.0f,  2.0f, -0.05f},
        f.z_max);

    check(std::abs(zn - 0.2f) < 1e-5f, "wall strictly behind camera does not shrink z_near");
}

void test_extreme_proximity_clamps_to_z_min()
{
    const auto f = make_viewport_clip_frustum(
        {0.0f, 0.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        99.0f,
        9.0f / 16.0f,
        0.2f,
        0.01f,
        0.015f);

    const float zn = clip_triangle_safe_near(
        f,
        {-1.0f, -1.0f, 0.004f},
        { 1.0f, -1.0f, 0.004f},
        { 0.0f,  1.0f, 0.004f},
        f.z_max);

    check(std::abs(zn - 0.01f) < 1e-6f, "wall closer than z_min clamps safely to z_min");
}

void test_rotated_camera_and_query_aabb()
{
    // Camera rotated 90 deg yaw: looking along +X, right along -Z, up along +Y
    const auto f = make_viewport_clip_frustum(
        {10.0f, 2.0f, -5.0f},
        {0.0f, 0.0f, -1.0f},
        {0.0f, 1.0f, 0.0f},
        {1.0f, 0.0f, 0.0f},
        90.0f,
        9.0f / 16.0f,
        0.2f);

    vec3 c{}, h{};
    compute_query_aabb(f, c, h);

    // Wall to the camera's right is at world z = -5.0 - 0.20 = -5.20
    const vec3 wall_pt{10.1f, 2.0f, -5.20f};
    const bool inside_aabb =
        std::abs(wall_pt.x - c.x) <= h.x &&
        std::abs(wall_pt.y - c.y) <= h.y &&
        std::abs(wall_pt.z - c.z) <= h.z;
    check(inside_aabb, "world query AABB encloses nearby rotated-camera wall point");

    const float zn = clip_triangle_safe_near(
        f,
        {8.0f, 0.0f, -5.20f},
        {8.0f, 4.0f, -5.20f},
        {14.0f, 2.0f, -5.20f},
        f.z_max);
    check(zn * f.tan_hx + 0.01f < 0.20f, "rotated camera shrinks z_near to avoid right wall clipping");
}

void test_extract_projection_near_plane()
{
    auto build_m33_m43 = [](float zn, float zf, float& m33, float& m43) {
        const float Q = zf / (zf - zn);
        m33 = Q;
        m43 = -Q * zn;
    };

    float m33 = 0.0f, m43 = 0.0f;
    for (float expected : {0.2f, 0.085f, 0.02f, 0.01f}) {
        build_m33_m43(expected, 450.0f, m33, m43);
        const float extracted = extract_projection_near_plane(m33, m43, 0.2f);
        check(std::abs(extracted - expected) < 1e-5f, "extract_projection_near_plane matches build_projection");
    }

    check(std::abs(extract_projection_near_plane(0.0f, 0.0f, 0.2f) - 0.2f) < 1e-6f,
          "degenerate projection matrix falls back to VIEWPORT_NEAR");
}

} // namespace

int main()
{
    test_open_room_preserves_full_near_plane();
    test_wide_fov_right_wall_no_clipping();
    test_narrow_corridor_both_walls_visible();
    test_front_wall_distance_and_margin();
    test_ceiling_and_floor_close_to_eye();
    test_behind_camera_ignored();
    test_extreme_proximity_clamps_to_z_min();
    test_rotated_camera_and_query_aabb();
    test_extract_projection_near_plane();

    if (g_failures > 0) {
        std::fprintf(stderr, "camera_viewport_clip_contract: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::puts("camera_viewport_clip_contract: ALL PASSED");
    return EXIT_SUCCESS;
}
