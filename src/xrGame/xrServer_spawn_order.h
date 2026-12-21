#pragma once

#include <algorithm>
#include <bitset>
#include <cstdint>
#include <limits>

template <typename IdVector, typename ParentOf>
IdVector xr_order_entity_spawns(IdVector ids, ParentOf parent_of)
{
    constexpr auto no_entity = std::numeric_limits<std::uint16_t>::max();
    std::sort(ids.begin(), ids.end());
    std::bitset<no_entity> visited;
    IdVector ordered;
    ordered.reserve(ids.size());
    IdVector chain;

    // ID 0 starts the traversal. Follow parent links before emitting each child.
    for (auto id : ids)
    {
        chain.clear();
        while (id != no_entity && !visited[id])
        {
            const auto parent = parent_of(id);
            if (!parent)
                break;

            // Mark before following the link so malformed cycles still terminate.
            visited.set(id);
            chain.push_back(id);
            id = *parent;
        }
        ordered.insert(ordered.end(), chain.rbegin(), chain.rend());
    }
    return ordered;
}
