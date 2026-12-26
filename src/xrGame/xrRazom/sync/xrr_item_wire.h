#pragma once

#include "../core/xrr_wire.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <variant>

namespace xrr
{
enum class ItemIntentOp : std::uint8_t { take = 1, drop = 2, buy = 3, sell = 4, gift = 5, peer_give = 6 };

inline constexpr std::uint8_t peer_gift_ammo_box = 0x40;
inline constexpr std::size_t max_peer_gift_section_len = 127;
inline constexpr std::size_t max_peer_gift_nick_len = 64;

struct PeerGiftData
{
    std::uint64_t target_player_id = 0;
    std::string sender_nick;
    std::string section;
    float condition = 1.f;
    std::uint8_t field_mask = 0;
    std::uint16_t ammo_elapsed = 0;
    std::uint8_t ammo_type = 0;
    std::uint16_t ammo_in_box = 0;
    std::uint8_t addons_state = 0;
    std::uint8_t remaining_uses = 0;
    std::vector<std::string> upgrades;
    WireBytes se_data;
    std::string scope_section;

    bool operator==(const PeerGiftData&) const = default;
};

struct ItemIntent
{
    ItemIntentOp op = ItemIntentOp::take;
    std::uint16_t item_id = 0xffff;
    std::uint16_t container_id = 0xffff;
    WireBytes row;
    std::uint32_t request_id = 0;
    std::uint32_t price = 0;
    std::optional<PeerGiftData> gift;

    bool operator==(const ItemIntent&) const = default;
};

enum class ContainerKind : std::uint8_t { box = 0, corpse = 1, npc = 2 };

inline constexpr std::uint8_t container_ready_treasure = 0x01;
inline constexpr std::uint8_t container_ready_nonempty = 0x02;
inline constexpr std::uint8_t container_ready_denied = 0x04;
inline constexpr std::size_t max_container_trade_cfg_bytes = 64 * 1024;

struct ContainerOpen
{
    ContainerKind kind = ContainerKind::box;
    std::uint16_t id = 0xffff;

    bool operator==(const ContainerOpen&) const = default;
};

struct ContainerReady
{
    ContainerKind kind = ContainerKind::box;
    std::uint8_t flags = 0;
    std::uint16_t id = 0xffff;
    std::uint32_t money = 0;
    std::string trade_cfg;

    bool operator==(const ContainerReady&) const = default;
};

enum class MoneyTransferKind : std::uint8_t
{
    transfer_request = 1,
    trade_debit = 2,
    trade_credit = 3,
    transfer_result = 4,
};

struct MoneyTransfer
{
    std::uint32_t request_id = 0;
    std::uint64_t target_player_id = 0;
    std::uint32_t amount = 0;
    MoneyTransferKind kind = MoneyTransferKind::transfer_request;
    bool accepted = false;

    bool operator==(const MoneyTransfer&) const = default;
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

inline constexpr std::uint8_t item_state_ammo = 0x01;
inline constexpr std::uint8_t item_state_addons = 0x02;
inline constexpr std::uint8_t item_state_uses = 0x04;
inline constexpr std::uint8_t item_state_upgrades = 0x08;
inline constexpr std::uint8_t item_state_se_data = 0x10;
inline constexpr std::uint8_t item_state_scope = 0x20;
inline constexpr std::size_t max_item_scope_len = 127;
inline constexpr std::uint8_t item_state_known_mask =
    item_state_ammo | item_state_addons | item_state_uses | item_state_upgrades | item_state_se_data | item_state_scope;
inline constexpr std::uint8_t peer_gift_known_mask = item_state_known_mask | peer_gift_ammo_box;
inline constexpr std::size_t max_item_state_upgrades = 64;
inline constexpr std::size_t max_item_upgrade_len = 64;
inline constexpr std::size_t max_item_se_data_bytes = 16 * 1024;

struct ItemState
{
    std::uint16_t item_id = 0xffff;
    float condition = 1.f;
    std::uint8_t field_mask = 0;
    std::uint16_t ammo_elapsed = 0;
    std::uint8_t ammo_type = 0;
    std::uint8_t addons_state = 0;
    std::uint8_t remaining_uses = 0;
    std::vector<std::string> upgrades;
    WireBytes se_data;
    std::string scope_section;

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

std::expected<WireBytes, const char*> encode_container_open(const ContainerOpen& open);
std::expected<ContainerOpen, const char*> decode_container_open(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_container_ready(const ContainerReady& ready);
std::expected<ContainerReady, const char*> decode_container_ready(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_money_transfer(const MoneyTransfer& transfer);
std::expected<MoneyTransfer, const char*> decode_money_transfer(std::span<const std::uint8_t> packet);
}
