#pragma once

#include "../core/xrr_wire.h"

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace xrr
{
inline constexpr std::size_t creature_anim_parts = 5;
inline constexpr std::uint32_t invalid_creature_motion = 0xffffffffu;
inline constexpr std::size_t max_creatures_per_bulk = 64;
inline constexpr std::size_t max_creature_weapon_section = 64;
inline constexpr std::uint16_t max_creature_hit_type = 16;
inline constexpr float max_creature_hit_power = 1000.f;
inline constexpr float max_creature_hit_impulse = 100000.f;
inline constexpr float max_creature_hit_ap = 100.f;

enum class CreatureEdgeKind { online, offline, release, died };

struct CreatureVec3
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;

    bool operator==(const CreatureVec3&) const = default;
};

struct CreatureEdge
{
    CreatureEdgeKind kind;
    std::uint16_t id;
    WireBytes row;
    std::uint16_t killer_id = 0xffff;
    CreatureVec3 pos{};

    bool operator==(const CreatureEdge&) const = default;
};

struct CreatureStateSample
{
    std::uint16_t id = 0xffff;
    CreatureVec3 pos{};
    float body_yaw = 0.f;
    float body_pitch = 0.f;
    float health = 1.f;
    std::uint8_t anim_mask = 0;
    std::array<std::uint32_t, creature_anim_parts> part_motions{
        invalid_creature_motion, invalid_creature_motion, invalid_creature_motion,
        invalid_creature_motion, invalid_creature_motion,
    };
    std::array<float, creature_anim_parts> part_speeds{1.f, 1.f, 1.f, 1.f, 1.f};

    bool operator==(const CreatureStateSample&) const = default;
};

struct CreatureStateBulk
{
    std::uint16_t seq = 0;
    std::vector<CreatureStateSample> samples;

    bool operator==(const CreatureStateBulk&) const = default;
};

struct CreatureWeaponChange
{
    std::uint16_t id = 0xffff;
    std::string weapon; // empty = unarmed / holstered
    std::uint8_t slot = 0;
    std::uint8_t addons = 0;
    bool strapped = false;

    bool operator==(const CreatureWeaponChange&) const = default;
};

struct CreatureHit
{
    std::uint16_t entity_id = 0xffff; // target on PEER_NPC_HIT/ECHO; attacker on NPC_HIT_PEER
    std::uint16_t bone_id = 0xffff;
    std::uint16_t hit_type = 0;
    float power = 0.f;
    float impulse = 0.f;
    CreatureVec3 dir{0.f, 0.f, 1.f};
    CreatureVec3 pos_in_bone{};
    float armor_piercing = 0.f;
    bool aim_bullet = false;

    bool operator==(const CreatureHit&) const = default;
};

struct CreatureHitEcho
{
    CreatureHit hit;
    float health_after = 1.f;

    bool operator==(const CreatureHitEcho&) const = default;
};

std::expected<WireBytes, const char*> encode_creature_edge(const CreatureEdge& edge);
std::expected<CreatureEdge, const char*> decode_creature_edge(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_creature_state_bulk(const CreatureStateBulk& bulk);
std::expected<CreatureStateBulk, const char*> decode_creature_state_bulk(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_creature_weapon_change(const CreatureWeaponChange& change);
std::expected<CreatureWeaponChange, const char*> decode_creature_weapon_change(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_peer_npc_hit(const CreatureHit& hit);
std::expected<CreatureHit, const char*> decode_peer_npc_hit(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_peer_npc_hit_echo(const CreatureHitEcho& echo);
std::expected<CreatureHitEcho, const char*> decode_peer_npc_hit_echo(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_npc_hit_peer(const CreatureHit& hit);
std::expected<CreatureHit, const char*> decode_npc_hit_peer(std::span<const std::uint8_t> packet);
}
