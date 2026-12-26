#pragma once

#include "../core/xrr_id_space.h"
#include "../core/xrr_wire.h"
#include "../net/xrr_messages.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_stage6_text_len = 128;
inline constexpr std::size_t max_stage6_long_text_len = 256;
inline constexpr std::size_t max_stage6_zones_per_packet = 256;
inline constexpr std::size_t max_stage6_torrid_per_packet = 256;
inline constexpr std::size_t max_stage6_art_paths_per_packet = 128;
inline constexpr std::size_t max_stage6_routes_per_packet = 256;
inline constexpr std::uint32_t max_time_advance_seconds = 604800u; // 7 days
inline constexpr std::uint32_t max_sleep_hours = 24u;
inline constexpr std::int16_t artifact_seq_reorder_window = 64;
inline constexpr std::uint8_t max_zone_state_value = 4u; // eZoneStateDisabled

struct Stage6Vec3
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;

    bool operator==(const Stage6Vec3&) const = default;
};

inline bool valid_stage6_vec3(const Stage6Vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool valid_stage6_text(std::string_view s, std::size_t max_len, bool allow_empty)
{
    return (allow_empty || !s.empty()) && s.size() <= max_len && s.find('\0') == std::string_view::npos;
}

inline bool valid_stage6_entity_id(std::uint16_t id)
{
    return is_leasable_id(id);
}

struct TimeAdvanceRequest
{
    std::uint32_t request_id = 0;
    std::uint32_t delta_seconds = 0;

    bool operator==(const TimeAdvanceRequest&) const = default;
};

struct SleepRequest
{
    std::uint32_t request_id = 0;
    std::uint32_t hours = 1;
    bool ready = true;

    bool operator==(const SleepRequest&) const = default;
};

struct SleepBegin
{
    std::uint32_t hours = 1;
    std::uint64_t target_game_time_ms = 0;

    bool operator==(const SleepBegin&) const = default;
};

enum class EmissionKind : std::uint8_t
{
    surge = 1,
    psi_storm = 2,
};

enum class EmissionPhase : std::uint8_t
{
    idle = 0,
    starting = 1,
    active = 2,
    ending = 3,
};

struct EmissionState
{
    EmissionKind kind = EmissionKind::surge;
    EmissionPhase phase = EmissionPhase::idle;
    std::uint32_t elapsed_ms = 0;
    std::uint32_t duration_ms = 0;
    std::uint32_t seed = 0;

    bool operator==(const EmissionState&) const = default;
};

struct AnomalyZoneEntry
{
    std::uint16_t zone_id = 0xffff;
    std::string section;
    std::uint8_t state = 0;
    bool enabled = true;

    bool operator==(const AnomalyZoneEntry&) const = default;
};

struct AnomalyZonesSync
{
    std::uint32_t generation = 0;
    bool is_snapshot = false;
    std::vector<AnomalyZoneEntry> zones;

    bool operator==(const AnomalyZonesSync&) const = default;
};

struct ZoneStateEvent
{
    std::uint16_t zone_id = 0xffff;
    std::uint8_t state = 0;

    bool operator==(const ZoneStateEvent&) const = default;
};

struct PulseAnomalyEvent
{
    std::uint16_t zone_id = 0xffff;
    Stage6Vec3 pos{};
    float intensity = 1.f;

    bool operator==(const PulseAnomalyEvent&) const = default;
};

enum class WorldEffectorKind : std::uint8_t
{
    pp = 1,
    cam = 2,
    sound = 3,
};

struct WorldEffectorEvent
{
    WorldEffectorKind kind = WorldEffectorKind::pp;
    std::string name;
    float intensity = 1.f;
    std::uint32_t duration_ms = 0;
    bool loop = false;
    bool stop = false;

    bool operator==(const WorldEffectorEvent&) const = default;
};

struct LevelMusicEvent
{
    std::string track;
    std::uint32_t offset_ms = 0;
    bool stop = false;

    bool operator==(const LevelMusicEvent&) const = default;
};

struct TorridZoneEntry
{
    std::uint16_t zone_id = 0xffff;
    float anim_time = 0.f;

    bool operator==(const TorridZoneEntry&) const = default;
};

struct JoinTorridZones
{
    std::vector<TorridZoneEntry> zones;

    bool operator==(const JoinTorridZones&) const = default;
};

struct ArtifactPathEntry
{
    std::uint16_t artifact_id = 0xffff;
    std::string path_name;
    std::uint16_t start_idx = 0;
    Stage6Vec3 force{};

    bool operator==(const ArtifactPathEntry&) const = default;
};

struct JoinArtifactPaths
{
    std::vector<ArtifactPathEntry> paths;

    bool operator==(const JoinArtifactPaths&) const = default;
};

struct ArtifactPosEvent
{
    std::uint16_t artifact_id = 0xffff;
    std::uint16_t seq = 0;
    Stage6Vec3 pos{};

    bool operator==(const ArtifactPosEvent&) const = default;
};

struct ArtifactRevealEvent
{
    std::uint16_t artifact_id = 0xffff;
    bool visible = false;

    bool operator==(const ArtifactRevealEvent&) const = default;
};

struct DetectorBeepEvent
{
    std::uint64_t player_id = 0;
    std::uint16_t artifact_id = 0xffff;
    float frequency = 1.f;

    bool operator==(const DetectorBeepEvent&) const = default;
};

struct PeerTeleportRequest
{
    std::uint32_t request_id = 0;
    std::string target_level;
    std::uint16_t gvid = 0xffff;
    std::uint32_t lvid = 0;
    Stage6Vec3 pos{};
    float yaw = 0.f;

    bool operator==(const PeerTeleportRequest&) const = default;
};

struct TeleportAllEvent
{
    std::uint32_t request_id = 0;
    std::uint16_t gvid = 0xffff;
    std::uint32_t lvid = 0;
    Stage6Vec3 pos{};
    float yaw = 0.f;
    float radius = 0.f;

    bool operator==(const TeleportAllEvent&) const = default;
};

struct AlifeTeleportEvent
{
    std::uint16_t entity_id = 0xffff;
    std::string section;
    std::uint16_t gvid = 0xffff;
    std::uint32_t lvid = 0;
    Stage6Vec3 pos{};

    bool operator==(const AlifeTeleportEvent&) const = default;
};

struct RestrictorEffectEvent
{
    std::uint16_t restrictor_id = 0xffff;
    std::uint8_t action = 0;
    std::string condlist;

    bool operator==(const RestrictorEffectEvent&) const = default;
};

struct RoutePair
{
    std::string from_level;
    std::string to_level;

    bool operator==(const RoutePair&) const = default;
    bool operator<(const RoutePair& other) const
    {
        return from_level != other.from_level ? from_level < other.from_level : to_level < other.to_level;
    }
};

struct JoinRoutes
{
    bool opened_routes = false;
    std::vector<RoutePair> routes;

    bool operator==(const JoinRoutes&) const = default;
};

// ---------------- Codecs ----------------

inline std::expected<WireBytes, const char*> encode_time_advance_request(const TimeAdvanceRequest& r)
{
    if (r.request_id == 0 || r.delta_seconds == 0 || r.delta_seconds > max_time_advance_seconds)
        return std::unexpected("Invalid TIME_ADVANCE_REQUEST");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::TIME_ADVANCE_REQUEST));
    w.u32(r.request_id);
    w.u32(r.delta_seconds);
    if (!w.good())
        return std::unexpected("TIME_ADVANCE_REQUEST exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<TimeAdvanceRequest, const char*> decode_time_advance_request(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::TIME_ADVANCE_REQUEST))
        return std::unexpected("Expected TIME_ADVANCE_REQUEST");
    TimeAdvanceRequest req{r.u32(), r.u32()};
    if (!r.finished() || req.request_id == 0 || req.delta_seconds == 0 || req.delta_seconds > max_time_advance_seconds)
        return std::unexpected("Malformed TIME_ADVANCE_REQUEST");
    return req;
}

inline std::expected<WireBytes, const char*> encode_sleep_request(const SleepRequest& s)
{
    if (s.request_id == 0 || s.hours == 0 || s.hours > max_sleep_hours)
        return std::unexpected("Invalid SLEEP_REQUEST");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::SLEEP_REQUEST));
    w.u32(s.request_id);
    w.u32(s.hours);
    w.u8(s.ready ? 1u : 0u);
    if (!w.good())
        return std::unexpected("SLEEP_REQUEST exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<SleepRequest, const char*> decode_sleep_request(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::SLEEP_REQUEST))
        return std::unexpected("Expected SLEEP_REQUEST");
    const auto req_id = r.u32();
    const auto hours = r.u32();
    const auto ready = r.u8();
    if (!r.finished() || req_id == 0 || hours == 0 || hours > max_sleep_hours || ready > 1u)
        return std::unexpected("Malformed SLEEP_REQUEST");
    return SleepRequest{req_id, hours, ready != 0u};
}

inline std::expected<WireBytes, const char*> encode_sleep_begin(const SleepBegin& s)
{
    if (s.hours == 0 || s.hours > max_sleep_hours || s.target_game_time_ms == 0)
        return std::unexpected("Invalid SLEEP_BEGIN");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::SLEEP_BEGIN));
    w.u32(s.hours);
    w.u64(s.target_game_time_ms);
    if (!w.good())
        return std::unexpected("SLEEP_BEGIN exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<SleepBegin, const char*> decode_sleep_begin(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::SLEEP_BEGIN))
        return std::unexpected("Expected SLEEP_BEGIN");
    SleepBegin s{r.u32(), r.u64()};
    if (!r.finished() || s.hours == 0 || s.hours > max_sleep_hours || s.target_game_time_ms == 0)
        return std::unexpected("Malformed SLEEP_BEGIN");
    return s;
}

inline std::expected<WireBytes, const char*> encode_emission(MessageType type, const EmissionState& e)
{
    if ((type != MessageType::EMISSION && type != MessageType::EMISSION_SYNC_WITH) ||
        (e.kind != EmissionKind::surge && e.kind != EmissionKind::psi_storm) ||
        static_cast<std::uint8_t>(e.phase) > static_cast<std::uint8_t>(EmissionPhase::ending))
        return std::unexpected("Invalid EMISSION/EMISSION_SYNC_WITH");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(type));
    w.u8(static_cast<std::uint8_t>(e.kind));
    w.u8(static_cast<std::uint8_t>(e.phase));
    w.u32(e.elapsed_ms);
    w.u32(e.duration_ms);
    w.u32(e.seed);
    if (!w.good())
        return std::unexpected("EMISSION exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<EmissionState, const char*> decode_emission(
    MessageType expected, std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(expected))
        return std::unexpected("Unexpected emission message type");
    EmissionState e;
    e.kind = static_cast<EmissionKind>(r.u8());
    e.phase = static_cast<EmissionPhase>(r.u8());
    e.elapsed_ms = r.u32();
    e.duration_ms = r.u32();
    e.seed = r.u32();
    if (!r.finished() ||
        (e.kind != EmissionKind::surge && e.kind != EmissionKind::psi_storm) ||
        static_cast<std::uint8_t>(e.phase) > static_cast<std::uint8_t>(EmissionPhase::ending))
        return std::unexpected("Malformed EMISSION message");
    return e;
}

inline std::expected<WireBytes, const char*> encode_anomaly_zones_sync(const AnomalyZonesSync& z)
{
    if (z.zones.size() > max_stage6_zones_per_packet)
        return std::unexpected("Invalid ANOMALY_ZONES_SYNC count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ANOMALY_ZONES_SYNC));
    w.u32(z.generation);
    w.u8(z.is_snapshot ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(z.zones.size()));
    for (const auto& entry : z.zones)
    {
        if (!valid_stage6_entity_id(entry.zone_id) ||
            !valid_stage6_text(entry.section, max_stage6_text_len, true) ||
            entry.state > max_zone_state_value)
            return std::unexpected("Invalid ANOMALY_ZONES_SYNC entry");
        w.u16(entry.zone_id);
        w.string(entry.section);
        w.u8(entry.state);
        w.u8(entry.enabled ? 1u : 0u);
    }
    if (!w.good())
        return std::unexpected("ANOMALY_ZONES_SYNC exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<AnomalyZonesSync, const char*> decode_anomaly_zones_sync(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ANOMALY_ZONES_SYNC))
        return std::unexpected("Expected ANOMALY_ZONES_SYNC");
    const auto gen = r.u32();
    const auto snap = r.u8();
    const auto count = r.u16();
    if (!r.good() || snap > 1u || count > max_stage6_zones_per_packet)
        return std::unexpected("Malformed ANOMALY_ZONES_SYNC header");
    AnomalyZonesSync out;
    out.generation = gen;
    out.is_snapshot = snap != 0u;
    out.zones.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        const auto id = r.u16();
        auto section = std::string(r.string());
        const auto state = r.u8();
        const auto enabled = r.u8();
        if (!r.good() || !valid_stage6_entity_id(id) ||
            !valid_stage6_text(section, max_stage6_text_len, true) ||
            state > max_zone_state_value || enabled > 1u)
            return std::unexpected("Malformed ANOMALY_ZONES_SYNC entry");
        out.zones.push_back({id, std::move(section), state, enabled != 0u});
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in ANOMALY_ZONES_SYNC");
    return out;
}

inline std::expected<WireBytes, const char*> encode_zone_state(const ZoneStateEvent& z)
{
    if (!valid_stage6_entity_id(z.zone_id) || z.state > max_zone_state_value)
        return std::unexpected("Invalid ZONE_STATE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ZONE_STATE));
    w.u16(z.zone_id);
    w.u8(z.state);
    if (!w.good())
        return std::unexpected("ZONE_STATE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<ZoneStateEvent, const char*> decode_zone_state(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ZONE_STATE))
        return std::unexpected("Expected ZONE_STATE");
    ZoneStateEvent z{r.u16(), r.u8()};
    if (!r.finished() || !valid_stage6_entity_id(z.zone_id) || z.state > max_zone_state_value)
        return std::unexpected("Malformed ZONE_STATE");
    return z;
}

inline std::expected<WireBytes, const char*> encode_pulse_anomaly(const PulseAnomalyEvent& p)
{
    if ((p.zone_id != 0xffff && !valid_stage6_entity_id(p.zone_id)) ||
        !valid_stage6_vec3(p.pos) || !std::isfinite(p.intensity) || p.intensity < 0.f || p.intensity > 10.f)
        return std::unexpected("Invalid PULSE_ANOMALY");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PULSE_ANOMALY));
    w.u16(p.zone_id);
    w.f32(p.pos.x); w.f32(p.pos.y); w.f32(p.pos.z);
    w.f32(p.intensity);
    if (!w.good())
        return std::unexpected("PULSE_ANOMALY exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PulseAnomalyEvent, const char*> decode_pulse_anomaly(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PULSE_ANOMALY))
        return std::unexpected("Expected PULSE_ANOMALY");
    PulseAnomalyEvent p;
    p.zone_id = r.u16();
    p.pos = {r.f32(), r.f32(), r.f32()};
    p.intensity = r.f32();
    if (!r.finished() || (p.zone_id != 0xffff && !valid_stage6_entity_id(p.zone_id)) ||
        !valid_stage6_vec3(p.pos) || !std::isfinite(p.intensity) || p.intensity < 0.f || p.intensity > 10.f)
        return std::unexpected("Malformed PULSE_ANOMALY");
    return p;
}

inline std::expected<WireBytes, const char*> encode_world_effector(const WorldEffectorEvent& e)
{
    if ((static_cast<std::uint8_t>(e.kind) < 1 || static_cast<std::uint8_t>(e.kind) > 3) ||
        !valid_stage6_text(e.name, max_stage6_text_len, false) ||
        !std::isfinite(e.intensity) || e.intensity < 0.f || e.intensity > 10.f)
        return std::unexpected("Invalid WORLD_EFFECTOR");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::WORLD_EFFECTOR));
    w.u8(static_cast<std::uint8_t>(e.kind));
    w.string(e.name);
    w.f32(e.intensity);
    w.u32(e.duration_ms);
    w.u8((e.loop ? 1u : 0u) | (e.stop ? 2u : 0u));
    if (!w.good())
        return std::unexpected("WORLD_EFFECTOR exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<WorldEffectorEvent, const char*> decode_world_effector(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::WORLD_EFFECTOR))
        return std::unexpected("Expected WORLD_EFFECTOR");
    WorldEffectorEvent e;
    e.kind = static_cast<WorldEffectorKind>(r.u8());
    e.name = std::string(r.string());
    e.intensity = r.f32();
    e.duration_ms = r.u32();
    const auto flags = r.u8();
    if (!r.finished() ||
        (static_cast<std::uint8_t>(e.kind) < 1 || static_cast<std::uint8_t>(e.kind) > 3) ||
        !valid_stage6_text(e.name, max_stage6_text_len, false) ||
        !std::isfinite(e.intensity) || e.intensity < 0.f || e.intensity > 10.f ||
        flags > 3u)
        return std::unexpected("Malformed WORLD_EFFECTOR");
    e.loop = (flags & 1u) != 0u;
    e.stop = (flags & 2u) != 0u;
    return e;
}

inline std::expected<WireBytes, const char*> encode_level_music(const LevelMusicEvent& m)
{
    if (!valid_stage6_text(m.track, max_stage6_text_len, m.stop))
        return std::unexpected("Invalid LEVEL_MUSIC");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::LEVEL_MUSIC));
    w.string(m.track);
    w.u32(m.offset_ms);
    w.u8(m.stop ? 1u : 0u);
    if (!w.good())
        return std::unexpected("LEVEL_MUSIC exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<LevelMusicEvent, const char*> decode_level_music(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::LEVEL_MUSIC))
        return std::unexpected("Expected LEVEL_MUSIC");
    LevelMusicEvent m;
    m.track = std::string(r.string());
    m.offset_ms = r.u32();
    const auto stop = r.u8();
    if (!r.finished() || stop > 1u || !valid_stage6_text(m.track, max_stage6_text_len, stop != 0u))
        return std::unexpected("Malformed LEVEL_MUSIC");
    m.stop = stop != 0u;
    return m;
}

inline std::expected<WireBytes, const char*> encode_join_torrid_zones(const JoinTorridZones& t)
{
    if (t.zones.size() > max_stage6_torrid_per_packet)
        return std::unexpected("Invalid JOIN_TORRID_ZONES count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_TORRID_ZONES));
    w.u16(static_cast<std::uint16_t>(t.zones.size()));
    for (const auto& z : t.zones)
    {
        if (!valid_stage6_entity_id(z.zone_id) || !std::isfinite(z.anim_time) || z.anim_time < 0.f)
            return std::unexpected("Invalid JOIN_TORRID_ZONES entry");
        w.u16(z.zone_id);
        w.f32(z.anim_time);
    }
    if (!w.good())
        return std::unexpected("JOIN_TORRID_ZONES exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinTorridZones, const char*> decode_join_torrid_zones(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_TORRID_ZONES))
        return std::unexpected("Expected JOIN_TORRID_ZONES");
    const auto count = r.u16();
    if (!r.good() || count > max_stage6_torrid_per_packet)
        return std::unexpected("Malformed JOIN_TORRID_ZONES header");
    JoinTorridZones out;
    out.zones.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        const auto id = r.u16();
        const auto t = r.f32();
        if (!r.good() || !valid_stage6_entity_id(id) || !std::isfinite(t) || t < 0.f)
            return std::unexpected("Malformed JOIN_TORRID_ZONES entry");
        out.zones.push_back({id, t});
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_TORRID_ZONES");
    return out;
}

inline std::expected<WireBytes, const char*> encode_join_artifact_paths(const JoinArtifactPaths& p)
{
    if (p.paths.size() > max_stage6_art_paths_per_packet)
        return std::unexpected("Invalid JOIN_ARTIFACT_PATHS count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_ARTIFACT_PATHS));
    w.u16(static_cast<std::uint16_t>(p.paths.size()));
    for (const auto& entry : p.paths)
    {
        if (!valid_stage6_entity_id(entry.artifact_id) ||
            !valid_stage6_text(entry.path_name, max_stage6_text_len, false) ||
            !valid_stage6_vec3(entry.force))
            return std::unexpected("Invalid JOIN_ARTIFACT_PATHS entry");
        w.u16(entry.artifact_id);
        w.string(entry.path_name);
        w.u16(entry.start_idx);
        w.f32(entry.force.x); w.f32(entry.force.y); w.f32(entry.force.z);
    }
    if (!w.good())
        return std::unexpected("JOIN_ARTIFACT_PATHS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinArtifactPaths, const char*> decode_join_artifact_paths(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_ARTIFACT_PATHS))
        return std::unexpected("Expected JOIN_ARTIFACT_PATHS");
    const auto count = r.u16();
    if (!r.good() || count > max_stage6_art_paths_per_packet)
        return std::unexpected("Malformed JOIN_ARTIFACT_PATHS header");
    JoinArtifactPaths out;
    out.paths.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        ArtifactPathEntry e;
        e.artifact_id = r.u16();
        e.path_name = std::string(r.string());
        e.start_idx = r.u16();
        e.force = {r.f32(), r.f32(), r.f32()};
        if (!r.good() || !valid_stage6_entity_id(e.artifact_id) ||
            !valid_stage6_text(e.path_name, max_stage6_text_len, false) ||
            !valid_stage6_vec3(e.force))
            return std::unexpected("Malformed JOIN_ARTIFACT_PATHS entry");
        out.paths.push_back(std::move(e));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_ARTIFACT_PATHS");
    return out;
}

inline std::expected<WireBytes, const char*> encode_artifact_pos(const ArtifactPosEvent& a)
{
    if (!valid_stage6_entity_id(a.artifact_id) || !valid_stage6_vec3(a.pos))
        return std::unexpected("Invalid ARTIFACT_POS");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ARTIFACT_POS));
    w.u16(a.artifact_id);
    w.u16(a.seq);
    w.f32(a.pos.x); w.f32(a.pos.y); w.f32(a.pos.z);
    if (!w.good())
        return std::unexpected("ARTIFACT_POS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<ArtifactPosEvent, const char*> decode_artifact_pos(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ARTIFACT_POS))
        return std::unexpected("Expected ARTIFACT_POS");
    ArtifactPosEvent a;
    a.artifact_id = r.u16();
    a.seq = r.u16();
    a.pos = {r.f32(), r.f32(), r.f32()};
    if (!r.finished() || !valid_stage6_entity_id(a.artifact_id) || !valid_stage6_vec3(a.pos))
        return std::unexpected("Malformed ARTIFACT_POS");
    return a;
}

inline std::expected<WireBytes, const char*> encode_artifact_reveal(const ArtifactRevealEvent& a)
{
    if (!valid_stage6_entity_id(a.artifact_id))
        return std::unexpected("Invalid ARTIFACT_REVEAL");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ARTIFACT_REVEAL));
    w.u16(a.artifact_id);
    w.u8(a.visible ? 1u : 0u);
    if (!w.good())
        return std::unexpected("ARTIFACT_REVEAL exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<ArtifactRevealEvent, const char*> decode_artifact_reveal(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ARTIFACT_REVEAL))
        return std::unexpected("Expected ARTIFACT_REVEAL");
    const auto id = r.u16();
    const auto vis = r.u8();
    if (!r.finished() || !valid_stage6_entity_id(id) || vis > 1u)
        return std::unexpected("Malformed ARTIFACT_REVEAL");
    return ArtifactRevealEvent{id, vis != 0u};
}

inline std::expected<WireBytes, const char*> encode_detector_beep(const DetectorBeepEvent& b)
{
    if (!b.player_id || (b.artifact_id != 0xffff && !valid_stage6_entity_id(b.artifact_id)) ||
        !std::isfinite(b.frequency) || b.frequency <= 0.f || b.frequency > 20.f)
        return std::unexpected("Invalid DETECTOR_BEEP");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::DETECTOR_BEEP));
    w.u64(b.player_id);
    w.u16(b.artifact_id);
    w.f32(b.frequency);
    if (!w.good())
        return std::unexpected("DETECTOR_BEEP exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<DetectorBeepEvent, const char*> decode_detector_beep(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::DETECTOR_BEEP))
        return std::unexpected("Expected DETECTOR_BEEP");
    DetectorBeepEvent b{r.u64(), r.u16(), r.f32()};
    if (!r.finished() || !b.player_id ||
        (b.artifact_id != 0xffff && !valid_stage6_entity_id(b.artifact_id)) ||
        !std::isfinite(b.frequency) || b.frequency <= 0.f || b.frequency > 20.f)
        return std::unexpected("Malformed DETECTOR_BEEP");
    return b;
}

inline std::expected<WireBytes, const char*> encode_peer_teleport_request(const PeerTeleportRequest& t)
{
    if (t.request_id == 0 || !valid_stage6_text(t.target_level, max_stage6_text_len, true) ||
        !valid_stage6_vec3(t.pos) || !std::isfinite(t.yaw))
        return std::unexpected("Invalid PEER_TELEPORT_REQUEST");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_TELEPORT_REQUEST));
    w.u32(t.request_id);
    w.string(t.target_level);
    w.u16(t.gvid);
    w.u32(t.lvid);
    w.f32(t.pos.x); w.f32(t.pos.y); w.f32(t.pos.z);
    w.f32(t.yaw);
    if (!w.good())
        return std::unexpected("PEER_TELEPORT_REQUEST exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerTeleportRequest, const char*> decode_peer_teleport_request(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_TELEPORT_REQUEST))
        return std::unexpected("Expected PEER_TELEPORT_REQUEST");
    PeerTeleportRequest t;
    t.request_id = r.u32();
    t.target_level = std::string(r.string());
    t.gvid = r.u16();
    t.lvid = r.u32();
    t.pos = {r.f32(), r.f32(), r.f32()};
    t.yaw = r.f32();
    if (!r.finished() || t.request_id == 0 || !valid_stage6_text(t.target_level, max_stage6_text_len, true) ||
        !valid_stage6_vec3(t.pos) || !std::isfinite(t.yaw))
        return std::unexpected("Malformed PEER_TELEPORT_REQUEST");
    return t;
}

inline std::expected<WireBytes, const char*> encode_teleport_all(const TeleportAllEvent& t)
{
    if (!valid_stage6_vec3(t.pos) || !std::isfinite(t.yaw) || !std::isfinite(t.radius) || t.radius < 0.f || t.radius > 10000.f)
        return std::unexpected("Invalid TELEPORT_ALL");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::TELEPORT_ALL));
    w.u32(t.request_id);
    w.u16(t.gvid);
    w.u32(t.lvid);
    w.f32(t.pos.x); w.f32(t.pos.y); w.f32(t.pos.z);
    w.f32(t.yaw);
    w.f32(t.radius);
    if (!w.good())
        return std::unexpected("TELEPORT_ALL exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<TeleportAllEvent, const char*> decode_teleport_all(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::TELEPORT_ALL))
        return std::unexpected("Expected TELEPORT_ALL");
    TeleportAllEvent t;
    t.request_id = r.u32();
    t.gvid = r.u16();
    t.lvid = r.u32();
    t.pos = {r.f32(), r.f32(), r.f32()};
    t.yaw = r.f32();
    t.radius = r.f32();
    if (!r.finished() || !valid_stage6_vec3(t.pos) || !std::isfinite(t.yaw) ||
        !std::isfinite(t.radius) || t.radius < 0.f || t.radius > 10000.f)
        return std::unexpected("Malformed TELEPORT_ALL");
    return t;
}

inline std::expected<WireBytes, const char*> encode_alife_teleport(const AlifeTeleportEvent& t)
{
    if (!valid_stage6_entity_id(t.entity_id) ||
        !valid_stage6_text(t.section, max_stage6_text_len, false) ||
        !valid_stage6_vec3(t.pos))
        return std::unexpected("Invalid ALIFE_TELEPORT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ALIFE_TELEPORT));
    w.u16(t.entity_id);
    w.string(t.section);
    w.u16(t.gvid);
    w.u32(t.lvid);
    w.f32(t.pos.x); w.f32(t.pos.y); w.f32(t.pos.z);
    if (!w.good())
        return std::unexpected("ALIFE_TELEPORT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<AlifeTeleportEvent, const char*> decode_alife_teleport(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ALIFE_TELEPORT))
        return std::unexpected("Expected ALIFE_TELEPORT");
    AlifeTeleportEvent t;
    t.entity_id = r.u16();
    t.section = std::string(r.string());
    t.gvid = r.u16();
    t.lvid = r.u32();
    t.pos = {r.f32(), r.f32(), r.f32()};
    if (!r.finished() || !valid_stage6_entity_id(t.entity_id) ||
        !valid_stage6_text(t.section, max_stage6_text_len, false) ||
        !valid_stage6_vec3(t.pos))
        return std::unexpected("Malformed ALIFE_TELEPORT");
    return t;
}

inline std::expected<WireBytes, const char*> encode_restrictor_effect(const RestrictorEffectEvent& e)
{
    if (!valid_stage6_entity_id(e.restrictor_id) ||
        !valid_stage6_text(e.condlist, max_stage6_long_text_len, false))
        return std::unexpected("Invalid RESTRICTOR_EFFECT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::RESTRICTOR_EFFECT));
    w.u16(e.restrictor_id);
    w.u8(e.action);
    w.string(e.condlist);
    if (!w.good())
        return std::unexpected("RESTRICTOR_EFFECT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<RestrictorEffectEvent, const char*> decode_restrictor_effect(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::RESTRICTOR_EFFECT))
        return std::unexpected("Expected RESTRICTOR_EFFECT");
    RestrictorEffectEvent e{r.u16(), r.u8(), std::string(r.string())};
    if (!r.finished() || !valid_stage6_entity_id(e.restrictor_id) ||
        !valid_stage6_text(e.condlist, max_stage6_long_text_len, false))
        return std::unexpected("Malformed RESTRICTOR_EFFECT");
    return e;
}

inline std::expected<WireBytes, const char*> encode_join_routes(const JoinRoutes& jr)
{
    if (jr.routes.size() > max_stage6_routes_per_packet)
        return std::unexpected("Invalid JOIN_ROUTES count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_ROUTES));
    w.u8(jr.opened_routes ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(jr.routes.size()));
    for (const auto& rp : jr.routes)
    {
        if (!valid_stage6_text(rp.from_level, max_stage6_text_len, false) ||
            !valid_stage6_text(rp.to_level, max_stage6_text_len, false))
            return std::unexpected("Invalid JOIN_ROUTES entry");
        w.string(rp.from_level);
        w.string(rp.to_level);
    }
    if (!w.good())
        return std::unexpected("JOIN_ROUTES exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinRoutes, const char*> decode_join_routes(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_ROUTES))
        return std::unexpected("Expected JOIN_ROUTES");
    const auto opened = r.u8();
    const auto count = r.u16();
    if (!r.good() || opened > 1u || count > max_stage6_routes_per_packet)
        return std::unexpected("Malformed JOIN_ROUTES header");
    JoinRoutes jr;
    jr.opened_routes = opened != 0u;
    jr.routes.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        auto from = std::string(r.string());
        auto to = std::string(r.string());
        if (!r.good() || !valid_stage6_text(from, max_stage6_text_len, false) ||
            !valid_stage6_text(to, max_stage6_text_len, false))
            return std::unexpected("Malformed JOIN_ROUTES entry");
        jr.routes.push_back({std::move(from), std::move(to)});
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_ROUTES");
    return jr;
}

inline std::expected<WireBytes, const char*> encode_route_opened(const RoutePair& rp)
{
    if (!valid_stage6_text(rp.from_level, max_stage6_text_len, false) ||
        !valid_stage6_text(rp.to_level, max_stage6_text_len, false))
        return std::unexpected("Invalid ROUTE_OPENED");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ROUTE_OPENED));
    w.string(rp.from_level);
    w.string(rp.to_level);
    if (!w.good())
        return std::unexpected("ROUTE_OPENED exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<RoutePair, const char*> decode_route_opened(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ROUTE_OPENED))
        return std::unexpected("Expected ROUTE_OPENED");
    RoutePair rp{std::string(r.string()), std::string(r.string())};
    if (!r.finished() || !valid_stage6_text(rp.from_level, max_stage6_text_len, false) ||
        !valid_stage6_text(rp.to_level, max_stage6_text_len, false))
        return std::unexpected("Malformed ROUTE_OPENED");
    return rp;
}

// ---------------- State Books / Arbiters ----------------

class EmissionSyncBook
{
public:
    void set(const EmissionState& state)
    {
        if (state.kind != EmissionKind::surge && state.kind != EmissionKind::psi_storm)
            return;
        states_[static_cast<std::uint8_t>(state.kind)] = state;
    }

    std::optional<EmissionState> get(EmissionKind kind) const
    {
        const auto it = states_.find(static_cast<std::uint8_t>(kind));
        return it == states_.end() ? std::nullopt : std::optional<EmissionState>{it->second};
    }

    std::vector<EmissionState> active_states() const
    {
        std::vector<EmissionState> out;
        for (const auto& [_, st] : states_)
            if (st.phase != EmissionPhase::idle)
                out.push_back(st);
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b)
        {
            return static_cast<std::uint8_t>(a.kind) < static_cast<std::uint8_t>(b.kind);
        });
        return out;
    }

    void tick(std::uint32_t dt_ms)
    {
        for (auto& [_, st] : states_)
        {
            if (st.phase == EmissionPhase::idle)
                continue;
            st.elapsed_ms += dt_ms;
            if (st.duration_ms > 0 && st.elapsed_ms >= st.duration_ms)
            {
                st.phase = EmissionPhase::idle;
                st.elapsed_ms = 0;
            }
        }
    }

    void clear() { states_.clear(); }

private:
    std::unordered_map<std::uint8_t, EmissionState> states_;
};

class SleepVoteBook
{
public:
    // Records a vote. Returns hours to sleep when all required_players are ready, else std::nullopt.
    std::optional<std::uint32_t> set_vote(
        std::uint64_t player_id, std::uint32_t hours, bool ready,
        std::span<const std::uint64_t> required_players)
    {
        if (!player_id || hours == 0 || hours > max_sleep_hours)
            return std::nullopt;
        if (!ready)
        {
            votes_.erase(player_id);
            return std::nullopt;
        }
        votes_[player_id] = hours;
        return check_consensus(required_players);
    }

    std::optional<std::uint32_t> check_consensus(std::span<const std::uint64_t> required_players)
    {
        if (required_players.empty())
            return std::nullopt;
        std::uint32_t min_hours = max_sleep_hours + 1;
        for (const auto id : required_players)
        {
            const auto it = votes_.find(id);
            if (it == votes_.end())
                return std::nullopt;
            min_hours = std::min(min_hours, it->second);
        }
        votes_.clear();
        return min_hours;
    }

    std::size_t ready_count() const { return votes_.size(); }
    void clear_peer(std::uint64_t player_id) { votes_.erase(player_id); }
    void clear() { votes_.clear(); }

private:
    std::unordered_map<std::uint64_t, std::uint32_t> votes_;
};

class AnomalyZoneBook
{
public:
    void apply(const AnomalyZonesSync& sync)
    {
        if (sync.is_snapshot || sync.generation > generation_)
        {
            if (sync.is_snapshot)
                zones_.clear();
            generation_ = sync.generation;
        }
        for (const auto& z : sync.zones)
            zones_[z.zone_id] = z;
    }

    void set_state(std::uint16_t zone_id, std::uint8_t state)
    {
        if (!valid_stage6_entity_id(zone_id) || state > max_zone_state_value)
            return;
        auto& entry = zones_[zone_id];
        entry.zone_id = zone_id;
        entry.state = state;
        entry.enabled = (state != max_zone_state_value);
    }

    std::uint32_t generation() const { return generation_; }

    std::optional<AnomalyZoneEntry> get(std::uint16_t zone_id) const
    {
        const auto it = zones_.find(zone_id);
        return it == zones_.end() ? std::nullopt : std::optional<AnomalyZoneEntry>{it->second};
    }

    std::vector<AnomalyZonesSync> snapshot_batches() const
    {
        std::vector<AnomalyZoneEntry> all;
        all.reserve(zones_.size());
        for (const auto& [_, z] : zones_)
            all.push_back(z);
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.zone_id < b.zone_id; });
        std::vector<AnomalyZonesSync> batches;
        if (all.empty())
        {
            batches.push_back({generation_, true, {}});
            return batches;
        }
        for (std::size_t i = 0; i < all.size(); i += max_stage6_zones_per_packet)
        {
            AnomalyZonesSync b;
            b.generation = generation_;
            b.is_snapshot = (i == 0);
            const auto end = std::min(all.size(), i + max_stage6_zones_per_packet);
            b.zones.assign(all.begin() + static_cast<std::ptrdiff_t>(i),
                           all.begin() + static_cast<std::ptrdiff_t>(end));
            batches.push_back(std::move(b));
        }
        return batches;
    }

    void clear()
    {
        generation_ = 0;
        zones_.clear();
    }

private:
    std::uint32_t generation_ = 0;
    std::unordered_map<std::uint16_t, AnomalyZoneEntry> zones_;
};

class ArtifactSyncBook
{
public:
    void set_path(const ArtifactPathEntry& entry)
    {
        if (valid_stage6_entity_id(entry.artifact_id))
            paths_[entry.artifact_id] = entry;
    }

    void apply_paths(const JoinArtifactPaths& bulk)
    {
        for (const auto& entry : bulk.paths)
            set_path(entry);
    }

    bool apply_pos(const ArtifactPosEvent& ev)
    {
        if (!valid_stage6_entity_id(ev.artifact_id) || !valid_stage6_vec3(ev.pos))
            return false;
        auto& st = pos_[ev.artifact_id];
        if (st.has_seq)
        {
            const auto ahead = static_cast<std::int16_t>(static_cast<std::uint16_t>(ev.seq - st.last_seq));
            if (ahead <= 0 && ahead >= -artifact_seq_reorder_window)
                return false;
        }
        st.has_seq = true;
        st.last_seq = ev.seq;
        st.pos = ev.pos;
        return true;
    }

    void set_visible(std::uint16_t artifact_id, bool visible)
    {
        if (valid_stage6_entity_id(artifact_id))
            visible_[artifact_id] = visible;
    }

    std::optional<bool> visible(std::uint16_t artifact_id) const
    {
        const auto it = visible_.find(artifact_id);
        return it == visible_.end() ? std::nullopt : std::optional<bool>{it->second};
    }

    std::optional<Stage6Vec3> last_pos(std::uint16_t artifact_id) const
    {
        const auto it = pos_.find(artifact_id);
        return (it == pos_.end() || !it->second.has_seq) ? std::nullopt : std::optional<Stage6Vec3>{it->second.pos};
    }

    JoinArtifactPaths snapshot_paths() const
    {
        JoinArtifactPaths out;
        for (const auto& [_, p] : paths_)
            out.paths.push_back(p);
        std::sort(out.paths.begin(), out.paths.end(),
            [](const auto& a, const auto& b) { return a.artifact_id < b.artifact_id; });
        if (out.paths.size() > max_stage6_art_paths_per_packet)
            out.paths.resize(max_stage6_art_paths_per_packet);
        return out;
    }

    std::vector<ArtifactRevealEvent> revealed_events() const
    {
        std::vector<ArtifactRevealEvent> out;
        for (const auto& [id, vis] : visible_)
            if (vis)
                out.push_back({id, true});
        std::sort(out.begin(), out.end(),
            [](const auto& a, const auto& b) { return a.artifact_id < b.artifact_id; });
        return out;
    }

    void clear()
    {
        paths_.clear();
        pos_.clear();
        visible_.clear();
    }

private:
    struct PosState
    {
        bool has_seq = false;
        std::uint16_t last_seq = 0;
        Stage6Vec3 pos{};
    };

    std::unordered_map<std::uint16_t, ArtifactPathEntry> paths_;
    std::unordered_map<std::uint16_t, PosState> pos_;
    std::unordered_map<std::uint16_t, bool> visible_;
};

class RouteBook
{
public:
    bool add(const RoutePair& rp)
    {
        if (!valid_stage6_text(rp.from_level, max_stage6_text_len, false) ||
            !valid_stage6_text(rp.to_level, max_stage6_text_len, false))
            return false;
        return routes_.insert(rp).second;
    }

    void apply_snapshot(const JoinRoutes& jr)
    {
        opened_routes_ = jr.opened_routes;
        routes_.clear();
        for (const auto& rp : jr.routes)
            add(rp);
    }

    bool has(std::string_view from, std::string_view to) const
    {
        return routes_.contains({std::string(from), std::string(to)});
    }

    void set_opened_routes(bool opened) { opened_routes_ = opened; }
    bool opened_routes() const { return opened_routes_; }

    JoinRoutes snapshot() const
    {
        JoinRoutes jr;
        jr.opened_routes = opened_routes_;
        for (const auto& rp : routes_)
        {
            if (jr.routes.size() >= max_stage6_routes_per_packet)
                break;
            jr.routes.push_back(rp);
        }
        return jr;
    }

    void clear()
    {
        opened_routes_ = false;
        routes_.clear();
    }

private:
    bool opened_routes_ = false;
    std::set<RoutePair> routes_;
};
} // namespace xrr
