#pragma once

#include "bullet_material_matrix.h"

#include <cstdint>
#include <memory>
#include <vector>

class btOptimizedBvh;
class btTriangleIndexVertexArray;

namespace xray::physics::bullet {

// Matches X-Ray CDB::OPT_* flags (src/xrCDB/xrCDB.h)
enum CdbQueryFlags : uint32_t {
    kCdbOptOnlyFirst   = (1u << 0u),
    kCdbOptOnlyNearest = (1u << 1u),
    kCdbOptCull        = (1u << 2u),
    kCdbOptFullTest    = (1u << 3u),
};

struct CdbTri {
    uint32_t verts[3] = {0, 0, 0};
    uint32_t dummy = 0; // packed material:14 | suppress_shadows:1 | suppress_wm:1 | sector:16
};

struct CdbHitResult {
    int32_t id = -1;
    float range = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    Vec3 verts[3]{};
    uint32_t dummy = 0;
};

// Plane equation: nx*x + ny*y + nz*z + d <= 0 is INSIDE (matches X-Ray CFrustum::fplane)
struct CdbPlane {
    float nx = 0.0f;
    float ny = 0.0f;
    float nz = 0.0f;
    float d = 0.0f;
};

// Thread-safe (lock-free concurrent const queries) btOptimizedBvh replacement for OPCODE in xrCDB
class BulletCdbBvh {
public:
    BulletCdbBvh();
    ~BulletCdbBvh();

    BulletCdbBvh(const BulletCdbBvh&) = delete;
    BulletCdbBvh& operator=(const BulletCdbBvh&) = delete;

    // Build quantized btOptimizedBvh from vertex & triangle buffers (copies data so BVH is self-contained)
    bool build(const Vec3* verts, uint32_t vert_count, const CdbTri* tris, uint32_t tri_count);

    // Build over external caller-owned buffers (zero extra copy when wired into CDB::MODEL)
    bool build_non_owning(const Vec3* verts, uint32_t vert_count, const CdbTri* tris, uint32_t tri_count);

    void reset();

    bool is_built() const noexcept { return m_bvh != nullptr && m_tri_count > 0; }
    uint32_t vertex_count() const noexcept { return m_vert_count; }
    uint32_t triangle_count() const noexcept { return m_tri_count; }
    size_t memory_bytes() const noexcept;

    Vec3 aabb_min() const noexcept { return m_aabb_min; }
    Vec3 aabb_max() const noexcept { return m_aabb_max; }

    // All query methods are strictly const and thread-safe for concurrent calls across threads.
    void ray_query(
        const Vec3& origin,
        const Vec3& dir,
        float max_range,
        uint32_t options,
        std::vector<CdbHitResult>& out_results) const;

    void box_query(
        const Vec3& center,
        const Vec3& half_extents,
        uint32_t options,
        std::vector<CdbHitResult>& out_results) const;

    void frustum_query(
        const CdbPlane* planes,
        uint32_t plane_count,
        uint32_t options,
        std::vector<CdbHitResult>& out_results) const;

private:
    bool build_bvh_internal();

    std::vector<Vec3> m_owned_verts;
    std::vector<CdbTri> m_owned_tris;
    std::vector<int> m_bt_indices;

    const Vec3* m_verts = nullptr;
    uint32_t m_vert_count = 0;
    const CdbTri* m_tris = nullptr;
    uint32_t m_tri_count = 0;

    Vec3 m_aabb_min{};
    Vec3 m_aabb_max{};

    std::unique_ptr<btTriangleIndexVertexArray> m_mesh_interface;
    std::unique_ptr<btOptimizedBvh> m_bvh;
};

} // namespace xray::physics::bullet
