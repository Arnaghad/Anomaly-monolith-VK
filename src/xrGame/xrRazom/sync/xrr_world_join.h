#pragma once

#include "../core/xrr_wire.h"

#include <expected>
#include <string>
#include <vector>

namespace xrr
{
inline constexpr std::uint8_t load_level_transition = 0;
inline constexpr std::uint8_t load_level_save_load_detach = 1;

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
};

std::expected<WireBytes, const char*> encode_load_level(const LoadLevelTarget& target);
std::expected<LoadLevelTarget, const char*> decode_load_level(std::span<const std::uint8_t> packet);
std::expected<WireBytes, const char*> encode_world_create(const WorldCreateBundle& bundle);
std::expected<WorldCreateBundle, const char*> decode_world_create(std::span<const std::uint8_t> packet);
}
