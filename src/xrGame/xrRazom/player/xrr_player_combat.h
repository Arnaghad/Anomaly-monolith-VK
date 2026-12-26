#pragma once

#include "../core/xrr_wire.h"
#include "../net/xrr_messages.h"
#include "xrr_player_wire.h"

#include <cmath>
#include <cstdint>
#include <deque>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_combat_section_len = 64;
inline constexpr std::size_t max_camp_level_name_len = 64;
inline constexpr std::uint32_t default_bleedout_ms = 30'000u;
inline constexpr std::uint32_t default_respawn_wait_ms = 30'000u;
inline constexpr std::uint32_t respawn_grace_ms = 2'500u;
inline constexpr std::uint32_t default_rescue_hold_ms = 2'500u;
inline constexpr float max_peer_hit_damage = 10.f;
inline constexpr float max_peer_hit_impulse = 500.f;
inline constexpr float max_peer_push_impulse = 50.f;
inline constexpr float max_grenade_force = 200.f;

inline bool valid_combat_vec3(const Vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool valid_combat_text(std::string_view s, std::size_t max_len, bool allow_empty)
{
    return (allow_empty || !s.empty()) && s.size() <= max_len && s.find('\0') == std::string_view::npos;
}

struct ActorShots
{
    std::uint64_t player_id = 0;
    std::uint16_t seq = 0;
    std::uint8_t shell_count = 1;
    Vec3 origin{};
    Vec3 dir{};
    std::string weapon_section;

    bool operator==(const ActorShots&) const = default;
};

struct PlayerGrenadeThrow
{
    std::uint64_t player_id = 0;
    std::uint32_t event_id = 0;
    std::string section;
    Vec3 origin{};
    Vec3 dir{};
    float force = 0.f;

    bool operator==(const PlayerGrenadeThrow&) const = default;
};

struct PeerActorHit
{
    std::uint64_t attacker_id = 0;
    std::uint64_t victim_id = 0;
    std::uint32_t event_id = 0;
    float damage = 0.f;
    std::uint8_t hit_type = 0;
    float impulse = 0.f;
    Vec3 dir{};
    std::uint16_t bone = 0xffff;

    bool operator==(const PeerActorHit&) const = default;
};

struct PeerAnim
{
    std::uint64_t player_id = 0;
    std::string gesture;
    std::string item_section;

    bool operator==(const PeerAnim&) const = default;
};

enum class GestureEdge : std::uint8_t { enter = 0, confirm = 1, exit = 2 };

inline std::string encode_phased_gesture_tag(std::string_view base, GestureEdge edge)
{
    const char* prefix = edge == GestureEdge::confirm ? "p!:"
                       : (edge == GestureEdge::exit ? "p-:" : "p+:");
    return std::string(prefix) + std::string(base);
}

inline bool decode_phased_gesture_tag(std::string_view gesture, GestureEdge& out_edge, std::string_view& out_base)
{
    if (gesture.size() <= 3 || gesture[0] != 'p' || gesture[2] != ':')
        return false;
    if (gesture[1] == '+') out_edge = GestureEdge::enter;
    else if (gesture[1] == '!') out_edge = GestureEdge::confirm;
    else if (gesture[1] == '-') out_edge = GestureEdge::exit;
    else return false;
    out_base = gesture.substr(3);
    return !out_base.empty();
}

struct PeerPush
{
    std::uint64_t pusher_id = 0;
    std::uint64_t target_id = 0;
    Vec3 dir{};
    float impulse = 0.f;

    bool operator==(const PeerPush&) const = default;
};

enum class PlayerLifeState : std::uint8_t
{
    alive = 0,
    downed = 1,
    respawning = 2,
    wiped = 3,
};

enum class RespawnDestKind : std::uint8_t
{
    camp = 0,
    level_entry = 1,
    fallback = 2,
};

enum class WoundedSub : std::uint8_t
{
    enter = 0,
    exit = 1,
    rescue_request = 2,
    rescue_result = 3,
    script_rescue = 4,
    finish_off = 5,
    respawn_wait = 6,
    respawn_execute = 7,
    squad_wipe = 8,
    camp_set_request = 9,
    camp_sync = 10,
};

enum class WoundedCause : std::uint8_t
{
    threshold = 0,
    lethal_clamp = 1,
};

enum class WoundedExitReason : std::uint8_t
{
    rescued = 0,
    self = 1,
    bleedout = 2,
    disconnected = 3,
    killed = 4,
};

inline constexpr std::size_t max_rescuer_name_len = 120;

struct WoundedStateEvent
{
    WoundedSub sub = WoundedSub::enter;
    std::uint64_t target_id = 0;
    std::uint64_t actor_id = 0; // rescuer for rescue_request / rescue_result / rescued exit, setter for camp_set_request / camp_sync
    WoundedCause cause = WoundedCause::threshold;
    WoundedExitReason exit_reason = WoundedExitReason::rescued;
    bool granted = false;
    std::uint32_t bleedout_ms = default_bleedout_ms;
    std::string medkit_section;
    RespawnDestKind dest_kind = RespawnDestKind::fallback;
    std::uint32_t respawn_ms = default_respawn_wait_ms;
    std::uint16_t campfire_id = 0xffffu;
    std::uint32_t gvid = 0;
    std::uint32_t lvid = 0;
    Vec3 pos{};
    float yaw = 0.f;
    std::string level_name;
    std::string rescuer_name;

    bool operator==(const WoundedStateEvent&) const = default;
};

// Bounded deduplication window keyed by (sender_id, event_id).
template <std::size_t MaxEntries = 256>
class EventDedupeWindow
{
public:
    bool claim(std::uint64_t sender_id, std::uint32_t event_id)
    {
        if (!sender_id || !event_id)
            return false;
        const std::string key = std::to_string(sender_id) + ':' + std::to_string(event_id);
        if (seen_.contains(key))
            return false;
        while (order_.size() >= MaxEntries)
        {
            seen_.erase(order_.front());
            order_.pop_front();
        }
        seen_.insert(key);
        order_.push_back(key);
        return true;
    }

    void clear_sender(std::uint64_t sender_id)
    {
        if (!sender_id)
            return;
        const std::string prefix = std::to_string(sender_id) + ':';
        std::erase_if(seen_, [&](const std::string& k) { return k.starts_with(prefix); });
        std::erase_if(order_, [&](const std::string& k) { return k.starts_with(prefix); });
    }

    void clear()
    {
        seen_.clear();
        order_.clear();
    }

private:
    std::unordered_set<std::string> seen_;
    std::deque<std::string> order_;
};

// Host-authoritative arbiter guaranteeing:
// - at most ONE rescuer is granted per downed cycle (so simultaneous rescuers consume 1 medkit total);
// - at most ONE bleedout death is emitted per downed cycle.
class RescueArbiter
{
public:
    struct DownedEntry
    {
        std::uint64_t target_id = 0;
        std::uint32_t bleedout_ms_left = default_bleedout_ms;
        std::uint64_t rescue_granted_to = 0;
        bool death_reported = false;
    };

    bool enter_downed(std::uint64_t target_id, std::uint32_t bleedout_ms = default_bleedout_ms)
    {
        if (!target_id || bleedout_ms == 0)
            return false;
        auto& entry = entries_[target_id];
        if (entry.target_id == target_id && !entry.death_reported)
            return false; // already downed
        entry = DownedEntry{target_id, bleedout_ms, 0, false};
        return true;
    }

    bool request_rescue(std::uint64_t target_id, std::uint64_t rescuer_id, std::string_view medkit_section)
    {
        if (!target_id || !rescuer_id || target_id == rescuer_id ||
            !valid_combat_text(medkit_section, max_combat_section_len, true))
            return false;
        const auto it = entries_.find(target_id);
        if (it == entries_.end() || it->second.death_reported || it->second.rescue_granted_to != 0)
            return false;
        it->second.rescue_granted_to = rescuer_id;
        return true;
    }

    bool exit_downed(std::uint64_t target_id)
    {
        return entries_.erase(target_id) != 0;
    }

    std::vector<std::uint64_t> tick(std::uint32_t dt_ms)
    {
        std::vector<std::uint64_t> expired;
        for (auto it = entries_.begin(); it != entries_.end();)
        {
            auto& e = it->second;
            if (e.rescue_granted_to != 0 || e.death_reported)
            {
                ++it;
                continue;
            }
            if (dt_ms >= e.bleedout_ms_left)
            {
                e.bleedout_ms_left = 0;
                e.death_reported = true;
                expired.push_back(e.target_id);
                ++it;
            }
            else
            {
                e.bleedout_ms_left -= dt_ms;
                ++it;
            }
        }
        return expired;
    }

    std::optional<DownedEntry> get(std::uint64_t target_id) const
    {
        const auto it = entries_.find(target_id);
        return it == entries_.end() ? std::nullopt : std::optional<DownedEntry>(it->second);
    }

    void clear_peer(std::uint64_t peer_id)
    {
        entries_.erase(peer_id);
        for (auto& [id, e] : entries_)
        {
            if (e.rescue_granted_to == peer_id)
                e.rescue_granted_to = 0;
        }
    }

    void clear() { entries_.clear(); }

private:
    std::unordered_map<std::uint64_t, DownedEntry> entries_;
};

// Host-authoritative squad life cycle arbiter:
// alive -> downed (bleedout 30s, rescuable by 1 alive rescuer) -> respawning (30s) -> alive,
// or immediate squad_wipe when >=2 active players and 0 remain alive.
class SquadLifeArbiter
{
public:
    struct Entry
    {
        std::uint64_t player_id = 0;
        PlayerLifeState state = PlayerLifeState::alive;
        std::uint32_t bleedout_ms_left = default_bleedout_ms;
        std::uint32_t respawn_ms_left = default_respawn_wait_ms;
        std::uint64_t rescue_granted_to = 0;
    };

    struct TransitionResult
    {
        bool changed = false;
        bool squad_wiped = false;
    };

    struct TickResult
    {
        std::vector<std::uint64_t> entered_respawn_wait;
        std::vector<std::uint64_t> ready_to_respawn;
        bool squad_wiped = false;
    };

    PlayerLifeState state_of(std::uint64_t player_id) const
    {
        if (wiped_)
            return PlayerLifeState::wiped;
        const auto it = entries_.find(player_id);
        return it == entries_.end() ? PlayerLifeState::alive : it->second.state;
    }

    std::uint32_t respawn_ms_left(std::uint64_t player_id) const
    {
        const auto it = entries_.find(player_id);
        if (it == entries_.end() || it->second.state != PlayerLifeState::respawning)
            return 0u;
        return it->second.respawn_ms_left;
    }

    std::uint32_t bleedout_ms_left(std::uint64_t player_id) const
    {
        const auto it = entries_.find(player_id);
        if (it == entries_.end() || it->second.state != PlayerLifeState::downed)
            return 0u;
        return it->second.bleedout_ms_left;
    }

    bool is_wiped() const { return wiped_; }

    TransitionResult enter_downed(
        std::uint64_t target_id,
        std::uint32_t bleedout_ms,
        std::span<const std::uint64_t> active_squad)
    {
        if (wiped_ || !target_id || bleedout_ms == 0 || state_of(target_id) != PlayerLifeState::alive)
            return {};
        entries_[target_id] = Entry{
            .player_id = target_id,
            .state = PlayerLifeState::downed,
            .bleedout_ms_left = bleedout_ms,
            .respawn_ms_left = default_respawn_wait_ms,
            .rescue_granted_to = 0,
        };
        return {true, check_wipe(active_squad)};
    }

    bool request_rescue(std::uint64_t target_id, std::uint64_t rescuer_id, std::string_view medkit_section)
    {
        if (wiped_ || !target_id || !rescuer_id || target_id == rescuer_id ||
            !valid_combat_text(medkit_section, max_combat_section_len, true))
            return false;
        if (state_of(rescuer_id) != PlayerLifeState::alive)
            return false;
        const auto it = entries_.find(target_id);
        if (it == entries_.end() || it->second.state != PlayerLifeState::downed ||
            it->second.rescue_granted_to != 0)
            return false;
        it->second.rescue_granted_to = rescuer_id;
        return true;
    }

    bool complete_rescue(std::uint64_t target_id)
    {
        if (wiped_)
            return false;
        const auto it = entries_.find(target_id);
        if (it == entries_.end() || it->second.state != PlayerLifeState::downed)
            return false;
        entries_.erase(it);
        return true;
    }

    bool request_scripted_rescue(std::uint64_t target_id)
    {
        if (wiped_ || !target_id)
            return false;
        const auto it = entries_.find(target_id);
        if (it == entries_.end() || it->second.state != PlayerLifeState::downed ||
            it->second.rescue_granted_to != 0)
            return false;
        entries_.erase(it);
        return true;
    }

    TransitionResult force_respawn_wait(
        std::uint64_t target_id,
        std::uint32_t respawn_ms,
        std::span<const std::uint64_t> active_squad)
    {
        if (wiped_ || !target_id || respawn_ms == 0)
            return {};
        const auto st = state_of(target_id);
        if (st == PlayerLifeState::respawning || st == PlayerLifeState::wiped)
            return {};
        if (st == PlayerLifeState::downed)
        {
            if (const auto it = entries_.find(target_id);
                it != entries_.end() && it->second.rescue_granted_to != 0)
                return {};
        }
        entries_[target_id] = Entry{
            .player_id = target_id,
            .state = PlayerLifeState::respawning,
            .bleedout_ms_left = 0,
            .respawn_ms_left = respawn_ms,
            .rescue_granted_to = 0,
        };
        return {true, check_wipe(active_squad)};
    }

    TickResult tick(std::uint32_t dt_ms, std::span<const std::uint64_t> active_squad)
    {
        TickResult out;
        if (wiped_)
            return out;
        for (auto& [id, e] : entries_)
        {
            if (e.state == PlayerLifeState::downed)
            {
                if (e.rescue_granted_to != 0)
                    continue;
                if (dt_ms >= e.bleedout_ms_left)
                {
                    e.bleedout_ms_left = 0;
                    e.state = PlayerLifeState::respawning;
                    e.respawn_ms_left = default_respawn_wait_ms;
                    out.entered_respawn_wait.push_back(id);
                }
                else
                {
                    e.bleedout_ms_left -= dt_ms;
                }
            }
            else if (e.state == PlayerLifeState::respawning)
            {
                if (dt_ms >= e.respawn_ms_left)
                {
                    e.respawn_ms_left = 0;
                    out.ready_to_respawn.push_back(id);
                }
                else
                {
                    e.respawn_ms_left -= dt_ms;
                }
            }
        }
        for (const auto id : out.ready_to_respawn)
            entries_.erase(id);
        if (!out.entered_respawn_wait.empty() && check_wipe(active_squad))
        {
            out.squad_wiped = true;
            out.ready_to_respawn.clear();
        }
        return out;
    }

    bool on_peer_disconnected(std::uint64_t peer_id, std::span<const std::uint64_t> remaining_squad)
    {
        entries_.erase(peer_id);
        for (auto& [id, e] : entries_)
        {
            if (e.rescue_granted_to == peer_id)
                e.rescue_granted_to = 0;
        }
        return check_wipe(remaining_squad);
    }

    void clear()
    {
        entries_.clear();
        wiped_ = false;
    }

private:
    bool check_wipe(std::span<const std::uint64_t> active_squad)
    {
        if (wiped_ || active_squad.size() < 2)
            return false;
        std::size_t standing = 0;
        for (const std::uint64_t id : active_squad)
        {
            const auto it = entries_.find(id);
            if (it == entries_.end() || it->second.state == PlayerLifeState::alive)
                ++standing;
        }
        if (standing == 0)
        {
            wiped_ = true;
            for (auto& [id, e] : entries_)
                e.state = PlayerLifeState::wiped;
            return true;
        }
        return false;
    }

    std::unordered_map<std::uint64_t, Entry> entries_;
    bool wiped_ = false;
};

// Pure C++23 wire codecs.
inline std::expected<WireBytes, const char*> encode_actor_shots(const ActorShots& s)
{
    if (!s.player_id || s.shell_count == 0 || s.shell_count > 64 ||
        !valid_combat_vec3(s.origin) || !valid_combat_vec3(s.dir) ||
        !valid_combat_text(s.weapon_section, max_combat_section_len, true))
        return std::unexpected("Invalid ACTOR_SHOTS");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::ACTOR_SHOTS));
    w.u64(s.player_id);
    w.u16(s.seq);
    w.u8(s.shell_count);
    w.f32(s.origin.x); w.f32(s.origin.y); w.f32(s.origin.z);
    w.f32(s.dir.x); w.f32(s.dir.y); w.f32(s.dir.z);
    w.string(s.weapon_section);
    if (!w.good())
        return std::unexpected("ACTOR_SHOTS exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<ActorShots, const char*> decode_actor_shots(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::ACTOR_SHOTS))
        return std::unexpected("Expected ACTOR_SHOTS");
    ActorShots s;
    s.player_id = r.u64();
    s.seq = r.u16();
    s.shell_count = r.u8();
    s.origin = {r.f32(), r.f32(), r.f32()};
    s.dir = {r.f32(), r.f32(), r.f32()};
    s.weapon_section = std::string(r.string());
    if (!r.finished() || !s.player_id || s.shell_count == 0 || s.shell_count > 64 ||
        !valid_combat_vec3(s.origin) || !valid_combat_vec3(s.dir) ||
        !valid_combat_text(s.weapon_section, max_combat_section_len, true))
        return std::unexpected("Malformed ACTOR_SHOTS");
    return s;
}

inline std::expected<WireBytes, const char*> encode_player_grenade_throw(const PlayerGrenadeThrow& g)
{
    if (!g.player_id || !g.event_id || !valid_combat_text(g.section, max_combat_section_len, false) ||
        !valid_combat_vec3(g.origin) || !valid_combat_vec3(g.dir) ||
        !std::isfinite(g.force) || g.force < 0.f || g.force > max_grenade_force)
        return std::unexpected("Invalid PLAYER_GRENADE_THROW");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PLAYER_GRENADE_THROW));
    w.u64(g.player_id);
    w.u32(g.event_id);
    w.string(g.section);
    w.f32(g.origin.x); w.f32(g.origin.y); w.f32(g.origin.z);
    w.f32(g.dir.x); w.f32(g.dir.y); w.f32(g.dir.z);
    w.f32(g.force);
    if (!w.good())
        return std::unexpected("PLAYER_GRENADE_THROW exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PlayerGrenadeThrow, const char*> decode_player_grenade_throw(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_GRENADE_THROW))
        return std::unexpected("Expected PLAYER_GRENADE_THROW");
    PlayerGrenadeThrow g;
    g.player_id = r.u64();
    g.event_id = r.u32();
    g.section = std::string(r.string());
    g.origin = {r.f32(), r.f32(), r.f32()};
    g.dir = {r.f32(), r.f32(), r.f32()};
    g.force = r.f32();
    if (!r.finished() || !g.player_id || !g.event_id ||
        !valid_combat_text(g.section, max_combat_section_len, false) ||
        !valid_combat_vec3(g.origin) || !valid_combat_vec3(g.dir) ||
        !std::isfinite(g.force) || g.force < 0.f || g.force > max_grenade_force)
        return std::unexpected("Malformed PLAYER_GRENADE_THROW");
    return g;
}

inline std::expected<WireBytes, const char*> encode_peer_actor_hit(const PeerActorHit& h)
{
    if (!h.attacker_id || !h.victim_id || h.attacker_id == h.victim_id || !h.event_id ||
        !std::isfinite(h.damage) || h.damage <= 0.f || h.damage > max_peer_hit_damage ||
        !std::isfinite(h.impulse) || h.impulse < 0.f || h.impulse > max_peer_hit_impulse ||
        !valid_combat_vec3(h.dir))
        return std::unexpected("Invalid PEER_ACTOR_HIT");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_ACTOR_HIT));
    w.u64(h.attacker_id);
    w.u64(h.victim_id);
    w.u32(h.event_id);
    w.f32(h.damage);
    w.u8(h.hit_type);
    w.f32(h.impulse);
    w.f32(h.dir.x); w.f32(h.dir.y); w.f32(h.dir.z);
    w.u16(h.bone);
    if (!w.good())
        return std::unexpected("PEER_ACTOR_HIT exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerActorHit, const char*> decode_peer_actor_hit(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_ACTOR_HIT))
        return std::unexpected("Expected PEER_ACTOR_HIT");
    PeerActorHit h;
    h.attacker_id = r.u64();
    h.victim_id = r.u64();
    h.event_id = r.u32();
    h.damage = r.f32();
    h.hit_type = r.u8();
    h.impulse = r.f32();
    h.dir = {r.f32(), r.f32(), r.f32()};
    h.bone = r.u16();
    if (!r.finished() || !h.attacker_id || !h.victim_id || h.attacker_id == h.victim_id || !h.event_id ||
        !std::isfinite(h.damage) || h.damage <= 0.f || h.damage > max_peer_hit_damage ||
        !std::isfinite(h.impulse) || h.impulse < 0.f || h.impulse > max_peer_hit_impulse ||
        !valid_combat_vec3(h.dir))
        return std::unexpected("Malformed PEER_ACTOR_HIT");
    return h;
}

inline std::expected<WireBytes, const char*> encode_peer_anim(const PeerAnim& a)
{
    if (!a.player_id || !valid_combat_text(a.gesture, max_combat_section_len, false) ||
        !valid_combat_text(a.item_section, max_combat_section_len, true))
        return std::unexpected("Invalid PEER_ANIM");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_ANIM));
    w.u64(a.player_id);
    w.string(a.gesture);
    w.string(a.item_section);
    if (!w.good())
        return std::unexpected("PEER_ANIM exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerAnim, const char*> decode_peer_anim(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_ANIM))
        return std::unexpected("Expected PEER_ANIM");
    PeerAnim a;
    a.player_id = r.u64();
    a.gesture = std::string(r.string());
    a.item_section = std::string(r.string());
    if (!r.finished() || !a.player_id ||
        !valid_combat_text(a.gesture, max_combat_section_len, false) ||
        !valid_combat_text(a.item_section, max_combat_section_len, true))
        return std::unexpected("Malformed PEER_ANIM");
    return a;
}

inline std::expected<WireBytes, const char*> encode_peer_push(const PeerPush& p)
{
    if (!p.pusher_id || !p.target_id || p.pusher_id == p.target_id ||
        !valid_combat_vec3(p.dir) || !std::isfinite(p.impulse) ||
        p.impulse <= 0.f || p.impulse > max_peer_push_impulse)
        return std::unexpected("Invalid PEER_PUSH");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_PUSH));
    w.u64(p.pusher_id);
    w.u64(p.target_id);
    w.f32(p.dir.x); w.f32(p.dir.y); w.f32(p.dir.z);
    w.f32(p.impulse);
    if (!w.good())
        return std::unexpected("PEER_PUSH exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<PeerPush, const char*> decode_peer_push(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_PUSH))
        return std::unexpected("Expected PEER_PUSH");
    PeerPush p;
    p.pusher_id = r.u64();
    p.target_id = r.u64();
    p.dir = {r.f32(), r.f32(), r.f32()};
    p.impulse = r.f32();
    if (!r.finished() || !p.pusher_id || !p.target_id || p.pusher_id == p.target_id ||
        !valid_combat_vec3(p.dir) || !std::isfinite(p.impulse) ||
        p.impulse <= 0.f || p.impulse > max_peer_push_impulse)
        return std::unexpected("Malformed PEER_PUSH");
    return p;
}

inline bool valid_wounded_state_event(const WoundedStateEvent& e)
{
    const auto sub_v = static_cast<std::uint8_t>(e.sub);
    if (sub_v > static_cast<std::uint8_t>(WoundedSub::camp_sync))
        return false;
    if (e.sub <= WoundedSub::script_rescue)
    {
        if (static_cast<std::uint8_t>(e.cause) > static_cast<std::uint8_t>(WoundedCause::lethal_clamp) ||
            static_cast<std::uint8_t>(e.exit_reason) > static_cast<std::uint8_t>(WoundedExitReason::killed) ||
            !e.target_id || !valid_combat_text(e.medkit_section, max_combat_section_len, true) ||
            !valid_combat_text(e.rescuer_name, max_rescuer_name_len, true))
            return false;
        if ((e.sub == WoundedSub::rescue_request || e.sub == WoundedSub::rescue_result) &&
            (!e.actor_id || e.actor_id == e.target_id || !e.rescuer_name.empty()))
            return false;
        if (e.sub == WoundedSub::enter && (e.bleedout_ms == 0 || !e.rescuer_name.empty()))
            return false;
        if (e.sub == WoundedSub::script_rescue && (e.actor_id != 0 || e.rescuer_name.empty()))
            return false;
        if (e.sub == WoundedSub::exit && !e.rescuer_name.empty() &&
            (e.exit_reason != WoundedExitReason::rescued || e.actor_id != 0))
            return false;
        return true;
    }
    switch (e.sub)
    {
    case WoundedSub::finish_off:
        return e.target_id != 0;
    case WoundedSub::respawn_wait:
        return e.target_id != 0 && e.respawn_ms > 0 &&
            static_cast<std::uint8_t>(e.dest_kind) <= static_cast<std::uint8_t>(RespawnDestKind::fallback);
    case WoundedSub::respawn_execute:
        return e.target_id != 0 &&
            static_cast<std::uint8_t>(e.dest_kind) <= static_cast<std::uint8_t>(RespawnDestKind::fallback) &&
            valid_combat_vec3(e.pos) && std::isfinite(e.yaw);
    case WoundedSub::squad_wipe:
        return true;
    case WoundedSub::camp_set_request:
        return e.actor_id != 0 && e.campfire_id > 0 && e.campfire_id < 0xffffu;
    case WoundedSub::camp_sync:
        return e.campfire_id > 0 && e.campfire_id < 0xffffu &&
            valid_combat_text(e.level_name, max_camp_level_name_len, false) &&
            valid_combat_vec3(e.pos) && std::isfinite(e.yaw);
    default:
        return false;
    }
}

inline std::expected<WireBytes, const char*> encode_wounded_state(const WoundedStateEvent& e)
{
    if (!valid_wounded_state_event(e))
        return std::unexpected("Invalid WOUNDED_STATE");
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::WOUNDED_STATE));
    w.u8(static_cast<std::uint8_t>(e.sub));
    w.u64(e.target_id);
    w.u64(e.actor_id);
    if (e.sub <= WoundedSub::script_rescue)
    {
        w.u8(static_cast<std::uint8_t>(e.cause));
        w.u8(static_cast<std::uint8_t>(e.exit_reason));
        w.u8(e.granted ? 1u : 0u);
        w.u32(e.bleedout_ms);
        w.string(e.medkit_section);
        w.string(e.rescuer_name);
    }
    else
    {
        switch (e.sub)
        {
        case WoundedSub::finish_off:
        case WoundedSub::squad_wipe:
            break;
        case WoundedSub::respawn_wait:
            w.u8(static_cast<std::uint8_t>(e.dest_kind));
            w.u32(e.respawn_ms);
            break;
        case WoundedSub::respawn_execute:
            w.u8(static_cast<std::uint8_t>(e.dest_kind));
            w.u32(e.gvid);
            w.u32(e.lvid);
            w.f32(e.pos.x); w.f32(e.pos.y); w.f32(e.pos.z);
            w.f32(e.yaw);
            break;
        case WoundedSub::camp_set_request:
            w.u16(e.campfire_id);
            break;
        case WoundedSub::camp_sync:
            w.u16(e.campfire_id);
            w.string(e.level_name);
            w.u32(e.gvid);
            w.u32(e.lvid);
            w.f32(e.pos.x); w.f32(e.pos.y); w.f32(e.pos.z);
            w.f32(e.yaw);
            break;
        default:
            return std::unexpected("Invalid WOUNDED_STATE sub");
        }
    }
    if (!w.good())
        return std::unexpected("WOUNDED_STATE exceeds wire limit");
    return std::move(w).take();
}

inline std::expected<WoundedStateEvent, const char*> decode_wounded_state(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::WOUNDED_STATE))
        return std::unexpected("Expected WOUNDED_STATE");
    WoundedStateEvent e;
    const auto sub_v = r.u8();
    if (sub_v > static_cast<std::uint8_t>(WoundedSub::camp_sync))
        return std::unexpected("Invalid WOUNDED_STATE sub");
    e.sub = static_cast<WoundedSub>(sub_v);
    e.target_id = r.u64();
    e.actor_id = r.u64();
    if (e.sub <= WoundedSub::script_rescue)
    {
        e.cause = static_cast<WoundedCause>(r.u8());
        e.exit_reason = static_cast<WoundedExitReason>(r.u8());
        const auto granted = r.u8();
        e.bleedout_ms = r.u32();
        e.medkit_section = std::string(r.string());
        e.rescuer_name = std::string(r.string());
        if (granted > 1u || !r.finished())
            return std::unexpected("Malformed WOUNDED_STATE");
        e.granted = granted != 0u;
    }
    else
    {
        switch (e.sub)
        {
        case WoundedSub::finish_off:
        case WoundedSub::squad_wipe:
            break;
        case WoundedSub::respawn_wait:
            e.dest_kind = static_cast<RespawnDestKind>(r.u8());
            e.respawn_ms = r.u32();
            break;
        case WoundedSub::respawn_execute:
            e.dest_kind = static_cast<RespawnDestKind>(r.u8());
            e.gvid = r.u32();
            e.lvid = r.u32();
            e.pos = {r.f32(), r.f32(), r.f32()};
            e.yaw = r.f32();
            break;
        case WoundedSub::camp_set_request:
            e.campfire_id = r.u16();
            break;
        case WoundedSub::camp_sync:
            e.campfire_id = r.u16();
            e.level_name = std::string(r.string());
            e.gvid = r.u32();
            e.lvid = r.u32();
            e.pos = {r.f32(), r.f32(), r.f32()};
            e.yaw = r.f32();
            break;
        default:
            return std::unexpected("Invalid WOUNDED_STATE sub");
        }
        if (!r.finished())
            return std::unexpected("Malformed WOUNDED_STATE");
    }
    if (!valid_wounded_state_event(e))
        return std::unexpected("Invalid WOUNDED_STATE fields");
    return e;
}
} // namespace xrr
