#pragma once

#include "xrr_item_wire.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>

namespace xrr
{
inline constexpr std::uint32_t max_money_transfer_amount = 100'000'000u;

struct TradeOutcome
{
    bool accepted = false;
    std::uint32_t price = 0;
    ItemRemoveCause reject_cause = ItemRemoveCause::denied;

    bool operator==(const TradeOutcome&) const = default;
};

struct MoneyOutcome
{
    bool accepted = false;
    std::uint32_t amount = 0;

    bool operator==(const MoneyOutcome&) const = default;
};

inline bool check_trade_balance(
    bool is_buy, std::uint32_t peer_money, std::uint32_t npc_money,
    bool npc_infinite_money, std::uint32_t price)
{
    if (price > max_money_transfer_amount)
        return false;
    if (is_buy)
        return peer_money >= price;
    return npc_infinite_money || npc_money >= price;
}

inline bool validate_trade_price(
    bool is_buy, std::uint32_t base_cost, float condition, std::uint32_t quoted_price)
{
    if (quoted_price > max_money_transfer_amount)
        return false;
    if (base_cost == 0u)
        return true;
    const double cond = std::isfinite(condition) ? std::clamp(double(condition), 0.0, 1.0) : 1.0;
    if (is_buy)
    {
        if (quoted_price == 0u)
            return false;
        const double floor_price = std::floor(double(base_cost) * (cond * 0.9 + 0.1) * 0.10);
        return double(quoted_price) >= floor_price;
    }
    const double ceil_price = std::ceil(double(base_cost) * 2.50);
    return double(quoted_price) <= ceil_price;
}

inline std::uint32_t clamp_money_add(std::uint32_t current, std::uint32_t add)
{
    constexpr std::uint32_t limit = 0x7fff'ffffu;
    return add > limit - current ? limit : current + add;
}

inline std::uint32_t clamp_money_sub(std::uint32_t current, std::uint32_t sub)
{
    return sub >= current ? 0u : current - sub;
}

// Bounded per-session idempotency cache keyed by (peer_id, request_id).
// Replaying a duplicate request returns the original outcome without charging again.
template <typename Outcome, std::size_t MaxEntries = 256>
class RequestLedger
{
public:
    struct Key
    {
        std::uint64_t peer_id = 0;
        std::uint32_t request_id = 0;
        bool operator==(const Key&) const = default;
    };

    struct KeyHash
    {
        std::size_t operator()(const Key& k) const noexcept
        {
            const std::uint64_t mixed = k.peer_id ^ (std::uint64_t(k.request_id) * 0x9e3779b97f4a7c15ull);
            return std::hash<std::uint64_t>{}(mixed);
        }
    };

    std::optional<Outcome> find(std::uint64_t peer_id, std::uint32_t request_id) const
    {
        if (!peer_id || !request_id)
            return std::nullopt;
        const auto it = map_.find({peer_id, request_id});
        return it == map_.end() ? std::nullopt : std::optional<Outcome>(it->second);
    }

    void record(std::uint64_t peer_id, std::uint32_t request_id, Outcome outcome)
    {
        if (!peer_id || !request_id)
            return;
        const Key key{peer_id, request_id};
        if (const auto it = map_.find(key); it != map_.end())
        {
            it->second = outcome;
            return;
        }
        while (order_.size() >= MaxEntries)
        {
            map_.erase(order_.front());
            order_.pop_front();
        }
        order_.push_back(key);
        map_.emplace(key, outcome);
    }

    void clear_peer(std::uint64_t peer_id)
    {
        if (!peer_id)
            return;
        std::erase_if(map_, [peer_id](const auto& kv) { return kv.first.peer_id == peer_id; });
        std::erase_if(order_, [peer_id](const Key& k) { return k.peer_id == peer_id; });
    }

    void clear()
    {
        map_.clear();
        order_.clear();
    }

    std::size_t size() const { return map_.size(); }

private:
    std::unordered_map<Key, Outcome, KeyHash> map_;
    std::deque<Key> order_;
};

using TradeRequestLedger = RequestLedger<TradeOutcome>;
using MoneyRequestLedger = RequestLedger<MoneyOutcome>;
}
