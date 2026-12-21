#pragma once

#include "../core/xrr_wire.h"

#include <expected>

namespace xrr
{
inline constexpr std::size_t max_fixture_row_size = 2 * (16 * 1024 + sizeof(std::uint16_t));

struct WorldFixtureDelta
{
    std::uint16_t id;
    WireBytes row; // A save row for creation, empty for removal.

    bool operator==(const WorldFixtureDelta&) const = default;
};

std::expected<WireBytes, const char*> encode_fixture_delta(const WorldFixtureDelta& delta);
std::expected<WorldFixtureDelta, const char*> decode_fixture_delta(std::span<const std::uint8_t> packet);
}
