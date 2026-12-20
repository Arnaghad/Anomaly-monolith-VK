#include "player/xrr_player_wire.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
void check(bool condition, std::string_view message)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void test_client_ready()
{
    const xrr::ClientReady ready{
        .player_id = 0x123456789abcULL,
        .visual = "actors\\stalker_hero\\stalker_hero_novice_1",
        .faction = "stalker",
        .pos = {12.5f, -3.25f, 44.0f},
        .lvid = 123456u,
        .gvid = 789u,
        .weapon = "wpn_ak74",
        .slot = 3,
        .reputation = -150,
        .rank = 420,
    };

    auto wire = xrr::encode_client_ready(ready);
    check(wire.has_value(), "encode_client_ready succeeds");
    auto decoded = xrr::decode_client_ready(*wire);
    check(decoded.has_value() && *decoded == ready, "CLIENT_READY roundtrip");

    // Wrong message type.
    auto bad_type = *wire;
    bad_type[0] = static_cast<std::uint8_t>(xrr::MessageType::PEER_LIVE);
    check(!xrr::decode_client_ready(bad_type).has_value(), "CLIENT_READY rejects wrong type");

    // Truncated.
    auto truncated = *wire;
    truncated.pop_back();
    check(!xrr::decode_client_ready(truncated).has_value(), "CLIENT_READY rejects truncation");

    // Trailing garbage.
    auto trailing = *wire;
    trailing.push_back(0xAA);
    check(!xrr::decode_client_ready(trailing).has_value(), "CLIENT_READY rejects trailing byte");
}

void test_edge_messages()
{
    const auto bulk = xrr::encode_join_bulk_complete();
    check(xrr::decode_join_bulk_complete(bulk).has_value(), "JOIN_BULK_COMPLETE valid");
    check(!xrr::decode_join_bulk_complete({}).has_value(), "JOIN_BULK_COMPLETE rejects empty");
    auto bulk_extra = bulk;
    bulk_extra.push_back(0);
    check(!xrr::decode_join_bulk_complete(bulk_extra).has_value(), "JOIN_BULK_COMPLETE rejects trailing");

    const auto live = xrr::encode_peer_live();
    check(xrr::decode_peer_live(live).has_value(), "PEER_LIVE valid");
    check(!xrr::decode_peer_live(bulk).has_value(), "PEER_LIVE rejects wrong type");
    auto live_extra = live;
    live_extra.push_back(1);
    check(!xrr::decode_peer_live(live_extra).has_value(), "PEER_LIVE rejects trailing");
}

void test_player_state_masks()
{
    // Empty mask.
    {
        const xrr::PlayerState empty{
            .player_id = 7,
            .seq = 1,
            .mask = 0,
            .lag_ms = 12,
        };
        auto wire = xrr::encode_player_state(empty);
        check(wire.has_value(), "encode empty PLAYER_STATE");
        auto decoded = xrr::decode_player_state(*wire);
        check(decoded.has_value() && decoded->player_id == 7 && decoded->seq == 1 &&
              decoded->mask == 0 && decoded->lag_ms == 12, "empty PLAYER_STATE roundtrip");
    }

    // Minimal mask (flags only).
    {
        const xrr::PlayerState minimal{
            .player_id = 42,
            .seq = 100,
            .mask = xrr::ai_flags,
            .flags = xrr::flag_crouch | xrr::flag_safe,
            .slot = 2,
            .mstate = 0x1024u | xrr::xrr_mstate_wounded,
            .lag_ms = 0,
        };
        auto wire = xrr::encode_player_state(minimal);
        check(wire.has_value(), "encode minimal PLAYER_STATE");
        auto decoded = xrr::decode_player_state(*wire);
        check(decoded.has_value() && decoded->flags == minimal.flags &&
              decoded->slot == minimal.slot && decoded->mstate == minimal.mstate,
              "minimal PLAYER_STATE roundtrip");
    }

    // Join-seed mask (with AI_WEAPON_STATE, no PLAYER_PHYS).
    {
        const xrr::PlayerState seed{
            .player_id = 99,
            .seq = 5,
            .mask = xrr::player_join_seed_mask,
            .pos = {1.f, 2.f, 3.f},
            .body_yaw = 0.5f,
            .torso_yaw = -0.25f,
            .torso_pitch = 0.1f,
            .health = 0.85f,
            .flags = xrr::flag_strapped,
            .slot = 0,
            .mstate = 0x4u,
            .weapon_state = 7,
            .weapon_substate = 2,
            .radiation = 0.05f,
            .torso_roll = -0.2f,
            .vel = {0.1f, 0.f, -0.2f},
            .lag_ms = 0,
        };
        auto wire = xrr::encode_player_state(seed);
        check(wire.has_value(), "encode seed PLAYER_STATE");
        auto decoded = xrr::decode_player_state(*wire);
        check(decoded.has_value() && *decoded == seed, "seed PLAYER_STATE roundtrip");
    }

    // Full tick mask (with PLAYER_PHYS).
    {
        const xrr::PlayerState full{
            .player_id = 55,
            .seq = 65535,
            .mask = xrr::player_full_tick_mask,
            .pos = {-100.5f, 4.25f, 200.75f},
            .body_yaw = -1.2f,
            .torso_yaw = 2.1f,
            .torso_pitch = -0.4f,
            .health = 0.99f,
            .flags = xrr::flag_aim | xrr::flag_firing,
            .slot = 3,
            .mstate = 0x80u,
            .radiation = 0.12f,
            .torso_roll = 0.3f,
            .vel = {3.f, 0.f, -1.5f},
            .phys_lin_vel = {0.4f, -0.1f, 0.2f},
            .phys_quat = {0.f, 0.707f, 0.f, 0.707f},
            .lag_ms = 33,
        };
        auto wire = xrr::encode_player_state(full);
        check(wire.has_value(), "encode full PLAYER_STATE");
        auto decoded = xrr::decode_player_state(*wire);
        check(decoded.has_value() && *decoded == full, "full PLAYER_STATE roundtrip");

        auto truncated = *wire;
        truncated.resize(truncated.size() - 3);
        check(!xrr::decode_player_state(truncated).has_value(), "PLAYER_STATE rejects truncation");

        auto trailing = *wire;
        trailing.push_back(0x55);
        check(!xrr::decode_player_state(trailing).has_value(), "PLAYER_STATE rejects trailing byte");
    }

    // Unknown mask bit rejected.
    {
        xrr::PlayerState bad{.player_id = 1, .seq = 1, .mask = 0x0080};
        check(!xrr::encode_player_state(bad).has_value(), "PLAYER_STATE encode rejects unknown mask bit");

        xrr::WireWriter w;
        w.u8(static_cast<std::uint8_t>(xrr::MessageType::PLAYER_STATE));
        w.u64(1);
        w.u16(1);
        w.u16(0x0080);
        w.u16(0);
        check(!xrr::decode_player_state(std::move(w).take()).has_value(),
              "PLAYER_STATE decode rejects unknown mask bit");
    }

    // Non-finite float rejected.
    {
        xrr::PlayerState bad{
            .player_id = 1,
            .seq = 1,
            .mask = xrr::ai_health,
            .health = std::numeric_limits<float>::quiet_NaN(),
        };
        check(!xrr::encode_player_state(bad).has_value(), "PLAYER_STATE rejects NaN");
    }
}
} // namespace

int main()
{
    test_client_ready();
    test_edge_messages();
    test_player_state_masks();
    return 0;
}
