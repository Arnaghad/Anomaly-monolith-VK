#pragma once

#include "../core/xrr_wire.h"

#include <expected>
#include <optional>

namespace xrr
{
inline constexpr std::size_t world_rows_chunk_size = 64 * 1024;
inline constexpr std::size_t max_world_rows_size = 64 * 1024 * 1024;
inline constexpr std::size_t max_packed_world_rows_size = max_world_rows_size + max_world_rows_size / 16 + 67;

struct PackedWorldRows
{
    WireBytes packed;
    std::uint32_t raw_size = 0;
    std::uint32_t packed_crc = 0;
    std::uint32_t raw_crc = 0;
};

WireBytes world_rows_begin();
WireBytes world_rows_chunk(std::uint16_t index, std::span<const std::uint8_t> bytes);
WireBytes world_rows_end(const PackedWorldRows& cut, std::uint16_t chunks);

// WORLD_ROWS rides one reliable GNS lane. A partial cut is never exposed to the engine.
class WorldRowsReceiver
{
public:
    std::expected<std::optional<PackedWorldRows>, const char*> receive(std::span<const std::uint8_t> packet);

    bool receiving() const { return receiving_; }

private:
    WireBytes packed_;
    std::uint16_t chunks_ = 0;
    bool receiving_ = false;
};
}
