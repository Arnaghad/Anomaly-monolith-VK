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

struct RootSaveRow
{
    std::span<const std::uint8_t> spawn;
    std::span<const std::uint8_t> update;
};

std::expected<RootSaveRow, const char*> verify_root_save_row(std::span<const std::uint8_t> row, std::uint16_t id);
std::expected<RootSaveRow, const char*> verify_item_save_row(
    std::span<const std::uint8_t> row, std::uint16_t id, std::uint16_t expected_parent);

std::expected<PackedWorldRows, const char*> pack_world_rows(std::span<const std::uint8_t> raw);
std::expected<WorldRowsSnapshot, const char*> unpack_world_rows(const PackedWorldRows& cut);

// Engine-side hooks live in a GNS-free translation unit (steamtypes.h clashes with X-Ray typedefs).
bool world_rows_capture_ready();
std::expected<PackedWorldRows, const char*> capture_world_rows();
}
