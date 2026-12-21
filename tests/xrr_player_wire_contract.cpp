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

void test_player_equipped_and_died()
{
    const xrr::PlayerEquipped eq{
        .player_id = 0xabcdef123456ULL,
        .visual = "actors\\stalker_hero\\stalker_hero_dolg_1",
        .armor = "dolg_outfit",
        .weapon = "wpn_ak74",
        .helmet = "helm_respirator",
        .active_slot = 3,
        .addon_state = 0x05,
        .fire_mode = 1,
        .gl_mode = 0,
        .lights = xrr::xrr_light_head_torch | xrr::xrr_light_hand_light,
        .device_id = 1234,
        .weapon_item_id = 2345,
        .outfit_item_id = 3456,
        .helmet_item_id = 4567,
        .torch_item_id = 5678,
        .worn_light_id = xrr::xrr_no_item_id,
    };
    auto wire = xrr::encode_player_equipped(eq);
    check(wire.has_value(), "encode_player_equipped succeeds");
    auto decoded = xrr::decode_player_equipped(*wire);
    check(decoded.has_value() && *decoded == eq, "PLAYER_EQUIPPED roundtrip");

    auto wrong_type = *wire;
    wrong_type[0] = static_cast<std::uint8_t>(xrr::MessageType::PLAYER_DIED);
    check(!xrr::decode_player_equipped(wrong_type).has_value(), "PLAYER_EQUIPPED rejects wrong type");

    auto truncated = *wire;
    truncated.pop_back();
    check(!xrr::decode_player_equipped(truncated).has_value(), "PLAYER_EQUIPPED rejects truncation");

    auto trailing = *wire;
    trailing.push_back(0x11);
    check(!xrr::decode_player_equipped(trailing).has_value(), "PLAYER_EQUIPPED rejects trailing byte");

    check(!xrr::encode_player_equipped(xrr::PlayerEquipped{}).has_value(),
          "PLAYER_EQUIPPED rejects zero player_id");

    auto died_wire = xrr::encode_player_died(0x424242ULL);
    check(died_wire.has_value(), "encode_player_died succeeds");
    auto died = xrr::decode_player_died(*died_wire);
    check(died.has_value() && *died == 0x424242ULL, "PLAYER_DIED roundtrip");
    check(!xrr::encode_player_died(0).has_value(), "PLAYER_DIED rejects zero player_id");
    check(!xrr::decode_player_died(*wire).has_value(), "PLAYER_DIED rejects wrong type");
    auto died_trunc = *died_wire;
    died_trunc.pop_back();
    check(!xrr::decode_player_died(died_trunc).has_value(), "PLAYER_DIED rejects truncation");
    auto died_extra = *died_wire;
    died_extra.push_back(0);
    check(!xrr::decode_player_died(died_extra).has_value(), "PLAYER_DIED rejects trailing byte");
}

void test_weapon_state_edge()
{
    const xrr::WeaponStateEdge edge{0x060504030201ULL, xrr::WeaponEdgeState::reload, 2, 1, 7, 0xff};
    const xrr::WireBytes expected{static_cast<std::uint8_t>(xrr::MessageType::WPN_STATE_EDGE),
        1, 2, 3, 4, 5, 6, 0, 0, 7, 2, 1, 7, 0xff};
    const auto wire = xrr::encode_weapon_state_edge(edge);
    check(wire && *wire == expected, "WPN_STATE_EDGE donor payload layout");
    const auto decoded = xrr::decode_weapon_state_edge(expected);
    check(decoded && *decoded == edge, "WPN_STATE_EDGE roundtrip");

    auto invalid = expected;
    invalid.pop_back();
    check(!xrr::decode_weapon_state_edge(invalid), "WPN_STATE_EDGE rejects truncation");
    invalid = expected;
    invalid.push_back(0);
    check(!xrr::decode_weapon_state_edge(invalid), "WPN_STATE_EDGE rejects trailing byte");
    invalid = expected;
    invalid[9] = 5;
    check(!xrr::decode_weapon_state_edge(invalid), "WPN_STATE_EDGE rejects fire in reload-only transport");
    invalid = expected;
    invalid[10] = 4;
    check(!xrr::decode_weapon_state_edge(invalid), "WPN_STATE_EDGE rejects invalid reload substate");
    check(!xrr::encode_weapon_state_edge({}), "WPN_STATE_EDGE requires a player id");
}

void test_player_chat()
{
    const xrr::PlayerChat chat{
        .player_id = 0x1122334455ULL,
        .sender = "Вовк",
        .text = "Привіт, брате! Йдемо на Звалище?",
    };
    const auto wire = xrr::encode_player_chat(chat);
    check(wire.has_value(), "encode_player_chat Cyrillic UTF-8 succeeds");
    const auto decoded = xrr::decode_player_chat(*wire);
    check(decoded.has_value() && *decoded == chat, "PLAYER_CHAT roundtrip");

    auto truncated = *wire;
    truncated.pop_back();
    check(!xrr::decode_player_chat(truncated), "PLAYER_CHAT rejects truncation");
    auto trailing = *wire;
    trailing.push_back(0x20);
    check(!xrr::decode_player_chat(trailing), "PLAYER_CHAT rejects trailing byte");
    auto wrong_type = *wire;
    wrong_type[0] = static_cast<std::uint8_t>(xrr::MessageType::PLAYER_DIED);
    check(!xrr::decode_player_chat(wrong_type), "PLAYER_CHAT rejects wrong type");

    check(!xrr::encode_player_chat({0, "Host", "hi"}), "PLAYER_CHAT rejects zero player_id");
    check(!xrr::encode_player_chat({1, "", "hi"}), "PLAYER_CHAT rejects empty sender");
    check(!xrr::encode_player_chat({1, "Host", ""}), "PLAYER_CHAT rejects empty text");
    check(!xrr::encode_player_chat({1, "Host", "line1\nline2"}), "PLAYER_CHAT rejects newline");
    check(!xrr::encode_player_chat({1, "Host", std::string(xrr::max_chat_text_bytes + 1, 'a')}),
          "PLAYER_CHAT rejects oversized text");
    check(!xrr::encode_player_chat({1, "Host", "\xff\xfe"}), "PLAYER_CHAT rejects invalid UTF-8");
    check(!xrr::encode_player_chat({1, "\xc3\x28", "hi"}), "PLAYER_CHAT rejects invalid UTF-8 sender");
}

void test_player_roster()
{
    const xrr::PlayerRoster roster{{
        {1u, "Хост", "stalker", true},
        {2u, "Вовк", "dolg", false},
        {3u, "Стрілець", "csky", false},
    }};
    const auto wire = xrr::encode_player_roster(roster);
    check(wire.has_value(), "encode_player_roster succeeds");
    const auto decoded = xrr::decode_player_roster(*wire);
    check(decoded.has_value() && *decoded == roster, "PLAYER_ROSTER roundtrip");

    const xrr::PlayerRoster empty{};
    const auto empty_wire = xrr::encode_player_roster(empty);
    check(empty_wire && xrr::decode_player_roster(*empty_wire) == empty, "PLAYER_ROSTER empty roundtrip");

    auto truncated = *wire;
    truncated.pop_back();
    check(!xrr::decode_player_roster(truncated), "PLAYER_ROSTER rejects truncation");
    auto trailing = *wire;
    trailing.push_back(0);
    check(!xrr::decode_player_roster(trailing), "PLAYER_ROSTER rejects trailing byte");
    auto wrong_type = *wire;
    wrong_type[0] = static_cast<std::uint8_t>(xrr::MessageType::PLAYER_CHAT);
    check(!xrr::decode_player_roster(wrong_type), "PLAYER_ROSTER rejects wrong type");
    auto bad_flag = *wire;
    bad_flag.back() = 2;
    check(!xrr::decode_player_roster(bad_flag), "PLAYER_ROSTER rejects invalid is_host flag");

    xrr::PlayerRoster dup{{{1u, "Хост", "stalker", true}, {1u, "Вовк", "dolg", false}}};
    check(!xrr::encode_player_roster(dup), "PLAYER_ROSTER rejects duplicate player_id");
    xrr::PlayerRoster zero_id{{{0u, "Хост", "stalker", true}}};
    check(!xrr::encode_player_roster(zero_id), "PLAYER_ROSTER rejects zero player_id");
    xrr::PlayerRoster bad_utf8{{{1u, "\xff\xfe", "stalker", true}}};
    check(!xrr::encode_player_roster(bad_utf8), "PLAYER_ROSTER rejects invalid UTF-8");
    xrr::PlayerRoster too_many;
    for (std::uint64_t i = 1; i <= xrr::max_roster_entries + 1; ++i)
        too_many.entries.push_back({i, "P", "stalker", i == 1});
    check(!xrr::encode_player_roster(too_many), "PLAYER_ROSTER rejects >max_roster_entries");
}
} // namespace

int main()
{
    test_client_ready();
    test_edge_messages();
    test_player_state_masks();
    test_player_equipped_and_died();
    test_weapon_state_edge();
    test_player_chat();
    test_player_roster();
    return 0;
}
