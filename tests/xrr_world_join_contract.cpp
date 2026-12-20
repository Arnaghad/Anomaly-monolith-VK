#include "core/xrr_id_space.h"
#include "sync/xrr_world_join.h"

#include <cmath>
#include <iostream>
#include <limits>

namespace
{
using namespace xrr;

bool load_level_contract()
{
    const LoadLevelTarget valid{
        .level_name = "l01_escape",
        .lvid = 123456,
        .gvid = 42,
        .x = -12.5f,
        .y = 3.25f,
        .z = 99.75f,
        .yaw = 1.5f,
        .kind = load_level_transition,
    };
    const auto wire = encode_load_level(valid);
    if (!wire)
        return false;
    const auto decoded = decode_load_level(*wire);
    if (!decoded || decoded->level_name != valid.level_name || decoded->lvid != valid.lvid ||
        decoded->gvid != valid.gvid || decoded->x != valid.x || decoded->y != valid.y ||
        decoded->z != valid.z || decoded->yaw != valid.yaw || decoded->kind != valid.kind)
        return false;

    for (std::size_t len = 0; len < wire->size(); ++len)
    {
        if (decode_load_level(std::span{*wire}.first(len)))
            return false;
    }
    auto trailing = *wire;
    trailing.push_back(0);
    if (decode_load_level(trailing))
        return false;

    auto bad = valid;
    bad.level_name.clear();
    if (encode_load_level(bad))
        return false;
    bad = valid;
    bad.x = std::numeric_limits<float>::quiet_NaN();
    if (encode_load_level(bad))
        return false;
    bad = valid;
    bad.yaw = std::numeric_limits<float>::infinity();
    if (encode_load_level(bad))
        return false;
    bad = valid;
    bad.kind = 2;
    return !encode_load_level(bad);
}

bool world_create_contract()
{
    const WorldCreateBundle valid{
        .lease_ids = {10, 20, 30, 5000},
        .host_game_time_ms = 0x0102030405ULL,
        .host_time_factor = 6.f,
        .faction = "csky",
        .join_health = 0.85f,
        .world_modes = 1,
    };
    const auto wire = encode_world_create(valid);
    if (!wire)
        return false;
    const auto decoded = decode_world_create(*wire);
    if (!decoded || decoded->lease_ids != valid.lease_ids ||
        decoded->host_game_time_ms != valid.host_game_time_ms ||
        decoded->host_time_factor != valid.host_time_factor ||
        decoded->faction != valid.faction || decoded->join_health != valid.join_health ||
        decoded->world_modes != valid.world_modes)
        return false;

    for (std::size_t len = 0; len < wire->size(); ++len)
    {
        if (decode_world_create(std::span{*wire}.first(len)))
            return false;
    }
    auto trailing = *wire;
    trailing.push_back(0);
    if (decode_world_create(trailing))
        return false;

    auto bad = valid;
    bad.host_time_factor = 0.f;
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.join_health = -0.1f;
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.faction.clear();
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.lease_ids = {10, wire_sentinel_self};
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.lease_ids = {10, 10};
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.lease_ids.resize(id_lease_max_grant + 1);
    for (std::size_t i = 0; i < bad.lease_ids.size(); ++i)
        bad.lease_ids[i] = static_cast<std::uint16_t>(i + 1);
    return !encode_world_create(bad);
}
}

int main()
{
    if (!load_level_contract() || !world_create_contract())
    {
        std::cerr << "xrRazom world join contract failed\n";
        return 1;
    }
    return 0;
}
