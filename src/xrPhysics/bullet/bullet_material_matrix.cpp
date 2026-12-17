#include "bullet_material_matrix.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xray::physics::bullet {

namespace {

constexpr uint16_t kGameMtlCurrentVersion = 0x0001u;
constexpr uint32_t kChunkVersion          = 0x1000u;
constexpr uint32_t kChunkAutoInc          = 0x1001u;
constexpr uint32_t kChunkMtls             = 0x1002u;

constexpr uint32_t kMtlChunkMain          = 0x1000u;
constexpr uint32_t kMtlChunkFlags         = 0x1001u;
constexpr uint32_t kMtlChunkPhysics       = 0x1002u;
constexpr uint32_t kMtlChunkFactors       = 0x1003u;
constexpr uint32_t kMtlChunkFlotation     = 0x1004u;
constexpr uint32_t kMtlChunkDesc          = 0x1005u;
constexpr uint32_t kMtlChunkInjurious     = 0x1006u;
constexpr uint32_t kMtlChunkDensity       = 0x1007u;
constexpr uint32_t kMtlChunkFactorsMp     = 0x1008u;

constexpr uint32_t kChunkCompressedMask   = 0x80000000u;

struct ChunkSlice {
    const uint8_t* ptr = nullptr;
    size_t size = 0;
};

bool find_chunk(const uint8_t* data, size_t size, uint32_t target_id, ChunkSlice& out)
{
    size_t offset = 0;
    while (offset + 8 <= size) {
        uint32_t id = 0;
        uint32_t len = 0;
        std::memcpy(&id, data + offset, 4);
        std::memcpy(&len, data + offset + 4, 4);
        offset += 8;
        if (offset + len > size) {
            return false;
        }
        if ((id & ~kChunkCompressedMask) == target_id) {
            out.ptr = data + offset;
            out.size = len;
            return true;
        }
        offset += len;
    }
    return false;
}

template <typename T>
bool read_pod(const uint8_t*& cur, const uint8_t* end, T& out)
{
    if (static_cast<size_t>(end - cur) < sizeof(T)) {
        return false;
    }
    std::memcpy(&out, cur, sizeof(T));
    cur += sizeof(T);
    return true;
}

bool read_string_z(const uint8_t*& cur, const uint8_t* end, std::string& out)
{
    const uint8_t* start = cur;
    while (cur < end && *cur != 0) {
        ++cur;
    }
    if (cur >= end) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(start), static_cast<size_t>(cur - start));
    ++cur; // consume NUL
    return true;
}

void append_pod(std::vector<uint8_t>& buf, const void* src, size_t n)
{
    const auto* bytes = static_cast<const uint8_t*>(src);
    buf.insert(buf.end(), bytes, bytes + n);
}

void append_chunk(std::vector<uint8_t>& out, uint32_t id, const std::vector<uint8_t>& payload)
{
    const uint32_t len = static_cast<uint32_t>(payload.size());
    append_pod(out, &id, 4);
    append_pod(out, &len, 4);
    out.insert(out.end(), payload.begin(), payload.end());
}

float vec_dot(const Vec3& a, const Vec3& b) noexcept
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 vec_normalize(const Vec3& v) noexcept
{
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len <= 1e-7f) {
        return {0.0f, 1.0f, 0.0f};
    }
    return {v.x / len, v.y / len, v.z / len};
}

} // namespace

GameMaterialMatrix::GameMaterialMatrix()
{
    m_fallback.id = 0;
    m_fallback.index = 0;
    m_fallback.name = "default";
    m_fallback.ph_friction = 1.0f;
    m_fallback.ph_damping = 1.0f;
    m_fallback.ph_spring = 1.0f;
    m_fallback.ph_bouncing = 0.01f;
    m_fallback.ph_bounce_start_velocity = 1.5f;
}

void GameMaterialMatrix::clear()
{
    m_materials.clear();
    m_name_to_idx.clear();
}

uint16_t GameMaterialMatrix::add_material(GameMaterial mtl)
{
    const uint16_t idx = static_cast<uint16_t>(m_materials.size());
    mtl.index = idx;
    if (mtl.id < 0) {
        mtl.id = static_cast<int32_t>(idx);
    }
    if (mtl.flotation_factor < 1.0f) {
        mtl.flags |= flSlowDown;
    }
    if (mtl.injurious_speed > 0.0f) {
        mtl.flags |= flInjurious;
    }
    m_name_to_idx[mtl.name] = idx;
    m_materials.push_back(std::move(mtl));
    return idx;
}

const GameMaterial& GameMaterialMatrix::get_by_index(uint16_t idx) const
{
    if (idx < m_materials.size()) {
        return m_materials[idx];
    }
    return m_fallback;
}

const GameMaterial* GameMaterialMatrix::find_by_name(const std::string& name) const
{
    const auto it = m_name_to_idx.find(name);
    if (it == m_name_to_idx.end()) {
        return nullptr;
    }
    return &m_materials[it->second];
}

float GameMaterialMatrix::compute_world_spring() noexcept
{
    // X-Ray PhysicsCommon.h: SPRING_S(CFM, ERP, S) = ERP / (CFM * S)
    return kBaseErp / (kBaseCfm * kBaseFixedStep);
}

float GameMaterialMatrix::compute_world_damping() noexcept
{
    // X-Ray PhysicsCommon.h: DAMPING(CFM, ERP) = (1 - ERP) / CFM
    return (1.0f - kBaseErp) / kBaseCfm;
}

float GameMaterialMatrix::compute_erp(float spring, float damping, float step) noexcept
{
    const float denom = step * spring + damping;
    if (denom <= 1e-12f) {
        return 0.2f;
    }
    return std::clamp((step * spring) / denom, 0.01f, 0.99f);
}

float GameMaterialMatrix::compute_cfm(float spring, float damping, float step) noexcept
{
    const float denom = step * spring + damping;
    if (denom <= 1e-12f) {
        return 1e-5f;
    }
    return std::clamp(1.0f / denom, 1e-8f, 0.5f);
}

bool GameMaterialMatrix::load_from_gamemtl_bytes(const uint8_t* data, size_t size)
{
    if (!data || size < 16) {
        return false;
    }

    ChunkSlice ver_chunk{};
    if (!find_chunk(data, size, kChunkVersion, ver_chunk) || ver_chunk.size < 2) {
        return false;
    }
    uint16_t version = 0;
    std::memcpy(&version, ver_chunk.ptr, 2);
    if (version != kGameMtlCurrentVersion) {
        return false;
    }

    ChunkSlice mtls_chunk{};
    if (!find_chunk(data, size, kChunkMtls, mtls_chunk)) {
        return false;
    }

    clear();

    size_t off = 0;
    while (off + 8 <= mtls_chunk.size) {
        uint32_t sub_id = 0;
        uint32_t sub_len = 0;
        std::memcpy(&sub_id, mtls_chunk.ptr + off, 4);
        std::memcpy(&sub_len, mtls_chunk.ptr + off + 4, 4);
        off += 8;
        if (off + sub_len > mtls_chunk.size) {
            return false;
        }
        const uint8_t* sub_ptr = mtls_chunk.ptr + off;
        off += sub_len;

        GameMaterial mtl{};
        ChunkSlice c{};

        if (!find_chunk(sub_ptr, sub_len, kMtlChunkMain, c)) {
            return false;
        }
        const uint8_t* cur = c.ptr;
        const uint8_t* end = c.ptr + c.size;
        uint32_t raw_id = 0;
        if (!read_pod(cur, end, raw_id) || !read_string_z(cur, end, mtl.name)) {
            return false;
        }
        mtl.id = static_cast<int32_t>(raw_id);

        if (find_chunk(sub_ptr, sub_len, kMtlChunkDesc, c)) {
            const uint8_t* dc = c.ptr;
            read_string_z(dc, c.ptr + c.size, mtl.desc);
        }

        if (!find_chunk(sub_ptr, sub_len, kMtlChunkFlags, c) || c.size < 4) {
            return false;
        }
        std::memcpy(&mtl.flags, c.ptr, 4);

        if (!find_chunk(sub_ptr, sub_len, kMtlChunkPhysics, c) || c.size < 20) {
            return false;
        }
        cur = c.ptr;
        end = c.ptr + c.size;
        read_pod(cur, end, mtl.ph_friction);
        read_pod(cur, end, mtl.ph_damping);
        read_pod(cur, end, mtl.ph_spring);
        read_pod(cur, end, mtl.ph_bounce_start_velocity);
        read_pod(cur, end, mtl.ph_bouncing);

        if (!find_chunk(sub_ptr, sub_len, kMtlChunkFactors, c) || c.size < 16) {
            return false;
        }
        cur = c.ptr;
        end = c.ptr + c.size;
        read_pod(cur, end, mtl.shoot_factor);
        read_pod(cur, end, mtl.bounce_damage_factor);
        read_pod(cur, end, mtl.vis_transparency_factor);
        read_pod(cur, end, mtl.snd_occlusion_factor);

        if (find_chunk(sub_ptr, sub_len, kMtlChunkFactorsMp, c) && c.size >= 4) {
            std::memcpy(&mtl.shoot_factor_mp, c.ptr, 4);
        } else {
            mtl.shoot_factor_mp = mtl.shoot_factor;
        }

        if (find_chunk(sub_ptr, sub_len, kMtlChunkFlotation, c) && c.size >= 4) {
            std::memcpy(&mtl.flotation_factor, c.ptr, 4);
        }
        if (find_chunk(sub_ptr, sub_len, kMtlChunkInjurious, c) && c.size >= 4) {
            std::memcpy(&mtl.injurious_speed, c.ptr, 4);
        }
        if (find_chunk(sub_ptr, sub_len, kMtlChunkDensity, c) && c.size >= 4) {
            std::memcpy(&mtl.density_factor, c.ptr, 4);
        }

        add_material(std::move(mtl));
    }

    return !m_materials.empty();
}

std::vector<uint8_t> GameMaterialMatrix::save_to_gamemtl_bytes() const
{
    std::vector<uint8_t> out;

    std::vector<uint8_t> ver_payload(2);
    std::memcpy(ver_payload.data(), &kGameMtlCurrentVersion, 2);
    append_chunk(out, kChunkVersion, ver_payload);

    std::vector<uint8_t> autoinc_payload;
    const uint32_t next_id = static_cast<uint32_t>(m_materials.size());
    const uint32_t pair_id = 0;
    append_pod(autoinc_payload, &next_id, 4);
    append_pod(autoinc_payload, &pair_id, 4);
    append_chunk(out, kChunkAutoInc, autoinc_payload);

    std::vector<uint8_t> mtls_payload;
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_materials.size()); ++i) {
        const auto& m = m_materials[i];
        std::vector<uint8_t> entry;

        std::vector<uint8_t> main_c;
        const uint32_t uid = static_cast<uint32_t>(m.id >= 0 ? m.id : static_cast<int32_t>(i));
        append_pod(main_c, &uid, 4);
        append_pod(main_c, m.name.c_str(), m.name.size() + 1);
        append_chunk(entry, kMtlChunkMain, main_c);

        if (!m.desc.empty()) {
            std::vector<uint8_t> desc_c;
            append_pod(desc_c, m.desc.c_str(), m.desc.size() + 1);
            append_chunk(entry, kMtlChunkDesc, desc_c);
        }

        std::vector<uint8_t> flags_c;
        append_pod(flags_c, &m.flags, 4);
        append_chunk(entry, kMtlChunkFlags, flags_c);

        std::vector<uint8_t> phys_c;
        append_pod(phys_c, &m.ph_friction, 4);
        append_pod(phys_c, &m.ph_damping, 4);
        append_pod(phys_c, &m.ph_spring, 4);
        append_pod(phys_c, &m.ph_bounce_start_velocity, 4);
        append_pod(phys_c, &m.ph_bouncing, 4);
        append_chunk(entry, kMtlChunkPhysics, phys_c);

        std::vector<uint8_t> fac_c;
        append_pod(fac_c, &m.shoot_factor, 4);
        append_pod(fac_c, &m.bounce_damage_factor, 4);
        append_pod(fac_c, &m.vis_transparency_factor, 4);
        append_pod(fac_c, &m.snd_occlusion_factor, 4);
        append_chunk(entry, kMtlChunkFactors, fac_c);

        std::vector<uint8_t> mp_c;
        append_pod(mp_c, &m.shoot_factor_mp, 4);
        append_chunk(entry, kMtlChunkFactorsMp, mp_c);

        std::vector<uint8_t> flt_c;
        append_pod(flt_c, &m.flotation_factor, 4);
        append_chunk(entry, kMtlChunkFlotation, flt_c);

        std::vector<uint8_t> inj_c;
        append_pod(inj_c, &m.injurious_speed, 4);
        append_chunk(entry, kMtlChunkInjurious, inj_c);

        std::vector<uint8_t> den_c;
        append_pod(den_c, &m.density_factor, 4);
        append_chunk(entry, kMtlChunkDensity, den_c);

        append_chunk(mtls_payload, i, entry);
    }

    append_chunk(out, kChunkMtls, mtls_payload);
    return out;
}

ResolvedContactSurface GameMaterialMatrix::resolve_contact(
    uint16_t mat_idx_a,
    uint16_t mat_idx_b,
    float fixed_step,
    float approach_speed) const
{
    const GameMaterial& m1 = get_by_index(mat_idx_a);
    const GameMaterial& m2 = get_by_index(mat_idx_b);

    ResolvedContactSurface out{};

    if (m1.has_flag(flPassable) || m2.has_flag(flPassable)) {
        out.do_collide = false;
    }

    if (m1.has_flag(flClimable) || m2.has_flag(flClimable)) {
        out.is_climable = true;
    }

    if (m1.has_flag(flSlowDown) || m2.has_flag(flSlowDown)) {
        out.apply_slowdown = true;
        out.slowdown_factor = std::min(m1.flotation_factor, m2.flotation_factor);
    }
    if (m1.has_flag(flLiquid) || m2.has_flag(flLiquid)) {
        out.is_liquid = true;
        out.apply_slowdown = true;
        out.slowdown_factor = std::min(out.slowdown_factor, std::min(m1.flotation_factor, m2.flotation_factor));
    }

    const float world_spring = compute_world_spring();
    const float world_damping = compute_world_damping();

    out.spring = std::max(0.0f, m1.ph_spring * m2.ph_spring * world_spring);
    out.damping = std::max(0.0f, m1.ph_damping * m2.ph_damping * world_damping);
    out.erp = compute_erp(out.spring, out.damping, fixed_step);
    out.cfm = compute_cfm(out.spring, out.damping, fixed_step);
    out.friction = std::max(0.0f, m1.ph_friction * m2.ph_friction);

    if (m1.has_flag(flBounceable) && m2.has_flag(flBounceable)) {
        out.bounce_enabled = true;
        out.bounce_vel_threshold = std::max(m1.ph_bounce_start_velocity, m2.ph_bounce_start_velocity);
        const float raw_restitution = std::clamp(std::min(m1.ph_bouncing, m2.ph_bouncing), 0.0f, 0.99f);
        out.restitution = (approach_speed >= out.bounce_vel_threshold) ? raw_restitution : 0.0f;
    } else {
        out.bounce_enabled = false;
        out.restitution = 0.0f;
    }

    return out;
}

BallisticImpactResult GameMaterialMatrix::evaluate_ballistic_impact(
    BallisticRayState& bullet,
    const Vec3& hit_normal_raw,
    uint16_t target_material_idx,
    float thickness_meters,
    float ricochet_roll) const
{
    constexpr float kEps = 1e-5f;
    const GameMaterial& mtl = get_by_index(target_material_idx);

    const Vec3 dir = vec_normalize(bullet.direction);
    const Vec3 normal = vec_normalize(hit_normal_raw);

    const float old_speed = std::max(bullet.speed, 0.0f);
    if (thickness_meters > 0.0f && mtl.density_factor > 0.0f) {
        bullet.speed = std::max(0.0f, bullet.speed - thickness_meters * mtl.density_factor);
    }

    const float speed_factor = (bullet.max_speed > kEps) ? (bullet.speed / bullet.max_speed) : 0.0f;

    BallisticImpactResult res{};
    res.hit_power = bullet.base_power * speed_factor;
    res.new_direction = dir;

    const float mtl_ap = mtl.shoot_factor;
    if (std::fabs(mtl_ap) <= kEps) {
        res.outcome = BallisticOutcome::PassThrough;
        res.new_speed = bullet.speed;
        res.energy_lost = (old_speed > kEps) ? (1.0f - bullet.speed / old_speed) : 0.0f;
        res.hit_impulse = bullet.base_impulse * speed_factor * res.energy_lost;
        return res;
    }

    float shoot_factor = 0.0f;
    if (bullet.armor_piercing > kEps && bullet.armor_piercing >= mtl_ap) {
        shoot_factor = (bullet.armor_piercing - mtl_ap) / bullet.armor_piercing;
    }

    // Reflection direction: r = d - 2*(d.n)*n
    const float dn = vec_dot(dir, normal);
    const Vec3 reflected = vec_normalize({
        dir.x - 2.0f * dn * normal.x,
        dir.y - 2.0f * dn * normal.y,
        dir.z - 2.0f * dn * normal.z,
    });
    const float ricochet_factor = vec_dot(dir, reflected);

    float speed_scale = 0.0f;
    if ((ricochet_roll < ricochet_factor) && !mtl.has_flag(flNoRicoshet) && bullet.allow_ricochet) {
        bullet.allow_ricochet = false;
        bullet.ricochet_was = true;
        float scale = 1.0f - std::fabs(dn) * bullet.collision_energy_min;
        scale = std::clamp(scale, 0.0f, bullet.collision_energy_max);
        speed_scale = scale;
        bullet.direction = reflected;
        res.outcome = BallisticOutcome::Ricochet;
        res.new_direction = reflected;
    } else if (shoot_factor < kEps) {
        speed_scale = 0.0f;
        res.outcome = BallisticOutcome::Stopped;
    } else {
        speed_scale = shoot_factor;
        res.outcome = BallisticOutcome::Penetrate;
    }

    bullet.speed *= speed_scale;
    res.new_speed = bullet.speed;
    res.energy_lost = (old_speed > kEps) ? std::clamp(1.0f - bullet.speed / old_speed, 0.0f, 1.0f) : 1.0f;
    res.hit_impulse = bullet.base_impulse * speed_factor * res.energy_lost;
    return res;
}

} // namespace xray::physics::bullet
