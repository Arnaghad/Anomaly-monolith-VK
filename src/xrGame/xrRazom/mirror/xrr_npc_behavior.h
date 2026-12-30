#pragma once

#include "../core/xrr_id_space.h"
#include "../core/xrr_wire.h"
#include "../net/xrr_messages.h"
#include "xrr_creature_wire.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_npc_text_len = 128;
inline constexpr std::size_t max_npc_relation_entries = 128;
inline constexpr std::uint8_t npc_script_anim_clear_all = 0xff;

inline bool valid_npc_vec3(const CreatureVec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool valid_npc_text(std::string_view s, std::size_t max_len, bool allow_empty)
{
    return (allow_empty || !s.empty()) && s.size() <= max_len && s.find('\0') == std::string_view::npos;
}

struct NpcScriptAnim
{
    std::uint16_t npc_id = 0xffff;
    std::uint8_t flags = 0; // 0xff = clear all
    std::string anim_name;

    bool operator==(const NpcScriptAnim&) const = default;
};

struct NpcShots
{
    std::uint16_t npc_id = 0xffff;
    std::uint8_t shell_count = 1;
    CreatureVec3 origin{};
    CreatureVec3 dir{0.f, 0.f, 1.f};

    bool operator==(const NpcShots&) const = default;
};

struct NpcGrenadeThrow
{
    std::uint16_t thrower_id = 0xffff;
    std::uint32_t grenade_id = 0;
    std::string section;
    CreatureVec3 origin{};
    CreatureVec3 vel{};

    bool operator==(const NpcGrenadeThrow&) const = default;
};

enum class NpcEdgeAction : std::uint8_t
{
    idle = 0,
    reload = 1,
    invuln_on = 2,
    invuln_off = 3,
};

struct NpcStateEdge
{
    std::uint16_t npc_id = 0xffff;
    NpcEdgeAction action = NpcEdgeAction::idle;
    std::uint8_t substate = 0;

    bool operator==(const NpcStateEdge&) const = default;
};

enum class MonsterAbilityKind : std::uint8_t
{
    burer_gravi = 1,
    burer_tele = 2,
    controller_psy = 3,
    bloodsucker_vampire = 4,
    polter_throw = 5,
    pseudodog_psy = 6,
};

struct MonsterAbilityEffect
{
    std::uint16_t monster_id = 0xffff;
    std::uint64_t target_player_id = 0;
    MonsterAbilityKind kind = MonsterAbilityKind::controller_psy;
    float intensity = 1.f;
    std::uint32_t duration_ms = 0;

    bool operator==(const MonsterAbilityEffect&) const = default;
};

struct NpcSound
{
    std::uint16_t entity_id = 0xffff;
    std::string sound_path;
    CreatureVec3 pos{};
    float volume = 1.f;

    bool operator==(const NpcSound&) const = default;
};

struct NpcFlags
{
    std::uint16_t npc_id = 0xffff;
    bool talkable = true;
    bool tradeable = true;

    bool operator==(const NpcFlags&) const = default;
};

struct NpcInfoPortion
{
    std::uint16_t npc_id = 0xffff;
    std::string info_id;
    bool enabled = true;

    bool operator==(const NpcInfoPortion&) const = default;
};

struct CommunityPairRelation
{
    std::string from;
    std::string to;
    std::int32_t value = 0;

    bool operator==(const CommunityPairRelation&) const = default;
};

struct CommunityRelations
{
    bool is_snapshot = false;
    std::vector<CommunityPairRelation> entries;

    bool operator==(const CommunityRelations&) const = default;
};

struct NpcCommunityChange
{
    std::uint16_t npc_id = 0xffff;
    std::string community;

    bool operator==(const NpcCommunityChange&) const = default;
};

struct PeerDisguise
{
    std::uint64_t player_id = 0;
    std::string community;
    bool active = false;

    bool operator==(const PeerDisguise&) const = default;
};

struct DisguiseExpose
{
    std::uint64_t target_player_id = 0;
    std::uint16_t spotter_npc_id = 0xffff;

    bool operator==(const DisguiseExpose&) const = default;
};

struct PeerFactionChange
{
    std::uint64_t player_id = 0;
    std::string faction;

    bool operator==(const PeerFactionChange&) const = default;
};

struct TeleEvent
{
    bool released = false;
    std::uint16_t caster_id = 0xffff;
    std::uint16_t object_id = 0xffff;
    CreatureVec3 pos{};
    CreatureVec3 vel{};

    bool operator==(const TeleEvent&) const = default;
};

inline std::expected<WireBytes, const char*> encode_npc_script_anim(const NpcScriptAnim& a)
{
    if (!is_leasable_id(a.npc_id) ||
        !valid_npc_text(a.anim_name, max_npc_text_len, a.flags == npc_script_anim_clear_all))
        return std::unexpected("Invalid ALIFE_NPC_SCRIPT_ANIM");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ALIFE_NPC_SCRIPT_ANIM));
    w.u16(a.npc_id);
    w.u8(a.flags);
    w.string(a.anim_name);
    if (!w.good())
        return std::unexpected("ALIFE_NPC_SCRIPT_ANIM exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcScriptAnim, const char*> decode_npc_script_anim(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ALIFE_NPC_SCRIPT_ANIM))
        return std::unexpected("Expected ALIFE_NPC_SCRIPT_ANIM");
    NpcScriptAnim a;
    a.npc_id = r.u16();
    a.flags = r.u8();
    a.anim_name = std::string(r.string());
    if (!r.finished() || !is_leasable_id(a.npc_id) ||
        !valid_npc_text(a.anim_name, max_npc_text_len, a.flags == npc_script_anim_clear_all))
        return std::unexpected("Malformed ALIFE_NPC_SCRIPT_ANIM");
    return a;
}

inline std::expected<WireBytes, const char*> encode_npc_shots(const NpcShots& s)
{
    if (!is_leasable_id(s.npc_id) || s.shell_count == 0 || s.shell_count > 64 ||
        !valid_npc_vec3(s.origin) || !valid_npc_vec3(s.dir))
        return std::unexpected("Invalid NPC_SHOTS");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::NPC_SHOTS));
    w.u16(s.npc_id);
    w.u8(s.shell_count);
    w.f32(s.origin.x); w.f32(s.origin.y); w.f32(s.origin.z);
    w.f32(s.dir.x); w.f32(s.dir.y); w.f32(s.dir.z);
    if (!w.good())
        return std::unexpected("NPC_SHOTS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcShots, const char*> decode_npc_shots(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::NPC_SHOTS))
        return std::unexpected("Expected NPC_SHOTS");
    NpcShots s;
    s.npc_id = r.u16();
    s.shell_count = r.u8();
    s.origin = {r.f32(), r.f32(), r.f32()};
    s.dir = {r.f32(), r.f32(), r.f32()};
    if (!r.finished() || !is_leasable_id(s.npc_id) || s.shell_count == 0 || s.shell_count > 64 ||
        !valid_npc_vec3(s.origin) || !valid_npc_vec3(s.dir))
        return std::unexpected("Malformed NPC_SHOTS");
    return s;
}

inline std::expected<WireBytes, const char*> encode_npc_grenade_throw(const NpcGrenadeThrow& g)
{
    if (!is_leasable_id(g.thrower_id) || !valid_npc_text(g.section, max_npc_text_len, false) ||
        !valid_npc_vec3(g.origin) || !valid_npc_vec3(g.vel))
        return std::unexpected("Invalid GRENADE_THROW");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::GRENADE_THROW));
    w.u16(g.thrower_id);
    w.u32(g.grenade_id);
    w.string(g.section);
    w.f32(g.origin.x); w.f32(g.origin.y); w.f32(g.origin.z);
    w.f32(g.vel.x); w.f32(g.vel.y); w.f32(g.vel.z);
    if (!w.good())
        return std::unexpected("GRENADE_THROW exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcGrenadeThrow, const char*> decode_npc_grenade_throw(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::GRENADE_THROW))
        return std::unexpected("Expected GRENADE_THROW");
    NpcGrenadeThrow g;
    g.thrower_id = r.u16();
    g.grenade_id = r.u32();
    g.section = std::string(r.string());
    g.origin = {r.f32(), r.f32(), r.f32()};
    g.vel = {r.f32(), r.f32(), r.f32()};
    if (!r.finished() || !is_leasable_id(g.thrower_id) ||
        !valid_npc_text(g.section, max_npc_text_len, false) ||
        !valid_npc_vec3(g.origin) || !valid_npc_vec3(g.vel))
        return std::unexpected("Malformed GRENADE_THROW");
    return g;
}

inline std::expected<WireBytes, const char*> encode_npc_state_edge(const NpcStateEdge& e)
{
    if (!is_leasable_id(e.npc_id) ||
        static_cast<std::uint8_t>(e.action) > static_cast<std::uint8_t>(NpcEdgeAction::invuln_off))
        return std::unexpected("Invalid NPC_STATE_EDGE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::NPC_STATE_EDGE));
    w.u16(e.npc_id);
    w.u8(static_cast<std::uint8_t>(e.action));
    w.u8(e.substate);
    if (!w.good())
        return std::unexpected("NPC_STATE_EDGE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcStateEdge, const char*> decode_npc_state_edge(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::NPC_STATE_EDGE))
        return std::unexpected("Expected NPC_STATE_EDGE");
    NpcStateEdge e;
    e.npc_id = r.u16();
    e.action = static_cast<NpcEdgeAction>(r.u8());
    e.substate = r.u8();
    if (!r.finished() || !is_leasable_id(e.npc_id) ||
        static_cast<std::uint8_t>(e.action) > static_cast<std::uint8_t>(NpcEdgeAction::invuln_off))
        return std::unexpected("Malformed NPC_STATE_EDGE");
    return e;
}

inline std::expected<WireBytes, const char*> encode_monster_ability(const MonsterAbilityEffect& m)
{
    if (!is_leasable_id(m.monster_id) || !m.target_player_id ||
        static_cast<std::uint8_t>(m.kind) < 1 || static_cast<std::uint8_t>(m.kind) > 6 ||
        !std::isfinite(m.intensity) || m.intensity < 0.f || m.intensity > 10.f)
        return std::unexpected("Invalid MONSTER_ABILITY_EFFECT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::MONSTER_ABILITY_EFFECT));
    w.u16(m.monster_id);
    w.u64(m.target_player_id);
    w.u8(static_cast<std::uint8_t>(m.kind));
    w.f32(m.intensity);
    w.u32(m.duration_ms);
    if (!w.good())
        return std::unexpected("MONSTER_ABILITY_EFFECT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<MonsterAbilityEffect, const char*> decode_monster_ability(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::MONSTER_ABILITY_EFFECT))
        return std::unexpected("Expected MONSTER_ABILITY_EFFECT");
    MonsterAbilityEffect m;
    m.monster_id = r.u16();
    m.target_player_id = r.u64();
    m.kind = static_cast<MonsterAbilityKind>(r.u8());
    m.intensity = r.f32();
    m.duration_ms = r.u32();
    if (!r.finished() || !is_leasable_id(m.monster_id) || !m.target_player_id ||
        static_cast<std::uint8_t>(m.kind) < 1 || static_cast<std::uint8_t>(m.kind) > 6 ||
        !std::isfinite(m.intensity) || m.intensity < 0.f || m.intensity > 10.f)
        return std::unexpected("Malformed MONSTER_ABILITY_EFFECT");
    return m;
}

inline std::expected<WireBytes, const char*> encode_npc_sound(const NpcSound& s)
{
    if (!is_leasable_id(s.entity_id) || !valid_npc_text(s.sound_path, max_npc_text_len, false) ||
        !valid_npc_vec3(s.pos) || !std::isfinite(s.volume) || s.volume < 0.f || s.volume > 4.f)
        return std::unexpected("Invalid SOUND");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::SOUND));
    w.u16(s.entity_id);
    w.string(s.sound_path);
    w.f32(s.pos.x); w.f32(s.pos.y); w.f32(s.pos.z);
    w.f32(s.volume);
    if (!w.good())
        return std::unexpected("SOUND exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcSound, const char*> decode_npc_sound(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::SOUND))
        return std::unexpected("Expected SOUND");
    NpcSound s;
    s.entity_id = r.u16();
    s.sound_path = std::string(r.string());
    s.pos = {r.f32(), r.f32(), r.f32()};
    s.volume = r.f32();
    if (!r.finished() || !is_leasable_id(s.entity_id) ||
        !valid_npc_text(s.sound_path, max_npc_text_len, false) ||
        !valid_npc_vec3(s.pos) || !std::isfinite(s.volume) || s.volume < 0.f || s.volume > 4.f)
        return std::unexpected("Malformed SOUND");
    return s;
}

inline std::expected<WireBytes, const char*> encode_npc_flags(const NpcFlags& f)
{
    if (!is_leasable_id(f.npc_id))
        return std::unexpected("Invalid NPC_FLAGS");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::NPC_FLAGS));
    w.u16(f.npc_id);
    w.u8((f.talkable ? 1u : 0u) | (f.tradeable ? 2u : 0u));
    if (!w.good())
        return std::unexpected("NPC_FLAGS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcFlags, const char*> decode_npc_flags(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::NPC_FLAGS))
        return std::unexpected("Expected NPC_FLAGS");
    const auto id = r.u16();
    const auto bits = r.u8();
    if (!r.finished() || !is_leasable_id(id) || bits > 3u)
        return std::unexpected("Malformed NPC_FLAGS");
    return NpcFlags{id, bool(bits & 1u), bool(bits & 2u)};
}

inline std::expected<WireBytes, const char*> encode_npc_info_portion(const NpcInfoPortion& p)
{
    if (!is_leasable_id(p.npc_id) || !valid_npc_text(p.info_id, max_npc_text_len, false))
        return std::unexpected("Invalid NPC_INFO_PORTION");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::NPC_INFO_PORTION));
    w.u16(p.npc_id);
    w.string(p.info_id);
    w.u8(p.enabled ? 1u : 0u);
    if (!w.good())
        return std::unexpected("NPC_INFO_PORTION exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcInfoPortion, const char*> decode_npc_info_portion(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::NPC_INFO_PORTION))
        return std::unexpected("Expected NPC_INFO_PORTION");
    NpcInfoPortion p;
    p.npc_id = r.u16();
    p.info_id = std::string(r.string());
    const auto en = r.u8();
    if (!r.finished() || !is_leasable_id(p.npc_id) ||
        !valid_npc_text(p.info_id, max_npc_text_len, false) || en > 1u)
        return std::unexpected("Malformed NPC_INFO_PORTION");
    p.enabled = en != 0u;
    return p;
}

inline std::expected<WireBytes, const char*> encode_community_relations(const CommunityRelations& c)
{
    if (c.entries.size() > max_npc_relation_entries)
        return std::unexpected("Invalid COMMUNITY_RELATIONS count");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::COMMUNITY_RELATIONS));
    w.u8(c.is_snapshot ? 1u : 0u);
    w.u16(static_cast<std::uint16_t>(c.entries.size()));
    for (const auto& e : c.entries)
    {
        if (!valid_npc_text(e.from, max_npc_text_len, false) || !valid_npc_text(e.to, max_npc_text_len, false))
            return std::unexpected("Invalid COMMUNITY_RELATIONS entry");
        w.string(e.from);
        w.string(e.to);
        w.s32(e.value);
    }
    if (!w.good())
        return std::unexpected("COMMUNITY_RELATIONS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<CommunityRelations, const char*> decode_community_relations(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::COMMUNITY_RELATIONS))
        return std::unexpected("Expected COMMUNITY_RELATIONS");
    const auto snap = r.u8();
    const auto count = r.u16();
    if (!r.good() || snap > 1u || count > max_npc_relation_entries)
        return std::unexpected("Malformed COMMUNITY_RELATIONS header");
    CommunityRelations c;
    c.is_snapshot = snap != 0u;
    c.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        auto from = std::string(r.string());
        auto to = std::string(r.string());
        auto val = r.s32();
        if (!r.good() || !valid_npc_text(from, max_npc_text_len, false) || !valid_npc_text(to, max_npc_text_len, false))
            return std::unexpected("Malformed COMMUNITY_RELATIONS entry");
        c.entries.push_back({std::move(from), std::move(to), val});
    }
    if (!r.finished())
        return std::unexpected("Trailing bytes in COMMUNITY_RELATIONS");
    return c;
}

inline std::expected<WireBytes, const char*> encode_npc_community_change(const NpcCommunityChange& c)
{
    if (!is_leasable_id(c.npc_id) || !valid_npc_text(c.community, max_npc_text_len, false))
        return std::unexpected("Invalid NPC_COMMUNITY_CHANGE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::NPC_COMMUNITY_CHANGE));
    w.u16(c.npc_id);
    w.string(c.community);
    if (!w.good())
        return std::unexpected("NPC_COMMUNITY_CHANGE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<NpcCommunityChange, const char*> decode_npc_community_change(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::NPC_COMMUNITY_CHANGE))
        return std::unexpected("Expected NPC_COMMUNITY_CHANGE");
    NpcCommunityChange c{r.u16(), std::string(r.string())};
    if (!r.finished() || !is_leasable_id(c.npc_id) || !valid_npc_text(c.community, max_npc_text_len, false))
        return std::unexpected("Malformed NPC_COMMUNITY_CHANGE");
    return c;
}

inline std::expected<WireBytes, const char*> encode_peer_disguise(MessageType type, const PeerDisguise& d)
{
    if ((type != MessageType::PEER_DISGUISE && type != MessageType::DISGUISE_MIRROR) ||
        !d.player_id || !valid_npc_text(d.community, max_npc_text_len, !d.active))
        return std::unexpected("Invalid PEER_DISGUISE/DISGUISE_MIRROR");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(type));
    w.u64(d.player_id);
    w.u8(d.active ? 1u : 0u);
    w.string(d.community);
    if (!w.good())
        return std::unexpected("Disguise message exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerDisguise, const char*> decode_peer_disguise(
    MessageType expected, std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(expected))
        return std::unexpected("Unexpected disguise message type");
    PeerDisguise d;
    d.player_id = r.u64();
    const auto active = r.u8();
    d.community = std::string(r.string());
    if (!r.finished() || !d.player_id || active > 1u ||
        !valid_npc_text(d.community, max_npc_text_len, active == 0u))
        return std::unexpected("Malformed disguise message");
    d.active = active != 0u;
    return d;
}

inline std::expected<WireBytes, const char*> encode_disguise_expose(const DisguiseExpose& e)
{
    if (!e.target_player_id || !is_leasable_id(e.spotter_npc_id))
        return std::unexpected("Invalid DISGUISE_EXPOSE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::DISGUISE_EXPOSE));
    w.u64(e.target_player_id);
    w.u16(e.spotter_npc_id);
    if (!w.good())
        return std::unexpected("DISGUISE_EXPOSE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<DisguiseExpose, const char*> decode_disguise_expose(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::DISGUISE_EXPOSE))
        return std::unexpected("Expected DISGUISE_EXPOSE");
    DisguiseExpose e{r.u64(), r.u16()};
    if (!r.finished() || !e.target_player_id || !is_leasable_id(e.spotter_npc_id))
        return std::unexpected("Malformed DISGUISE_EXPOSE");
    return e;
}

inline std::expected<WireBytes, const char*> encode_peer_faction_change(const PeerFactionChange& f)
{
    if (!f.player_id || !valid_npc_text(f.faction, max_npc_text_len, false))
        return std::unexpected("Invalid PEER_FACTION_CHANGE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_FACTION_CHANGE));
    w.u64(f.player_id);
    w.string(f.faction);
    if (!w.good())
        return std::unexpected("PEER_FACTION_CHANGE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerFactionChange, const char*> decode_peer_faction_change(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_FACTION_CHANGE))
        return std::unexpected("Expected PEER_FACTION_CHANGE");
    PeerFactionChange f{r.u64(), std::string(r.string())};
    if (!r.finished() || !f.player_id || !valid_npc_text(f.faction, max_npc_text_len, false))
        return std::unexpected("Malformed PEER_FACTION_CHANGE");
    return f;
}

inline std::expected<WireBytes, const char*> encode_tele_event(const TeleEvent& t)
{
    if (!is_leasable_id(t.caster_id) || !is_leasable_id(t.object_id) ||
        !valid_npc_vec3(t.pos) || !valid_npc_vec3(t.vel))
        return std::unexpected("Invalid TELE_GRAB/TELE_RELEASE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(t.released ? MessageType::TELE_RELEASE : MessageType::TELE_GRAB));
    w.u16(t.caster_id);
    w.u16(t.object_id);
    w.f32(t.pos.x); w.f32(t.pos.y); w.f32(t.pos.z);
    w.f32(t.vel.x); w.f32(t.vel.y); w.f32(t.vel.z);
    if (!w.good())
        return std::unexpected("TELE event exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<TeleEvent, const char*> decode_tele_event(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    const auto type = static_cast<MessageType>(r.u8());
    if (type != MessageType::TELE_GRAB && type != MessageType::TELE_RELEASE)
        return std::unexpected("Expected TELE_GRAB or TELE_RELEASE");
    TeleEvent t;
    t.released = (type == MessageType::TELE_RELEASE);
    t.caster_id = r.u16();
    t.object_id = r.u16();
    t.pos = {r.f32(), r.f32(), r.f32()};
    t.vel = {r.f32(), r.f32(), r.f32()};
    if (!r.finished() || !is_leasable_id(t.caster_id) || !is_leasable_id(t.object_id) ||
        !valid_npc_vec3(t.pos) || !valid_npc_vec3(t.vel))
        return std::unexpected("Malformed TELE event");
    return t;
}

class TelekinesisBook
{
public:
    bool try_grab(std::uint16_t caster_id, std::uint16_t object_id)
    {
        if (!is_leasable_id(caster_id) || !is_leasable_id(object_id))
            return false;
        const auto [it, inserted] = owners_.emplace(object_id, caster_id);
        return inserted;
    }

    bool release(std::uint16_t caster_id, std::uint16_t object_id)
    {
        const auto it = owners_.find(object_id);
        if (it == owners_.end() || it->second != caster_id)
            return false;
        owners_.erase(it);
        return true;
    }

    std::vector<std::uint16_t> release_for_caster(std::uint16_t caster_id)
    {
        std::vector<std::uint16_t> released;
        for (auto it = owners_.begin(); it != owners_.end();)
        {
            if (it->second == caster_id)
            {
                released.push_back(it->first);
                it = owners_.erase(it);
            }
            else
            {
                ++it;
            }
        }
        std::sort(released.begin(), released.end());
        return released;
    }

    std::optional<std::uint16_t> release_object(std::uint16_t object_id)
    {
        const auto it = owners_.find(object_id);
        if (it == owners_.end())
            return std::nullopt;
        const std::uint16_t caster_id = it->second;
        owners_.erase(it);
        return caster_id;
    }

    std::optional<std::uint16_t> owner(std::uint16_t object_id) const
    {
        const auto it = owners_.find(object_id);
        return it == owners_.end() ? std::nullopt : std::optional<std::uint16_t>{it->second};
    }

    bool empty() const { return owners_.empty(); }
    void clear() { owners_.clear(); }

private:
    std::unordered_map<std::uint16_t, std::uint16_t> owners_; // object_id -> caster_id
};

class DisguiseBook
{
public:
    struct Entry
    {
        std::string base_faction;
        std::string disguise_community;
        bool active = false;
        bool exposed = false;
    };

    void set_faction(std::uint64_t player_id, std::string_view faction)
    {
        if (!player_id || !valid_npc_text(faction, max_npc_text_len, false))
            return;
        auto& e = entries_[player_id];
        e.base_faction = std::string(faction);
        e.disguise_community.clear();
        e.active = false;
        e.exposed = false;
    }

    void seed_base_faction(std::uint64_t player_id, std::string_view faction)
    {
        if (!player_id || !valid_npc_text(faction, max_npc_text_len, false))
            return;
        entries_[player_id].base_faction = std::string(faction);
    }

    bool set_disguise(std::uint64_t player_id, bool active, std::string_view community)
    {
        if (!player_id || !valid_npc_text(community, max_npc_text_len, !active))
            return false;
        auto& e = entries_[player_id];
        e.active = active;
        e.disguise_community = active ? std::string(community) : std::string{};
        e.exposed = false;
        return true;
    }

    // Returns true if the player was newly exposed (active disguise dropped or not yet exposed).
    bool expose(std::uint64_t target_player_id)
    {
        if (!target_player_id)
            return false;
        auto& e = entries_[target_player_id];
        const bool changed = e.active || !e.exposed;
        e.active = false;
        e.disguise_community.clear();
        e.exposed = true;
        return changed;
    }

    std::string_view effective_community(std::uint64_t player_id) const
    {
        const auto it = entries_.find(player_id);
        if (it == entries_.end())
            return {};
        if (it->second.active && !it->second.exposed && !it->second.disguise_community.empty())
            return it->second.disguise_community;
        return it->second.base_faction;
    }

    std::optional<Entry> get(std::uint64_t player_id) const
    {
        const auto it = entries_.find(player_id);
        return it == entries_.end() ? std::nullopt : std::optional<Entry>{it->second};
    }

    bool clear_peer(std::uint64_t player_id) { return entries_.erase(player_id) > 0; }
    void clear() { entries_.clear(); }

private:
    std::unordered_map<std::uint64_t, Entry> entries_;
};

class CommunityRelationBook
{
public:
    static std::string make_key(std::string_view from, std::string_view to)
    {
        std::string key;
        key.reserve(from.size() + 1 + to.size());
        key.append(from);
        key.push_back('\x1f');
        key.append(to);
        return key;
    }

    void set(std::string_view from, std::string_view to, std::int32_t value)
    {
        if (!valid_npc_text(from, max_npc_text_len, false) || !valid_npc_text(to, max_npc_text_len, false))
            return;
        values_[make_key(from, to)] = value;
    }

    void apply(const CommunityRelations& rels)
    {
        if (rels.is_snapshot)
            values_.clear();
        for (const auto& e : rels.entries)
            set(e.from, e.to, e.value);
    }

    std::optional<std::int32_t> get(std::string_view from, std::string_view to) const
    {
        const auto it = values_.find(make_key(from, to));
        return it == values_.end() ? std::nullopt : std::optional<std::int32_t>{it->second};
    }

    std::vector<CommunityRelations> snapshot_batches() const
    {
        std::vector<CommunityPairRelation> all;
        all.reserve(values_.size());
        for (const auto& [k, v] : values_)
        {
            const auto sep = k.find('\x1f');
            if (sep == std::string::npos)
                continue;
            all.push_back({k.substr(0, sep), k.substr(sep + 1), v});
        }
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b)
        {
            return a.from != b.from ? a.from < b.from : a.to < b.to;
        });
        std::vector<CommunityRelations> batches;
        if (all.empty())
            return batches;
        for (std::size_t i = 0; i < all.size(); i += max_npc_relation_entries)
        {
            CommunityRelations batch;
            batch.is_snapshot = (i == 0);
            const auto end = std::min(all.size(), i + max_npc_relation_entries);
            batch.entries.assign(all.begin() + static_cast<std::ptrdiff_t>(i),
                                 all.begin() + static_cast<std::ptrdiff_t>(end));
            batches.push_back(std::move(batch));
        }
        return batches;
    }

    void clear() { values_.clear(); }

private:
    std::unordered_map<std::string, std::int32_t> values_;
};

inline std::string preferred_actor_community_id(std::string_view community)
{
    if (community.empty())
        return {};
    if (community == "actor" || community.starts_with("actor_"))
        return std::string(community);
    std::string out;
    out.reserve(6 + community.size());
    out.append("actor_");
    out.append(community);
    return out;
}

inline bool avatar_name_safe_for_server_str(std::string_view name)
{
    return !name.empty() && name.find(":lname_") == std::string_view::npos;
}
} // namespace xrr
