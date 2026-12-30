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
inline constexpr std::size_t max_stage7_text_len = 128;
inline constexpr std::size_t max_stage7_hint_len = 256;
inline constexpr std::size_t max_stage7_news_text_len = 512;
inline constexpr std::size_t max_stage7_mark_text_len = 64;
inline constexpr std::size_t max_stage7_spots_per_packet = 256;
inline constexpr std::size_t max_stage7_stashes_per_packet = 256;
inline constexpr std::size_t max_stage7_squads_per_packet = 128;
inline constexpr std::size_t max_stage7_squad_members = 32;
inline constexpr std::size_t max_stage7_strings_per_packet = 256;
inline constexpr std::size_t max_stage7_marks = 256;
inline constexpr std::size_t max_stage7_rankings = 100;
inline constexpr std::size_t max_stage7_rf_entries = 256;
inline constexpr std::size_t max_stage7_radio_channels = 16;
inline constexpr std::size_t max_stage7_squad_history = 512;
inline constexpr float stage7_ping_retag_radius = 2.0f;

inline constexpr std::array<std::uint32_t, 8> stage7_default_palette{
    0xFFFFCC55u, // host / amber
    0xFF55CCFFu, // cyan
    0xFF88EE66u, // lime
    0xFFFF77AAu, // rose
    0xFFBB88FFu, // violet
    0xFFFF9944u, // orange
    0xFF44EEDDu, // teal
    0xFFEEEE55u, // yellow
};

inline constexpr std::uint32_t stage7_palette_color(std::size_t idx)
{
    return stage7_default_palette[idx % stage7_default_palette.size()];
}

struct Stage7Vec3
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;

    bool operator==(const Stage7Vec3&) const = default;
};

inline bool valid_stage7_vec3(const Stage7Vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool valid_stage7_text(std::string_view s, std::size_t max_len, bool allow_empty)
{
    return (allow_empty || !s.empty()) && s.size() <= max_len && s.find('\0') == std::string_view::npos;
}

inline bool valid_stage7_entity_id(std::uint16_t id)
{
    return is_leasable_id(id);
}

// ---------------- Map spots & stashes ----------------

enum class MapSpotFamily : std::uint8_t
{
    sterrain = 0,
    role = 1,
    stash = 2,
    custom = 3,
};

struct MapSpotEntry
{
    MapSpotFamily family = MapSpotFamily::custom;
    std::uint16_t entity_id = 0xffff;
    std::string spot_type;
    std::string hint;
    std::string section;

    bool operator==(const MapSpotEntry&) const = default;
};

struct JoinMapSpots
{
    bool is_first_chunk = true;
    std::vector<MapSpotEntry> spots;

    bool operator==(const JoinMapSpots&) const = default;
};

enum class MapSpotDeltaOp : std::uint8_t
{
    add = 0,
    remove = 1,
    change_hint = 2,
};

struct MapSpotDelta
{
    MapSpotDeltaOp op = MapSpotDeltaOp::add;
    MapSpotFamily family = MapSpotFamily::custom;
    std::uint16_t entity_id = 0xffff;
    std::string spot_type;
    std::string hint;
    std::string section;

    bool operator==(const MapSpotDelta&) const = default;
};

struct StashSpotEntry
{
    std::uint16_t box_id = 0xffff;
    std::string spot_type;
    std::string section;
    std::string hint;

    bool operator==(const StashSpotEntry&) const = default;
};

struct JoinStashSpots
{
    bool is_first_chunk = true;
    std::vector<StashSpotEntry> stashes;

    bool operator==(const JoinStashSpots&) const = default;
};

struct PdaStashReveal
{
    std::uint16_t box_id = 0xffff;
    std::string hint;

    bool operator==(const PdaStashReveal&) const = default;
};

// ---------------- Squad registry ----------------

struct SquadEntry
{
    std::uint16_t squad_id = 0xffff;
    std::uint16_t commander_id = 0xffff;
    std::string faction;
    std::uint16_t gvid = 0xffff;
    std::uint32_t lvid = 0;
    Stage7Vec3 pos{};
    std::vector<std::uint16_t> members;

    bool operator==(const SquadEntry&) const = default;
};

struct JoinSquadRegistry
{
    std::uint32_t revision = 0;
    bool is_first_chunk = true;
    std::vector<SquadEntry> squads;

    bool operator==(const JoinSquadRegistry&) const = default;
};

enum class SquadDeltaOp : std::uint8_t
{
    upsert = 0,
    move = 1,
    remove = 2,
};

struct SquadDelta
{
    std::uint32_t revision = 0;
    SquadDeltaOp op = SquadDeltaOp::upsert;
    SquadEntry entry;

    bool operator==(const SquadDelta&) const = default;
};

// ---------------- Map marks & party focus ----------------

enum class MapMarkOp : std::uint8_t
{
    upsert = 0,
    remove = 1,
    snapshot = 2,
    focus = 3,
};

struct MapMarkWire
{
    std::uint32_t id = 0;
    std::string level;
    Stage7Vec3 pos{};
    std::uint8_t icon = 0;
    std::string text;
    std::uint64_t owner = 0;
    std::uint32_t argb = 0;

    bool operator==(const MapMarkWire&) const = default;
};

enum class PartyFocusKind : std::uint8_t
{
    none = 0,
    task = 1,
    mark = 2,
    object = 3,
};

struct PartyFocusWire
{
    std::uint64_t owner = 0;
    PartyFocusKind kind = PartyFocusKind::none;
    std::string target_id;

    bool operator==(const PartyFocusWire&) const = default;
};

struct MapMarkEvent
{
    MapMarkOp op = MapMarkOp::upsert;
    MapMarkWire mark;
    std::uint32_t next_id = 1;
    std::vector<MapMarkWire> snapshot;
    PartyFocusWire focus;

    bool operator==(const MapMarkEvent&) const = default;
};

// ---------------- Ping tags ----------------

enum class PlayerTagOp : std::uint8_t
{
    place = 0,
    remove = 1,
};

enum class PlayerTagKind : std::uint8_t
{
    spot = 0,
    entity = 1,
};

struct PlayerTagEvent
{
    PlayerTagOp op = PlayerTagOp::place;
    std::uint64_t owner = 0;
    std::string nick;
    PlayerTagKind kind = PlayerTagKind::spot;
    bool hostile = false;
    std::uint16_t entity_id = 0xffff;
    std::string level;
    Stage7Vec3 pos{};
    std::uint32_t duration_ms = 0;
    std::uint32_t color = 0;

    bool operator==(const PlayerTagEvent&) const = default;
};

// ---------------- News, screen messages, stats, rankings ----------------

struct GameNewsEvent
{
    std::string caption;
    std::string text;
    std::string texture;
    std::uint32_t delay_ms = 0;
    std::uint32_t show_time_ms = 5000;
    std::uint8_t news_type = 0;
    std::string sound;
    bool caption_is_key = false;
    bool text_is_key = false;

    bool operator==(const GameNewsEvent&) const = default;
};

struct PeerScreenMsgEvent
{
    std::uint8_t kind = 0;
    std::string arg;

    bool operator==(const PeerScreenMsgEvent&) const = default;
};

struct StatIncrementEvent
{
    std::string key;
    std::uint8_t count = 1;
    std::int16_t rank_delta = 0;
    std::int16_t rep_delta = 0;

    bool operator==(const StatIncrementEvent&) const = default;
};

struct RankingRequest
{
    std::uint32_t actor_rank = 0;

    bool operator==(const RankingRequest&) const = default;
};

struct RankingEntry
{
    std::string name;
    std::uint32_t rank = 0;
    std::string comm;
    std::int16_t rep = 0;
    std::string icon;
    std::string rank_name;
    std::string rep_name;

    bool operator==(const RankingEntry&) const = default;
};

struct RankingResponse
{
    std::uint16_t actor_place = 0;
    std::vector<RankingEntry> entries;

    bool operator==(const RankingResponse&) const = default;
};

// ---------------- Achievements, encyclopedia, RF, Zone FM ----------------

struct StringListBulk
{
    bool is_first_chunk = true;
    std::vector<std::string> items;

    bool operator==(const StringListBulk&) const = default;
};

struct RfStashEntry
{
    std::string level;
    std::uint16_t object_id = 0xffff;
    std::uint16_t freq = 0;

    bool operator==(const RfStashEntry&) const = default;
};

struct RfTargetEntry
{
    std::uint16_t object_id = 0xffff;
    std::uint16_t freq = 0;
    std::uint16_t dist = 200;

    bool operator==(const RfTargetEntry&) const = default;
};

struct RfBindEvent
{
    bool is_bulk = false;
    std::vector<RfStashEntry> stashes;
    std::vector<RfTargetEntry> targets;
    std::vector<std::uint16_t> removed_targets;

    bool operator==(const RfBindEvent&) const = default;
};

struct RadioChannelState
{
    std::uint8_t channel = 1;
    std::uint8_t kind = 0; // 0 = track, 1 = session
    std::string track_name;

    bool operator==(const RadioChannelState&) const = default;
};

// ---------------- Validation helpers ----------------

inline bool valid_map_spot_family(MapSpotFamily f)
{
    return static_cast<std::uint8_t>(f) <= static_cast<std::uint8_t>(MapSpotFamily::custom);
}

inline bool valid_map_spot_entry(const MapSpotEntry& e)
{
    return valid_map_spot_family(e.family) &&
        valid_stage7_entity_id(e.entity_id) &&
        valid_stage7_text(e.spot_type, max_stage7_text_len, false) &&
        valid_stage7_text(e.hint, max_stage7_hint_len, true) &&
        valid_stage7_text(e.section, max_stage7_text_len, true);
}

inline bool valid_squad_entry(const SquadEntry& s, bool allow_empty_pos)
{
    if (!valid_stage7_entity_id(s.squad_id) ||
        (s.commander_id != 0xffff && !valid_stage7_entity_id(s.commander_id)) ||
        !valid_stage7_text(s.faction, max_stage7_text_len, allow_empty_pos) ||
        !valid_stage7_vec3(s.pos) ||
        s.members.size() > max_stage7_squad_members)
        return false;
    for (const auto m : s.members)
        if (!valid_stage7_entity_id(m))
            return false;
    return true;
}

inline bool valid_map_mark_wire(const MapMarkWire& m, bool allow_zero_id, bool allow_empty_level)
{
    return (allow_zero_id || m.id != 0) &&
        valid_stage7_text(m.level, max_stage7_text_len, allow_empty_level) &&
        valid_stage7_vec3(m.pos) &&
        m.icon < 255u &&
        valid_stage7_text(m.text, max_stage7_mark_text_len, true);
}

inline void write_squad_entry(WireWriter& w, const SquadEntry& s)
{
    w.u16(s.squad_id);
    w.u16(s.commander_id);
    w.string(s.faction);
    w.u16(s.gvid);
    w.u32(s.lvid);
    w.f32(s.pos.x);
    w.f32(s.pos.y);
    w.f32(s.pos.z);
    w.u8(static_cast<std::uint8_t>(s.members.size()));
    for (const auto m : s.members)
        w.u16(m);
}

inline bool read_squad_entry(WireReader& r, SquadEntry& s, bool allow_empty_pos)
{
    s.squad_id = r.u16();
    s.commander_id = r.u16();
    s.faction = std::string(r.string());
    s.gvid = r.u16();
    s.lvid = r.u32();
    s.pos = {r.f32(), r.f32(), r.f32()};
    const auto mcount = r.u8();
    if (!r.good() || mcount > max_stage7_squad_members)
        return false;
    s.members.clear();
    s.members.reserve(mcount);
    for (std::uint8_t i = 0; i < mcount; ++i)
        s.members.push_back(r.u16());
    return r.good() && valid_squad_entry(s, allow_empty_pos);
}

inline void write_map_mark_wire(WireWriter& w, const MapMarkWire& m)
{
    w.u32(m.id);
    w.string(m.level);
    w.f32(m.pos.x);
    w.f32(m.pos.y);
    w.f32(m.pos.z);
    w.u8(m.icon);
    w.string(m.text);
    w.u64(m.owner);
    w.u32(m.argb);
}

inline bool read_map_mark_wire(WireReader& r, MapMarkWire& m, bool allow_zero_id, bool allow_empty_level)
{
    m.id = r.u32();
    m.level = std::string(r.string());
    m.pos = {r.f32(), r.f32(), r.f32()};
    m.icon = r.u8();
    m.text = std::string(r.string());
    m.owner = r.u64();
    m.argb = r.u32();
    return r.good() && valid_map_mark_wire(m, allow_zero_id, allow_empty_level);
}

// ---------------- Codecs ----------------

inline std::expected<WireBytes, const char*> encode_join_map_spots(const JoinMapSpots& j)
{
    if (j.spots.size() > max_stage7_spots_per_packet)
        return std::unexpected("Invalid JOIN_MAP_SPOTS count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_MAP_SPOTS));
    w.u8(j.is_first_chunk ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(j.spots.size()));
    for (const auto& s : j.spots)
    {
        if (!valid_map_spot_entry(s))
            return std::unexpected("Invalid JOIN_MAP_SPOTS entry");
        w.u8(static_cast<std::uint8_t>(s.family));
        w.u16(s.entity_id);
        w.string(s.spot_type);
        w.string(s.hint);
        w.string(s.section);
    }
    if (!w.good())
        return std::unexpected("JOIN_MAP_SPOTS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinMapSpots, const char*> decode_join_map_spots(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_MAP_SPOTS))
        return std::unexpected("Expected JOIN_MAP_SPOTS");
    const auto first = r.u8();
    const auto count = r.u16();
    if (!r.good() || first > 1u || count > max_stage7_spots_per_packet)
        return std::unexpected("Malformed JOIN_MAP_SPOTS header");
    JoinMapSpots out;
    out.is_first_chunk = first != 0u;
    out.spots.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        MapSpotEntry e;
        e.family = static_cast<MapSpotFamily>(r.u8());
        e.entity_id = r.u16();
        e.spot_type = std::string(r.string());
        e.hint = std::string(r.string());
        e.section = std::string(r.string());
        if (!r.good() || !valid_map_spot_entry(e))
            return std::unexpected("Malformed JOIN_MAP_SPOTS entry");
        out.spots.push_back(std::move(e));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_MAP_SPOTS");
    return out;
}

inline std::expected<WireBytes, const char*> encode_map_spot_delta(const MapSpotDelta& d)
{
    if (static_cast<std::uint8_t>(d.op) > static_cast<std::uint8_t>(MapSpotDeltaOp::change_hint) ||
        !valid_map_spot_family(d.family) ||
        !valid_stage7_entity_id(d.entity_id) ||
        !valid_stage7_text(d.spot_type, max_stage7_text_len, false) ||
        !valid_stage7_text(d.hint, max_stage7_hint_len, true) ||
        !valid_stage7_text(d.section, max_stage7_text_len, true))
        return std::unexpected("Invalid MAP_SPOT_DELTA");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::MAP_SPOT_DELTA));
    w.u8(static_cast<std::uint8_t>(d.op));
    w.u8(static_cast<std::uint8_t>(d.family));
    w.u16(d.entity_id);
    w.string(d.spot_type);
    w.string(d.hint);
    w.string(d.section);
    if (!w.good())
        return std::unexpected("MAP_SPOT_DELTA exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<MapSpotDelta, const char*> decode_map_spot_delta(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::MAP_SPOT_DELTA))
        return std::unexpected("Expected MAP_SPOT_DELTA");
    MapSpotDelta d;
    d.op = static_cast<MapSpotDeltaOp>(r.u8());
    d.family = static_cast<MapSpotFamily>(r.u8());
    d.entity_id = r.u16();
    d.spot_type = std::string(r.string());
    d.hint = std::string(r.string());
    d.section = std::string(r.string());
    if (!r.finished() ||
        static_cast<std::uint8_t>(d.op) > static_cast<std::uint8_t>(MapSpotDeltaOp::change_hint) ||
        !valid_map_spot_family(d.family) ||
        !valid_stage7_entity_id(d.entity_id) ||
        !valid_stage7_text(d.spot_type, max_stage7_text_len, false) ||
        !valid_stage7_text(d.hint, max_stage7_hint_len, true) ||
        !valid_stage7_text(d.section, max_stage7_text_len, true))
        return std::unexpected("Malformed MAP_SPOT_DELTA");
    return d;
}

inline std::expected<WireBytes, const char*> encode_join_stash_spots(const JoinStashSpots& j)
{
    if (j.stashes.size() > max_stage7_stashes_per_packet)
        return std::unexpected("Invalid JOIN_STASH_SPOTS count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_STASH_SPOTS));
    w.u8(j.is_first_chunk ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(j.stashes.size()));
    for (const auto& s : j.stashes)
    {
        if (!valid_stage7_entity_id(s.box_id) ||
            !valid_stage7_text(s.spot_type, max_stage7_text_len, false) ||
            !valid_stage7_text(s.section, max_stage7_text_len, true) ||
            !valid_stage7_text(s.hint, max_stage7_hint_len, true))
            return std::unexpected("Invalid JOIN_STASH_SPOTS entry");
        w.u16(s.box_id);
        w.string(s.spot_type);
        w.string(s.section);
        w.string(s.hint);
    }
    if (!w.good())
        return std::unexpected("JOIN_STASH_SPOTS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinStashSpots, const char*> decode_join_stash_spots(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_STASH_SPOTS))
        return std::unexpected("Expected JOIN_STASH_SPOTS");
    const auto first = r.u8();
    const auto count = r.u16();
    if (!r.good() || first > 1u || count > max_stage7_stashes_per_packet)
        return std::unexpected("Malformed JOIN_STASH_SPOTS header");
    JoinStashSpots out;
    out.is_first_chunk = first != 0u;
    out.stashes.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        StashSpotEntry e;
        e.box_id = r.u16();
        e.spot_type = std::string(r.string());
        e.section = std::string(r.string());
        e.hint = std::string(r.string());
        if (!r.good() || !valid_stage7_entity_id(e.box_id) ||
            !valid_stage7_text(e.spot_type, max_stage7_text_len, false) ||
            !valid_stage7_text(e.section, max_stage7_text_len, true) ||
            !valid_stage7_text(e.hint, max_stage7_hint_len, true))
            return std::unexpected("Malformed JOIN_STASH_SPOTS entry");
        out.stashes.push_back(std::move(e));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_STASH_SPOTS");
    return out;
}

inline std::expected<WireBytes, const char*> encode_pda_stash_reveal(const PdaStashReveal& p)
{
    if (!valid_stage7_entity_id(p.box_id) || !valid_stage7_text(p.hint, max_stage7_hint_len, true))
        return std::unexpected("Invalid PDA_STASH_REVEAL");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PDA_STASH_REVEAL));
    w.u16(p.box_id);
    w.string(p.hint);
    if (!w.good())
        return std::unexpected("PDA_STASH_REVEAL exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PdaStashReveal, const char*> decode_pda_stash_reveal(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PDA_STASH_REVEAL))
        return std::unexpected("Expected PDA_STASH_REVEAL");
    PdaStashReveal p{r.u16(), std::string(r.string())};
    if (!r.finished() || !valid_stage7_entity_id(p.box_id) || !valid_stage7_text(p.hint, max_stage7_hint_len, true))
        return std::unexpected("Malformed PDA_STASH_REVEAL");
    return p;
}

inline std::expected<WireBytes, const char*> encode_join_squad_registry(const JoinSquadRegistry& j)
{
    if (j.squads.size() > max_stage7_squads_per_packet)
        return std::unexpected("Invalid JOIN_SQUAD_REGISTRY count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::JOIN_SQUAD_REGISTRY));
    w.u32(j.revision);
    w.u8(j.is_first_chunk ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(j.squads.size()));
    for (const auto& s : j.squads)
    {
        if (!valid_squad_entry(s, false))
            return std::unexpected("Invalid JOIN_SQUAD_REGISTRY entry");
        write_squad_entry(w, s);
    }
    if (!w.good())
        return std::unexpected("JOIN_SQUAD_REGISTRY exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<JoinSquadRegistry, const char*> decode_join_squad_registry(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::JOIN_SQUAD_REGISTRY))
        return std::unexpected("Expected JOIN_SQUAD_REGISTRY");
    const auto rev = r.u32();
    const auto first = r.u8();
    const auto count = r.u16();
    if (!r.good() || first > 1u || count > max_stage7_squads_per_packet)
        return std::unexpected("Malformed JOIN_SQUAD_REGISTRY header");
    JoinSquadRegistry out;
    out.revision = rev;
    out.is_first_chunk = first != 0u;
    out.squads.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        SquadEntry s;
        if (!read_squad_entry(r, s, false))
            return std::unexpected("Malformed JOIN_SQUAD_REGISTRY entry");
        out.squads.push_back(std::move(s));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in JOIN_SQUAD_REGISTRY");
    return out;
}

inline std::expected<WireBytes, const char*> encode_squad_registry(const SquadDelta& d)
{
    if (static_cast<std::uint8_t>(d.op) > static_cast<std::uint8_t>(SquadDeltaOp::remove))
        return std::unexpected("Invalid SQUAD_REGISTRY op");
    const bool allow_empty = (d.op == SquadDeltaOp::remove);
    if (!valid_squad_entry(d.entry, allow_empty))
        return std::unexpected("Invalid SQUAD_REGISTRY entry");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::SQUAD_REGISTRY));
    w.u32(d.revision);
    w.u8(static_cast<std::uint8_t>(d.op));
    write_squad_entry(w, d.entry);
    if (!w.good())
        return std::unexpected("SQUAD_REGISTRY exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<SquadDelta, const char*> decode_squad_registry(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::SQUAD_REGISTRY))
        return std::unexpected("Expected SQUAD_REGISTRY");
    SquadDelta d;
    d.revision = r.u32();
    d.op = static_cast<SquadDeltaOp>(r.u8());
    if (!r.good() || static_cast<std::uint8_t>(d.op) > static_cast<std::uint8_t>(SquadDeltaOp::remove))
        return std::unexpected("Malformed SQUAD_REGISTRY header");
    if (!read_squad_entry(r, d.entry, d.op == SquadDeltaOp::remove) || !r.finished())
        return std::unexpected("Malformed SQUAD_REGISTRY body");
    return d;
}

inline std::expected<WireBytes, const char*> encode_map_mark(const MapMarkEvent& ev)
{
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::MAP_MARK));
    w.u8(static_cast<std::uint8_t>(ev.op));
    switch (ev.op)
    {
    case MapMarkOp::upsert:
        if (!valid_map_mark_wire(ev.mark, true, false))
            return std::unexpected("Invalid MAP_MARK upsert");
        write_map_mark_wire(w, ev.mark);
        break;
    case MapMarkOp::remove:
        if (ev.mark.id == 0)
            return std::unexpected("Invalid MAP_MARK remove id");
        w.u32(ev.mark.id);
        break;
    case MapMarkOp::snapshot:
        if (ev.next_id == 0 || ev.snapshot.size() > max_stage7_marks)
            return std::unexpected("Invalid MAP_MARK snapshot header");
        w.u32(ev.next_id);
        w.u16(static_cast<std::uint16_t>(ev.snapshot.size()));
        for (const auto& m : ev.snapshot)
        {
            if (!valid_map_mark_wire(m, false, false))
                return std::unexpected("Invalid MAP_MARK snapshot entry");
            write_map_mark_wire(w, m);
        }
        break;
    case MapMarkOp::focus:
        if (static_cast<std::uint8_t>(ev.focus.kind) > static_cast<std::uint8_t>(PartyFocusKind::object) ||
            !valid_stage7_text(ev.focus.target_id, max_stage7_text_len, ev.focus.kind == PartyFocusKind::none))
            return std::unexpected("Invalid MAP_MARK focus");
        w.u64(ev.focus.owner);
        w.u8(static_cast<std::uint8_t>(ev.focus.kind));
        w.string(ev.focus.target_id);
        break;
    default:
        return std::unexpected("Invalid MAP_MARK op");
    }
    if (!w.good())
        return std::unexpected("MAP_MARK exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<MapMarkEvent, const char*> decode_map_mark(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::MAP_MARK))
        return std::unexpected("Expected MAP_MARK");
    MapMarkEvent ev;
    ev.op = static_cast<MapMarkOp>(r.u8());
    if (!r.good())
        return std::unexpected("Malformed MAP_MARK op");
    switch (ev.op)
    {
    case MapMarkOp::upsert:
        if (!read_map_mark_wire(r, ev.mark, true, false))
            return std::unexpected("Malformed MAP_MARK upsert");
        break;
    case MapMarkOp::remove:
        ev.mark.id = r.u32();
        if (!r.good() || ev.mark.id == 0)
            return std::unexpected("Malformed MAP_MARK remove");
        break;
    case MapMarkOp::snapshot:
    {
        ev.next_id = r.u32();
        const auto count = r.u16();
        if (!r.good() || ev.next_id == 0 || count > max_stage7_marks)
            return std::unexpected("Malformed MAP_MARK snapshot header");
        ev.snapshot.reserve(count);
        for (std::uint16_t i = 0; i < count; ++i)
        {
            MapMarkWire m;
            if (!read_map_mark_wire(r, m, false, false))
                return std::unexpected("Malformed MAP_MARK snapshot entry");
            ev.snapshot.push_back(std::move(m));
        }
        break;
    }
    case MapMarkOp::focus:
        ev.focus.owner = r.u64();
        ev.focus.kind = static_cast<PartyFocusKind>(r.u8());
        ev.focus.target_id = std::string(r.string());
        if (!r.good() ||
            static_cast<std::uint8_t>(ev.focus.kind) > static_cast<std::uint8_t>(PartyFocusKind::object) ||
            !valid_stage7_text(ev.focus.target_id, max_stage7_text_len, ev.focus.kind == PartyFocusKind::none))
            return std::unexpected("Malformed MAP_MARK focus");
        break;
    default:
        return std::unexpected("Unknown MAP_MARK op");
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in MAP_MARK");
    return ev;
}

inline std::expected<WireBytes, const char*> encode_player_tag(const PlayerTagEvent& t)
{
    if (!t.owner ||
        static_cast<std::uint8_t>(t.op) > static_cast<std::uint8_t>(PlayerTagOp::remove))
        return std::unexpected("Invalid PLAYER_TAG header");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PLAYER_TAG));
    w.u8(static_cast<std::uint8_t>(t.op));
    w.u64(t.owner);
    if (t.op == PlayerTagOp::place)
    {
        if (static_cast<std::uint8_t>(t.kind) > static_cast<std::uint8_t>(PlayerTagKind::entity) ||
            !valid_stage7_text(t.nick, 64, true) ||
            !valid_stage7_text(t.level, max_stage7_text_len, t.kind == PlayerTagKind::entity) ||
            !valid_stage7_vec3(t.pos) ||
            (t.kind == PlayerTagKind::entity && !valid_stage7_entity_id(t.entity_id)))
            return std::unexpected("Invalid PLAYER_TAG place body");
        w.string(t.nick);
        w.u8(static_cast<std::uint8_t>(t.kind));
        w.u8(t.hostile ? 1u : 0u);
        w.u16(t.entity_id);
        w.string(t.level);
        w.f32(t.pos.x);
        w.f32(t.pos.y);
        w.f32(t.pos.z);
        w.u32(t.duration_ms);
        w.u32(t.color);
    }
    if (!w.good())
        return std::unexpected("PLAYER_TAG exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PlayerTagEvent, const char*> decode_player_tag(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_TAG))
        return std::unexpected("Expected PLAYER_TAG");
    PlayerTagEvent t;
    t.op = static_cast<PlayerTagOp>(r.u8());
    t.owner = r.u64();
    if (!r.good() || !t.owner ||
        static_cast<std::uint8_t>(t.op) > static_cast<std::uint8_t>(PlayerTagOp::remove))
        return std::unexpected("Malformed PLAYER_TAG header");
    if (t.op == PlayerTagOp::place)
    {
        t.nick = std::string(r.string());
        t.kind = static_cast<PlayerTagKind>(r.u8());
        const auto hostile = r.u8();
        t.entity_id = r.u16();
        t.level = std::string(r.string());
        t.pos = {r.f32(), r.f32(), r.f32()};
        t.duration_ms = r.u32();
        t.color = r.u32();
        if (!r.good() || hostile > 1u ||
            static_cast<std::uint8_t>(t.kind) > static_cast<std::uint8_t>(PlayerTagKind::entity) ||
            !valid_stage7_text(t.nick, 64, true) ||
            !valid_stage7_text(t.level, max_stage7_text_len, t.kind == PlayerTagKind::entity) ||
            !valid_stage7_vec3(t.pos) ||
            (t.kind == PlayerTagKind::entity && !valid_stage7_entity_id(t.entity_id)))
            return std::unexpected("Malformed PLAYER_TAG place body");
        t.hostile = hostile != 0u;
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in PLAYER_TAG");
    return t;
}

inline std::expected<WireBytes, const char*> encode_game_news(const GameNewsEvent& n)
{
    if (!valid_stage7_text(n.caption, max_stage7_text_len, true) ||
        !valid_stage7_text(n.text, max_stage7_news_text_len, false) ||
        !valid_stage7_text(n.texture, max_stage7_text_len, true) ||
        !valid_stage7_text(n.sound, max_stage7_text_len, true))
        return std::unexpected("Invalid GAME_NEWS");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::GAME_NEWS));
    w.string(n.caption);
    w.string(n.text);
    w.string(n.texture);
    w.u32(n.delay_ms);
    w.u32(n.show_time_ms);
    w.u8(n.news_type);
    w.string(n.sound);
    w.u8((n.caption_is_key ? 1u : 0u) | (n.text_is_key ? 2u : 0u));
    if (!w.good())
        return std::unexpected("GAME_NEWS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<GameNewsEvent, const char*> decode_game_news(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::GAME_NEWS))
        return std::unexpected("Expected GAME_NEWS");
    GameNewsEvent n;
    n.caption = std::string(r.string());
    n.text = std::string(r.string());
    n.texture = std::string(r.string());
    n.delay_ms = r.u32();
    n.show_time_ms = r.u32();
    n.news_type = r.u8();
    n.sound = std::string(r.string());
    const auto flags = r.u8();
    if (!r.finished() || flags > 3u ||
        !valid_stage7_text(n.caption, max_stage7_text_len, true) ||
        !valid_stage7_text(n.text, max_stage7_news_text_len, false) ||
        !valid_stage7_text(n.texture, max_stage7_text_len, true) ||
        !valid_stage7_text(n.sound, max_stage7_text_len, true))
        return std::unexpected("Malformed GAME_NEWS");
    n.caption_is_key = (flags & 1u) != 0u;
    n.text_is_key = (flags & 2u) != 0u;
    return n;
}

inline std::expected<WireBytes, const char*> encode_peer_screen_msg(const PeerScreenMsgEvent& m)
{
    if (!valid_stage7_text(m.arg, max_stage7_hint_len, true))
        return std::unexpected("Invalid PEER_SCREEN_MSG");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_SCREEN_MSG));
    w.u8(m.kind);
    w.string(m.arg);
    if (!w.good())
        return std::unexpected("PEER_SCREEN_MSG exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerScreenMsgEvent, const char*> decode_peer_screen_msg(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_SCREEN_MSG))
        return std::unexpected("Expected PEER_SCREEN_MSG");
    PeerScreenMsgEvent m{r.u8(), std::string(r.string())};
    if (!r.finished() || !valid_stage7_text(m.arg, max_stage7_hint_len, true))
        return std::unexpected("Malformed PEER_SCREEN_MSG");
    return m;
}

inline std::expected<WireBytes, const char*> encode_stat_increment(const StatIncrementEvent& s)
{
    if (!valid_stage7_text(s.key, max_stage7_text_len, false))
        return std::unexpected("Invalid STAT_INCREMENT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::STAT_INCREMENT));
    w.string(s.key);
    w.u8(s.count);
    w.u16(static_cast<std::uint16_t>(s.rank_delta));
    w.u16(static_cast<std::uint16_t>(s.rep_delta));
    if (!w.good())
        return std::unexpected("STAT_INCREMENT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<StatIncrementEvent, const char*> decode_stat_increment(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::STAT_INCREMENT))
        return std::unexpected("Expected STAT_INCREMENT");
    StatIncrementEvent s;
    s.key = std::string(r.string());
    s.count = r.u8();
    s.rank_delta = static_cast<std::int16_t>(r.u16());
    s.rep_delta = static_cast<std::int16_t>(r.u16());
    if (!r.finished() || !valid_stage7_text(s.key, max_stage7_text_len, false))
        return std::unexpected("Malformed STAT_INCREMENT");
    return s;
}

inline std::expected<WireBytes, const char*> encode_ranking_request(const RankingRequest& req)
{
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::RANKING_REQUEST));
    w.u32(req.actor_rank);
    if (!w.good())
        return std::unexpected("RANKING_REQUEST exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<RankingRequest, const char*> decode_ranking_request(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::RANKING_REQUEST))
        return std::unexpected("Expected RANKING_REQUEST");
    RankingRequest req{r.u32()};
    if (!r.finished())
        return std::unexpected("Malformed RANKING_REQUEST");
    return req;
}

inline std::expected<WireBytes, const char*> encode_ranking_response(const RankingResponse& rsp)
{
    if (rsp.entries.size() > max_stage7_rankings)
        return std::unexpected("Invalid RANKING_RESPONSE count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::RANKING_RESPONSE));
    w.u16(rsp.actor_place);
    w.u8(static_cast<std::uint8_t>(rsp.entries.size()));
    for (const auto& e : rsp.entries)
    {
        if (!valid_stage7_text(e.name, max_stage7_text_len, true) ||
            !valid_stage7_text(e.comm, max_stage7_text_len, true) ||
            !valid_stage7_text(e.icon, max_stage7_text_len, true) ||
            !valid_stage7_text(e.rank_name, max_stage7_text_len, true) ||
            !valid_stage7_text(e.rep_name, max_stage7_text_len, true))
            return std::unexpected("Invalid RANKING_RESPONSE entry");
        w.string(e.name);
        w.u32(e.rank);
        w.string(e.comm);
        w.u16(static_cast<std::uint16_t>(e.rep));
        w.string(e.icon);
        w.string(e.rank_name);
        w.string(e.rep_name);
    }
    if (!w.good())
        return std::unexpected("RANKING_RESPONSE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<RankingResponse, const char*> decode_ranking_response(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::RANKING_RESPONSE))
        return std::unexpected("Expected RANKING_RESPONSE");
    const auto place = r.u16();
    const auto count = r.u8();
    if (!r.good() || count > max_stage7_rankings)
        return std::unexpected("Malformed RANKING_RESPONSE header");
    RankingResponse rsp;
    rsp.actor_place = place;
    rsp.entries.reserve(count);
    for (std::uint8_t i = 0; i < count; ++i)
    {
        RankingEntry e;
        e.name = std::string(r.string());
        e.rank = r.u32();
        e.comm = std::string(r.string());
        e.rep = static_cast<std::int16_t>(r.u16());
        e.icon = std::string(r.string());
        e.rank_name = std::string(r.string());
        e.rep_name = std::string(r.string());
        if (!r.good() ||
            !valid_stage7_text(e.name, max_stage7_text_len, true) ||
            !valid_stage7_text(e.comm, max_stage7_text_len, true) ||
            !valid_stage7_text(e.icon, max_stage7_text_len, true) ||
            !valid_stage7_text(e.rank_name, max_stage7_text_len, true) ||
            !valid_stage7_text(e.rep_name, max_stage7_text_len, true))
            return std::unexpected("Malformed RANKING_RESPONSE entry");
        rsp.entries.push_back(std::move(e));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in RANKING_RESPONSE");
    return rsp;
}

inline std::expected<WireBytes, const char*> encode_string_list_bulk(MessageType type, const StringListBulk& bulk)
{
    if ((type != MessageType::JOIN_ACHIEVEMENTS && type != MessageType::JOIN_ENCYCLOPEDIA) ||
        bulk.items.size() > max_stage7_strings_per_packet)
        return std::unexpected("Invalid string list bulk");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(type));
    w.u8(bulk.is_first_chunk ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(bulk.items.size()));
    for (const auto& s : bulk.items)
    {
        if (!valid_stage7_text(s, max_stage7_text_len, false))
            return std::unexpected("Invalid string list bulk item");
        w.string(s);
    }
    if (!w.good())
        return std::unexpected("String list bulk exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<StringListBulk, const char*> decode_string_list_bulk(
    MessageType expected, std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(expected))
        return std::unexpected("Unexpected string list bulk type");
    const auto first = r.u8();
    const auto count = r.u16();
    if (!r.good() || first > 1u || count > max_stage7_strings_per_packet)
        return std::unexpected("Malformed string list bulk header");
    StringListBulk out;
    out.is_first_chunk = first != 0u;
    out.items.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        auto s = std::string(r.string());
        if (!r.good() || !valid_stage7_text(s, max_stage7_text_len, false))
            return std::unexpected("Malformed string list bulk item");
        out.items.push_back(std::move(s));
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in string list bulk");
    return out;
}

inline std::expected<WireBytes, const char*> encode_named_unlock(MessageType type, std::string_view name)
{
    if ((type != MessageType::ACHIEVEMENT_EARNED && type != MessageType::ENCYCLOPEDIA_UNLOCKED) ||
        !valid_stage7_text(name, max_stage7_text_len, false))
        return std::unexpected("Invalid unlock message");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(type));
    w.string(name);
    if (!w.good())
        return std::unexpected("Unlock message exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<std::string, const char*> decode_named_unlock(
    MessageType expected, std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(expected))
        return std::unexpected("Unexpected unlock message type");
    auto s = std::string(r.string());
    if (!r.finished() || !valid_stage7_text(s, max_stage7_text_len, false))
        return std::unexpected("Malformed unlock message");
    return s;
}

inline std::expected<WireBytes, const char*> encode_rf_bind(const RfBindEvent& rf)
{
    if (rf.stashes.size() > max_stage7_rf_entries ||
        rf.targets.size() > max_stage7_rf_entries ||
        rf.removed_targets.size() > max_stage7_rf_entries)
        return std::unexpected("Invalid RF_BIND count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::RF_BIND));
    w.u8(rf.is_bulk ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(rf.stashes.size()));
    for (const auto& s : rf.stashes)
    {
        if (!valid_stage7_text(s.level, max_stage7_text_len, false) || !valid_stage7_entity_id(s.object_id))
            return std::unexpected("Invalid RF_BIND stash entry");
        w.string(s.level);
        w.u16(s.object_id);
        w.u16(s.freq);
    }
    w.u16(static_cast<std::uint16_t>(rf.targets.size()));
    for (const auto& t : rf.targets)
    {
        if (!valid_stage7_entity_id(t.object_id))
            return std::unexpected("Invalid RF_BIND target entry");
        w.u16(t.object_id);
        w.u16(t.freq);
        w.u16(t.dist);
    }
    w.u16(static_cast<std::uint16_t>(rf.removed_targets.size()));
    for (const auto id : rf.removed_targets)
    {
        if (!valid_stage7_entity_id(id))
            return std::unexpected("Invalid RF_BIND removed target");
        w.u16(id);
    }
    if (!w.good())
        return std::unexpected("RF_BIND exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<RfBindEvent, const char*> decode_rf_bind(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::RF_BIND))
        return std::unexpected("Expected RF_BIND");
    const auto bulk = r.u8();
    const auto scount = r.u16();
    if (!r.good() || bulk > 1u || scount > max_stage7_rf_entries)
        return std::unexpected("Malformed RF_BIND header");
    RfBindEvent out;
    out.is_bulk = bulk != 0u;
    out.stashes.reserve(scount);
    for (std::uint16_t i = 0; i < scount; ++i)
    {
        RfStashEntry e{std::string(r.string()), r.u16(), r.u16()};
        if (!r.good() || !valid_stage7_text(e.level, max_stage7_text_len, false) || !valid_stage7_entity_id(e.object_id))
            return std::unexpected("Malformed RF_BIND stash entry");
        out.stashes.push_back(std::move(e));
    }
    const auto tcount = r.u16();
    if (!r.good() || tcount > max_stage7_rf_entries)
        return std::unexpected("Malformed RF_BIND target count");
    out.targets.reserve(tcount);
    for (std::uint16_t i = 0; i < tcount; ++i)
    {
        RfTargetEntry e{r.u16(), r.u16(), r.u16()};
        if (!r.good() || !valid_stage7_entity_id(e.object_id))
            return std::unexpected("Malformed RF_BIND target entry");
        out.targets.push_back(e);
    }
    const auto rcount = r.u16();
    if (!r.good() || rcount > max_stage7_rf_entries)
        return std::unexpected("Malformed RF_BIND removed count");
    out.removed_targets.reserve(rcount);
    for (std::uint16_t i = 0; i < rcount; ++i)
    {
        const auto id = r.u16();
        if (!r.good() || !valid_stage7_entity_id(id))
            return std::unexpected("Malformed RF_BIND removed target");
        out.removed_targets.push_back(id);
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in RF_BIND");
    return out;
}

inline std::expected<WireBytes, const char*> encode_radio_channel_state(const RadioChannelState& ch)
{
    if (ch.channel == 0 || ch.channel > max_stage7_radio_channels || ch.kind > 1u ||
        !valid_stage7_text(ch.track_name, max_stage7_text_len, false))
        return std::unexpected("Invalid RADIO_CHANNEL_STATE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::RADIO_CHANNEL_STATE));
    w.u8(ch.channel);
    w.u8(ch.kind);
    w.string(ch.track_name);
    if (!w.good())
        return std::unexpected("RADIO_CHANNEL_STATE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<RadioChannelState, const char*> decode_radio_channel_state(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::RADIO_CHANNEL_STATE))
        return std::unexpected("Expected RADIO_CHANNEL_STATE");
    RadioChannelState ch{r.u8(), r.u8(), std::string(r.string())};
    if (!r.finished() || ch.channel == 0 || ch.channel > max_stage7_radio_channels || ch.kind > 1u ||
        !valid_stage7_text(ch.track_name, max_stage7_text_len, false))
        return std::unexpected("Malformed RADIO_CHANNEL_STATE");
    return ch;
}

// ---------------- State Books ----------------

class MapSpotBook
{
public:
    using SpotKey = std::pair<std::uint16_t, std::string>;

    void apply_delta(const MapSpotDelta& d)
    {
        if (!valid_stage7_entity_id(d.entity_id) || !valid_stage7_text(d.spot_type, max_stage7_text_len, false))
            return;
        const SpotKey key{d.entity_id, d.spot_type};
        if (d.op == MapSpotDeltaOp::remove)
        {
            spots_.erase(key);
            stashes_.erase(key);
            removed_.insert(key);
            return;
        }
        if (d.op == MapSpotDeltaOp::add)
        {
            removed_.erase(key);
            if (d.family == MapSpotFamily::stash)
                stashes_[key] = {d.entity_id, d.spot_type, d.section, d.hint};
            else
                spots_[key] = {d.family, d.entity_id, d.spot_type, d.hint, d.section};
            return;
        }
        if (d.op == MapSpotDeltaOp::change_hint)
        {
            if (auto it = spots_.find(key); it != spots_.end())
                it->second.hint = d.hint;
            if (auto it = stashes_.find(key); it != stashes_.end())
                it->second.hint = d.hint;
        }
    }

    std::vector<MapSpotEntry> apply_join_spots(const JoinMapSpots& bulk)
    {
        std::vector<MapSpotEntry> accepted;
        for (const auto& e : bulk.spots)
        {
            const SpotKey key{e.entity_id, e.spot_type};
            if (removed_.contains(key))
                continue;
            spots_[key] = e;
            accepted.push_back(e);
        }
        return accepted;
    }

    std::vector<StashSpotEntry> apply_join_stashes(const JoinStashSpots& bulk)
    {
        std::vector<StashSpotEntry> accepted;
        for (const auto& s : bulk.stashes)
        {
            const SpotKey key{s.box_id, s.spot_type};
            if (removed_.contains(key))
                continue;
            stashes_[key] = s;
            accepted.push_back(s);
        }
        return accepted;
    }

    bool has_spot(std::uint16_t entity_id, std::string_view spot_type) const
    {
        const SpotKey key{entity_id, std::string(spot_type)};
        return spots_.contains(key) || stashes_.contains(key);
    }

    bool is_removed(std::uint16_t entity_id, std::string_view spot_type) const
    {
        return removed_.contains({entity_id, std::string(spot_type)});
    }

    std::optional<std::string> hint(std::uint16_t entity_id, std::string_view spot_type) const
    {
        const SpotKey key{entity_id, std::string(spot_type)};
        if (const auto it = spots_.find(key); it != spots_.end())
            return it->second.hint;
        if (const auto it = stashes_.find(key); it != stashes_.end())
            return it->second.hint;
        return std::nullopt;
    }

    void remove_all_for_entity(std::uint16_t entity_id)
    {
        for (auto it = spots_.begin(); it != spots_.end();)
        {
            if (it->first.first == entity_id)
            {
                removed_.insert(it->first);
                it = spots_.erase(it);
            }
            else
                ++it;
        }
        for (auto it = stashes_.begin(); it != stashes_.end();)
        {
            if (it->first.first == entity_id)
            {
                removed_.insert(it->first);
                it = stashes_.erase(it);
            }
            else
                ++it;
        }
    }

    std::vector<JoinMapSpots> snapshot_spots() const
    {
        std::vector<MapSpotEntry> all;
        all.reserve(spots_.size());
        for (const auto& [_, e] : spots_)
            all.push_back(e);
        std::vector<JoinMapSpots> out;
        for (std::size_t i = 0; i < all.size(); i += max_stage7_spots_per_packet)
        {
            JoinMapSpots chunk;
            chunk.is_first_chunk = (i == 0);
            const auto end = std::min(all.size(), i + max_stage7_spots_per_packet);
            chunk.spots.assign(all.begin() + static_cast<std::ptrdiff_t>(i),
                               all.begin() + static_cast<std::ptrdiff_t>(end));
            out.push_back(std::move(chunk));
        }
        return out;
    }

    std::vector<JoinStashSpots> snapshot_stashes() const
    {
        std::vector<StashSpotEntry> all;
        all.reserve(stashes_.size());
        for (const auto& [_, s] : stashes_)
            all.push_back(s);
        std::vector<JoinStashSpots> out;
        for (std::size_t i = 0; i < all.size(); i += max_stage7_stashes_per_packet)
        {
            JoinStashSpots chunk;
            chunk.is_first_chunk = (i == 0);
            const auto end = std::min(all.size(), i + max_stage7_stashes_per_packet);
            chunk.stashes.assign(all.begin() + static_cast<std::ptrdiff_t>(i),
                                 all.begin() + static_cast<std::ptrdiff_t>(end));
            out.push_back(std::move(chunk));
        }
        return out;
    }

    std::size_t spot_count() const { return spots_.size(); }
    std::size_t stash_count() const { return stashes_.size(); }
    std::size_t tombstone_count() const { return removed_.size(); }

    void clear()
    {
        spots_.clear();
        stashes_.clear();
        removed_.clear();
    }

private:
    std::map<SpotKey, MapSpotEntry> spots_;
    std::map<SpotKey, StashSpotEntry> stashes_;
    std::set<SpotKey> removed_;
};

class MapMarkBook
{
public:
    std::optional<MapMarkWire> add(const MapMarkWire& raw, std::uint64_t stamped_owner)
    {
        if (marks_.size() >= max_stage7_marks || !valid_map_mark_wire(raw, true, false))
            return std::nullopt;
        MapMarkWire m = raw;
        m.id = next_id_++;
        m.owner = stamped_owner;
        marks_[m.id] = m;
        return m;
    }

    std::optional<MapMarkWire> edit(const MapMarkWire& raw)
    {
        const auto it = marks_.find(raw.id);
        if (it == marks_.end() || !valid_map_mark_wire(raw, false, false))
            return std::nullopt;
        MapMarkWire m = it->second;
        m.icon = raw.icon;
        m.text = raw.text;
        m.argb = raw.argb;
        it->second = m;
        return m;
    }

    void put_authoritative(const MapMarkWire& m)
    {
        if (!valid_map_mark_wire(m, false, false))
            return;
        if (!marks_.contains(m.id) && marks_.size() >= max_stage7_marks)
            return;
        marks_[m.id] = m;
        next_id_ = std::max(next_id_, m.id + 1);
    }

    bool remove(std::uint32_t id)
    {
        return marks_.erase(id) > 0;
    }

    void apply_snapshot(std::uint32_t next_id, const std::vector<MapMarkWire>& items)
    {
        marks_.clear();
        next_id_ = std::max<std::uint32_t>(next_id, 1u);
        for (const auto& m : items)
        {
            if (marks_.size() >= max_stage7_marks || !valid_map_mark_wire(m, false, false))
                continue;
            marks_[m.id] = m;
            next_id_ = std::max(next_id_, m.id + 1);
        }
    }

    MapMarkEvent snapshot_event() const
    {
        MapMarkEvent ev;
        ev.op = MapMarkOp::snapshot;
        ev.next_id = next_id_;
        ev.snapshot.reserve(marks_.size());
        for (const auto& [_, m] : marks_)
            ev.snapshot.push_back(m);
        return ev;
    }

    const MapMarkWire* get(std::uint32_t id) const
    {
        const auto it = marks_.find(id);
        return it == marks_.end() ? nullptr : &it->second;
    }

    std::size_t size() const { return marks_.size(); }
    std::uint32_t next_id() const { return next_id_; }

    void set_focus(const PartyFocusWire& f)
    {
        if (f.kind == PartyFocusKind::none)
            focuses_.erase(f.owner);
        else
            focuses_[f.owner] = f;
    }

    void clear_focus(std::uint64_t owner) { focuses_.erase(owner); }

    std::vector<PartyFocusWire> all_focuses() const
    {
        std::vector<PartyFocusWire> out;
        out.reserve(focuses_.size());
        for (const auto& [_, f] : focuses_)
            out.push_back(f);
        return out;
    }

    void clear()
    {
        marks_.clear();
        focuses_.clear();
        next_id_ = 1;
    }

private:
    std::map<std::uint32_t, MapMarkWire> marks_;
    std::map<std::uint64_t, PartyFocusWire> focuses_;
    std::uint32_t next_id_ = 1;
};

class PingTagBook
{
public:
    struct Entry
    {
        PlayerTagEvent tag;
        std::uint32_t expire_at_ms = 0; // 0 = permanent
    };

    static bool same_target(const PlayerTagEvent& a, const PlayerTagEvent& b)
    {
        if (a.kind != b.kind)
            return false;
        if (a.kind == PlayerTagKind::entity)
            return a.entity_id == b.entity_id;
        if (a.level != b.level)
            return false;
        const float dx = a.pos.x - b.pos.x;
        const float dy = a.pos.y - b.pos.y;
        const float dz = a.pos.z - b.pos.z;
        return (dx * dx + dy * dy + dz * dz) < (stage7_ping_retag_radius * stage7_ping_retag_radius);
    }

    // Returns true if placed, false if toggled off (same owner re-pinged own target).
    bool place(const PlayerTagEvent& tag, std::uint32_t now_ms)
    {
        if (!tag.owner)
            return false;
        if (const auto it = tags_.find(tag.owner); it != tags_.end() && same_target(it->second.tag, tag))
        {
            tags_.erase(it);
            return false;
        }
        tags_.erase(tag.owner);
        for (auto it = tags_.begin(); it != tags_.end();)
        {
            if (same_target(it->second.tag, tag))
                it = tags_.erase(it);
            else
                ++it;
        }
        PlayerTagEvent stored = tag;
        stored.op = PlayerTagOp::place;
        const std::uint32_t expire_at = tag.duration_ms > 0 ? (now_ms + tag.duration_ms) : 0u;
        tags_[tag.owner] = {std::move(stored), expire_at};
        return true;
    }

    bool remove(std::uint64_t owner)
    {
        return tags_.erase(owner) > 0;
    }

    std::vector<std::uint64_t> tick(std::uint32_t now_ms)
    {
        std::vector<std::uint64_t> expired;
        for (auto it = tags_.begin(); it != tags_.end();)
        {
            if (it->second.expire_at_ms != 0 && static_cast<std::int32_t>(now_ms - it->second.expire_at_ms) >= 0)
            {
                expired.push_back(it->first);
                it = tags_.erase(it);
            }
            else
                ++it;
        }
        return expired;
    }

    std::vector<std::uint64_t> on_level_change()
    {
        std::vector<std::uint64_t> dropped;
        for (auto it = tags_.begin(); it != tags_.end();)
        {
            if (it->second.tag.kind == PlayerTagKind::entity)
            {
                dropped.push_back(it->first);
                it = tags_.erase(it);
            }
            else
                ++it;
        }
        return dropped;
    }

    const Entry* get(std::uint64_t owner) const
    {
        const auto it = tags_.find(owner);
        return it == tags_.end() ? nullptr : &it->second;
    }

    std::vector<Entry> all() const
    {
        std::vector<Entry> out;
        out.reserve(tags_.size());
        for (const auto& [_, e] : tags_)
            out.push_back(e);
        return out;
    }

    std::size_t size() const { return tags_.size(); }
    void clear() { tags_.clear(); }

private:
    std::map<std::uint64_t, Entry> tags_;
};

class SquadRegistryBook
{
public:
    SquadDelta upsert(const SquadEntry& entry)
    {
        squads_[entry.squad_id] = entry;
        SquadDelta d{++revision_, SquadDeltaOp::upsert, entry};
        record_delta(d);
        return d;
    }

    SquadDelta move(const SquadEntry& entry)
    {
        if (auto it = squads_.find(entry.squad_id); it != squads_.end())
        {
            it->second.gvid = entry.gvid;
            it->second.lvid = entry.lvid;
            it->second.pos = entry.pos;
        }
        else
        {
            squads_[entry.squad_id] = entry;
        }
        SquadDelta d{++revision_, SquadDeltaOp::move, entry};
        record_delta(d);
        return d;
    }

    SquadDelta remove(std::uint16_t squad_id)
    {
        squads_.erase(squad_id);
        SquadEntry entry;
        entry.squad_id = squad_id;
        SquadDelta d{++revision_, SquadDeltaOp::remove, std::move(entry)};
        record_delta(d);
        return d;
    }

    void apply_join(const JoinSquadRegistry& bulk)
    {
        if (bulk.is_first_chunk)
            squads_.clear();
        revision_ = std::max(revision_, bulk.revision);
        for (const auto& s : bulk.squads)
            squads_[s.squad_id] = s;
    }

    void apply_delta(const SquadDelta& d)
    {
        revision_ = std::max(revision_, d.revision);
        if (d.op == SquadDeltaOp::remove)
            squads_.erase(d.entry.squad_id);
        else
            squads_[d.entry.squad_id] = d.entry;
    }

    std::vector<JoinSquadRegistry> snapshot_for_new_peer() const
    {
        std::vector<SquadEntry> all;
        all.reserve(squads_.size());
        for (const auto& [_, s] : squads_)
            all.push_back(s);
        std::vector<JoinSquadRegistry> out;
        if (all.empty())
        {
            out.push_back({revision_, true, {}});
            return out;
        }
        for (std::size_t i = 0; i < all.size(); i += max_stage7_squads_per_packet)
        {
            JoinSquadRegistry chunk;
            chunk.revision = revision_;
            chunk.is_first_chunk = (i == 0);
            const auto end = std::min(all.size(), i + max_stage7_squads_per_packet);
            chunk.squads.assign(all.begin() + static_cast<std::ptrdiff_t>(i),
                                all.begin() + static_cast<std::ptrdiff_t>(end));
            out.push_back(std::move(chunk));
        }
        return out;
    }

    // Returns nullopt when peer must receive a full snapshot (first join or fell behind history).
    std::optional<std::vector<SquadDelta>> catchup_deltas_for_peer(std::uint64_t peer_id) const
    {
        const auto it = last_seen_rev_.find(peer_id);
        if (it == last_seen_rev_.end())
            return std::nullopt;
        const std::uint32_t seen = it->second;
        if (!history_.empty() && seen + 1u < history_.front().revision)
            return std::nullopt;
        std::vector<SquadDelta> out;
        for (const auto& d : history_)
            if (d.revision > seen)
                out.push_back(d);
        return out;
    }

    void mark_peer_synced(std::uint64_t peer_id) { last_seen_rev_[peer_id] = revision_; }
    void on_peer_disconnected(std::uint64_t peer_id) { last_seen_rev_.erase(peer_id); }

    bool has(std::uint16_t squad_id) const { return squads_.contains(squad_id); }
    const SquadEntry* find(std::uint16_t squad_id) const
    {
        const auto it = squads_.find(squad_id);
        return it != squads_.end() ? &it->second : nullptr;
    }
    std::size_t size() const { return squads_.size(); }
    std::uint32_t revision() const { return revision_; }

    void clear()
    {
        squads_.clear();
        history_.clear();
        last_seen_rev_.clear();
        revision_ = 0;
    }

private:
    void record_delta(const SquadDelta& d)
    {
        history_.push_back(d);
        if (history_.size() > max_stage7_squad_history)
            history_.erase(history_.begin());
    }

    std::uint32_t revision_ = 0;
    std::map<std::uint16_t, SquadEntry> squads_;
    std::vector<SquadDelta> history_;
    std::unordered_map<std::uint64_t, std::uint32_t> last_seen_rev_;
};

class SharedProgressBook
{
public:
    bool earn_achievement(std::string_view name)
    {
        if (!valid_stage7_text(name, max_stage7_text_len, false))
            return false;
        return achievements_.insert(std::string(name)).second;
    }

    bool unlock_encyclopedia(std::string_view section)
    {
        if (!valid_stage7_text(section, max_stage7_text_len, false))
            return false;
        return encyclopedia_.insert(std::string(section)).second;
    }

    bool has_achievement(std::string_view name) const { return achievements_.contains(std::string(name)); }
    bool has_encyclopedia(std::string_view section) const { return encyclopedia_.contains(std::string(section)); }

    std::vector<StringListBulk> achievement_bulks() const { return make_bulks(achievements_); }
    std::vector<StringListBulk> encyclopedia_bulks() const { return make_bulks(encyclopedia_); }

    void apply_rf_bind(const RfBindEvent& rf)
    {
        if (rf.is_bulk)
        {
            rf_stashes_.clear();
            rf_targets_.clear();
        }
        for (const auto& s : rf.stashes)
            rf_stashes_[{s.level, s.object_id}] = s;
        for (const auto& t : rf.targets)
            rf_targets_[t.object_id] = t;
        for (const auto id : rf.removed_targets)
            rf_targets_.erase(id);
    }

    RfBindEvent rf_bulk_snapshot() const
    {
        RfBindEvent ev;
        ev.is_bulk = true;
        for (const auto& [_, s] : rf_stashes_)
            if (ev.stashes.size() < max_stage7_rf_entries)
                ev.stashes.push_back(s);
        for (const auto& [_, t] : rf_targets_)
            if (ev.targets.size() < max_stage7_rf_entries)
                ev.targets.push_back(t);
        return ev;
    }

    std::size_t rf_stash_count() const { return rf_stashes_.size(); }
    std::size_t rf_target_count() const { return rf_targets_.size(); }

    void set_radio_channel(const RadioChannelState& ch)
    {
        if (ch.channel == 0 || ch.channel > max_stage7_radio_channels || ch.kind > 1u)
            return;
        radio_channels_[ch.channel] = ch;
    }

    std::vector<RadioChannelState> radio_channels() const
    {
        std::vector<RadioChannelState> out;
        out.reserve(radio_channels_.size());
        for (const auto& [_, ch] : radio_channels_)
            out.push_back(ch);
        return out;
    }

    void clear()
    {
        achievements_.clear();
        encyclopedia_.clear();
        rf_stashes_.clear();
        rf_targets_.clear();
        radio_channels_.clear();
    }

private:
    static std::vector<StringListBulk> make_bulks(const std::set<std::string>& set)
    {
        std::vector<std::string> all(set.begin(), set.end());
        std::vector<StringListBulk> out;
        for (std::size_t i = 0; i < all.size(); i += max_stage7_strings_per_packet)
        {
            StringListBulk chunk;
            chunk.is_first_chunk = (i == 0);
            const auto end = std::min(all.size(), i + max_stage7_strings_per_packet);
            chunk.items.assign(all.begin() + static_cast<std::ptrdiff_t>(i),
                               all.begin() + static_cast<std::ptrdiff_t>(end));
            out.push_back(std::move(chunk));
        }
        return out;
    }

    std::set<std::string> achievements_;
    std::set<std::string> encyclopedia_;
    std::map<std::pair<std::string, std::uint16_t>, RfStashEntry> rf_stashes_;
    std::map<std::uint16_t, RfTargetEntry> rf_targets_;
    std::map<std::uint8_t, RadioChannelState> radio_channels_;
};
} // namespace xrr
