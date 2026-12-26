#pragma once

#include "../core/xrr_id_space.h"
#include "../core/xrr_wire.h"
#include "../net/xrr_messages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_stage8_destroyed_per_packet = 1024;
inline constexpr std::size_t max_stage8_phys_per_packet = 64;
inline constexpr std::size_t max_stage8_corpses_per_packet = 16;
inline constexpr std::size_t max_stage8_corpse_elems = 64;
inline constexpr std::size_t max_stage8_static_released_per_packet = 256;
inline constexpr std::size_t max_stage8_section_len = 128;
inline constexpr std::size_t max_stage8_visual_len = 256;

inline constexpr std::uint8_t phys_flag_enabled = 0x01;
inline constexpr std::uint8_t phys_flag_has_linvel = 0x02;
inline constexpr std::uint8_t phys_flag_has_angvel = 0x04;
inline constexpr std::uint8_t phys_flag_settled = 0x08;
inline constexpr std::uint8_t corpse_flag_settled = 0x01;

inline constexpr float stage8_vel_q16_min = -32.f;
inline constexpr float stage8_vel_q16_max = 32.f;
inline constexpr float stage8_linvel_zero_sq = 0.001f;
inline constexpr float stage8_angvel_zero_sq = 0.001f;
inline constexpr float stage8_max_impulse = 1.0e6f;
inline constexpr std::uint32_t stage8_kin_interval_max_ms = 150u;
inline constexpr float stage8_kin_delay_margin_ms = 20.f;
inline constexpr float stage8_kin_delay_min_ms = 30.f;
inline constexpr float stage8_kin_delay_max_ms = 250.f;
inline constexpr float stage8_kin_delay_slew = 0.1f;

struct Stage8Vec3
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;

    bool operator==(const Stage8Vec3&) const = default;
};

struct Stage8Quat
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float w = 1.f;

    bool operator==(const Stage8Quat&) const = default;
};

inline bool valid_stage8_vec3(const Stage8Vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool valid_stage8_quat(const Stage8Quat& q)
{
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
        return false;
    const float len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return len_sq > 1.0e-6f && len_sq < 4.0f;
}

inline bool valid_stage8_entity_id(std::uint16_t id)
{
    return is_leasable_id(id);
}

inline bool valid_stage8_text(std::string_view s, std::size_t max_len, bool allow_empty)
{
    return (allow_empty || !s.empty()) && s.size() <= max_len && s.find('\0') == std::string_view::npos;
}

inline Stage8Quat stage8_normalize_quat(Stage8Quat q)
{
    const float len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (len_sq <= 1.0e-8f)
        return {};
    const float inv = 1.0f / std::sqrt(len_sq);
    q.x *= inv;
    q.y *= inv;
    q.z *= inv;
    q.w *= inv;
    return q;
}

inline std::array<std::int8_t, 4> pack_quat_q8(const Stage8Quat& raw)
{
    const Stage8Quat q = stage8_normalize_quat(raw);
    auto to_i8 = [](float v) -> std::int8_t
    {
        const float clamped = std::clamp(v, -1.f, 1.f);
        return static_cast<std::int8_t>(std::lround(clamped * 127.f));
    };
    return {to_i8(q.x), to_i8(q.y), to_i8(q.z), to_i8(q.w)};
}

inline Stage8Quat unpack_quat_q8(std::array<std::int8_t, 4> packed)
{
    Stage8Quat q{
        static_cast<float>(packed[0]) / 127.f,
        static_cast<float>(packed[1]) / 127.f,
        static_cast<float>(packed[2]) / 127.f,
        static_cast<float>(packed[3]) / 127.f,
    };
    return stage8_normalize_quat(q);
}

inline std::uint16_t pack_vel_q16(float v)
{
    const float clamped = std::clamp(std::isfinite(v) ? v : 0.f, stage8_vel_q16_min, stage8_vel_q16_max);
    const float norm = (clamped - stage8_vel_q16_min) / (stage8_vel_q16_max - stage8_vel_q16_min);
    return static_cast<std::uint16_t>(std::lround(norm * 65535.f));
}

inline float unpack_vel_q16(std::uint16_t q)
{
    const float norm = static_cast<float>(q) / 65535.f;
    return stage8_vel_q16_min + norm * (stage8_vel_q16_max - stage8_vel_q16_min);
}

inline std::int32_t stage8_ms_diff(std::uint32_t a, std::uint32_t b)
{
    return static_cast<std::int32_t>(a - b);
}

inline Stage8Vec3 stage8_lerp_vec3(const Stage8Vec3& a, const Stage8Vec3& b, float t)
{
    return {
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
    };
}

inline Stage8Quat stage8_slerp_quat(const Stage8Quat& a_raw, const Stage8Quat& b_raw, float t)
{
    Stage8Quat a = stage8_normalize_quat(a_raw);
    Stage8Quat b = stage8_normalize_quat(b_raw);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.f)
    {
        dot = -dot;
        b.x = -b.x;
        b.y = -b.y;
        b.z = -b.z;
        b.w = -b.w;
    }
    if (dot > 0.9995f)
    {
        return stage8_normalize_quat({
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t,
            a.w + (b.w - a.w) * t,
        });
    }
    const float theta_0 = std::acos(std::clamp(dot, -1.f, 1.f));
    const float theta = theta_0 * t;
    const float sin_theta = std::sin(theta);
    const float sin_theta_0 = std::sin(theta_0);
    const float s0 = std::cos(theta) - dot * sin_theta / sin_theta_0;
    const float s1 = sin_theta / sin_theta_0;
    return stage8_normalize_quat({
        s0 * a.x + s1 * b.x,
        s0 * a.y + s1 * b.y,
        s0 * a.z + s1 * b.z,
        s0 * a.w + s1 * b.w,
    });
}

inline void write_stage8_vec3(WireWriter& w, const Stage8Vec3& v)
{
    w.f32(v.x);
    w.f32(v.y);
    w.f32(v.z);
}

inline Stage8Vec3 read_stage8_vec3(WireReader& r)
{
    return {r.f32(), r.f32(), r.f32()};
}

inline void write_stage8_quat(WireWriter& w, const Stage8Quat& q)
{
    w.f32(q.x);
    w.f32(q.y);
    w.f32(q.z);
    w.f32(q.w);
}

inline Stage8Quat read_stage8_quat(WireReader& r)
{
    return {r.f32(), r.f32(), r.f32(), r.f32()};
}

inline void write_stage8_quat_q8(WireWriter& w, const Stage8Quat& q)
{
    const auto p = pack_quat_q8(q);
    for (const auto b : p)
        w.u8(static_cast<std::uint8_t>(b));
}

inline Stage8Quat read_stage8_quat_q8(WireReader& r)
{
    std::array<std::int8_t, 4> p{};
    for (auto& b : p)
        b = static_cast<std::int8_t>(r.u8());
    return unpack_quat_q8(p);
}

// ---------------- 1. JOIN_DESTROYED_OBJECTS ----------------

struct JoinDestroyedObjects
{
    std::vector<std::uint16_t> object_ids;

    bool operator==(const JoinDestroyedObjects&) const = default;
};

inline std::expected<WireBytes, const char*> encode_join_destroyed_objects(const JoinDestroyedObjects& j)
{
    if (j.object_ids.size() > max_stage8_destroyed_per_packet)
        return std::unexpected("Invalid JOIN_DESTROYED_OBJECTS count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_DESTROYED_OBJECTS));
    w.u16(static_cast<std::uint16_t>(j.object_ids.size()));
    for (const auto id : j.object_ids)
    {
        if (!valid_stage8_entity_id(id))
            return std::unexpected("Invalid JOIN_DESTROYED_OBJECTS id");
        w.u16(id);
    }
    if (!w.good())
        return std::unexpected("JOIN_DESTROYED_OBJECTS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinDestroyedObjects, const char*> decode_join_destroyed_objects(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_DESTROYED_OBJECTS))
        return std::unexpected("Expected JOIN_DESTROYED_OBJECTS");
    const auto count = r.u16();
    if (!r.good() || count > max_stage8_destroyed_per_packet)
        return std::unexpected("Malformed JOIN_DESTROYED_OBJECTS header");
    JoinDestroyedObjects out;
    out.object_ids.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        const auto id = r.u16();
        if (!r.good() || !valid_stage8_entity_id(id))
            return std::unexpected("Malformed JOIN_DESTROYED_OBJECTS id");
        out.object_ids.push_back(id);
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_DESTROYED_OBJECTS");
    return out;
}

// ---------------- 2. DESTROYABLE_DESTROY ----------------

struct DestroyableDestroy
{
    std::uint16_t object_id = 0xffff;
    Stage8Vec3 hit_dir{0.f, 1.f, 0.f};

    bool operator==(const DestroyableDestroy&) const = default;
};

inline std::expected<WireBytes, const char*> encode_destroyable_destroy(const DestroyableDestroy& d)
{
    if (!valid_stage8_entity_id(d.object_id) || !valid_stage8_vec3(d.hit_dir))
        return std::unexpected("Invalid DESTROYABLE_DESTROY");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::DESTROYABLE_DESTROY));
    w.u16(d.object_id);
    write_stage8_vec3(w, d.hit_dir);
    if (!w.good())
        return std::unexpected("DESTROYABLE_DESTROY exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<DestroyableDestroy, const char*> decode_destroyable_destroy(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::DESTROYABLE_DESTROY))
        return std::unexpected("Expected DESTROYABLE_DESTROY");
    DestroyableDestroy d;
    d.object_id = r.u16();
    d.hit_dir = read_stage8_vec3(r);
    if (!r.finished() || !valid_stage8_entity_id(d.object_id) || !valid_stage8_vec3(d.hit_dir))
        return std::unexpected("Malformed DESTROYABLE_DESTROY");
    return d;
}

// ---------------- 3. EXPLOSIVE_EXPLODE ----------------

struct ExplosiveExplode
{
    std::uint16_t object_id = 0xffff;
    std::uint16_t initiator_id = 0xffff;
    Stage8Vec3 pos{};
    Stage8Vec3 normal{0.f, 1.f, 0.f};

    bool operator==(const ExplosiveExplode&) const = default;
};

inline std::expected<WireBytes, const char*> encode_explosive_explode(const ExplosiveExplode& e)
{
    if (!valid_stage8_entity_id(e.object_id) || !valid_stage8_vec3(e.pos) || !valid_stage8_vec3(e.normal))
        return std::unexpected("Invalid EXPLOSIVE_EXPLODE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::EXPLOSIVE_EXPLODE));
    w.u16(e.object_id);
    w.u16(e.initiator_id);
    write_stage8_vec3(w, e.pos);
    write_stage8_vec3(w, e.normal);
    if (!w.good())
        return std::unexpected("EXPLOSIVE_EXPLODE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<ExplosiveExplode, const char*> decode_explosive_explode(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::EXPLOSIVE_EXPLODE))
        return std::unexpected("Expected EXPLOSIVE_EXPLODE");
    ExplosiveExplode e;
    e.object_id = r.u16();
    e.initiator_id = r.u16();
    e.pos = read_stage8_vec3(r);
    e.normal = read_stage8_vec3(r);
    if (!r.finished() || !valid_stage8_entity_id(e.object_id) || !valid_stage8_vec3(e.pos) || !valid_stage8_vec3(e.normal))
        return std::unexpected("Malformed EXPLOSIVE_EXPLODE");
    return e;
}

// ---------------- 4. PEER_DESTROYABLE_HIT ----------------

struct PeerDestroyableHit
{
    std::uint64_t sender_id = 0;
    std::uint16_t target_id = 0xffff;
    std::uint16_t bone_id = 0xffff;
    std::uint16_t hit_type = 0;
    float power = 0.f;
    float impulse = 0.f;
    Stage8Vec3 dir{0.f, 0.f, 1.f};
    Stage8Vec3 pos_in_bone{};
    float armor_piercing = 0.f;
    bool aim_bullet = false;

    bool operator==(const PeerDestroyableHit&) const = default;
};

inline bool valid_peer_destroyable_hit(const PeerDestroyableHit& h)
{
    return h.sender_id != 0 &&
        valid_stage8_entity_id(h.target_id) &&
        std::isfinite(h.power) && h.power >= 0.f && h.power <= 1.0e5f &&
        std::isfinite(h.impulse) && h.impulse >= 0.f && h.impulse <= stage8_max_impulse &&
        valid_stage8_vec3(h.dir) &&
        valid_stage8_vec3(h.pos_in_bone) &&
        std::isfinite(h.armor_piercing);
}

inline std::expected<WireBytes, const char*> encode_peer_destroyable_hit(const PeerDestroyableHit& h)
{
    if (!valid_peer_destroyable_hit(h))
        return std::unexpected("Invalid PEER_DESTROYABLE_HIT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_DESTROYABLE_HIT));
    w.u64(h.sender_id);
    w.u16(h.target_id);
    w.u16(h.bone_id);
    w.u16(h.hit_type);
    w.f32(h.power);
    w.f32(h.impulse);
    write_stage8_vec3(w, h.dir);
    write_stage8_vec3(w, h.pos_in_bone);
    w.f32(h.armor_piercing);
    w.u8(h.aim_bullet ? 1u : 0u);
    if (!w.good())
        return std::unexpected("PEER_DESTROYABLE_HIT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerDestroyableHit, const char*> decode_peer_destroyable_hit(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_DESTROYABLE_HIT))
        return std::unexpected("Expected PEER_DESTROYABLE_HIT");
    PeerDestroyableHit h;
    h.sender_id = r.u64();
    h.target_id = r.u16();
    h.bone_id = r.u16();
    h.hit_type = r.u16();
    h.power = r.f32();
    h.impulse = r.f32();
    h.dir = read_stage8_vec3(r);
    h.pos_in_bone = read_stage8_vec3(r);
    h.armor_piercing = r.f32();
    const auto aim = r.u8();
    h.aim_bullet = aim != 0u;
    if (!r.finished() || aim > 1u || !valid_peer_destroyable_hit(h))
        return std::unexpected("Malformed PEER_DESTROYABLE_HIT");
    return h;
}

// ---------------- 5. PHYS_STATE_BULK ----------------

struct PhysStateEntry
{
    std::uint16_t object_id = 0xffff;
    std::uint8_t flags = 0;
    Stage8Vec3 pos{};
    Stage8Quat quat{};
    Stage8Vec3 linear_vel{};
    Stage8Vec3 angular_vel{};

    bool operator==(const PhysStateEntry&) const = default;
};

struct PhysStateBulk
{
    std::uint32_t server_ms = 0;
    std::vector<PhysStateEntry> entries;

    bool operator==(const PhysStateBulk&) const = default;
};

inline std::expected<WireBytes, const char*> encode_phys_state_bulk(const PhysStateBulk& b)
{
    if (b.entries.size() > max_stage8_phys_per_packet)
        return std::unexpected("Invalid PHYS_STATE_BULK count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PHYS_STATE_BULK));
    w.u32(b.server_ms);
    w.u16(static_cast<std::uint16_t>(b.entries.size()));
    for (const auto& e : b.entries)
    {
        if (!valid_stage8_entity_id(e.object_id) || !valid_stage8_vec3(e.pos) || !valid_stage8_quat(e.quat) ||
            !valid_stage8_vec3(e.linear_vel) || !valid_stage8_vec3(e.angular_vel))
            return std::unexpected("Invalid PHYS_STATE_BULK entry");
        std::uint8_t flags = static_cast<std::uint8_t>(e.flags & (phys_flag_enabled | phys_flag_settled));
        const float lv_sq = e.linear_vel.x * e.linear_vel.x + e.linear_vel.y * e.linear_vel.y + e.linear_vel.z * e.linear_vel.z;
        const float av_sq = e.angular_vel.x * e.angular_vel.x + e.angular_vel.y * e.angular_vel.y + e.angular_vel.z * e.angular_vel.z;
        const bool has_lv = (e.flags & phys_flag_has_linvel) != 0 || lv_sq > stage8_linvel_zero_sq;
        const bool has_av = (e.flags & phys_flag_has_angvel) != 0 || av_sq > stage8_angvel_zero_sq;
        if (has_lv) flags |= phys_flag_has_linvel;
        if (has_av) flags |= phys_flag_has_angvel;

        w.u16(e.object_id);
        w.u8(flags);
        write_stage8_vec3(w, e.pos);
        write_stage8_quat_q8(w, e.quat);
        if (has_lv)
        {
            w.u16(pack_vel_q16(e.linear_vel.x));
            w.u16(pack_vel_q16(e.linear_vel.y));
            w.u16(pack_vel_q16(e.linear_vel.z));
        }
        if (has_av)
        {
            w.u16(pack_vel_q16(e.angular_vel.x));
            w.u16(pack_vel_q16(e.angular_vel.y));
            w.u16(pack_vel_q16(e.angular_vel.z));
        }
    }
    if (!w.good())
        return std::unexpected("PHYS_STATE_BULK exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PhysStateBulk, const char*> decode_phys_state_bulk(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PHYS_STATE_BULK))
        return std::unexpected("Expected PHYS_STATE_BULK");
    PhysStateBulk out;
    out.server_ms = r.u32();
    const auto count = r.u16();
    if (!r.good() || count > max_stage8_phys_per_packet)
        return std::unexpected("Malformed PHYS_STATE_BULK header");
    out.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        PhysStateEntry e;
        e.object_id = r.u16();
        e.flags = r.u8();
        e.pos = read_stage8_vec3(r);
        e.quat = read_stage8_quat_q8(r);
        if ((e.flags & phys_flag_has_linvel) != 0)
        {
            e.linear_vel.x = unpack_vel_q16(r.u16());
            e.linear_vel.y = unpack_vel_q16(r.u16());
            e.linear_vel.z = unpack_vel_q16(r.u16());
        }
        if ((e.flags & phys_flag_has_angvel) != 0)
        {
            e.angular_vel.x = unpack_vel_q16(r.u16());
            e.angular_vel.y = unpack_vel_q16(r.u16());
            e.angular_vel.z = unpack_vel_q16(r.u16());
        }
        if (!r.good() || !valid_stage8_entity_id(e.object_id) ||
            (e.flags & ~0x0fu) != 0 ||
            !valid_stage8_vec3(e.pos) || !valid_stage8_quat(e.quat))
            return std::unexpected("Malformed PHYS_STATE_BULK entry");
        out.entries.push_back(e);
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in PHYS_STATE_BULK");
    return out;
}

// ---------------- 6. PHYS_IMPULSE ----------------

struct PhysImpulseEvent
{
    std::uint16_t target_id = 0xffff;
    Stage8Vec3 pos{};
    Stage8Vec3 dir{0.f, 1.f, 0.f};
    float impulse = 0.f;
    std::uint16_t bone_id = 0xffff;

    bool operator==(const PhysImpulseEvent&) const = default;
};

inline std::expected<WireBytes, const char*> encode_phys_impulse(const PhysImpulseEvent& ev)
{
    if (!valid_stage8_entity_id(ev.target_id) || !valid_stage8_vec3(ev.pos) || !valid_stage8_vec3(ev.dir) ||
        !std::isfinite(ev.impulse) || ev.impulse <= 0.f || ev.impulse > stage8_max_impulse)
        return std::unexpected("Invalid PHYS_IMPULSE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PHYS_IMPULSE));
    w.u16(ev.target_id);
    write_stage8_vec3(w, ev.pos);
    write_stage8_vec3(w, ev.dir);
    w.f32(ev.impulse);
    w.u16(ev.bone_id);
    if (!w.good())
        return std::unexpected("PHYS_IMPULSE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PhysImpulseEvent, const char*> decode_phys_impulse(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PHYS_IMPULSE))
        return std::unexpected("Expected PHYS_IMPULSE");
    PhysImpulseEvent ev;
    ev.target_id = r.u16();
    ev.pos = read_stage8_vec3(r);
    ev.dir = read_stage8_vec3(r);
    ev.impulse = r.f32();
    ev.bone_id = r.u16();
    if (!r.finished() || !valid_stage8_entity_id(ev.target_id) ||
        !valid_stage8_vec3(ev.pos) || !valid_stage8_vec3(ev.dir) ||
        !std::isfinite(ev.impulse) || ev.impulse <= 0.f || ev.impulse > stage8_max_impulse)
        return std::unexpected("Malformed PHYS_IMPULSE");
    return ev;
}

// ---------------- 7. CORPSE_POSE ----------------

struct CorpseElemPoseWire
{
    Stage8Vec3 pos{};
    Stage8Quat quat{};

    bool operator==(const CorpseElemPoseWire&) const = default;
};

struct CorpsePoseEntry
{
    std::uint16_t corpse_id = 0xffff;
    std::uint8_t flags = 0;
    std::vector<CorpseElemPoseWire> elems;

    bool operator==(const CorpsePoseEntry&) const = default;
};

struct CorpsePoseBulk
{
    std::uint32_t server_ms = 0;
    std::vector<CorpsePoseEntry> corpses;

    bool operator==(const CorpsePoseBulk&) const = default;
};

inline std::expected<WireBytes, const char*> encode_corpse_pose(const CorpsePoseBulk& b)
{
    if (b.corpses.size() > max_stage8_corpses_per_packet)
        return std::unexpected("Invalid CORPSE_POSE count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::CORPSE_POSE));
    w.u32(b.server_ms);
    w.u16(static_cast<std::uint16_t>(b.corpses.size()));
    for (const auto& c : b.corpses)
    {
        if (!valid_stage8_entity_id(c.corpse_id) || c.elems.empty() || c.elems.size() > max_stage8_corpse_elems ||
            (c.flags & ~corpse_flag_settled) != 0)
            return std::unexpected("Invalid CORPSE_POSE entry");
        w.u16(c.corpse_id);
        w.u8(c.flags);
        w.u8(static_cast<std::uint8_t>(c.elems.size()));
        for (const auto& el : c.elems)
        {
            if (!valid_stage8_vec3(el.pos) || !valid_stage8_quat(el.quat))
                return std::unexpected("Invalid CORPSE_POSE elem");
            write_stage8_vec3(w, el.pos);
            write_stage8_quat_q8(w, el.quat);
        }
    }
    if (!w.good())
        return std::unexpected("CORPSE_POSE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<CorpsePoseBulk, const char*> decode_corpse_pose(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::CORPSE_POSE))
        return std::unexpected("Expected CORPSE_POSE");
    CorpsePoseBulk out;
    out.server_ms = r.u32();
    const auto count = r.u16();
    if (!r.good() || count > max_stage8_corpses_per_packet)
        return std::unexpected("Malformed CORPSE_POSE header");
    out.corpses.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        CorpsePoseEntry c;
        c.corpse_id = r.u16();
        c.flags = r.u8();
        const auto ne = r.u8();
        if (!r.good() || !valid_stage8_entity_id(c.corpse_id) ||
            (c.flags & ~corpse_flag_settled) != 0 || ne == 0 || ne > max_stage8_corpse_elems)
            return std::unexpected("Malformed CORPSE_POSE entry");
        c.elems.reserve(ne);
        for (std::uint8_t j = 0; j < ne; ++j)
        {
            CorpseElemPoseWire el;
            el.pos = read_stage8_vec3(r);
            el.quat = read_stage8_quat_q8(r);
            if (!r.good() || !valid_stage8_vec3(el.pos) || !valid_stage8_quat(el.quat))
                return std::unexpected("Malformed CORPSE_POSE elem");
            c.elems.push_back(el);
        }
        out.corpses.push_back(std::move(c));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in CORPSE_POSE");
    return out;
}

// ---------------- 8. CORPSE_DRAG ----------------

struct CorpseDragEvent
{
    std::uint64_t sender_id = 0;
    std::uint16_t corpse_id = 0xffff;
    bool grab = false;
    std::uint16_t element = 0;

    bool operator==(const CorpseDragEvent&) const = default;
};

inline std::expected<WireBytes, const char*> encode_corpse_drag(const CorpseDragEvent& ev)
{
    if (ev.sender_id == 0 || (ev.grab && !valid_stage8_entity_id(ev.corpse_id)))
        return std::unexpected("Invalid CORPSE_DRAG");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::CORPSE_DRAG));
    w.u64(ev.sender_id);
    w.u16(ev.corpse_id);
    w.u8(ev.grab ? 1u : 0u);
    w.u16(ev.element);
    if (!w.good())
        return std::unexpected("CORPSE_DRAG exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<CorpseDragEvent, const char*> decode_corpse_drag(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::CORPSE_DRAG))
        return std::unexpected("Expected CORPSE_DRAG");
    CorpseDragEvent ev;
    ev.sender_id = r.u64();
    ev.corpse_id = r.u16();
    const auto action = r.u8();
    ev.grab = action != 0u;
    ev.element = r.u16();
    if (!r.finished() || action > 1u || ev.sender_id == 0 || (ev.grab && !valid_stage8_entity_id(ev.corpse_id)))
        return std::unexpected("Malformed CORPSE_DRAG");
    return ev;
}

// ---------------- 9. WORLD_OBJECT_SPAWN ----------------

struct WorldObjectSpawn
{
    std::uint16_t id = 0xffff;
    std::string section;
    std::string visual;
    Stage8Vec3 pos{};
    Stage8Quat quat{};
    std::uint32_t lvid = 0;
    std::uint16_t gvid = 0;
    std::uint16_t source_id = 0xffff;
    std::uint16_t split_bone = 0xffff;

    bool operator==(const WorldObjectSpawn&) const = default;
};

inline std::expected<WireBytes, const char*> encode_world_object_spawn(const WorldObjectSpawn& s)
{
    if (!valid_stage8_entity_id(s.id) ||
        !valid_stage8_text(s.section, max_stage8_section_len, false) ||
        !valid_stage8_text(s.visual, max_stage8_visual_len, true) ||
        !valid_stage8_vec3(s.pos) || !valid_stage8_quat(s.quat) ||
        (s.source_id != 0xffff && !valid_stage8_entity_id(s.source_id)))
        return std::unexpected("Invalid WORLD_OBJECT_SPAWN");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::WORLD_OBJECT_SPAWN));
    w.u16(s.id);
    w.string(s.section);
    w.string(s.visual);
    write_stage8_vec3(w, s.pos);
    write_stage8_quat(w, s.quat);
    w.u32(s.lvid);
    w.u16(s.gvid);
    w.u16(s.source_id);
    w.u16(s.split_bone);
    if (!w.good())
        return std::unexpected("WORLD_OBJECT_SPAWN exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<WorldObjectSpawn, const char*> decode_world_object_spawn(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::WORLD_OBJECT_SPAWN))
        return std::unexpected("Expected WORLD_OBJECT_SPAWN");
    WorldObjectSpawn s;
    s.id = r.u16();
    s.section = std::string(r.string());
    s.visual = std::string(r.string());
    s.pos = read_stage8_vec3(r);
    s.quat = read_stage8_quat(r);
    s.lvid = r.u32();
    s.gvid = r.u16();
    s.source_id = r.u16();
    s.split_bone = r.u16();
    if (!r.finished() || !valid_stage8_entity_id(s.id) ||
        !valid_stage8_text(s.section, max_stage8_section_len, false) ||
        !valid_stage8_text(s.visual, max_stage8_visual_len, true) ||
        !valid_stage8_vec3(s.pos) || !valid_stage8_quat(s.quat) ||
        (s.source_id != 0xffff && !valid_stage8_entity_id(s.source_id)))
        return std::unexpected("Malformed WORLD_OBJECT_SPAWN");
    return s;
}

// ---------------- 10. WORLD_OBJECT_REMOVE ----------------

struct WorldObjectRemove
{
    std::uint16_t id = 0xffff;
    std::string section;

    bool operator==(const WorldObjectRemove&) const = default;
};

inline std::expected<WireBytes, const char*> encode_world_object_remove(const WorldObjectRemove& rm)
{
    if (!valid_stage8_entity_id(rm.id) || !valid_stage8_text(rm.section, max_stage8_section_len, false))
        return std::unexpected("Invalid WORLD_OBJECT_REMOVE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::WORLD_OBJECT_REMOVE));
    w.u16(rm.id);
    w.string(rm.section);
    if (!w.good())
        return std::unexpected("WORLD_OBJECT_REMOVE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<WorldObjectRemove, const char*> decode_world_object_remove(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::WORLD_OBJECT_REMOVE))
        return std::unexpected("Expected WORLD_OBJECT_REMOVE");
    WorldObjectRemove rm;
    rm.id = r.u16();
    rm.section = std::string(r.string());
    if (!r.finished() || !valid_stage8_entity_id(rm.id) || !valid_stage8_text(rm.section, max_stage8_section_len, false))
        return std::unexpected("Malformed WORLD_OBJECT_REMOVE");
    return rm;
}

// ---------------- 11. STATIC_RELEASED ----------------

struct StaticReleasedEntry
{
    std::uint16_t id = 0xffff;
    std::string section;

    bool operator==(const StaticReleasedEntry&) const = default;
};

struct StaticReleasedBulk
{
    std::vector<StaticReleasedEntry> entries;

    bool operator==(const StaticReleasedBulk&) const = default;
};

inline std::expected<WireBytes, const char*> encode_static_released(const StaticReleasedBulk& b)
{
    if (b.entries.empty() || b.entries.size() > max_stage8_static_released_per_packet)
        return std::unexpected("Invalid STATIC_RELEASED count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::STATIC_RELEASED));
    w.u16(static_cast<std::uint16_t>(b.entries.size()));
    for (const auto& e : b.entries)
    {
        if (!valid_stage8_entity_id(e.id) || !valid_stage8_text(e.section, max_stage8_section_len, false))
            return std::unexpected("Invalid STATIC_RELEASED entry");
        w.u16(e.id);
        w.string(e.section);
    }
    if (!w.good())
        return std::unexpected("STATIC_RELEASED exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<StaticReleasedBulk, const char*> decode_static_released(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::STATIC_RELEASED))
        return std::unexpected("Expected STATIC_RELEASED");
    const auto count = r.u16();
    if (!r.good() || count == 0 || count > max_stage8_static_released_per_packet)
        return std::unexpected("Malformed STATIC_RELEASED header");
    StaticReleasedBulk out;
    out.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        StaticReleasedEntry e;
        e.id = r.u16();
        e.section = std::string(r.string());
        if (!r.good() || !valid_stage8_entity_id(e.id) || !valid_stage8_text(e.section, max_stage8_section_len, false))
            return std::unexpected("Malformed STATIC_RELEASED entry");
        out.entries.push_back(std::move(e));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in STATIC_RELEASED");
    return out;
}

// ---------------- 12. DESPAWN_REQUEST ----------------

struct DespawnRequest
{
    std::uint16_t object_id = 0xffff;
    std::string section;

    bool operator==(const DespawnRequest&) const = default;
};

inline std::expected<WireBytes, const char*> encode_despawn_request(const DespawnRequest& req)
{
    if (req.object_id == 0 || !valid_stage8_entity_id(req.object_id) ||
        !valid_stage8_text(req.section, max_stage8_section_len, false))
        return std::unexpected("Invalid DESPAWN_REQUEST");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::DESPAWN_REQUEST));
    w.u16(req.object_id);
    w.string(req.section);
    if (!w.good())
        return std::unexpected("DESPAWN_REQUEST exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<DespawnRequest, const char*> decode_despawn_request(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::DESPAWN_REQUEST))
        return std::unexpected("Expected DESPAWN_REQUEST");
    DespawnRequest req;
    req.object_id = r.u16();
    req.section = std::string(r.string());
    if (!r.finished() || req.object_id == 0 || !valid_stage8_entity_id(req.object_id) ||
        !valid_stage8_text(req.section, max_stage8_section_len, false))
        return std::unexpected("Malformed DESPAWN_REQUEST");
    return req;
}

// ---------------- 13. PEER_MINE_PLANT ----------------

struct PeerMinePlant
{
    std::string section;
    std::uint8_t mode = 0;
    std::uint8_t delay = 5;
    Stage8Vec3 pos{};
    std::uint32_t lvid = 0;
    std::uint16_t gvid = 0;

    bool operator==(const PeerMinePlant&) const = default;
};

inline std::expected<WireBytes, const char*> encode_peer_mine_plant(const PeerMinePlant& p)
{
    if (!valid_stage8_text(p.section, max_stage8_section_len, false) || !valid_stage8_vec3(p.pos))
        return std::unexpected("Invalid PEER_MINE_PLANT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_MINE_PLANT));
    w.string(p.section);
    w.u8(p.mode);
    w.u8(p.delay);
    write_stage8_vec3(w, p.pos);
    w.u32(p.lvid);
    w.u16(p.gvid);
    if (!w.good())
        return std::unexpected("PEER_MINE_PLANT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerMinePlant, const char*> decode_peer_mine_plant(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_MINE_PLANT))
        return std::unexpected("Expected PEER_MINE_PLANT");
    PeerMinePlant p;
    p.section = std::string(r.string());
    p.mode = r.u8();
    p.delay = r.u8();
    p.pos = read_stage8_vec3(r);
    p.lvid = r.u32();
    p.gvid = r.u16();
    if (!r.finished() || !valid_stage8_text(p.section, max_stage8_section_len, false) || !valid_stage8_vec3(p.pos))
        return std::unexpected("Malformed PEER_MINE_PLANT");
    return p;
}

// =========================================================================
// State Books
// =========================================================================

// 1. DestroyedObjectBook: tracks destroyed & exploded IDs, prevents double explosions,
//    prunes recycled IDs, and builds late-join snapshot chunks.
class DestroyedObjectBook
{
public:
    void mark_destroyed(std::uint16_t id)
    {
        if (valid_stage8_entity_id(id))
            destroyed_ids_.insert(id);
    }

    // Returns true on first explosion for id, false if already exploded.
    bool mark_exploded(std::uint16_t id)
    {
        if (!valid_stage8_entity_id(id))
            return false;
        destroyed_ids_.insert(id);
        return exploded_ids_.insert(id).second;
    }

    void prune(std::uint16_t id)
    {
        destroyed_ids_.erase(id);
        exploded_ids_.erase(id);
    }

    bool is_destroyed(std::uint16_t id) const { return destroyed_ids_.contains(id); }
    bool is_exploded(std::uint16_t id) const { return exploded_ids_.contains(id); }
    std::size_t size() const { return destroyed_ids_.size(); }

    void apply_join(const JoinDestroyedObjects& bulk)
    {
        for (const auto id : bulk.object_ids)
        {
            destroyed_ids_.insert(id);
            exploded_ids_.insert(id);
        }
    }

    std::vector<JoinDestroyedObjects> snapshot_chunks() const
    {
        std::vector<JoinDestroyedObjects> out;
        if (destroyed_ids_.empty())
            return out;
        std::vector<std::uint16_t> sorted(destroyed_ids_.begin(), destroyed_ids_.end());
        for (std::size_t i = 0; i < sorted.size(); i += max_stage8_destroyed_per_packet)
        {
            const auto end = std::min(sorted.size(), i + max_stage8_destroyed_per_packet);
            JoinDestroyedObjects chunk;
            chunk.object_ids.assign(sorted.begin() + static_cast<std::ptrdiff_t>(i),
                                    sorted.begin() + static_cast<std::ptrdiff_t>(end));
            out.push_back(std::move(chunk));
        }
        return out;
    }

    void clear()
    {
        destroyed_ids_.clear();
        exploded_ids_.clear();
    }

private:
    std::set<std::uint16_t> destroyed_ids_;
    std::set<std::uint16_t> exploded_ids_;
};

// 2. PhysKinRingBook: 6-slot host-clock ring buffer for peer kinematic prop playback.
class PhysKinRingBook
{
public:
    static constexpr std::uint8_t ring_cap = 6;

    struct Snap
    {
        std::uint32_t host_ms = 0;
        Stage8Vec3 pos{};
        Stage8Quat quat{};
        bool settled = false;
    };

    struct ObjectState
    {
        std::array<Snap, ring_cap> snaps{};
        std::uint8_t count = 0;
        float interval_ms = 0.f;
        float delay_ms = 0.f;
        Stage8Vec3 applied_pos{};
        Stage8Quat applied_quat{};
        bool has_applied = false;
    };

    ObjectState& seed(std::uint16_t id)
    {
        return states_[id];
    }

    bool push(std::uint16_t id, std::uint32_t host_ms, bool settled, const Stage8Vec3& pos, const Stage8Quat& quat)
    {
        if (!valid_stage8_entity_id(id) || !valid_stage8_vec3(pos) || !valid_stage8_quat(quat))
            return false;
        ObjectState& st = states_[id];
        if (st.count > 0)
        {
            const Snap& newest = st.snaps[st.count - 1];
            const std::int32_t gap = stage8_ms_diff(host_ms, newest.host_ms);
            if (gap <= 0)
                return false;
            if (!settled && !newest.settled && static_cast<std::uint32_t>(gap) <= stage8_kin_interval_max_ms)
            {
                const float sample_ms = static_cast<float>(gap);
                if (st.interval_ms == 0.f)
                    st.interval_ms = sample_ms;
                else if (sample_ms > st.interval_ms)
                    st.interval_ms += (sample_ms - st.interval_ms) * 0.5f;
                else
                    st.interval_ms += (sample_ms - st.interval_ms) * 0.1f;
            }
        }
        if (st.count == ring_cap)
            std::rotate(st.snaps.begin(), st.snaps.begin() + 1, st.snaps.end());
        else
            ++st.count;

        Snap& dst = st.snaps[st.count - 1];
        dst.host_ms = host_ms;
        dst.pos = pos;
        dst.quat = stage8_normalize_quat(quat);
        dst.settled = settled;
        return true;
    }

    // Returns true if a sample was produced (count >= 1), sets out_holding if holding an end.
    bool sample(std::uint16_t id, std::uint32_t host_now_ms, std::uint32_t dt_ms,
                Stage8Vec3& out_pos, Stage8Quat& out_quat, Stage8Vec3& out_lin_vel, bool* out_holding = nullptr)
    {
        auto it = states_.find(id);
        if (it == states_.end() || it->second.count == 0)
            return false;
        ObjectState& st = it->second;
        if (st.interval_ms > 0.f)
        {
            const float target = std::clamp(st.interval_ms + stage8_kin_delay_margin_ms,
                                            stage8_kin_delay_min_ms, stage8_kin_delay_max_ms);
            if (st.delay_ms == 0.f)
                st.delay_ms = target;
            else
            {
                const float step = static_cast<float>(dt_ms) * stage8_kin_delay_slew;
                st.delay_ms += std::clamp(target - st.delay_ms, -step, step);
            }
        }
        const float delay = st.delay_ms > 0.f ? st.delay_ms : stage8_kin_delay_min_ms;
        const std::uint32_t render_ms = host_now_ms - static_cast<std::uint32_t>(delay);

        std::uint8_t from_idx = 0;
        std::uint8_t to_idx = 0;
        float frac = 0.f;
        bool holding = true;

        if (st.count == 1 || stage8_ms_diff(render_ms, st.snaps[0].host_ms) <= 0)
        {
            from_idx = 0;
            to_idx = 0;
        }
        else if (stage8_ms_diff(render_ms, st.snaps[st.count - 1].host_ms) >= 0)
        {
            from_idx = static_cast<std::uint8_t>(st.count - 1);
            to_idx = from_idx;
        }
        else
        {
            for (std::uint8_t i = 0; i + 1 < st.count; ++i)
            {
                if (stage8_ms_diff(render_ms, st.snaps[i].host_ms) >= 0 &&
                    stage8_ms_diff(render_ms, st.snaps[i + 1].host_ms) <= 0)
                {
                    from_idx = i;
                    to_idx = static_cast<std::uint8_t>(i + 1);
                    const std::int32_t span = stage8_ms_diff(st.snaps[to_idx].host_ms, st.snaps[from_idx].host_ms);
                    frac = span > 0 ? std::clamp(static_cast<float>(stage8_ms_diff(render_ms, st.snaps[from_idx].host_ms)) /
                                                 static_cast<float>(span), 0.f, 1.f) : 0.f;
                    holding = false;
                    break;
                }
            }
        }

        out_pos = stage8_lerp_vec3(st.snaps[from_idx].pos, st.snaps[to_idx].pos, frac);
        out_quat = stage8_slerp_quat(st.snaps[from_idx].quat, st.snaps[to_idx].quat, frac);
        out_lin_vel = {};
        const std::uint8_t seg_end = holding ? from_idx : to_idx;
        if (seg_end > 0)
        {
            const Snap& s0 = st.snaps[seg_end - 1];
            const Snap& s1 = st.snaps[seg_end];
            const std::int32_t span_ms = stage8_ms_diff(s1.host_ms, s0.host_ms);
            if (span_ms > 0)
            {
                const float inv_s = 1000.f / static_cast<float>(span_ms);
                out_lin_vel = {
                    (s1.pos.x - s0.pos.x) * inv_s,
                    (s1.pos.y - s0.pos.y) * inv_s,
                    (s1.pos.z - s0.pos.z) * inv_s,
                };
            }
        }
        if (out_holding)
            *out_holding = holding;
        return true;
    }

    bool is_kinematic(std::uint16_t id) const { return states_.contains(id); }
    ObjectState* get(std::uint16_t id)
    {
        auto it = states_.find(id);
        return it == states_.end() ? nullptr : &it->second;
    }
    const ObjectState* get(std::uint16_t id) const
    {
        auto it = states_.find(id);
        return it == states_.end() ? nullptr : &it->second;
    }
    void erase(std::uint16_t id) { states_.erase(id); }
    std::vector<std::uint16_t> all_ids() const
    {
        std::vector<std::uint16_t> out;
        out.reserve(states_.size());
        for (const auto& [id, _] : states_)
            out.push_back(id);
        return out;
    }
    std::size_t size() const { return states_.size(); }
    void clear() { states_.clear(); }

private:
    std::unordered_map<std::uint16_t, ObjectState> states_;
};

// 3. CorpseDragBook: exclusive drag ownership per corpse and per player.
class CorpseDragBook
{
public:
    struct ClaimResult
    {
        std::optional<std::uint64_t> displaced_owner;
        std::optional<std::uint16_t> previous_corpse_of_owner;
    };

    ClaimResult claim(std::uint64_t owner, std::uint16_t corpse_id)
    {
        ClaimResult res;
        if (!owner || !valid_stage8_entity_id(corpse_id))
            return res;
        if (auto it = owner_to_corpse_.find(owner); it != owner_to_corpse_.end())
        {
            if (it->second == corpse_id)
                return res;
            res.previous_corpse_of_owner = it->second;
            corpse_to_owner_.erase(it->second);
            owner_to_corpse_.erase(it);
        }
        if (auto it = corpse_to_owner_.find(corpse_id); it != corpse_to_owner_.end())
        {
            res.displaced_owner = it->second;
            owner_to_corpse_.erase(it->second);
            corpse_to_owner_.erase(it);
        }
        corpse_to_owner_[corpse_id] = owner;
        owner_to_corpse_[owner] = corpse_id;
        return res;
    }

    std::optional<std::uint16_t> release(std::uint64_t owner)
    {
        auto it = owner_to_corpse_.find(owner);
        if (it == owner_to_corpse_.end())
            return std::nullopt;
        const std::uint16_t corpse = it->second;
        corpse_to_owner_.erase(corpse);
        owner_to_corpse_.erase(it);
        return corpse;
    }

    void on_corpse_removed(std::uint16_t corpse_id)
    {
        auto it = corpse_to_owner_.find(corpse_id);
        if (it == corpse_to_owner_.end())
            return;
        owner_to_corpse_.erase(it->second);
        corpse_to_owner_.erase(it);
    }

    std::optional<std::uint16_t> on_peer_disconnected(std::uint64_t owner)
    {
        return release(owner);
    }

    std::optional<std::uint64_t> holder_of(std::uint16_t corpse_id) const
    {
        auto it = corpse_to_owner_.find(corpse_id);
        return it == corpse_to_owner_.end() ? std::nullopt : std::optional<std::uint64_t>(it->second);
    }

    std::optional<std::uint16_t> corpse_of(std::uint64_t owner) const
    {
        auto it = owner_to_corpse_.find(owner);
        return it == owner_to_corpse_.end() ? std::nullopt : std::optional<std::uint16_t>(it->second);
    }

    std::size_t size() const { return corpse_to_owner_.size(); }

    void clear()
    {
        corpse_to_owner_.clear();
        owner_to_corpse_.clear();
    }

private:
    std::unordered_map<std::uint16_t, std::uint64_t> corpse_to_owner_;
    std::unordered_map<std::uint64_t, std::uint16_t> owner_to_corpse_;
};

// 4. CorpsePoseRingBook: 5-slot host-clock ragdoll pose interpolation ring.
class CorpsePoseRingBook
{
public:
    static constexpr std::uint8_t ring_cap = 5;

    struct Snap
    {
        std::uint32_t host_ms = 0;
        bool settled = false;
        std::vector<CorpseElemPoseWire> elems;
    };

    struct Stream
    {
        std::array<Snap, ring_cap> snaps{};
        std::uint8_t count = 0;
        std::uint32_t last_arrival_ms = 0;
        bool holding = false;
        std::uint32_t hold_ms = 0;
    };

    bool push(std::uint16_t corpse_id, std::uint32_t host_ms, bool settled,
              std::span<const CorpseElemPoseWire> elems, std::uint32_t arrival_ms)
    {
        if (!valid_stage8_entity_id(corpse_id) || elems.empty() || elems.size() > max_stage8_corpse_elems)
            return false;
        Stream& st = streams_[corpse_id];
        if (st.count > 0)
        {
            if (st.snaps[0].elems.size() != elems.size())
                st = Stream{};
            else if (stage8_ms_diff(host_ms, st.snaps[st.count - 1].host_ms) <= 0)
                return false;
        }
        if (st.count == ring_cap)
            std::rotate(st.snaps.begin(), st.snaps.begin() + 1, st.snaps.end());
        else
            ++st.count;

        Snap& dst = st.snaps[st.count - 1];
        dst.host_ms = host_ms;
        dst.settled = settled;
        dst.elems.assign(elems.begin(), elems.end());
        st.last_arrival_ms = arrival_ms;
        return true;
    }

    // Returns true when out_elems should be applied this frame. Sets out_settled_done when the
    // settled final frame has been reached (caller should erase the stream).
    bool sample(std::uint16_t corpse_id, std::uint32_t render_ms,
                std::vector<CorpseElemPoseWire>& out_elems, bool& out_settled_done)
    {
        out_settled_done = false;
        auto it = streams_.find(corpse_id);
        if (it == streams_.end() || it->second.count == 0)
            return false;
        Stream& st = it->second;

        std::uint8_t from_idx = 0;
        std::uint8_t to_idx = 0;
        float frac = 0.f;
        bool holding = true;

        if (st.count == 1 || stage8_ms_diff(render_ms, st.snaps[0].host_ms) <= 0)
        {
            from_idx = 0;
            to_idx = 0;
        }
        else if (stage8_ms_diff(render_ms, st.snaps[st.count - 1].host_ms) >= 0)
        {
            from_idx = static_cast<std::uint8_t>(st.count - 1);
            to_idx = from_idx;
        }
        else
        {
            for (std::uint8_t i = 0; i + 1 < st.count; ++i)
            {
                if (stage8_ms_diff(render_ms, st.snaps[i].host_ms) >= 0 &&
                    stage8_ms_diff(render_ms, st.snaps[i + 1].host_ms) <= 0)
                {
                    from_idx = i;
                    to_idx = static_cast<std::uint8_t>(i + 1);
                    const std::int32_t span = stage8_ms_diff(st.snaps[to_idx].host_ms, st.snaps[from_idx].host_ms);
                    frac = span > 0 ? std::clamp(static_cast<float>(stage8_ms_diff(render_ms, st.snaps[from_idx].host_ms)) /
                                                 static_cast<float>(span), 0.f, 1.f) : 0.f;
                    holding = false;
                    break;
                }
            }
        }

        const Snap& a = st.snaps[from_idx];
        const Snap& b = st.snaps[to_idx];
        bool should_apply = true;
        if (holding)
        {
            if (st.holding && st.hold_ms == a.host_ms)
                should_apply = false;
            else
            {
                st.holding = true;
                st.hold_ms = a.host_ms;
            }
        }
        else
        {
            st.holding = false;
        }

        if (should_apply)
        {
            out_elems.resize(a.elems.size());
            for (std::size_t i = 0; i < a.elems.size(); ++i)
            {
                out_elems[i].pos = stage8_lerp_vec3(a.elems[i].pos, b.elems[i].pos, frac);
                out_elems[i].quat = stage8_slerp_quat(a.elems[i].quat, b.elems[i].quat, frac);
            }
        }
        if (from_idx + 1 == st.count && a.settled)
            out_settled_done = true;
        return should_apply;
    }

    void prune_stale(std::uint32_t now_ms, std::uint32_t max_age_ms)
    {
        for (auto it = streams_.begin(); it != streams_.end();)
        {
            if (now_ms - it->second.last_arrival_ms > max_age_ms)
                it = streams_.erase(it);
            else
                ++it;
        }
    }

    void erase(std::uint16_t corpse_id) { streams_.erase(corpse_id); }
    std::vector<std::uint16_t> all_ids() const
    {
        std::vector<std::uint16_t> out;
        out.reserve(streams_.size());
        for (const auto& [id, _] : streams_)
            out.push_back(id);
        return out;
    }
    std::size_t size() const { return streams_.size(); }
    void clear() { streams_.clear(); }

private:
    std::unordered_map<std::uint16_t, Stream> streams_;
};

// 5. WorldObjectTracker: parked spawns waiting on ID claim + section-fingerprint checks.
class WorldObjectTracker
{
public:
    void park_spawn(const WorldObjectSpawn& spawn)
    {
        if (!valid_stage8_entity_id(spawn.id))
            return;
        parked_[spawn.id] = spawn;
    }

    std::vector<WorldObjectSpawn> take_parked()
    {
        std::vector<WorldObjectSpawn> out;
        out.reserve(parked_.size());
        for (auto& [_, sp] : parked_)
            out.push_back(std::move(sp));
        parked_.clear();
        return out;
    }

    void forget(std::uint16_t id) { parked_.erase(id); }
    bool has_parked(std::uint16_t id) const { return parked_.contains(id); }
    std::size_t parked_count() const { return parked_.size(); }
    void clear() { parked_.clear(); }

    static bool section_matches(std::string_view local_sec, std::string_view wire_sec)
    {
        return !local_sec.empty() && !wire_sec.empty() && local_sec == wire_sec;
    }

    static bool can_despawn_entity(std::uint16_t id, std::string_view local_sec,
                                   std::string_view wire_sec, bool is_creature_or_squad_or_player)
    {
        if (id == 0 || is_creature_or_squad_or_player)
            return false;
        return section_matches(local_sec, wire_sec);
    }

private:
    std::map<std::uint16_t, WorldObjectSpawn> parked_;
};

} // namespace xrr
