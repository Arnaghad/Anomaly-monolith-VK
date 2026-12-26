#include "xrr_item_wire.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"
#include "xrr_creation_rows.h"
#include "xrr_trade_ledger.h"

#include <cmath>
#include <optional>

namespace xrr
{
namespace
{
bool is_trade_intent(ItemIntentOp op)
{
    return op == ItemIntentOp::buy || op == ItemIntentOp::sell || op == ItemIntentOp::gift;
}

bool valid_container_kind(ContainerKind kind)
{
    return kind == ContainerKind::box || kind == ContainerKind::corpse || kind == ContainerKind::npc;
}

bool valid_money_kind(MoneyTransferKind kind)
{
    return kind == MoneyTransferKind::transfer_request ||
        kind == MoneyTransferKind::trade_debit ||
        kind == MoneyTransferKind::trade_credit ||
        kind == MoneyTransferKind::transfer_result;
}

bool valid_parent_or_none(std::uint16_t id)
{
    return id == no_entity_id || is_leasable_id(id);
}

bool valid_peer_gift(const PeerGiftData& gift)
{
    if (gift.section.empty() || gift.section.size() > max_peer_gift_section_len ||
        gift.section.find('\0') != std::string::npos)
        return false;
    if (gift.sender_nick.size() > max_peer_gift_nick_len ||
        gift.sender_nick.find('\0') != std::string::npos)
        return false;
    if (!std::isfinite(gift.condition) || gift.condition < 0.f || gift.condition > 1.f ||
        (gift.field_mask & ~peer_gift_known_mask) != 0)
        return false;
    if (!(gift.field_mask & item_state_ammo) && (gift.ammo_elapsed != 0 || gift.ammo_type != 0))
        return false;
    if (!(gift.field_mask & peer_gift_ammo_box) && gift.ammo_in_box != 0)
        return false;
    if (!(gift.field_mask & item_state_addons) && gift.addons_state != 0)
        return false;
    if (!(gift.field_mask & item_state_uses) && gift.remaining_uses != 0)
        return false;
    if (bool(gift.field_mask & item_state_scope) != !gift.scope_section.empty() ||
        gift.scope_section.size() > max_item_scope_len || gift.scope_section.find('\0') != std::string::npos ||
        ((gift.field_mask & item_state_scope) && !(gift.field_mask & item_state_addons)))
        return false;
    if (gift.field_mask & item_state_upgrades)
    {
        if (gift.upgrades.size() > max_item_state_upgrades)
            return false;
        for (const auto& upg : gift.upgrades)
            if (upg.empty() || upg.size() > max_item_upgrade_len)
                return false;
    }
    else if (!gift.upgrades.empty())
        return false;
    if (gift.field_mask & item_state_se_data)
    {
        if (gift.se_data.size() > max_item_se_data_bytes)
            return false;
    }
    else if (!gift.se_data.empty())
        return false;
    return true;
}

bool valid_item_intent(const ItemIntent& intent)
{
    if (intent.op == ItemIntentOp::peer_give)
    {
        return valid_parent_or_none(intent.item_id) && intent.container_id == no_entity_id &&
            intent.row.empty() && intent.request_id == 0 && intent.price == 0 &&
            intent.gift.has_value() && valid_peer_gift(*intent.gift);
    }
    if (intent.gift.has_value())
        return false;
    if (!is_leasable_id(intent.item_id) || !valid_parent_or_none(intent.container_id))
        return false;
    if (intent.op == ItemIntentOp::take)
        return intent.row.empty() && intent.request_id == 0 && intent.price == 0;
    if (intent.op == ItemIntentOp::drop)
        return !intent.row.empty() && intent.row.size() <= max_fixture_row_size &&
            intent.request_id == 0 && intent.price == 0;
    if (intent.op == ItemIntentOp::buy)
        return is_leasable_id(intent.container_id) && intent.request_id != 0 &&
            intent.price <= max_money_transfer_amount && intent.row.empty();
    if (intent.op == ItemIntentOp::sell)
        return is_leasable_id(intent.container_id) && intent.request_id != 0 &&
            intent.price <= max_money_transfer_amount &&
            !intent.row.empty() && intent.row.size() <= max_fixture_row_size;
    if (intent.op == ItemIntentOp::gift)
        return is_leasable_id(intent.container_id) && intent.request_id != 0 &&
            intent.price == 0 && !intent.row.empty() && intent.row.size() <= max_fixture_row_size;
    return false;
}

bool valid_container_open(const ContainerOpen& open)
{
    return valid_container_kind(open.kind) && is_leasable_id(open.id);
}

bool valid_container_ready(const ContainerReady& ready)
{
    constexpr std::uint8_t known_flags =
        container_ready_treasure | container_ready_nonempty | container_ready_denied;
    if (!valid_container_kind(ready.kind) || !is_leasable_id(ready.id) || (ready.flags & ~known_flags) != 0)
        return false;
    if (ready.trade_cfg.size() > max_container_trade_cfg_bytes)
        return false;
    if (ready.kind == ContainerKind::box && (ready.money != 0 || !ready.trade_cfg.empty()))
        return false;
    if (ready.kind == ContainerKind::corpse && !ready.trade_cfg.empty())
        return false;
    return true;
}

bool valid_money_transfer(const MoneyTransfer& transfer)
{
    if (!valid_money_kind(transfer.kind) || transfer.request_id == 0 ||
        transfer.amount > max_money_transfer_amount)
        return false;
    if (transfer.kind != MoneyTransferKind::transfer_result && (transfer.accepted || transfer.amount == 0))
        return false;
    return true;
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
    if (!is_leasable_id(state.item_id) ||
        !std::isfinite(state.condition) || state.condition < 0.f || state.condition > 1.f ||
        (state.field_mask & ~item_state_known_mask) != 0)
        return false;
    if (!(state.field_mask & item_state_ammo) && (state.ammo_elapsed != 0 || state.ammo_type != 0))
        return false;
    if (!(state.field_mask & item_state_addons) && state.addons_state != 0)
        return false;
    if (!(state.field_mask & item_state_uses) && state.remaining_uses != 0)
        return false;
    if (bool(state.field_mask & item_state_scope) != !state.scope_section.empty() ||
        state.scope_section.size() > max_item_scope_len || state.scope_section.find('\0') != std::string::npos ||
        ((state.field_mask & item_state_scope) && !(state.field_mask & item_state_addons)))
        return false;
    if (state.field_mask & item_state_upgrades)
    {
        if (state.upgrades.size() > max_item_state_upgrades)
            return false;
        for (const auto& upg : state.upgrades)
            if (upg.empty() || upg.size() > max_item_upgrade_len)
                return false;
    }
    else if (!state.upgrades.empty())
        return false;
    if (state.field_mask & item_state_se_data)
    {
        if (state.se_data.size() > max_item_se_data_bytes)
            return false;
    }
    else if (!state.se_data.empty())
        return false;
    return true;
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
    if (intent.op == ItemIntentOp::peer_give)
    {
        const auto& g = *intent.gift;
        writer.u64(g.target_player_id);
        writer.string(g.sender_nick);
        writer.string(g.section);
        writer.f32(g.condition);
        writer.u8(g.field_mask);
        if (g.field_mask & item_state_ammo)
        {
            writer.u16(g.ammo_elapsed);
            writer.u8(g.ammo_type);
        }
        if (g.field_mask & peer_gift_ammo_box)
            writer.u16(g.ammo_in_box);
        if (g.field_mask & item_state_addons)
            writer.u8(g.addons_state);
        if (g.field_mask & item_state_uses)
            writer.u8(g.remaining_uses);
        if (g.field_mask & item_state_upgrades)
        {
            writer.u8(static_cast<std::uint8_t>(g.upgrades.size()));
            for (const auto& upg : g.upgrades)
                writer.string(upg);
        }
        if (g.field_mask & item_state_se_data)
        {
            writer.u16(static_cast<std::uint16_t>(g.se_data.size()));
            writer.bytes(g.se_data);
        }
        if (g.field_mask & item_state_scope)
            writer.string(g.scope_section);
        if (!writer.good())
            return std::unexpected("xrRazom ITEM_INTENT exceeds wire limit");
        return std::move(writer).take();
    }
    if (is_trade_intent(intent.op))
    {
        writer.u32(intent.request_id);
        writer.u32(intent.price);
    }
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
    if (intent.op == ItemIntentOp::peer_give)
    {
        PeerGiftData g;
        g.target_player_id = reader.u64();
        g.sender_nick = reader.string();
        g.section = reader.string();
        g.condition = reader.f32();
        g.field_mask = reader.u8();
        if (!reader.good() || (g.field_mask & ~peer_gift_known_mask) != 0)
            return std::unexpected("Invalid xrRazom ITEM_INTENT peer_give field mask");
        if (g.field_mask & item_state_ammo)
        {
            g.ammo_elapsed = reader.u16();
            g.ammo_type = reader.u8();
        }
        if (g.field_mask & peer_gift_ammo_box)
            g.ammo_in_box = reader.u16();
        if (g.field_mask & item_state_addons)
            g.addons_state = reader.u8();
        if (g.field_mask & item_state_uses)
            g.remaining_uses = reader.u8();
        if (g.field_mask & item_state_upgrades)
        {
            const auto count = reader.u8();
            if (!reader.good() || count > max_item_state_upgrades)
                return std::unexpected("Invalid xrRazom ITEM_INTENT peer_give upgrade count");
            g.upgrades.reserve(count);
            for (std::uint8_t i = 0; i < count; ++i)
            {
                const auto upg = reader.string();
                if (!reader.good() || upg.empty() || upg.size() > max_item_upgrade_len)
                    return std::unexpected("Invalid xrRazom ITEM_INTENT peer_give upgrade");
                g.upgrades.emplace_back(upg);
            }
        }
        if (g.field_mask & item_state_se_data)
        {
            const auto size = reader.u16();
            if (!reader.good() || size > max_item_se_data_bytes)
                return std::unexpected("Invalid xrRazom ITEM_INTENT peer_give se_data size");
            const auto blob = reader.bytes(size);
            g.se_data.assign(blob.begin(), blob.end());
        }
        if (g.field_mask & item_state_scope)
            g.scope_section = reader.string();
        intent.gift = std::move(g);
        if (!reader.finished() || !valid_item_intent(intent))
            return std::unexpected("Invalid xrRazom ITEM_INTENT peer_give fields");
        return intent;
    }
    if (is_trade_intent(intent.op))
    {
        intent.request_id = reader.u32();
        intent.price = reader.u32();
    }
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
    if (state.field_mask != 0)
    {
        writer.u8(state.field_mask);
        if (state.field_mask & item_state_ammo)
        {
            writer.u16(state.ammo_elapsed);
            writer.u8(state.ammo_type);
        }
        if (state.field_mask & item_state_addons)
            writer.u8(state.addons_state);
        if (state.field_mask & item_state_uses)
            writer.u8(state.remaining_uses);
        if (state.field_mask & item_state_upgrades)
        {
            writer.u8(static_cast<std::uint8_t>(state.upgrades.size()));
            for (const auto& upg : state.upgrades)
                writer.string(upg);
        }
        if (state.field_mask & item_state_se_data)
        {
            writer.u16(static_cast<std::uint16_t>(state.se_data.size()));
            writer.bytes(state.se_data);
        }
        if (state.field_mask & item_state_scope)
            writer.string(state.scope_section);
    }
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
    if (reader.good() && reader.remaining() > 0)
    {
        state.field_mask = reader.u8();
        if (state.field_mask == 0 || (state.field_mask & ~item_state_known_mask) != 0)
            return std::unexpected("Invalid xrRazom ITEM_STATE field mask");
        if (state.field_mask & item_state_ammo)
        {
            state.ammo_elapsed = reader.u16();
            state.ammo_type = reader.u8();
        }
        if (state.field_mask & item_state_addons)
            state.addons_state = reader.u8();
        if (state.field_mask & item_state_uses)
            state.remaining_uses = reader.u8();
        if (state.field_mask & item_state_upgrades)
        {
            const auto count = reader.u8();
            if (!reader.good() || count > max_item_state_upgrades)
                return std::unexpected("Invalid xrRazom ITEM_STATE upgrade count");
            state.upgrades.reserve(count);
            for (std::uint8_t i = 0; i < count; ++i)
            {
                const auto upg = reader.string();
                if (!reader.good() || upg.empty() || upg.size() > max_item_upgrade_len)
                    return std::unexpected("Invalid xrRazom ITEM_STATE upgrade");
                state.upgrades.emplace_back(upg);
            }
        }
        if (state.field_mask & item_state_se_data)
        {
            const auto size = reader.u16();
            if (!reader.good() || size > max_item_se_data_bytes)
                return std::unexpected("Invalid xrRazom ITEM_STATE se_data size");
            const auto blob = reader.bytes(size);
            state.se_data.assign(blob.begin(), blob.end());
        }
        if (state.field_mask & item_state_scope)
            state.scope_section = reader.string();
    }
    if (!reader.finished() || !valid_item_state(state))
        return std::unexpected("Invalid xrRazom ITEM_STATE packet");
    return state;
}

std::expected<WireBytes, const char*> encode_container_open(const ContainerOpen& open)
{
    if (!valid_container_open(open))
        return std::unexpected("Invalid xrRazom CONTAINER_OPEN");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::CONTAINER_OPEN));
    writer.u8(static_cast<std::uint8_t>(open.kind));
    writer.u16(open.id);
    if (!writer.good())
        return std::unexpected("xrRazom CONTAINER_OPEN exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ContainerOpen, const char*> decode_container_open(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::CONTAINER_OPEN))
        return std::unexpected("Expected an xrRazom CONTAINER_OPEN packet");
    ContainerOpen open;
    open.kind = static_cast<ContainerKind>(reader.u8());
    open.id = reader.u16();
    if (!reader.finished() || !valid_container_open(open))
        return std::unexpected("Invalid xrRazom CONTAINER_OPEN packet");
    return open;
}

std::expected<WireBytes, const char*> encode_container_ready(const ContainerReady& ready)
{
    if (!valid_container_ready(ready))
        return std::unexpected("Invalid xrRazom CONTAINER_READY");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::CONTAINER_READY));
    writer.u8(static_cast<std::uint8_t>(ready.kind));
    writer.u8(ready.flags);
    writer.u16(ready.id);
    if (ready.kind != ContainerKind::box)
        writer.u32(ready.money);
    if (ready.kind == ContainerKind::npc)
        writer.string(ready.trade_cfg);
    if (!writer.good())
        return std::unexpected("xrRazom CONTAINER_READY exceeds wire limit");
    return std::move(writer).take();
}

std::expected<ContainerReady, const char*> decode_container_ready(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::CONTAINER_READY))
        return std::unexpected("Expected an xrRazom CONTAINER_READY packet");
    ContainerReady ready;
    ready.kind = static_cast<ContainerKind>(reader.u8());
    ready.flags = reader.u8();
    ready.id = reader.u16();
    if (!valid_container_kind(ready.kind))
        return std::unexpected("Invalid xrRazom CONTAINER_READY kind");
    if (ready.kind != ContainerKind::box)
        ready.money = reader.u32();
    if (ready.kind == ContainerKind::npc)
    {
        const auto cfg = reader.string();
        if (!reader.good() || cfg.size() > max_container_trade_cfg_bytes)
            return std::unexpected("Invalid xrRazom CONTAINER_READY trade config");
        ready.trade_cfg.assign(cfg);
    }
    if (!reader.finished() || !valid_container_ready(ready))
        return std::unexpected("Invalid xrRazom CONTAINER_READY packet");
    return ready;
}

std::expected<WireBytes, const char*> encode_money_transfer(const MoneyTransfer& transfer)
{
    if (!valid_money_transfer(transfer))
        return std::unexpected("Invalid xrRazom MONEY_TRANSFER");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::MONEY_TRANSFER));
    writer.u32(transfer.request_id);
    writer.u64(transfer.target_player_id);
    writer.u32(transfer.amount);
    writer.u8(static_cast<std::uint8_t>(transfer.kind));
    writer.u8(transfer.accepted ? 1u : 0u);
    if (!writer.good())
        return std::unexpected("xrRazom MONEY_TRANSFER exceeds wire limit");
    return std::move(writer).take();
}

std::expected<MoneyTransfer, const char*> decode_money_transfer(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::MONEY_TRANSFER))
        return std::unexpected("Expected an xrRazom MONEY_TRANSFER packet");
    MoneyTransfer transfer;
    transfer.request_id = reader.u32();
    transfer.target_player_id = reader.u64();
    transfer.amount = reader.u32();
    transfer.kind = static_cast<MoneyTransferKind>(reader.u8());
    const auto accepted = reader.u8();
    if (accepted > 1u)
        return std::unexpected("Invalid xrRazom MONEY_TRANSFER accepted flag");
    transfer.accepted = accepted != 0u;
    if (!reader.finished() || !valid_money_transfer(transfer))
        return std::unexpected("Invalid xrRazom MONEY_TRANSFER packet");
    return transfer;
}
}
