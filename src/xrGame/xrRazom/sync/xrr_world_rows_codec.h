#pragma once

#include "xrr_world_rows.h"

namespace xrr
{
inline constexpr std::uint16_t world_rows_spawn_version = 128;

struct WorldRowsSnapshot
{
    WireBytes raw;
    std::uint32_t row_count;
    std::uint32_t crc;
};

std::expected<PackedWorldRows, const char*> pack_world_rows(std::span<const std::uint8_t> raw);
std::expected<WorldRowsSnapshot, const char*> unpack_world_rows(const PackedWorldRows& cut);

// Engine-side hooks live in a GNS-free translation unit (steamtypes.h clashes with X-Ray typedefs).
bool world_rows_capture_ready();
std::expected<PackedWorldRows, const char*> capture_world_rows();
}
