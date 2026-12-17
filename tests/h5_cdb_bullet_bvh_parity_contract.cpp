#include "bullet_cdb_bvh.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

using namespace xray::physics::bullet;

namespace {

int g_failures = 0;

inline void check_impl(bool cond, const char* file, int line, const char* msg)
{
    if (!cond) {
        std::cerr << "[FAIL] " << file << ":" << line << ": " << msg << std::endl;
        ++g_failures;
    }
}

#define CHECK(cond, msg) check_impl((cond), __FILE__, __LINE__, (msg))

struct SyntheticMesh {
    std::vector<Vec3> verts;
    std::vector<CdbTri> tris;

    void add_quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, uint32_t material_id)
    {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        verts.push_back(a);
        verts.push_back(b);
        verts.push_back(c);
        verts.push_back(d);
        CdbTri t0{{base, base + 1, base + 2}, material_id & 0x3FFFu};
        CdbTri t1{{base, base + 2, base + 3}, material_id & 0x3FFFu};
        tris.push_back(t0);
        tris.push_back(t1);
    }
};

SyntheticMesh make_level_feature_mesh()
{
    SyntheticMesh m;
    // Floor at y = 0 (material 1)
    m.add_quad({-20.0f, 0.0f, -20.0f}, {20.0f, 0.0f, -20.0f}, {20.0f, 0.0f, 20.0f}, {-20.0f, 0.0f, 20.0f}, 1);
    // Raised platform at y = 2.5 (material 2)
    m.add_quad({-3.0f, 2.5f, -3.0f}, {3.0f, 2.5f, -3.0f}, {3.0f, 2.5f, 3.0f}, {-3.0f, 2.5f, 3.0f}, 2);
    // Sloped ramp from x=4..10, y=0..3 (material 3)
    m.add_quad({4.0f, 0.0f, -2.0f}, {10.0f, 3.0f, -2.0f}, {10.0f, 3.0f, 2.0f}, {4.0f, 0.0f, 2.0f}, 3);
    // Vertical wall at x = -6 (material 4)
    m.add_quad({-6.0f, 0.0f, -4.0f}, {-6.0f, 0.0f, 4.0f}, {-6.0f, 5.0f, 4.0f}, {-6.0f, 5.0f, -4.0f}, 4);
    // Overhang ceiling at y = 6 (material 5)
    m.add_quad({-5.0f, 6.0f, -5.0f}, {5.0f, 6.0f, -5.0f}, {5.0f, 6.0f, 5.0f}, {-5.0f, 6.0f, 5.0f}, 5);
    return m;
}

// Brute-force Moller-Trumbore reference oracle for ray parity
std::vector<int32_t> brute_force_ray_ids(
    const SyntheticMesh& mesh,
    const Vec3& orig,
    const Vec3& dir_raw,
    float max_range,
    bool cull,
    bool only_nearest,
    float* out_nearest_t = nullptr)
{
    const float len = std::sqrt(dir_raw.x * dir_raw.x + dir_raw.y * dir_raw.y + dir_raw.z * dir_raw.z);
    const Vec3 dir{dir_raw.x / len, dir_raw.y / len, dir_raw.z / len};

    auto sub = [](Vec3 a, Vec3 b) -> Vec3 { return {a.x - b.x, a.y - b.y, a.z - b.z}; };
    auto cross = [](Vec3 a, Vec3 b) -> Vec3 {
        return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    auto dot = [](Vec3 a, Vec3 b) -> float { return a.x * b.x + a.y * b.y + a.z * b.z; };

    std::vector<int32_t> hits;
    float best_t = max_range;
    int32_t best_id = -1;

    for (uint32_t i = 0; i < mesh.tris.size(); ++i) {
        const auto& tri = mesh.tris[i];
        const Vec3 v0 = mesh.verts[tri.verts[0]];
        const Vec3 v1 = mesh.verts[tri.verts[1]];
        const Vec3 v2 = mesh.verts[tri.verts[2]];
        const Vec3 e1 = sub(v1, v0);
        const Vec3 e2 = sub(v2, v0);
        const Vec3 pvec = cross(dir, e2);
        const float det = dot(e1, pvec);
        if (cull) {
            if (det < 1e-6f) continue;
        } else {
            if (std::fabs(det) < 1e-6f) continue;
        }
        const float inv = 1.0f / det;
        const Vec3 tvec = sub(orig, v0);
        const float u = dot(tvec, pvec) * inv;
        if (u < 0.0f || u > 1.0f) continue;
        const Vec3 qvec = cross(tvec, e1);
        const float v = dot(dir, qvec) * inv;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float t = dot(e2, qvec) * inv;
        if (t < 0.0f || t > max_range) continue;

        if (only_nearest) {
            if (t < best_t) {
                best_t = t;
                best_id = static_cast<int32_t>(i);
            }
        } else {
            hits.push_back(static_cast<int32_t>(i));
        }
    }

    if (only_nearest && best_id >= 0) {
        hits.push_back(best_id);
        if (out_nearest_t) *out_nearest_t = best_t;
    }
    return hits;
}

void test_ray_box_frustum_parity()
{
    const SyntheticMesh mesh = make_level_feature_mesh();
    BulletCdbBvh bvh;
    CHECK(bvh.build(mesh.verts.data(), static_cast<uint32_t>(mesh.verts.size()),
                    mesh.tris.data(), static_cast<uint32_t>(mesh.tris.size())),
          "btOptimizedBvh build must succeed on feature mesh");
    CHECK(bvh.is_built() && bvh.triangle_count() == mesh.tris.size(),
          "BVH must report accurate triangle count");

    // 1. Ray queries (all hits, nearest hit, only first, backface culling)
    struct RayCase {
        Vec3 orig;
        Vec3 dir;
        float range;
    };
    const RayCase rays[] = {
        {{0.0f, 10.0f, 0.0f},  {0.0f, -1.0f, 0.0f}, 50.0f}, // hits ceiling (y=6), platform (y=2.5), floor (y=0)
        {{7.0f, 5.0f, 0.0f},   {0.0f, -1.0f, 0.0f}, 20.0f}, // hits sloped ramp + floor
        {{-10.0f, 2.0f, 0.0f}, {1.0f, 0.0f, 0.0f},  30.0f}, // hits vertical wall at x=-6
        {{0.0f, 10.0f, 0.0f},  {0.0f, 1.0f, 0.0f},  50.0f}, // misses everything
    };

    std::vector<CdbHitResult> out;
    for (const RayCase& rc : rays) {
        // All-hits parity
        bvh.ray_query(rc.orig, rc.dir, rc.range, 0, out);
        const auto ref_all = brute_force_ray_ids(mesh, rc.orig, rc.dir, rc.range, false, false);
        std::set<int32_t> got_ids;
        for (const auto& h : out) got_ids.insert(h.id);
        std::set<int32_t> ref_ids(ref_all.begin(), ref_all.end());
        CHECK(got_ids == ref_ids, "BulletCdbBvh all-hits ray_query must match brute-force oracle");

        // Nearest-hit parity
        bvh.ray_query(rc.orig, rc.dir, rc.range, kCdbOptOnlyNearest, out);
        float ref_t = 0.0f;
        const auto ref_near = brute_force_ray_ids(mesh, rc.orig, rc.dir, rc.range, false, true, &ref_t);
        CHECK(out.size() == ref_near.size(), "BulletCdbBvh OPT_ONLYNEAREST count must match oracle");
        if (!out.empty() && !ref_near.empty()) {
            CHECK(std::fabs(out[0].range - ref_t) < 1e-4f, "OPT_ONLYNEAREST range must match oracle");
        }

        // Backface cull parity
        bvh.ray_query(rc.orig, rc.dir, rc.range, kCdbOptCull, out);
        const auto ref_cull = brute_force_ray_ids(mesh, rc.orig, rc.dir, rc.range, true, false);
        std::set<int32_t> got_cull;
        for (const auto& h : out) got_cull.insert(h.id);
        std::set<int32_t> exp_cull(ref_cull.begin(), ref_cull.end());
        CHECK(got_cull == exp_cull, "BulletCdbBvh OPT_CULL ray_query must match oracle");
    }

    // OPT_ONLYFIRST must return at most 1 hit
    bvh.ray_query({0.0f, 10.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 50.0f, kCdbOptOnlyFirst, out);
    CHECK(out.size() == 1, "OPT_ONLYFIRST must early-exit after first hit");

    // 2. Box query parity (full SAT test)
    bvh.box_query({0.0f, 2.5f, 0.0f}, {1.0f, 0.5f, 1.0f}, kCdbOptFullTest, out);
    CHECK(!out.empty(), "Box query around raised platform must hit platform triangles");
    bool found_platform = false;
    bool found_floor = false;
    for (const auto& h : out) {
        if ((h.dummy & 0x3FFFu) == 2u) found_platform = true;
        if ((h.dummy & 0x3FFFu) == 1u) found_floor = true;
    }
    CHECK(found_platform && !found_floor, "Box query at y=2.5+/-0.5 must hit platform (mat=2) and NOT floor (mat=1)");

    // 3. Frustum query parity (axis-aligned box frustum enclosing platform only: x,z in [-4,4], y in [1.5, 4.0])
    // X-Ray plane convention: dot(n, p) + d <= 0 is INSIDE
    const CdbPlane frustum[6] = {
        { 1.0f,  0.0f,  0.0f, -4.0f}, // x <= 4
        {-1.0f,  0.0f,  0.0f, -4.0f}, // x >= -4
        { 0.0f,  1.0f,  0.0f, -4.0f}, // y <= 4
        { 0.0f, -1.0f,  0.0f,  1.5f}, // y >= 1.5
        { 0.0f,  0.0f,  1.0f, -4.0f}, // z <= 4
        { 0.0f,  0.0f, -1.0f, -4.0f}, // z >= -4
    };
    bvh.frustum_query(frustum, 6, kCdbOptFullTest, out);
    CHECK(!out.empty(), "Frustum query must detect platform inside frustum");
    bool f_platform = false;
    bool f_ceiling = false;
    bool f_floor = false;
    for (const auto& h : out) {
        const uint32_t mat = h.dummy & 0x3FFFu;
        if (mat == 2u) f_platform = true;
        if (mat == 5u) f_ceiling = true;
        if (mat == 1u) f_floor = true;
    }
    CHECK(f_platform && !f_ceiling && !f_floor,
          "Frustum query with OPT_FULL_TEST must isolate platform without leaking ceiling or floor");
}

// 4. Multithreaded lock-free stress test + 10k+ triangle build/query performance check
void test_multithreaded_and_large_mesh()
{
    // Generate 80x80 terrain heightfield grid = 12,800 triangles
    constexpr int N = 80;
    SyntheticMesh grid;
    grid.verts.reserve(static_cast<size_t>((N + 1) * (N + 1)));
    for (int z = 0; z <= N; ++z) {
        for (int x = 0; x <= N; ++x) {
            const float fx = static_cast<float>(x) - N * 0.5f;
            const float fz = static_cast<float>(z) - N * 0.5f;
            const float fy = std::sin(fx * 0.25f) * std::cos(fz * 0.25f) * 2.0f;
            grid.verts.push_back({fx, fy, fz});
        }
    }
    grid.tris.reserve(static_cast<size_t>(N * N * 2));
    for (int z = 0; z < N; ++z) {
        for (int x = 0; x < N; ++x) {
            const uint32_t i0 = static_cast<uint32_t>(z * (N + 1) + x);
            const uint32_t i1 = i0 + 1;
            const uint32_t i2 = i0 + (N + 1);
            const uint32_t i3 = i2 + 1;
            grid.tris.push_back({{i0, i2, i1}, 1u});
            grid.tris.push_back({{i1, i2, i3}, 1u});
        }
    }

    const auto t0 = std::chrono::steady_clock::now();
    BulletCdbBvh bvh;
    CHECK(bvh.build(grid.verts.data(), static_cast<uint32_t>(grid.verts.size()),
                    grid.tris.data(), static_cast<uint32_t>(grid.tris.size())),
          "Large 12,800-tri btOptimizedBvh build must succeed");
    const auto t1 = std::chrono::steady_clock::now();
    const double build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    CHECK(build_ms < 2000.0, "12,800-tri BVH build must complete well under 2 seconds");

    // Precompute deterministic reference results for 128 ray probes
    constexpr int kProbes = 128;
    std::vector<float> ref_ranges(kProbes, -1.0f);
    std::vector<int32_t> ref_ids(kProbes, -1);
    {
        std::vector<CdbHitResult> tmp;
        for (int i = 0; i < kProbes; ++i) {
            const float x = -35.0f + 70.0f * (static_cast<float>(i) / static_cast<float>(kProbes - 1));
            const float z = -30.0f + 60.0f * (static_cast<float>((i * 37) % kProbes) / static_cast<float>(kProbes - 1));
            bvh.ray_query({x, 20.0f, z}, {0.0f, -1.0f, 0.0f}, 50.0f, kCdbOptOnlyNearest, tmp);
            CHECK(tmp.size() == 1, "Downward probe over terrain grid must hit exactly 1 nearest triangle");
            if (!tmp.empty()) {
                ref_ranges[i] = tmp[0].range;
                ref_ids[i] = tmp[0].id;
            }
        }
    }

    // Launch 8 concurrent worker threads hammering the shared BVH without any mutex
    constexpr int kThreads = 8;
    std::atomic<int> mt_mismatches{0};
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            std::vector<CdbHitResult> local_hits;
            for (int rep = 0; rep < 8; ++rep) {
                for (int i = 0; i < kProbes; ++i) {
                    const int idx = (i + t * 13 + rep * 7) % kProbes;
                    const float x = -35.0f + 70.0f * (static_cast<float>(idx) / static_cast<float>(kProbes - 1));
                    const float z = -30.0f + 60.0f * (static_cast<float>((idx * 37) % kProbes) / static_cast<float>(kProbes - 1));
                    bvh.ray_query({x, 20.0f, z}, {0.0f, -1.0f, 0.0f}, 50.0f, kCdbOptOnlyNearest, local_hits);
                    if (local_hits.size() != 1 ||
                        local_hits[0].id != ref_ids[idx] ||
                        std::fabs(local_hits[0].range - ref_ranges[idx]) > 1e-6f) {
                        mt_mismatches.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                bvh.box_query({0.0f, 0.0f, 0.0f}, {2.0f, 5.0f, 2.0f}, kCdbOptFullTest, local_hits);
                if (local_hits.empty()) {
                    mt_mismatches.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& th : workers) {
        th.join();
    }
    CHECK(mt_mismatches.load() == 0,
          "8-thread concurrent lock-free btOptimizedBvh queries must produce 100% bit-identical results");
}

} // namespace

int main()
{
    test_ray_box_frustum_parity();
    test_multithreaded_and_large_mesh();

    if (g_failures == 0) {
        std::cout << "[PASS] h5_cdb_bullet_bvh_parity_contract: ray/box/frustum parity and 8-thread MT stress passed." << std::endl;
        return 0;
    }
    std::cerr << "[FAIL] h5_cdb_bullet_bvh_parity_contract: " << g_failures << " check(s) failed." << std::endl;
    return 1;
}
