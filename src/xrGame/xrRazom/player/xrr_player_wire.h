#pragma once

#include "../core/xrr_wire.h"
#include "../net/xrr_messages.h"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <variant>

namespace xrr
{
// Delta-mask bits matching donor xrr_ai_flags.h for PLAYER_STATE.
enum AiStateMask : std::uint16_t
{
    ai_pos           = 0x0001,
    ai_yaw           = 0x0002,
    ai_aim           = 0x0004,
    ai_health        = 0x0008,
    ai_flags         = 0x0010,
    ai_weapon_state  = 0x0100,
    player_radiation = 0x0200,
    player_lean      = 0x0400,
    player_vel       = 0x2000,
    player_phys      = 0x4000,
};

enum AiFlagBit : std::uint8_t
{
    flag_crouch    = 0x01,
    flag_aim       = 0x02,
    flag_safe      = 0x04,
    flag_mental_lo = 0x08,
    flag_mental_hi = 0x10,
    flag_strapped  = 0x20,
    flag_firing    = 0x40,
    flag_reload    = 0x80,
};

inline constexpr std::uint32_t xrr_mstate_wounded    = (std::uint32_t{1} << 31);
inline constexpr std::uint32_t xrr_mstate_seated     = (std::uint32_t{1} << 30);
inline constexpr std::uint32_t xrr_mstate_respawning = (std::uint32_t{1} << 29);

inline constexpr std::uint8_t xrr_wpn_mode_unstated  = 0xff;
inline constexpr std::uint8_t xrr_addons_unstated    = 0xff;
inline constexpr std::uint8_t xrr_light_head_torch   = 0x01;
inline constexpr std::uint8_t xrr_light_hand_light   = 0x02;
inline constexpr std::uint16_t xrr_no_item_id        = 0xffff;

inline constexpr std::uint16_t player_state_supported_mask =
    ai_pos | ai_yaw | ai_aim | ai_health | ai_flags | ai_weapon_state |
    player_radiation | player_lean | player_vel | player_phys;

inline constexpr std::uint16_t player_join_seed_mask =
    ai_pos | ai_yaw | ai_aim | ai_health | ai_flags | ai_weapon_state |
    player_radiation | player_lean | player_vel;

inline constexpr std::uint16_t player_full_tick_mask =
    ai_pos | ai_yaw | ai_aim | ai_health | ai_flags |
    player_radiation | player_lean | player_vel | player_phys;

struct Vec3
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;

    bool operator==(const Vec3&) const = default;
};

struct Quat
{
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float w = 1.f;

    bool operator==(const Quat&) const = default;
};

struct ClientReady
{
    std::uint64_t player_id = 0;
    std::string visual;
    std::string faction;
    Vec3 pos{};
    std::uint32_t lvid = 0;
    std::uint32_t gvid = 0;
    std::string weapon;
    std::uint8_t slot = 0;
    std::int32_t reputation = 0;
    std::int32_t rank = 0;

    bool operator==(const ClientReady&) const = default;
};

struct PlayerState
{
    std::uint64_t player_id = 0;
    std::uint16_t seq = 0;
    std::uint16_t mask = 0;
    Vec3 pos{};
    float body_yaw = 0.f;
    float torso_yaw = 0.f;
    float torso_pitch = 0.f;
    float health = 1.f;
    std::uint8_t flags = 0;
    std::uint8_t slot = 0;
    std::uint32_t mstate = 0;
    std::uint8_t weapon_state = 0;
    std::uint8_t weapon_substate = 0;
    float radiation = 0.f;
    float torso_roll = 0.f;
    Vec3 vel{};
    Vec3 phys_lin_vel{};
    Quat phys_quat{};
    std::uint16_t lag_ms = 0;

    bool operator==(const PlayerState&) const = default;
};

std::expected<WireBytes, const char*> encode_client_ready(const ClientReady& ready);
std::expected<ClientReady, const char*> decode_client_ready(std::span<const std::uint8_t> packet);

WireBytes encode_join_bulk_complete();
std::expected<void, const char*> decode_join_bulk_complete(std::span<const std::uint8_t> packet);

WireBytes encode_peer_live();
std::expected<void, const char*> decode_peer_live(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_player_state(const PlayerState& state);
std::expected<PlayerState, const char*> decode_player_state(std::span<const std::uint8_t> packet);

struct PlayerEquipped
{
    std::uint64_t player_id = 0;
    std::string visual;
    std::string armor;
    std::string weapon;
    std::string helmet;
    std::uint8_t active_slot = 0;
    std::uint8_t addon_state = 0;
    std::uint8_t fire_mode = xrr_wpn_mode_unstated;
    std::uint8_t gl_mode = 0;
    std::uint8_t lights = 0;
    std::uint16_t device_id = xrr_no_item_id;
    std::uint16_t weapon_item_id = xrr_no_item_id;
    std::uint16_t outfit_item_id = xrr_no_item_id;
    std::uint16_t helmet_item_id = xrr_no_item_id;
    std::uint16_t torch_item_id = xrr_no_item_id;
    std::uint16_t worn_light_id = xrr_no_item_id;

    bool operator==(const PlayerEquipped&) const = default;
};

std::expected<WireBytes, const char*> encode_player_equipped(const PlayerEquipped& equipped);
std::expected<PlayerEquipped, const char*> decode_player_equipped(std::span<const std::uint8_t> packet);

// Subset of the donor's weapon states for reload and its return to idle.
enum class WeaponEdgeState : std::uint8_t { idle = 0, reload = 7 };

struct WeaponStateEdge
{
    std::uint64_t player_id = 0;
    WeaponEdgeState state = WeaponEdgeState::idle;
    std::uint8_t reload_substate = 0;
    std::uint8_t ammo_type = 0;
    std::uint8_t ammo_elapsed = 0;
    std::uint8_t next_ammo_type = 0xff;

    bool operator==(const WeaponStateEdge&) const = default;
};

std::expected<WireBytes, const char*> encode_weapon_state_edge(const WeaponStateEdge& edge);
std::expected<WeaponStateEdge, const char*> decode_weapon_state_edge(std::span<const std::uint8_t> packet);

struct PlayerDied
{
    std::uint64_t player_id = 0;

    bool operator==(const PlayerDied&) const = default;
};
using PlayerAction = std::variant<PlayerEquipped, WeaponStateEdge, PlayerDied>;

std::expected<WireBytes, const char*> encode_player_died(std::uint64_t player_id);
std::expected<std::uint64_t, const char*> decode_player_died(std::span<const std::uint8_t> packet);

inline constexpr std::size_t max_chat_sender_bytes = 64;
inline constexpr std::size_t max_chat_text_bytes = 512;
inline constexpr std::size_t max_roster_entries = 16;

struct RosterEntry
{
    std::uint64_t player_id = 0;
    std::string nickname;
    std::string faction;
    bool is_host = false;

    bool operator==(const RosterEntry&) const = default;
};

struct PlayerRoster
{
    std::vector<RosterEntry> entries;

    bool operator==(const PlayerRoster&) const = default;
};

std::expected<WireBytes, const char*> encode_player_roster(const PlayerRoster& roster);
std::expected<PlayerRoster, const char*> decode_player_roster(std::span<const std::uint8_t> packet);

struct PlayerChat
{
    std::uint64_t player_id = 0;
    std::string sender;
    std::string text;

    bool operator==(const PlayerChat&) const = default;
};

std::expected<WireBytes, const char*> encode_player_chat(const PlayerChat& chat);
std::expected<PlayerChat, const char*> decode_player_chat(std::span<const std::uint8_t> packet);
}
