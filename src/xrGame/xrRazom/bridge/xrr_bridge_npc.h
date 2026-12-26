#pragma once

#include <cstdint>

class CInventoryBox;
class CInventoryItem;
class CInventoryOwner;

namespace xrr
{
// A guest retries the UI entry point only after a matching reliable grant.
bool allow_npc_interaction(CInventoryOwner* partner, bool trade);
void on_guest_trade_open(CInventoryOwner* partner);
void on_guest_container_open(CInventoryOwner* partner, CInventoryBox* box);
// Returns true when the trade/gift was forwarded to the host and must not run locally.
bool intercept_guest_trade_item(
    CInventoryOwner* partner, CInventoryItem* item, bool is_buy, bool is_gift, std::uint32_t price);
}
