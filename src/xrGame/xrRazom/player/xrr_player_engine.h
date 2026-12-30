#pragma once

#include "xrr_player_wire.h"

#include <cstdint>
#include <optional>
#include <string_view>

class CWeapon;

namespace xrr
{
struct ActorShots;
struct AvatarTelemetry
{
    bool spawned = false;
    bool online = false;
    std::uint16_t id = 0xffff;
    bool alive = false;
    bool third_person = false;
    float health = 1.f;
    float radiation = 0.f;
    Vec3 pos{};
    float body_yaw = 0.f;
    std::uint32_t mstate = 0;
    std::uint32_t applied = 0;
    std::string visual;
    std::string weapon;
    std::uint16_t slot = 0;
    std::uint32_t equipped_applied = 0;
    std::uint8_t weapon_state = 0xff;
    std::uint8_t weapon_reload_substate = 0;
};

// GNS-free engine helpers called from xrr_engine_session.cpp.
bool local_actor_ready();
bool local_actor_dead();
std::uint32_t current_time_delta_ms();
std::uint32_t current_local_gvid();
std::optional<ClientReady> build_local_client_ready(std::uint64_t player_id, std::string_view fallback_faction);
std::optional<PlayerState> sample_local_player_state(std::uint64_t player_id, std::uint16_t seq, bool join_seed);
std::optional<PlayerEquipped> sample_local_player_equipped(std::uint64_t player_id, const CWeapon* expected_weapon = nullptr);
std::uint16_t spawn_peer_avatar(const Vec3& pos, std::uint32_t lvid, std::uint32_t gvid,
                                std::string_view visual, std::string_view nickname,
                                std::string_view community = {});
bool apply_peer_avatar_name(std::uint16_t avatar_id, std::string_view nickname);
bool apply_peer_avatar_community(std::uint16_t avatar_id, std::string_view community);
bool sync_peer_avatar_identity(std::uint16_t avatar_id, std::uint64_t player_id,
                               std::string_view nickname, std::string_view community);
bool apply_peer_avatar_state(std::uint16_t avatar_id, const PlayerState& state);
bool apply_peer_avatar_equipped(std::uint16_t avatar_id, const PlayerEquipped& equipped);
bool peer_avatar_online(std::uint16_t avatar_id);
std::optional<Vec3> sample_live_avatar_position(std::uint16_t avatar_id);
void apply_peer_avatar_weapon_state(std::uint16_t avatar_id, const WeaponStateEdge& edge);
void apply_peer_avatar_shot(std::uint16_t avatar_id, const ActorShots& shots);
void apply_peer_avatar_death(std::uint16_t avatar_id);
void despawn_peer_avatar(std::uint16_t avatar_id);
AvatarTelemetry query_peer_avatar_telemetry(std::uint16_t avatar_id);
} // namespace xrr
