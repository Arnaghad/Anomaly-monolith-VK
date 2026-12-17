#include "bullet_cdb_bvh.h"

#include <BulletCollision/BroadphaseCollision/btQuantizedBvh.h>
#include <BulletCollision/CollisionShapes/btOptimizedBvh.h>
#include <BulletCollision/CollisionShapes/btTriangleIndexVertexArray.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace xray::physics::bullet {

namespace {

inline Vec3 vsub(const Vec3& a, const Vec3& b) noexcept
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3 vcross(const Vec3& a, const Vec3& b) noexcept
{
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

inline float vdot(const Vec3& a, const Vec3& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Exact Moller-Trumbore ray-triangle test matching X-Ray xrCDB_ray.cpp
bool intersect_ray_tri(
    const Vec3& orig,
    const Vec3& dir,
    const Vec3& v0,
    const Vec3& v1,
    const Vec3& v2,
    bool cull_backface,
    float max_range,
    float& out_t,
    float& out_u,
    float& out_v) noexcept
{
    constexpr float kEps = 1e-6f;
    const Vec3 e1 = vsub(v1, v0);
    const Vec3 e2 = vsub(v2, v0);
    const Vec3 pvec = vcross(dir, e2);
    const float det = vdot(e1, pvec);

    if (cull_backface) {
        if (det < kEps) {
            return false;
        }
        const Vec3 tvec = vsub(orig, v0);
        const float u = vdot(tvec, pvec);
        if (u < 0.0f || u > det) {
            return false;
        }
        const Vec3 qvec = vcross(tvec, e1);
        const float v = vdot(dir, qvec);
        if (v < 0.0f || u + v > det) {
            return false;
        }
        const float t = vdot(e2, qvec);
        const float inv_det = 1.0f / det;
        const float range = t * inv_det;
        if (range < 0.0f || range > max_range) {
            return false;
        }
        out_t = range;
        out_u = u * inv_det;
        out_v = v * inv_det;
        return true;
    }

    if (det > -kEps && det < kEps) {
        return false;
    }
    const float inv_det = 1.0f / det;
    const Vec3 tvec = vsub(orig, v0);
    const float u = vdot(tvec, pvec) * inv_det;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const Vec3 qvec = vcross(tvec, e1);
    const float v = vdot(dir, qvec) * inv_det;
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    const float range = vdot(e2, qvec) * inv_det;
    if (range < 0.0f || range > max_range) {
        return false;
    }
    out_t = range;
    out_u = u;
    out_v = v;
    return true;
}

// Fast slab ray-AABB overlap test
bool ray_aabb_overlap(
    const Vec3& orig,
    const Vec3& inv_dir,
    float max_range,
    const Vec3& bmin,
    const Vec3& bmax) noexcept
{
    float tmin = 0.0f;
    float tmax = max_range;

    const float o[3] = {orig.x, orig.y, orig.z};
    const float id[3] = {inv_dir.x, inv_dir.y, inv_dir.z};
    const float mn[3] = {bmin.x, bmin.y, bmin.z};
    const float mx[3] = {bmax.x, bmax.y, bmax.z};

    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(id[i])) {
            if (o[i] < mn[i] || o[i] > mx[i]) {
                return false;
            }
            continue;
        }
        float t1 = (mn[i] - o[i]) * id[i];
        float t2 = (mx[i] - o[i]) * id[i];
        if (t1 > t2) {
            std::swap(t1, t2);
        }
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmin > tmax) {
            return false;
        }
    }
    return true;
}

// Exact Akenine-Moller SAT triangle-box overlap test (matches xrCDB_box.cpp)
bool plane_box_overlap(const Vec3& normal, float d, const Vec3& half_ext) noexcept
{
    const float nx = normal.x;
    const float ny = normal.y;
    const float nz = normal.z;
    const float vmin_x = (nx > 0.0f) ? -half_ext.x : half_ext.x;
    const float vmax_x = -vmin_x;
    const float vmin_y = (ny > 0.0f) ? -half_ext.y : half_ext.y;
    const float vmax_y = -vmin_y;
    const float vmin_z = (nz > 0.0f) ? -half_ext.z : half_ext.z;
    const float vmax_z = -vmin_z;

    if (nx * vmin_x + ny * vmin_y + nz * vmin_z + d > 0.0f) {
        return false;
    }
    return (nx * vmax_x + ny * vmax_y + nz * vmax_z + d) >= 0.0f;
}

bool tri_box_overlap(
    const Vec3& box_center,
    const Vec3& half_ext,
    const Vec3& tv0,
    const Vec3& tv1,
    const Vec3& tv2) noexcept
{
    const Vec3 v0 = vsub(tv0, box_center);
    const Vec3 v1 = vsub(tv1, box_center);
    const Vec3 v2 = vsub(tv2, box_center);

    const Vec3 e0 = vsub(v1, v0);
    const Vec3 e1 = vsub(v2, v1);
    const Vec3 e2 = vsub(v0, v2);

    auto axis_test = [](float p0, float p1, float rad) -> bool {
        const float mn = std::min(p0, p1);
        const float mx = std::max(p0, p1);
        return !(mn > rad || mx < -rad);
    };

    // 9 edge cross-product axes
    const float fe0x = std::fabs(e0.x), fe0y = std::fabs(e0.y), fe0z = std::fabs(e0.z);
    if (!axis_test(e0.z * v0.y - e0.y * v0.z, e0.z * v2.y - e0.y * v2.z, fe0z * half_ext.y + fe0y * half_ext.z)) return false;
    if (!axis_test(-e0.z * v0.x + e0.x * v0.z, -e0.z * v2.x + e0.x * v2.z, fe0z * half_ext.x + fe0x * half_ext.z)) return false;
    if (!axis_test(e0.y * v1.x - e0.x * v1.y, e0.y * v2.x - e0.x * v2.y, fe0y * half_ext.x + fe0x * half_ext.y)) return false;

    const float fe1x = std::fabs(e1.x), fe1y = std::fabs(e1.y), fe1z = std::fabs(e1.z);
    if (!axis_test(e1.z * v0.y - e1.y * v0.z, e1.z * v2.y - e1.y * v2.z, fe1z * half_ext.y + fe1y * half_ext.z)) return false;
    if (!axis_test(-e1.z * v0.x + e1.x * v0.z, -e1.z * v2.x + e1.x * v2.z, fe1z * half_ext.x + fe1x * half_ext.z)) return false;
    if (!axis_test(e1.y * v0.x - e1.x * v0.y, e1.y * v1.x - e1.x * v1.y, fe1y * half_ext.x + fe1x * half_ext.y)) return false;

    const float fe2x = std::fabs(e2.x), fe2y = std::fabs(e2.y), fe2z = std::fabs(e2.z);
    if (!axis_test(e2.z * v0.y - e2.y * v0.z, e2.z * v1.y - e2.y * v1.z, fe2z * half_ext.y + fe2y * half_ext.z)) return false;
    if (!axis_test(-e2.z * v0.x + e2.x * v0.z, -e2.z * v1.x + e2.x * v1.z, fe2z * half_ext.x + fe2x * half_ext.z)) return false;
    if (!axis_test(e2.y * v1.x - e2.x * v1.y, e2.y * v2.x - e2.x * v2.y, fe2y * half_ext.x + fe2x * half_ext.y)) return false;

    // 3 AABB axes
    if (std::min({v0.x, v1.x, v2.x}) > half_ext.x || std::max({v0.x, v1.x, v2.x}) < -half_ext.x) return false;
    if (std::min({v0.y, v1.y, v2.y}) > half_ext.y || std::max({v0.y, v1.y, v2.y}) < -half_ext.y) return false;
    if (std::min({v0.z, v1.z, v2.z}) > half_ext.z || std::max({v0.z, v1.z, v2.z}) < -half_ext.z) return false;

    // Triangle plane test
    const Vec3 normal = vcross(e0, e1);
    const float d = -vdot(normal, v0);
    return plane_box_overlap(normal, d, half_ext);
}

bool aabb_overlap(const Vec3& a_min, const Vec3& a_max, const Vec3& b_min, const Vec3& b_max) noexcept
{
    return (a_min.x <= b_max.x && a_max.x >= b_min.x) &&
           (a_min.y <= b_max.y && a_max.y >= b_min.y) &&
           (a_min.z <= b_max.z && a_max.z >= b_min.z);
}

// X-Ray plane convention: dot(n, p) + d <= 0 is INSIDE
bool frustum_aabb_overlap(const CdbPlane* planes, uint32_t plane_count, const Vec3& bmin, const Vec3& bmax) noexcept
{
    for (uint32_t i = 0; i < plane_count; ++i) {
        const CdbPlane& p = planes[i];
        // Negative vertex (most inside along outward normal)
        const float nx = (p.nx >= 0.0f) ? bmin.x : bmax.x;
        const float ny = (p.ny >= 0.0f) ? bmin.y : bmax.y;
        const float nz = (p.nz >= 0.0f) ? bmin.z : bmax.z;
        if (p.nx * nx + p.ny * ny + p.nz * nz + p.d > 0.0f) {
            return false;
        }
    }
    return true;
}

// Sutherland-Hodgman polygon clip against outward-normal frustum planes (dot(n,p)+d <= 0 inside)
bool clip_tri_against_frustum(
    const CdbPlane* planes,
    uint32_t plane_count,
    const Vec3& v0,
    const Vec3& v1,
    const Vec3& v2) noexcept
{
    Vec3 buf_a[32];
    Vec3 buf_b[32];
    buf_a[0] = v0;
    buf_a[1] = v1;
    buf_a[2] = v2;
    int count = 3;

    Vec3* src = buf_a;
    Vec3* dst = buf_b;

    for (uint32_t p_idx = 0; p_idx < plane_count && count > 0; ++p_idx) {
        const CdbPlane& p = planes[p_idx];
        int out_count = 0;
        Vec3 prev = src[count - 1];
        float prev_d = p.nx * prev.x + p.ny * prev.y + p.nz * prev.z + p.d;
        bool prev_in = (prev_d <= 1e-5f);

        for (int i = 0; i < count; ++i) {
            const Vec3 cur = src[i];
            const float cur_d = p.nx * cur.x + p.ny * cur.y + p.nz * cur.z + p.d;
            const bool cur_in = (cur_d <= 1e-5f);

            if (cur_in != prev_in) {
                const float denom = prev_d - cur_d;
                const float t = (std::fabs(denom) > 1e-12f) ? (prev_d / denom) : 0.0f;
                if (out_count < 32) {
                    dst[out_count++] = {
                        prev.x + t * (cur.x - prev.x),
                        prev.y + t * (cur.y - prev.y),
                        prev.z + t * (cur.z - prev.z),
                    };
                }
            }
            if (cur_in && out_count < 32) {
                dst[out_count++] = cur;
            }
            prev = cur;
            prev_d = cur_d;
            prev_in = cur_in;
        }
        std::swap(src, dst);
        count = out_count;
    }

    return count >= 3;
}

} // namespace

BulletCdbBvh::BulletCdbBvh() = default;
BulletCdbBvh::~BulletCdbBvh() = default;

void BulletCdbBvh::reset()
{
    m_bvh.reset();
    m_mesh_interface.reset();
    m_bt_indices.clear();
    m_owned_verts.clear();
    m_owned_tris.clear();
    m_verts = nullptr;
    m_vert_count = 0;
    m_tris = nullptr;
    m_tri_count = 0;
    m_aabb_min = {};
    m_aabb_max = {};
}

bool BulletCdbBvh::build(const Vec3* verts, uint32_t vert_count, const CdbTri* tris, uint32_t tri_count)
{
    reset();
    if (!verts || !tris || vert_count < 3 || tri_count == 0) {
        return false;
    }
    m_owned_verts.assign(verts, verts + vert_count);
    m_owned_tris.assign(tris, tris + tri_count);
    m_verts = m_owned_verts.data();
    m_vert_count = vert_count;
    m_tris = m_owned_tris.data();
    m_tri_count = tri_count;
    return build_bvh_internal();
}

bool BulletCdbBvh::build_non_owning(const Vec3* verts, uint32_t vert_count, const CdbTri* tris, uint32_t tri_count)
{
    reset();
    if (!verts || !tris || vert_count < 3 || tri_count == 0) {
        return false;
    }
    m_verts = verts;
    m_vert_count = vert_count;
    m_tris = tris;
    m_tri_count = tri_count;
    return build_bvh_internal();
}

bool BulletCdbBvh::build_bvh_internal()
{
    m_bt_indices.resize(static_cast<size_t>(m_tri_count) * 3);
    Vec3 bmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec3 bmax{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};

    for (uint32_t t = 0; t < m_tri_count; ++t) {
        const CdbTri& tri = m_tris[t];
        for (int k = 0; k < 3; ++k) {
            const uint32_t vi = tri.verts[k];
            if (vi >= m_vert_count) {
                reset();
                return false;
            }
            m_bt_indices[static_cast<size_t>(t) * 3 + k] = static_cast<int>(vi);
            const Vec3& v = m_verts[vi];
            bmin.x = std::min(bmin.x, v.x);
            bmin.y = std::min(bmin.y, v.y);
            bmin.z = std::min(bmin.z, v.z);
            bmax.x = std::max(bmax.x, v.x);
            bmax.y = std::max(bmax.y, v.y);
            bmax.z = std::max(bmax.z, v.z);
        }
    }

    // Pad slightly to avoid zero-thickness quantization degeneracy on flat planes
    constexpr float kPad = 1e-3f;
    m_aabb_min = {bmin.x - kPad, bmin.y - kPad, bmin.z - kPad};
    m_aabb_max = {bmax.x + kPad, bmax.y + kPad, bmax.z + kPad};

    btIndexedMesh mesh{};
    mesh.m_numTriangles = static_cast<int>(m_tri_count);
    mesh.m_triangleIndexBase = reinterpret_cast<const unsigned char*>(m_bt_indices.data());
    mesh.m_triangleIndexStride = 3 * static_cast<int>(sizeof(int));
    mesh.m_numVertices = static_cast<int>(m_vert_count);
    mesh.m_vertexBase = reinterpret_cast<const unsigned char*>(m_verts);
    mesh.m_vertexStride = static_cast<int>(sizeof(Vec3));
    mesh.m_indexType = PHY_INTEGER;
    mesh.m_vertexType = PHY_FLOAT;

    m_mesh_interface = std::make_unique<btTriangleIndexVertexArray>();
    m_mesh_interface->addIndexedMesh(mesh, PHY_INTEGER);

    m_bvh = std::make_unique<btOptimizedBvh>();
    m_bvh->build(
        m_mesh_interface.get(),
        true,
        btVector3(m_aabb_min.x, m_aabb_min.y, m_aabb_min.z),
        btVector3(m_aabb_max.x, m_aabb_max.y, m_aabb_max.z));

    return true;
}

size_t BulletCdbBvh::memory_bytes() const noexcept
{
    size_t bytes = m_bt_indices.size() * sizeof(int) +
                   m_owned_verts.size() * sizeof(Vec3) +
                   m_owned_tris.size() * sizeof(CdbTri);
    if (m_bvh) {
        bytes += static_cast<size_t>(m_bvh->getQuantizedNodeArray().size()) * sizeof(btQuantizedBvhNode);
    }
    return bytes;
}

void BulletCdbBvh::ray_query(
    const Vec3& origin,
    const Vec3& dir_raw,
    float max_range,
    uint32_t options,
    std::vector<CdbHitResult>& out_results) const
{
    out_results.clear();
    if (!m_bvh || !(max_range > 0.0f)) {
        return;
    }

    const float dir_len = std::sqrt(dir_raw.x * dir_raw.x + dir_raw.y * dir_raw.y + dir_raw.z * dir_raw.z);
    if (!(dir_len > 1e-8f)) {
        return;
    }
    const Vec3 dir{dir_raw.x / dir_len, dir_raw.y / dir_len, dir_raw.z / dir_len};
    const Vec3 inv_dir{
        (std::fabs(dir.x) > 1e-12f) ? (1.0f / dir.x) : std::numeric_limits<float>::infinity(),
        (std::fabs(dir.y) > 1e-12f) ? (1.0f / dir.y) : std::numeric_limits<float>::infinity(),
        (std::fabs(dir.z) > 1e-12f) ? (1.0f / dir.z) : std::numeric_limits<float>::infinity(),
    };

    const bool only_first = (options & kCdbOptOnlyFirst) != 0u;
    const bool only_nearest = (options & kCdbOptOnlyNearest) != 0u;
    const bool cull = (options & kCdbOptCull) != 0u;

    float current_max_range = max_range;
    bool has_nearest = false;
    CdbHitResult nearest{};

    const QuantizedNodeArray& nodes = m_bvh->getQuantizedNodeArray();
    const int node_count = nodes.size();
    int cur = 0;

    while (cur < node_count) {
        const btQuantizedBvhNode& node = nodes[cur];
        const btVector3 mn = m_bvh->unQuantize(node.m_quantizedAabbMin);
        const btVector3 mx = m_bvh->unQuantize(node.m_quantizedAabbMax);
        const Vec3 nmin{static_cast<float>(mn.x()), static_cast<float>(mn.y()), static_cast<float>(mn.z())};
        const Vec3 nmax{static_cast<float>(mx.x()), static_cast<float>(mx.y()), static_cast<float>(mx.z())};

        const bool overlap = ray_aabb_overlap(origin, inv_dir, current_max_range, nmin, nmax);
        const bool is_leaf = node.isLeafNode();

        if (is_leaf && overlap) {
            const int tri_idx = node.getTriangleIndex();
            if (tri_idx >= 0 && static_cast<uint32_t>(tri_idx) < m_tri_count) {
                const CdbTri& tri = m_tris[tri_idx];
                const Vec3& v0 = m_verts[tri.verts[0]];
                const Vec3& v1 = m_verts[tri.verts[1]];
                const Vec3& v2 = m_verts[tri.verts[2]];
                float t = 0.0f, u = 0.0f, v = 0.0f;
                if (intersect_ray_tri(origin, dir, v0, v1, v2, cull, current_max_range, t, u, v)) {
                    CdbHitResult hit{};
                    hit.id = tri_idx;
                    hit.range = t;
                    hit.u = u;
                    hit.v = v;
                    hit.verts[0] = v0;
                    hit.verts[1] = v1;
                    hit.verts[2] = v2;
                    hit.dummy = tri.dummy;

                    if (only_first) {
                        out_results.push_back(hit);
                        return;
                    }
                    if (only_nearest) {
                        nearest = hit;
                        has_nearest = true;
                        current_max_range = t;
                    } else {
                        out_results.push_back(hit);
                    }
                }
            }
        }

        if (overlap || is_leaf) {
            ++cur;
        } else {
            cur += node.getEscapeIndex();
        }
    }

    if (only_nearest && has_nearest) {
        out_results.push_back(nearest);
    }
}

void BulletCdbBvh::box_query(
    const Vec3& center,
    const Vec3& half_extents,
    uint32_t options,
    std::vector<CdbHitResult>& out_results) const
{
    out_results.clear();
    if (!m_bvh) {
        return;
    }

    const Vec3 qmin{center.x - half_extents.x, center.y - half_extents.y, center.z - half_extents.z};
    const Vec3 qmax{center.x + half_extents.x, center.y + half_extents.y, center.z + half_extents.z};
    const bool only_first = (options & kCdbOptOnlyFirst) != 0u;
    const bool full_test = (options & kCdbOptFullTest) != 0u;

    const QuantizedNodeArray& nodes = m_bvh->getQuantizedNodeArray();
    const int node_count = nodes.size();
    int cur = 0;

    while (cur < node_count) {
        const btQuantizedBvhNode& node = nodes[cur];
        const btVector3 mn = m_bvh->unQuantize(node.m_quantizedAabbMin);
        const btVector3 mx = m_bvh->unQuantize(node.m_quantizedAabbMax);
        const Vec3 nmin{static_cast<float>(mn.x()), static_cast<float>(mn.y()), static_cast<float>(mn.z())};
        const Vec3 nmax{static_cast<float>(mx.x()), static_cast<float>(mx.y()), static_cast<float>(mx.z())};

        const bool overlap = aabb_overlap(qmin, qmax, nmin, nmax);
        const bool is_leaf = node.isLeafNode();

        if (is_leaf && overlap) {
            const int tri_idx = node.getTriangleIndex();
            if (tri_idx >= 0 && static_cast<uint32_t>(tri_idx) < m_tri_count) {
                const CdbTri& tri = m_tris[tri_idx];
                const Vec3& v0 = m_verts[tri.verts[0]];
                const Vec3& v1 = m_verts[tri.verts[1]];
                const Vec3& v2 = m_verts[tri.verts[2]];

                bool hit_ok = true;
                if (full_test) {
                    hit_ok = tri_box_overlap(center, half_extents, v0, v1, v2);
                }
                if (hit_ok) {
                    CdbHitResult hit{};
                    hit.id = tri_idx;
                    hit.verts[0] = v0;
                    hit.verts[1] = v1;
                    hit.verts[2] = v2;
                    hit.dummy = tri.dummy;
                    out_results.push_back(hit);
                    if (only_first) {
                        return;
                    }
                }
            }
        }

        if (overlap || is_leaf) {
            ++cur;
        } else {
            cur += node.getEscapeIndex();
        }
    }
}

void BulletCdbBvh::frustum_query(
    const CdbPlane* planes,
    uint32_t plane_count,
    uint32_t options,
    std::vector<CdbHitResult>& out_results) const
{
    out_results.clear();
    if (!m_bvh || !planes || plane_count == 0) {
        return;
    }

    const bool only_first = (options & kCdbOptOnlyFirst) != 0u;
    const bool full_test = (options & kCdbOptFullTest) != 0u;

    const QuantizedNodeArray& nodes = m_bvh->getQuantizedNodeArray();
    const int node_count = nodes.size();
    int cur = 0;

    while (cur < node_count) {
        const btQuantizedBvhNode& node = nodes[cur];
        const btVector3 mn = m_bvh->unQuantize(node.m_quantizedAabbMin);
        const btVector3 mx = m_bvh->unQuantize(node.m_quantizedAabbMax);
        const Vec3 nmin{static_cast<float>(mn.x()), static_cast<float>(mn.y()), static_cast<float>(mn.z())};
        const Vec3 nmax{static_cast<float>(mx.x()), static_cast<float>(mx.y()), static_cast<float>(mx.z())};

        const bool overlap = frustum_aabb_overlap(planes, plane_count, nmin, nmax);
        const bool is_leaf = node.isLeafNode();

        if (is_leaf && overlap) {
            const int tri_idx = node.getTriangleIndex();
            if (tri_idx >= 0 && static_cast<uint32_t>(tri_idx) < m_tri_count) {
                const CdbTri& tri = m_tris[tri_idx];
                const Vec3& v0 = m_verts[tri.verts[0]];
                const Vec3& v1 = m_verts[tri.verts[1]];
                const Vec3& v2 = m_verts[tri.verts[2]];

                bool hit_ok = true;
                if (full_test) {
                    hit_ok = clip_tri_against_frustum(planes, plane_count, v0, v1, v2);
                }
                if (hit_ok) {
                    CdbHitResult hit{};
                    hit.id = tri_idx;
                    hit.verts[0] = v0;
                    hit.verts[1] = v1;
                    hit.verts[2] = v2;
                    hit.dummy = tri.dummy;
                    out_results.push_back(hit);
                    if (only_first) {
                        return;
                    }
                }
            }
        }

        if (overlap || is_leaf) {
            ++cur;
        } else {
            cur += node.getEscapeIndex();
        }
    }
}

} // namespace xray::physics::bullet
