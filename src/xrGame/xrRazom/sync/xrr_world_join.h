#pragma once

#include "../core/xrr_wire.h"

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace xrr
{
inline constexpr std::uint8_t load_level_transition = 0;
inline constexpr std::uint8_t load_level_save_load_detach = 1;
inline constexpr std::size_t max_world_create_mdata_size = 256 * 1024;
inline constexpr std::size_t max_save_name_size = 128;

enum class SessionResetKind : std::uint8_t
{
    level_transition = 0,
    save_load = 1,
    full_rejoin = 2,
};

struct PeerLevelRequest
{
    std::uint32_t gvid = 0;
    std::uint32_t lvid = 0;
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float yaw = 0.f;

    bool operator==(const PeerLevelRequest&) const = default;
};

struct PeerSaveRequest
{
    std::string save_name;

    bool operator==(const PeerSaveRequest&) const = default;
};

struct PeerLoadRequest
{
    std::string save_name;

    bool operator==(const PeerLoadRequest&) const = default;
};

struct HostGameSaved
{
    std::string save_name;

    bool operator==(const HostGameSaved&) const = default;
};

struct LoadLevelTarget
{
    std::string level_name;
    std::uint32_t lvid = 0;
    std::uint32_t gvid = 0;
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float yaw = 0.f;
    std::uint8_t kind = load_level_transition;
};

struct WorldCreateBundle
{
    std::vector<std::uint16_t> lease_ids;
    std::uint64_t host_game_time_ms = 0;
    float host_time_factor = 1.f;
    std::string faction;
    float join_health = 1.f;
    std::uint8_t world_modes = 0;
    WireBytes m_data;
    std::uint64_t mdata_at = 0;
    bool restore_expected = false;
};

std::expected<WireBytes, const char*> encode_load_level(const LoadLevelTarget& target);
std::expected<LoadLevelTarget, const char*> decode_load_level(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_world_create(const WorldCreateBundle& bundle);
std::expected<WorldCreateBundle, const char*> decode_world_create(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_session_reset(SessionResetKind kind);
std::expected<SessionResetKind, const char*> decode_session_reset(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_peer_level_request(const PeerLevelRequest& req);
std::expected<PeerLevelRequest, const char*> decode_peer_level_request(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_peer_quicksave_request(const PeerSaveRequest& req);
std::expected<PeerSaveRequest, const char*> decode_peer_quicksave_request(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_peer_load_last_save_request(const PeerLoadRequest& req);
std::expected<PeerLoadRequest, const char*> decode_peer_load_last_save_request(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_host_game_saved(const HostGameSaved& saved);
std::expected<HostGameSaved, const char*> decode_host_game_saved(std::span<const std::uint8_t> packet);
}
