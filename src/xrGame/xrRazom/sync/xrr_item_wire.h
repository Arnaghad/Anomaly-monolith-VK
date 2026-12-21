#pragma once

#include "../core/xrr_wire.h"

#include <cstdint>
#include <expected>
#include <span>
#include <variant>

namespace xrr
{
enum class ItemIntentOp : std::uint8_t { take = 1, drop = 2 };

struct ItemIntent
{
    ItemIntentOp op = ItemIntentOp::take;
    std::uint16_t item_id = 0xffff;
    std::uint16_t container_id = 0xffff;
    WireBytes row;

    bool operator==(const ItemIntent&) const = default;
};

struct ItemSpawn
{
    std::uint16_t item_id = 0xffff;
    std::uint16_t parent_id = 0xffff;
    WireBytes row;

    bool operator==(const ItemSpawn&) const = default;
};

enum class ItemMoveTarget : std::uint8_t { to_peer_actor = 1, to_world = 2, to_container = 3 };

struct ItemMove
{
    std::uint16_t item_id = 0xffff;
    ItemMoveTarget target = ItemMoveTarget::to_peer_actor;
    std::uint16_t container_id = 0xffff;

    bool operator==(const ItemMove&) const = default;
};

enum class ItemRemoveCause : std::uint8_t { taken = 1, destroyed = 2, denied = 3 };

struct ItemRemove
{
    std::uint16_t item_id = 0xffff;
    ItemRemoveCause cause = ItemRemoveCause::taken;

    bool operator==(const ItemRemove&) const = default;
};

struct ItemState
{
    std::uint16_t item_id = 0xffff;
    float condition = 1.f;

    bool operator==(const ItemState&) const = default;
};

using HostItemEvent = std::variant<ItemSpawn, ItemMove, ItemRemove, ItemState>;

std::expected<WireBytes, const char*> encode_item_intent(const ItemIntent& intent);
std::expected<ItemIntent, const char*> decode_item_intent(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_item_spawn(const ItemSpawn& spawn);
std::expected<ItemSpawn, const char*> decode_item_spawn(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_item_move(const ItemMove& move);
std::expected<ItemMove, const char*> decode_item_move(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_item_remove(const ItemRemove& remove);
std::expected<ItemRemove, const char*> decode_item_remove(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_item_state(const ItemState& state);
std::expected<ItemState, const char*> decode_item_state(std::span<const std::uint8_t> packet);
}
