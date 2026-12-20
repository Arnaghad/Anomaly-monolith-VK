#pragma once

#include "xrr_player_wire.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace xrr
{
struct AvatarTelemetry
{
    bool spawned = false;
    bool online = false;
    std::uint16_t id = 0xffff;
    bool alive = false;
    bool third_person = false;
    Vec3 pos{};
    float body_yaw = 0.f;
    std::uint32_t mstate = 0;
    std::uint32_t applied = 0;
};

// GNS-free engine helpers called from xrr_engine_session.cpp.
bool local_actor_ready();
std::uint32_t current_time_delta_ms();
std::uint32_t current_local_gvid();
std::optional<ClientReady> build_local_client_ready(std::uint64_t player_id, std::string_view fallback_faction);
std::optional<PlayerState> sample_local_player_state(std::uint64_t player_id, std::uint16_t seq, bool join_seed);
std::uint16_t spawn_peer_avatar(const Vec3& pos, std::uint32_t lvid, std::uint32_t gvid,
                                std::string_view visual, std::string_view nickname);
bool apply_peer_avatar_state(std::uint16_t avatar_id, const PlayerState& state);
void despawn_peer_avatar(std::uint16_t avatar_id);
AvatarTelemetry query_peer_avatar_telemetry(std::uint16_t avatar_id);
} // namespace xrr
