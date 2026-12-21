#include "../../StdAfx.h"
#include "../bridge/xrr_bridge_creatures.h"
#include "../core/xrr_id_space.h"
#include "../player/xrr_player_engine.h"
#include "xrr_sched_views.h"

#include <vector>

namespace xrr
{
namespace
{
// Published from the main simulation, before the parallel ALife update for the frame.
std::vector<Fvector> guest_positions;
}

void refresh_guest_switch_view(std::span<const std::uint16_t> avatar_ids)
{
    guest_positions.clear();
    guest_positions.reserve(avatar_ids.size());
    for (const std::uint16_t avatar_id : avatar_ids)
    {
        if (avatar_id == no_entity_id)
            continue;
        if (const auto position = sample_live_avatar_position(avatar_id))
            guest_positions.emplace_back(position->x, position->y, position->z);
    }
}

bool guest_within_switch_distance(const Fvector& position, float distance)
{
    for (const auto& guest_pos : guest_positions)
        if (guest_pos.distance_to(position) <= distance)
            return true;
    return false;
}
}
