#include "../src/xrGame/xrServer_spawn_order.h"

#include <iostream>
#include <optional>
#include <unordered_map>
#include <vector>

namespace
{
using Id = std::uint16_t;
constexpr Id no_parent = 0xffff;

bool check_order(std::vector<Id> ids, const std::unordered_map<Id, Id>& parents,
    const std::vector<Id>& expected)
{
    const auto find_parent = [&parents](Id id) -> std::optional<Id>
    {
        const auto entity = parents.find(id);
        if (entity == parents.end())
            return std::nullopt;
        return entity->second;
    };

    if (xr_order_entity_spawns(ids, find_parent) != expected)
        return false;
    std::ranges::reverse(ids);
    return xr_order_entity_spawns(ids, find_parent) == expected;
}
}

int main()
{
    // The actor comes first even if the lowest child precedes both of its ancestors by ID.
    if (!check_order({8, 2, 0, 9, 4, 3, 5},
            {{0, no_parent}, {2, 9}, {3, 0}, {4, no_parent}, {5, 6}, {8, no_parent}, {9, 4}},
            {0, 4, 9, 2, 3, 5, 8}))
    {
        std::cerr << "Server spawn order did not put the actor and parent chains first\n";
        return 1;
    }

    if (!check_order({5, 2, 7, 0}, {{0, no_parent}, {2, 5}, {5, 2}, {7, 7}}, {0, 5, 2, 7}))
    {
        std::cerr << "Server spawn order did not visit a cyclic parent chain exactly once\n";
        return 1;
    }
}
