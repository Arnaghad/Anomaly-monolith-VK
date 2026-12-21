#include "xrr_item_wire.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"
#include "xrr_creation_rows.h"

#include <cmath>

namespace xrr
{
namespace
{
bool valid_parent_or_none(std::uint16_t id)
{
    return id == no_entity_id || is_leasable_id(id);
}

bool valid_item_intent(const ItemIntent& intent)
{
    if (!is_leasable_id(intent.item_id) || !valid_parent_or_none(intent.container_id))
        return false;
    if (intent.op == ItemIntentOp::take)
        return intent.row.empty();
    if (intent.op == ItemIntentOp::drop)
        return !intent.row.empty() && intent.row.size() <= max_fixture_row_size;
    return false;
}

bool valid_item_spawn(const ItemSpawn& spawn)
{
    return is_leasable_id(spawn.item_id) && valid_parent_or_none(spawn.parent_id) &&
        !spawn.row.empty() && spawn.row.size() <= max_fixture_row_size;
}

bool valid_item_move(const ItemMove& move)
{
    if (!is_leasable_id(move.item_id))
        return false;
    if (move.target == ItemMoveTarget::to_peer_actor || move.target == ItemMoveTarget::to_world)
        return move.container_id == no_entity_id;
    if (move.target == ItemMoveTarget::to_container)
        return is_leasable_id(move.container_id);
    return false;
}

bool valid_item_remove(const ItemRemove& remove)
{
    return is_leasable_id(remove.item_id) &&
        (remove.cause == ItemRemoveCause::taken ||
         remove.cause == ItemRemoveCause::destroyed ||
         remove.cause == ItemRemoveCause::denied);
}

bool valid_item_state(const ItemState& state)
{
    return is_leasable_id(state.item_id) &&
        std::isfinite(state.condition) && state.condition >= 0.f && state.condition <= 1.f;
}
}

std::expected<WireBytes, const char*> encode_item_intent(const ItemIntent& intent)
{
    if (!valid_item_intent(intent))
        return std::unexpected("Invalid xrRazom ITEM_INTENT");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ITEM_INTENT));
    writer.u8(static_cast<std::uint8_t>(intent.op));
    writer.u16(intent.item_id);
    writer.u16(intent.container_id);
    writer.bytes(intent.row);
    if (!writer.good())
        return std::unexpected("xrRazom ITEM_INTENT exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ItemIntent, const char*> decode_item_intent(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ITEM_INTENT))
        return std::unexpected("Expected an xrRazom ITEM_INTENT packet");
    ItemIntent intent;
    intent.op = static_cast<ItemIntentOp>(reader.u8());
    intent.item_id = reader.u16();
    intent.container_id = reader.u16();
    if (!reader.good() || reader.remaining() > max_fixture_row_size)
        return std::unexpected("Invalid xrRazom ITEM_INTENT packet");
    const auto row = reader.bytes(reader.remaining());
    intent.row.assign(row.begin(), row.end());
    if (!reader.finished() || !valid_item_intent(intent))
        return std::unexpected("Invalid xrRazom ITEM_INTENT fields");
    return intent;
}

std::expected<WireBytes, const char*> encode_item_spawn(const ItemSpawn& spawn)
{
    if (!valid_item_spawn(spawn))
        return std::unexpected("Invalid xrRazom ITEM_SPAWN");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ITEM_SPAWN));
    writer.u16(spawn.item_id);
    writer.u16(spawn.parent_id);
    writer.bytes(spawn.row);
    if (!writer.good())
        return std::unexpected("xrRazom ITEM_SPAWN exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ItemSpawn, const char*> decode_item_spawn(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ITEM_SPAWN))
        return std::unexpected("Expected an xrRazom ITEM_SPAWN packet");
    ItemSpawn spawn;
    spawn.item_id = reader.u16();
    spawn.parent_id = reader.u16();
    if (!reader.good() || reader.remaining() == 0 || reader.remaining() > max_fixture_row_size)
        return std::unexpected("Invalid xrRazom ITEM_SPAWN packet");
    const auto row = reader.bytes(reader.remaining());
    spawn.row.assign(row.begin(), row.end());
    if (!reader.finished() || !valid_item_spawn(spawn))
        return std::unexpected("Invalid xrRazom ITEM_SPAWN fields");
    return spawn;
}

std::expected<WireBytes, const char*> encode_item_move(const ItemMove& move)
{
    if (!valid_item_move(move))
        return std::unexpected("Invalid xrRazom ITEM_MOVE");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ITEM_MOVE));
    writer.u16(move.item_id);
    writer.u8(static_cast<std::uint8_t>(move.target));
    writer.u16(move.container_id);
    if (!writer.good())
        return std::unexpected("xrRazom ITEM_MOVE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ItemMove, const char*> decode_item_move(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ITEM_MOVE))
        return std::unexpected("Expected an xrRazom ITEM_MOVE packet");
    ItemMove move;
    move.item_id = reader.u16();
    move.target = static_cast<ItemMoveTarget>(reader.u8());
    move.container_id = reader.u16();
    if (!reader.finished() || !valid_item_move(move))
        return std::unexpected("Invalid xrRazom ITEM_MOVE packet");
    return move;
}

std::expected<WireBytes, const char*> encode_item_remove(const ItemRemove& remove)
{
    if (!valid_item_remove(remove))
        return std::unexpected("Invalid xrRazom ITEM_REMOVE");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ITEM_REMOVE));
    writer.u16(remove.item_id);
    writer.u8(static_cast<std::uint8_t>(remove.cause));
    if (!writer.good())
        return std::unexpected("xrRazom ITEM_REMOVE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ItemRemove, const char*> decode_item_remove(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ITEM_REMOVE))
        return std::unexpected("Expected an xrRazom ITEM_REMOVE packet");
    ItemRemove remove;
    remove.item_id = reader.u16();
    remove.cause = static_cast<ItemRemoveCause>(reader.u8());
    if (!reader.finished() || !valid_item_remove(remove))
        return std::unexpected("Invalid xrRazom ITEM_REMOVE packet");
    return remove;
}

std::expected<WireBytes, const char*> encode_item_state(const ItemState& state)
{
    if (!valid_item_state(state))
        return std::unexpected("Invalid xrRazom ITEM_STATE");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ITEM_STATE));
    writer.u16(state.item_id);
    writer.f32(state.condition);
    if (!writer.good())
        return std::unexpected("xrRazom ITEM_STATE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ItemState, const char*> decode_item_state(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ITEM_STATE))
        return std::unexpected("Expected an xrRazom ITEM_STATE packet");
    ItemState state;
    state.item_id = reader.u16();
    state.condition = reader.f32();
    if (!reader.finished() || !valid_item_state(state))
        return std::unexpected("Invalid xrRazom ITEM_STATE packet");
    return state;
}
}
