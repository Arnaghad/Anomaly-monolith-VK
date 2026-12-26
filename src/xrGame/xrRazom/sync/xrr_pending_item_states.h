#pragma once

#include "xrr_item_wire.h"

#include <unordered_map>
#include <utility>

namespace xrr
{
// A condition-only update can overtake the client spawn of a full snapshot.
// Coalesce per ID without losing fields omitted by the newer packet.
class PendingItemStates
{
    struct Entry
    {
        ItemState state;
        unsigned frames = 120;
    };
    std::unordered_map<std::uint16_t, Entry> pending_;

public:
    void clear() { pending_.clear(); }
    void erase(std::uint16_t id) { pending_.erase(id); }

    void push(const ItemState& update)
    {
        auto& current = pending_[update.item_id].state;
        current.item_id = update.item_id;
        current.condition = update.condition;
        if (update.field_mask & item_state_ammo)
        {
            current.ammo_type = update.ammo_type;
            current.ammo_elapsed = update.ammo_elapsed;
        }
        if (update.field_mask & item_state_addons)
        {
            current.addons_state = update.addons_state;
            current.scope_section = update.scope_section;
            current.field_mask &= ~item_state_scope;
        }
        if (update.field_mask & item_state_uses)
            current.remaining_uses = update.remaining_uses;
        if (update.field_mask & item_state_upgrades)
            current.upgrades = update.upgrades;
        if (update.field_mask & item_state_se_data)
            current.se_data = update.se_data;
        current.field_mask |= update.field_mask;
    }

    ItemState take(std::uint16_t id)
    {
        return std::move(pending_.extract(id).mapped().state);
    }

    template<class Ready, class Apply>
    void tick(Ready ready, Apply apply)
    {
        // Lua callbacks can unregister items. Finish iteration before applying.
        std::vector<std::uint16_t> available;
        for (auto it = pending_.begin(); it != pending_.end();)
        {
            if (ready(it->first))
                available.push_back(it->first);
            else if (--it->second.frames == 0)
            {
                it = pending_.erase(it);
                continue;
            }
            ++it;
        }
        for (auto id : available)
            if (pending_.contains(id))
                apply(take(id));
    }
};
}
