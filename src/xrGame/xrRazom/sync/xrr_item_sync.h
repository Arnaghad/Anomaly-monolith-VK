#pragma once

#include "xrr_item_wire.h"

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
void tick_host_item_holds(HostIdLeaseBook& leases);
void clear_host_item_holds_for_peer(std::uint64_t peer_id);

std::vector<ItemIntent> take_guest_item_intents();
// false means the target ID is still draining from the guest client registry and must be retried.
bool apply_peer_item_event(const HostItemEvent& event, PeerIdLeasePool& leases);
}
