#pragma once

#include "xrr_item_wire.h"
#include "xrr_trade_ledger.h"

#include <cstdint>
#include <vector>

namespace xrr
{
class HostIdLeaseBook;
class PeerIdLeasePool;

void begin_item_cut();
void reset_item_sync();

std::vector<HostItemEvent> take_host_item_events();
// false means the target ID is still being destroyed on the host and must be retried.
bool apply_host_item_intent(
    const ItemIntent& intent, HostIdLeaseBook& leases, std::uint64_t peer_id,
    std::vector<HostItemEvent>& out_replies);
bool apply_host_trade_intent(
    const ItemIntent& intent, HostIdLeaseBook& leases, std::uint64_t peer_id,
    std::uint32_t peer_money, TradeOutcome& out_outcome,
    std::vector<HostItemEvent>& out_replies);
bool inspect_host_container(
    ContainerKind kind, std::uint16_t id,
    std::uint32_t& out_money, std::uint8_t& out_flags);
void tick_host_item_holds(HostIdLeaseBook& leases);
void clear_host_item_holds_for_peer(std::uint64_t peer_id);

std::vector<ItemIntent> take_guest_item_intents();
bool capture_guest_item_row_for_parent(
    std::uint16_t item_id, std::uint16_t target_parent_id, WireBytes& out);
void move_guest_sold_item_to_npc(std::uint16_t item_id, std::uint16_t npc_id);
// false means the target ID is still draining from the guest client registry and must be retried.
bool apply_peer_item_event(const HostItemEvent& event, PeerIdLeasePool& leases);
}
