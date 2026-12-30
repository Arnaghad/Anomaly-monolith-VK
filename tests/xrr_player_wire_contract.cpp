#include "mirror/xrr_npc_behavior.h"
#include "player/xrr_player_combat.h"
#include "player/xrr_player_wire.h"
#include "sync/xrr_stage6_wire.h"
#include "sync/xrr_stage7_wire.h"
#include "sync/xrr_stage8_wire.h"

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

void test_combat_and_revive()
{
    const xrr::ActorShots shots{2u, 7u, 3u, {1.f, 2.f, 3.f}, {0.f, 0.f, 1.f}, "wpn_ak74"};
    auto sw = xrr::encode_actor_shots(shots);
    check(sw && xrr::decode_actor_shots(*sw) == shots, "ACTOR_SHOTS roundtrip");
    check(!xrr::encode_actor_shots({0u, 1u, 1u, {}, {}, "wpn_ak74"}), "ACTOR_SHOTS rejects 0 player");
    check(!xrr::encode_actor_shots({2u, 1u, 0u, {}, {}, "wpn_ak74"}), "ACTOR_SHOTS rejects 0 shells");

    const xrr::PlayerGrenadeThrow gren{2u, 15u, "grenade_f1", {1.f, 2.f, 3.f}, {0.f, 0.5f, 0.8f}, 18.f};
    auto gw = xrr::encode_player_grenade_throw(gren);
    check(gw && xrr::decode_player_grenade_throw(*gw) == gren, "PLAYER_GRENADE_THROW roundtrip");
    check(!xrr::encode_player_grenade_throw({2u, 0u, "grenade_f1", {}, {}, 10.f}), "GRENADE rejects 0 event_id");
    check(!xrr::encode_player_grenade_throw({2u, 1u, "", {}, {}, 10.f}), "GRENADE rejects empty section");

    const xrr::PeerActorHit hit{2u, 3u, 9u, 0.35f, 6u, 12.f, {0.f, 0.f, 1.f}, 15u};
    auto hw = xrr::encode_peer_actor_hit(hit);
    check(hw && xrr::decode_peer_actor_hit(*hw) == hit, "PEER_ACTOR_HIT roundtrip");
    check(!xrr::encode_peer_actor_hit({2u, 2u, 9u, 0.35f, 6u, 12.f, {}, 15u}), "HIT rejects self-hit");
    check(!xrr::encode_peer_actor_hit({2u, 3u, 9u, -0.1f, 6u, 12.f, {}, 15u}), "HIT rejects negative dmg");

    const xrr::PeerAnim anim{2u, "wave", "medkit"};
    auto aw = xrr::encode_peer_anim(anim);
    check(aw && xrr::decode_peer_anim(*aw) == anim, "PEER_ANIM roundtrip");
    check(!xrr::encode_peer_anim({2u, "", "medkit"}), "PEER_ANIM rejects empty gesture");

    // Phased gesture tags over PEER_ANIM
    {
        xrr::GestureEdge edge{};
        std::string_view base;
        check(!xrr::decode_phased_gesture_tag("wave", edge, base), "plain gesture is not phased");
        for (const auto e : {xrr::GestureEdge::enter, xrr::GestureEdge::confirm, xrr::GestureEdge::exit})
        {
            const std::string tag = xrr::encode_phased_gesture_tag("xrr_leer_wave", e);
            check(xrr::decode_phased_gesture_tag(tag, edge, base) && edge == e && base == "xrr_leer_wave",
                  "phased gesture tag roundtrip");
            const xrr::PeerAnim phased_anim{2u, tag, "xrr_emotes\\clapping"};
            auto paw = xrr::encode_peer_anim(phased_anim);
            check(paw && xrr::decode_peer_anim(*paw) == phased_anim, "phased PEER_ANIM roundtrip");
        }
    }

    const xrr::PeerPush push{2u, 3u, {1.f, 0.f, 0.f}, 8.f};
    auto pw = xrr::encode_peer_push(push);
    check(pw && xrr::decode_peer_push(*pw) == push, "PEER_PUSH roundtrip");
    check(!xrr::encode_peer_push({2u, 2u, {1.f, 0.f, 0.f}, 8.f}), "PEER_PUSH rejects self-push");

    xrr::WoundedStateEvent req;
    req.sub = xrr::WoundedSub::rescue_request;
    req.target_id = 2u;
    req.actor_id = 3u;
    req.medkit_section = "medkit";
    auto ww = xrr::encode_wounded_state(req);
    check(ww && xrr::decode_wounded_state(*ww) == req, "WOUNDED_STATE rescue_request roundtrip");
    for (std::size_t n = 0; n < ww->size(); ++n)
        check(!xrr::decode_wounded_state(std::span(*ww).first(n)), "WOUNDED_STATE rejects truncation");

    // Scripted rescue wire & validation checks (#143)
    {
        xrr::WoundedStateEvent sr;
        sr.sub = xrr::WoundedSub::script_rescue;
        sr.target_id = 3u;
        sr.actor_id = 0u;
        sr.rescuer_name = "Test medic";
        auto srw = xrr::encode_wounded_state(sr);
        check(srw && xrr::decode_wounded_state(*srw) == sr, "WOUNDED_STATE script_rescue roundtrip");

        xrr::WoundedStateEvent sr_exit;
        sr_exit.sub = xrr::WoundedSub::exit;
        sr_exit.target_id = 3u;
        sr_exit.actor_id = 0u;
        sr_exit.exit_reason = xrr::WoundedExitReason::rescued;
        sr_exit.rescuer_name = "Test medic";
        auto sew = xrr::encode_wounded_state(sr_exit);
        check(sew && xrr::decode_wounded_state(*sew) == sr_exit, "WOUNDED_STATE scripted exit roundtrip");

        xrr::WoundedStateEvent bad_empty = sr;
        bad_empty.rescuer_name.clear();
        check(!xrr::encode_wounded_state(bad_empty), "script_rescue rejects empty rescuer_name");
        xrr::WoundedStateEvent bad_enter;
        bad_enter.sub = xrr::WoundedSub::enter;
        bad_enter.target_id = 2u;
        bad_enter.bleedout_ms = 1000u;
        bad_enter.rescuer_name = "Medic";
        check(!xrr::encode_wounded_state(bad_enter), "enter rejects non-empty rescuer_name");
        xrr::WoundedStateEvent bad_exit = sr_exit;
        bad_exit.actor_id = 2u;
        check(!xrr::encode_wounded_state(bad_exit), "scripted exit rejects non-zero actor_id");

        xrr::SquadLifeArbiter life;
        const std::array<std::uint64_t, 2> squad{1u, 2u};
        check(!life.request_scripted_rescue(2u), "standing player cannot be script-rescued");
        check(life.enter_downed(2u, 30000u, squad).changed, "down player 2");
        check(life.request_scripted_rescue(2u), "scripted rescue grants downed player");
        check(!life.request_scripted_rescue(2u), "double scripted rescue refused");
        check(life.enter_downed(1u, 30000u, squad).changed, "down player 1");
        check(life.enter_downed(2u, 30000u, squad).squad_wiped, "both downed triggers wipe");
        check(!life.request_scripted_rescue(2u), "wiped squad cannot be script-rescued");
    }

    // Dedupe window
    xrr::EventDedupeWindow<2> dedupe;
    check(dedupe.claim(2u, 1u) && !dedupe.claim(2u, 1u), "dedupe rejects replay");
    check(dedupe.claim(3u, 1u), "dedupe scopes by sender");
    check(dedupe.claim(2u, 2u), "dedupe evicts oldest");
    check(dedupe.claim(2u, 1u), "dedupe accepts evicted key");

    // RescueArbiter: simultaneous rescuers -> exactly 1 granted; bleedout -> exactly 1 death.
    xrr::RescueArbiter arbiter;
    check(arbiter.enter_downed(10u, 1000u), "enter downed");
    check(!arbiter.enter_downed(10u, 1000u), "double enter ignored");
    check(arbiter.request_rescue(10u, 20u, "medkit"), "first rescuer granted");
    check(!arbiter.request_rescue(10u, 30u, "medkit"), "second rescuer denied");
    check(arbiter.tick(5000u).empty(), "no bleedout while rescue granted");
    check(arbiter.exit_downed(10u), "exit downed");

    check(arbiter.enter_downed(11u, 1000u), "enter downed for bleedout");
    check(arbiter.tick(600u).empty(), "no early bleedout");
    auto died = arbiter.tick(500u);
    check(died.size() == 1 && died[0] == 11u, "exact one bleedout death");
    check(arbiter.tick(500u).empty(), "no duplicate bleedout death");
    check(!arbiter.request_rescue(11u, 20u, "medkit"), "no rescue after bleedout death");

    // New WOUNDED_STATE subtypes round-trip & truncation checks.
    auto check_wounded = [](const char* label, const xrr::WoundedStateEvent& ev)
    {
        auto bytes = xrr::encode_wounded_state(ev);
        check(bytes.has_value(), label);
        auto dec = xrr::decode_wounded_state(*bytes);
        check(dec.has_value() && *dec == ev, label);
        for (std::size_t n = 0; n < bytes->size(); ++n)
            check(!xrr::decode_wounded_state(std::span(*bytes).first(n)), label);
        auto extra = *bytes;
        extra.push_back(0x33);
        check(!xrr::decode_wounded_state(extra), label);
    };
    {
        xrr::WoundedStateEvent ev{};
        ev.sub = xrr::WoundedSub::finish_off;
        ev.target_id = 2u;
        check_wounded("WOUNDED_STATE finish_off", ev);
    }
    {
        xrr::WoundedStateEvent ev{};
        ev.sub = xrr::WoundedSub::respawn_wait;
        ev.target_id = 2u;
        ev.dest_kind = xrr::RespawnDestKind::camp;
        ev.respawn_ms = xrr::default_respawn_wait_ms;
        check_wounded("WOUNDED_STATE respawn_wait", ev);
    }
    {
        xrr::WoundedStateEvent ev{};
        ev.sub = xrr::WoundedSub::respawn_execute;
        ev.target_id = 2u;
        ev.dest_kind = xrr::RespawnDestKind::level_entry;
        ev.gvid = 123u;
        ev.lvid = 45678u;
        ev.pos = {10.5f, -2.25f, 30.0f};
        ev.yaw = 1.5f;
        check_wounded("WOUNDED_STATE respawn_execute", ev);
    }
    {
        xrr::WoundedStateEvent ev{};
        ev.sub = xrr::WoundedSub::squad_wipe;
        ev.target_id = 1u;
        check_wounded("WOUNDED_STATE squad_wipe", ev);
    }
    {
        xrr::WoundedStateEvent ev{};
        ev.sub = xrr::WoundedSub::camp_set_request;
        ev.actor_id = 2u;
        ev.campfire_id = 8281u;
        check_wounded("WOUNDED_STATE camp_set_request", ev);
    }
    {
        xrr::WoundedStateEvent ev{};
        ev.sub = xrr::WoundedSub::camp_sync;
        ev.actor_id = 2u;
        ev.campfire_id = 8281u;
        ev.level_name = "l01_escape";
        ev.gvid = 55u;
        ev.lvid = 9999u;
        ev.pos = {-120.f, -20.f, -350.f};
        ev.yaw = 0.75f;
        check_wounded("WOUNDED_STATE camp_sync", ev);
    }
    {
        xrr::WoundedStateEvent bad{};
        bad.sub = xrr::WoundedSub::camp_sync;
        bad.campfire_id = 0xffffu;
        bad.level_name = "l01_escape";
        check(!xrr::encode_wounded_state(bad).has_value(), "camp_sync rejects invalid campfire_id");
    }

    // SquadLifeArbiter: downed -> rescue, downed -> 30s -> respawning -> 30s -> respawn,
    // finish_off -> respawning, squad wipe on 0 standing, squad wipe on disconnect.
    {
        const std::array<std::uint64_t, 2> squad{1u, 2u};
        xrr::SquadLifeArbiter life;
        auto r1 = life.enter_downed(2u, 30'000u, squad);
        check(r1.changed && !r1.squad_wiped, "p2 downed, p1 standing");
        check(!life.request_rescue(2u, 2u, "medkit"), "cannot self-rescue");
        check(life.request_rescue(2u, 1u, "medkit"), "p1 rescues p2");
        check(!life.request_rescue(2u, 1u, "medkit"), "double rescue denied");
        check(life.complete_rescue(2u) && life.state_of(2u) == xrr::PlayerLifeState::alive, "p2 rescued");

        // Bleedout 30s -> respawning 30s -> ready_to_respawn
        check(life.enter_downed(2u, 30'000u, squad).changed, "p2 downed again");
        auto t1 = life.tick(30'000u, squad);
        check(t1.entered_respawn_wait.size() == 1 && t1.entered_respawn_wait[0] == 2u &&
              t1.ready_to_respawn.empty() && !t1.squad_wiped &&
              life.state_of(2u) == xrr::PlayerLifeState::respawning,
              "p2 enters respawning after 30s bleedout");
        auto t2 = life.tick(29'999u, squad);
        check(t2.ready_to_respawn.empty() && life.respawn_ms_left(2u) == 1u, "p2 still waiting 1ms");
        auto t3 = life.tick(1u, squad);
        check(t3.ready_to_respawn.size() == 1 && t3.ready_to_respawn[0] == 2u &&
              life.state_of(2u) == xrr::PlayerLifeState::alive,
              "p2 respawns after 30s wait");

        // finish_off -> respawning -> p1 downed triggers squad wipe
        check(life.enter_downed(2u, 30'000u, squad).changed, "p2 downed for finish_off");
        auto fo = life.force_respawn_wait(2u, 30'000u, squad);
        check(fo.changed && !fo.squad_wiped && life.state_of(2u) == xrr::PlayerLifeState::respawning,
              "finish_off moves p2 to respawning");
        auto wipe = life.enter_downed(1u, 30'000u, squad);
        check(wipe.changed && wipe.squad_wiped && life.is_wiped(), "0 standing triggers squad wipe");
        check(life.tick(60'000u, squad).ready_to_respawn.empty(), "no respawn after wipe");
        life.clear();
        check(!life.is_wiped() && life.state_of(1u) == xrr::PlayerLifeState::alive, "clear resets wipe");

        // Disconnect of last standing player triggers squad wipe.
        const std::array<std::uint64_t, 3> squad3{1u, 2u, 3u};
        const std::array<std::uint64_t, 2> squad2{1u, 2u};
        check(life.enter_downed(1u, 30'000u, squad3).changed, "p1 downed");
        check(!life.enter_downed(2u, 30'000u, squad3).squad_wiped, "p2 downed, p3 still alive");
        check(life.on_peer_disconnected(3u, squad2), "p3 disconnect leaves 0 standing -> wipe");
    }
}

void test_npc_behavior_and_factions()
{
    const xrr::NpcScriptAnim sa{1200u, 1u, "sit_ass"};
    auto saw = xrr::encode_npc_script_anim(sa);
    check(saw && xrr::decode_npc_script_anim(*saw) == sa, "ALIFE_NPC_SCRIPT_ANIM roundtrip");
    check(!xrr::encode_npc_script_anim({1200u, 0u, ""}), "ALIFE_NPC_SCRIPT_ANIM rejects empty non-clear");
    check(xrr::encode_npc_script_anim({1200u, xrr::npc_script_anim_clear_all, ""}).has_value(),
          "ALIFE_NPC_SCRIPT_ANIM allows empty on clear-all");
    for (std::size_t n = 0; n < saw->size(); ++n)
        check(!xrr::decode_npc_script_anim(std::span(*saw).first(n)), "ALIFE_NPC_SCRIPT_ANIM rejects truncation");
    auto saw_extra = *saw;
    saw_extra.push_back(0);
    check(!xrr::decode_npc_script_anim(saw_extra), "ALIFE_NPC_SCRIPT_ANIM rejects trailing byte");

    const xrr::NpcShots ns{1200u, 4u, {1.f, 2.f, 3.f}, {0.f, 0.f, 1.f}};
    auto nsw = xrr::encode_npc_shots(ns);
    check(nsw && xrr::decode_npc_shots(*nsw) == ns, "NPC_SHOTS roundtrip");
    check(!xrr::encode_npc_shots({1200u, 0u, {}, {0.f, 0.f, 1.f}}), "NPC_SHOTS rejects 0 shells");
    check(!xrr::encode_npc_shots({1200u, 65u, {}, {0.f, 0.f, 1.f}}), "NPC_SHOTS rejects >64 shells");
    check(!xrr::encode_npc_shots({1200u, 1u, {std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f}, {0.f, 0.f, 1.f}}),
          "NPC_SHOTS rejects NaN");

    const xrr::NpcGrenadeThrow ng{1200u, 99u, "grenade_rgd5", {1.f, 2.f, 3.f}, {2.f, 4.f, 6.f}};
    auto ngw = xrr::encode_npc_grenade_throw(ng);
    check(ngw && xrr::decode_npc_grenade_throw(*ngw) == ng, "GRENADE_THROW roundtrip");
    check(!xrr::encode_npc_grenade_throw({1200u, 99u, "", {}, {}}), "GRENADE_THROW rejects empty section");

    const xrr::NpcStateEdge ne{1200u, xrr::NpcEdgeAction::reload, 2u};
    auto new_w = xrr::encode_npc_state_edge(ne);
    check(new_w && xrr::decode_npc_state_edge(*new_w) == ne, "NPC_STATE_EDGE roundtrip");
    auto bad_ne = *new_w;
    bad_ne[3] = 99u;
    check(!xrr::decode_npc_state_edge(bad_ne), "NPC_STATE_EDGE rejects invalid action");

    const xrr::MonsterAbilityEffect ma{1300u, 3u, xrr::MonsterAbilityKind::controller_psy, 1.5f, 2500u};
    auto maw = xrr::encode_monster_ability(ma);
    check(maw && xrr::decode_monster_ability(*maw) == ma, "MONSTER_ABILITY_EFFECT roundtrip");
    check(!xrr::encode_monster_ability({1300u, 0u, xrr::MonsterAbilityKind::controller_psy, 1.f, 100u}),
          "MONSTER_ABILITY_EFFECT rejects 0 target");
    check(!xrr::encode_monster_ability({1300u, 3u, xrr::MonsterAbilityKind::controller_psy, 11.f, 100u}),
          "MONSTER_ABILITY_EFFECT rejects intensity > 10");

    const xrr::NpcSound snd{1200u, "characters_voice\\human\\stalker_1\\fight\\attack\\attack_1", {1.f, 2.f, 3.f}, 1.2f};
    auto sndw = xrr::encode_npc_sound(snd);
    check(sndw && xrr::decode_npc_sound(*sndw) == snd, "SOUND roundtrip");
    check(!xrr::encode_npc_sound({1200u, "a", {}, 5.f}), "SOUND rejects volume > 4");

    const xrr::NpcFlags nf{1200u, true, false};
    auto nfw = xrr::encode_npc_flags(nf);
    check(nfw && xrr::decode_npc_flags(*nfw) == nf, "NPC_FLAGS roundtrip");
    auto bad_nf = *nfw;
    bad_nf[3] = 0x04;
    check(!xrr::decode_npc_flags(bad_nf), "NPC_FLAGS rejects unknown bits");

    const xrr::NpcInfoPortion nip{1200u, "esc_trader_talked", true};
    auto nipw = xrr::encode_npc_info_portion(nip);
    check(nipw && xrr::decode_npc_info_portion(*nipw) == nip, "NPC_INFO_PORTION roundtrip");

    const xrr::CommunityRelations cr{true, {{"stalker", "bandit", -1000}, {"dolg", "freedom", -5000}}};
    auto crw = xrr::encode_community_relations(cr);
    check(crw && xrr::decode_community_relations(*crw) == cr, "COMMUNITY_RELATIONS roundtrip");

    const xrr::NpcCommunityChange ncc{1200u, "dolg"};
    auto nccw = xrr::encode_npc_community_change(ncc);
    check(nccw && xrr::decode_npc_community_change(*nccw) == ncc, "NPC_COMMUNITY_CHANGE roundtrip");

    const xrr::PeerDisguise pd{2u, "bandit", true};
    auto pdw = xrr::encode_peer_disguise(xrr::MessageType::PEER_DISGUISE, pd);
    check(pdw && xrr::decode_peer_disguise(xrr::MessageType::PEER_DISGUISE, *pdw) == pd, "PEER_DISGUISE roundtrip");
    auto dmw = xrr::encode_peer_disguise(xrr::MessageType::DISGUISE_MIRROR, {2u, "", false});
    check(dmw && xrr::decode_peer_disguise(xrr::MessageType::DISGUISE_MIRROR, *dmw) == xrr::PeerDisguise{2u, "", false},
          "DISGUISE_MIRROR clear roundtrip");
    check(!xrr::encode_peer_disguise(xrr::MessageType::PEER_DISGUISE, {2u, "", true}),
          "PEER_DISGUISE rejects empty active community");

    const xrr::DisguiseExpose de{2u, 1200u};
    auto dew = xrr::encode_disguise_expose(de);
    check(dew && xrr::decode_disguise_expose(*dew) == de, "DISGUISE_EXPOSE roundtrip");

    const xrr::PeerFactionChange pfc{2u, "freedom"};
    auto pfcw = xrr::encode_peer_faction_change(pfc);
    check(pfcw && xrr::decode_peer_faction_change(*pfcw) == pfc, "PEER_FACTION_CHANGE roundtrip");

    const xrr::TeleEvent tg{false, 1301u, 2005u, {1.f, 2.f, 3.f}, {0.f, 1.f, 0.f}};
    auto tgw = xrr::encode_tele_event(tg);
    check(tgw && xrr::decode_tele_event(*tgw) == tg, "TELE_GRAB roundtrip");
    const xrr::TeleEvent tr{true, 1301u, 2005u, {1.f, 3.f, 3.f}, {5.f, 0.f, 2.f}};
    auto trw = xrr::encode_tele_event(tr);
    check(trw && xrr::decode_tele_event(*trw) == tr, "TELE_RELEASE roundtrip");

    // TelekinesisBook: one caster owns one object until released or caster cleaned up.
    xrr::TelekinesisBook tele;
    check(tele.try_grab(1301u, 2005u), "burer grabs object");
    check(!tele.try_grab(1302u, 2005u), "second burer denied same object");
    check(tele.owner(2005u) == 1301u, "object owner is first burer");
    check(!tele.release(1302u, 2005u), "wrong caster cannot release");
    check(tele.release(1301u, 2005u), "owning caster releases");
    check(!tele.owner(2005u).has_value(), "released object has no owner");
    check(tele.try_grab(1302u, 2005u) && tele.try_grab(1302u, 2006u), "second caster grabs two objects");
    auto rel = tele.release_for_caster(1302u);
    check(rel.size() == 2 && rel[0] == 2005u && rel[1] == 2006u, "caster cleanup releases both");
    check(tele.empty(), "tele book empty after caster cleanup");

    // DisguiseBook: disguise overrides faction until exposed, expose drops disguise once.
    xrr::DisguiseBook disb;
    disb.set_faction(2u, "stalker");
    check(disb.effective_community(2u) == "stalker", "base faction active");
    check(disb.set_disguise(2u, true, "bandit"), "set disguise");
    check(disb.effective_community(2u) == "bandit", "disguise overrides community");
    check(disb.expose(2u), "first expose reports change");
    check(disb.effective_community(2u) == "stalker", "exposed falls back to base faction");
    check(!disb.expose(2u), "second expose is idempotent");
    disb.set_faction(2u, "dolg");
    check(disb.effective_community(2u) == "dolg" && !disb.get(2u)->exposed, "faction change clears exposed");

    // seed_base_faction preserves active disguise, then expose reverts to the seeded base.
    disb.set_disguise(3u, true, "bandit");
    disb.seed_base_faction(3u, "freedom");
    check(disb.effective_community(3u) == "bandit", "seed_base_faction keeps active disguise");
    check(disb.expose(3u) && disb.effective_community(3u) == "freedom",
          "expose reverts to seeded base faction");

    check(xrr::preferred_actor_community_id("killer") == "actor_killer",
          "preferred_actor_community_id prefixes killer");
    check(xrr::preferred_actor_community_id("stalker") == "actor_stalker",
          "preferred_actor_community_id prefixes stalker");
    check(xrr::preferred_actor_community_id("actor_killer") == "actor_killer",
          "preferred_actor_community_id preserves actor_killer");
    check(xrr::preferred_actor_community_id("actor") == "actor",
          "preferred_actor_community_id preserves actor");
    check(xrr::preferred_actor_community_id("").empty(),
          "preferred_actor_community_id preserves empty");
    check(xrr::avatar_name_safe_for_server_str("Джеброні Аутфіт"),
          "avatar_name_safe_for_server_str accepts UTF-8 name");
    check(xrr::avatar_name_safe_for_server_str("Вовк"),
          "avatar_name_safe_for_server_str accepts short name");
    check(!xrr::avatar_name_safe_for_server_str(""),
          "avatar_name_safe_for_server_str rejects empty");
    check(!xrr::avatar_name_safe_for_server_str("name_stalker_0:lname_stalker_0"),
          "avatar_name_safe_for_server_str rejects :lname_ marker");

    // CommunityRelationBook: snapshot resets, delta updates.
    xrr::CommunityRelationBook rels;
    rels.set("old", "pair", 500);
    rels.apply(cr);
    check(!rels.get("old", "pair").has_value(), "snapshot clears prior pairs");
    check(rels.get("stalker", "bandit") == -1000, "snapshot applied pair");
    rels.apply({false, {{"stalker", "bandit", 250}}});
    check(rels.get("stalker", "bandit") == 250, "delta updates pair");
    auto batches = rels.snapshot_batches();
    check(batches.size() == 1 && batches[0].is_snapshot && batches[0].entries.size() == 2,
          "snapshot_batches produces single snapshot batch");
}

void test_stage6_wire_and_books()
{
    const xrr::TimeAdvanceRequest tar{11u, 3600u};
    auto tarw = xrr::encode_time_advance_request(tar);
    check(tarw && xrr::decode_time_advance_request(*tarw) == tar, "TIME_ADVANCE_REQUEST roundtrip");
    check(!xrr::encode_time_advance_request({0u, 100u}), "TIME_ADVANCE_REQUEST rejects 0 id");
    check(!xrr::encode_time_advance_request({1u, xrr::max_time_advance_seconds + 1u}),
          "TIME_ADVANCE_REQUEST rejects > 7d");
    for (std::size_t n = 0; n < tarw->size(); ++n)
        check(!xrr::decode_time_advance_request(std::span(*tarw).first(n)), "TIME_ADVANCE_REQUEST rejects truncation");

    const xrr::SleepRequest sr{5u, 8u, true};
    auto srw = xrr::encode_sleep_request(sr);
    check(srw && xrr::decode_sleep_request(*srw) == sr, "SLEEP_REQUEST roundtrip");
    check(!xrr::encode_sleep_request({5u, 25u, true}), "SLEEP_REQUEST rejects > 24h");

    const xrr::SleepBegin sb{8u, 987654321ULL};
    auto sbw = xrr::encode_sleep_begin(sb);
    check(sbw && xrr::decode_sleep_begin(*sbw) == sb, "SLEEP_BEGIN roundtrip");
    check(!xrr::encode_sleep_begin({8u, 0ULL}), "SLEEP_BEGIN rejects 0 target");

    const xrr::EmissionState em{xrr::EmissionKind::psi_storm, xrr::EmissionPhase::active, 12000u, 90000u, 777u};
    auto emw = xrr::encode_emission(xrr::MessageType::EMISSION, em);
    auto emsw = xrr::encode_emission(xrr::MessageType::EMISSION_SYNC_WITH, em);
    check(emw && xrr::decode_emission(xrr::MessageType::EMISSION, *emw) == em, "EMISSION roundtrip");
    check(emsw && xrr::decode_emission(xrr::MessageType::EMISSION_SYNC_WITH, *emsw) == em,
          "EMISSION_SYNC_WITH roundtrip");
    check(!xrr::decode_emission(xrr::MessageType::EMISSION_SYNC_WITH, *emw), "EMISSION type mismatch rejected");

    const xrr::AnomalyZonesSync az{3u, true, {{1200u, "zone_mine_acidic", 2u, true}, {1201u, "zone_gravi", 4u, false}}};
    auto azw = xrr::encode_anomaly_zones_sync(az);
    check(azw && xrr::decode_anomaly_zones_sync(*azw) == az, "ANOMALY_ZONES_SYNC roundtrip");
    check(!xrr::encode_anomaly_zones_sync({1u, false, {{1200u, "z", 5u, true}}}),
          "ANOMALY_ZONES_SYNC rejects invalid state");

    const xrr::ZoneStateEvent zs{1200u, 3u};
    auto zsw = xrr::encode_zone_state(zs);
    check(zsw && xrr::decode_zone_state(*zsw) == zs, "ZONE_STATE roundtrip");

    const xrr::PulseAnomalyEvent pa{1200u, {10.f, 2.f, -5.f}, 1.5f};
    auto paw = xrr::encode_pulse_anomaly(pa);
    check(paw && xrr::decode_pulse_anomaly(*paw) == pa, "PULSE_ANOMALY roundtrip");
    check(!xrr::encode_pulse_anomaly({1200u, {std::numeric_limits<float>::infinity(), 0.f, 0.f}, 1.f}),
          "PULSE_ANOMALY rejects Inf");

    const xrr::WorldEffectorEvent we{xrr::WorldEffectorKind::pp, "surge_fade.ppe", 0.8f, 3000u, true, false};
    auto wew = xrr::encode_world_effector(we);
    check(wew && xrr::decode_world_effector(*wew) == we, "WORLD_EFFECTOR roundtrip");
    auto wew_extra = *wew;
    wew_extra.push_back(1);
    check(!xrr::decode_world_effector(wew_extra), "WORLD_EFFECTOR rejects trailing byte");

    const xrr::LevelMusicEvent lm{"music\\wasteland2", 14500u, false};
    auto lmw = xrr::encode_level_music(lm);
    check(lmw && xrr::decode_level_music(*lmw) == lm, "LEVEL_MUSIC roundtrip");
    check(xrr::encode_level_music({"", 0u, true}).has_value(), "LEVEL_MUSIC allows empty track on stop");
    check(!xrr::encode_level_music({"", 0u, false}), "LEVEL_MUSIC rejects empty track when playing");

    const xrr::JoinTorridZones tz{{{1210u, 4.25f}, {1211u, 0.5f}}};
    auto tzw = xrr::encode_join_torrid_zones(tz);
    check(tzw && xrr::decode_join_torrid_zones(*tzw) == tz, "JOIN_TORRID_ZONES roundtrip");

    const xrr::JoinArtifactPaths jap{{{1300u, "esc_af_path_1", 2u, {0.f, 1.5f, 0.f}}}};
    auto japw = xrr::encode_join_artifact_paths(jap);
    check(japw && xrr::decode_join_artifact_paths(*japw) == jap, "JOIN_ARTIFACT_PATHS roundtrip");

    const xrr::ArtifactPosEvent ap{1300u, 42u, {1.f, 2.f, 3.f}};
    auto apw = xrr::encode_artifact_pos(ap);
    check(apw && xrr::decode_artifact_pos(*apw) == ap, "ARTIFACT_POS roundtrip");

    const xrr::ArtifactRevealEvent ar{1300u, true};
    auto arw = xrr::encode_artifact_reveal(ar);
    check(arw && xrr::decode_artifact_reveal(*arw) == ar, "ARTIFACT_REVEAL roundtrip");

    const xrr::DetectorBeepEvent db{2u, 1300u, 4.5f};
    auto dbw = xrr::encode_detector_beep(db);
    check(dbw && xrr::decode_detector_beep(*dbw) == db, "DETECTOR_BEEP roundtrip");
    check(!xrr::encode_detector_beep({2u, 1300u, 0.f}), "DETECTOR_BEEP rejects <=0 frequency");

    const xrr::PeerTeleportRequest ptr{3u, "l02_garbage", 300u, 12345u, {5.f, 1.f, -2.f}, 1.25f};
    auto ptrw = xrr::encode_peer_teleport_request(ptr);
    check(ptrw && xrr::decode_peer_teleport_request(*ptrw) == ptr, "PEER_TELEPORT_REQUEST roundtrip");

    const xrr::TeleportAllEvent tpa{3u, 77u, 555u, {-10.f, 2.f, 30.f}, 0.5f, 45.f};
    auto tpaw = xrr::encode_teleport_all(tpa);
    check(tpaw && xrr::decode_teleport_all(*tpaw) == tpa, "TELEPORT_ALL roundtrip");

    const xrr::AlifeTeleportEvent alt{1400u, "stalker_outfit", 120u, 9876u, {2.f, 0.f, 4.f}};
    auto altw = xrr::encode_alife_teleport(alt);
    check(altw && xrr::decode_alife_teleport(*altw) == alt, "ALIFE_TELEPORT roundtrip");

    const xrr::RestrictorEffectEvent re{1450u, 1u, "%+esc_quest_done%"};
    auto rew = xrr::encode_restrictor_effect(re);
    check(rew && xrr::decode_restrictor_effect(*rew) == re, "RESTRICTOR_EFFECT roundtrip");

    const xrr::JoinRoutes jr{true, {{"l01_escape", "l02_garbage"}, {"l02_garbage", "l03_agroprom"}}};
    auto jrw = xrr::encode_join_routes(jr);
    check(jrw && xrr::decode_join_routes(*jrw) == jr, "JOIN_ROUTES roundtrip");

    const xrr::RoutePair rp{"l01_escape", "l04_darkvalley"};
    auto rpw = xrr::encode_route_opened(rp);
    check(rpw && xrr::decode_route_opened(*rpw) == rp, "ROUTE_OPENED roundtrip");

    // Stage 6 arbiters / books.
    xrr::EmissionSyncBook em_book;
    em_book.set(em);
    check(em_book.active_states().size() == 1, "EmissionSyncBook tracks active emission");
    em_book.tick(80000u);
    check(em_book.active_states().empty(), "EmissionSyncBook expires finished emission");

    xrr::SleepVoteBook sleep_book;
    const std::array<std::uint64_t, 3> sleep_peers{1u, 2u, 3u};
    check(!sleep_book.set_vote(1u, 8u, true, sleep_peers).has_value(), "sleep waits for all peers");
    check(!sleep_book.set_vote(2u, 6u, true, sleep_peers).has_value(), "sleep still waits for peer 3");
    check(sleep_book.set_vote(3u, 10u, true, sleep_peers) == 6u, "sleep consensus uses min hours");
    check(sleep_book.ready_count() == 0, "sleep consensus resets votes");

    xrr::AnomalyZoneBook az_book;
    az_book.apply(az);
    az_book.set_state(1200u, 4u);
    check(az_book.get(1200u) && !az_book.get(1200u)->enabled, "AnomalyZoneBook state=4 disables zone");
    auto az_batches = az_book.snapshot_batches();
    check(az_batches.size() == 1 && az_batches[0].is_snapshot && az_batches[0].zones.size() == 2,
          "AnomalyZoneBook snapshot");

    xrr::ArtifactSyncBook af_book;
    af_book.apply_paths(jap);
    check(af_book.apply_pos({1300u, 10u, {1.f, 0.f, 0.f}}), "ArtifactSyncBook accepts seq 10");
    check(!af_book.apply_pos({1300u, 9u, {9.f, 0.f, 0.f}}), "ArtifactSyncBook drops older seq 9");
    check(af_book.apply_pos({1300u, 11u, {2.f, 0.f, 0.f}}), "ArtifactSyncBook accepts seq 11");
    af_book.set_visible(1300u, true);
    check(af_book.revealed_events().size() == 1 && af_book.snapshot_paths().paths.size() == 1,
          "ArtifactSyncBook tracks paths and reveals");

    xrr::RouteBook route_book;
    route_book.apply_snapshot(jr);
    check(route_book.has("l01_escape", "l02_garbage"), "RouteBook has snapshot route");
    check(!route_book.add({"l01_escape", "l02_garbage"}), "RouteBook deduplicates existing route");
    check(route_book.add(rp) && route_book.has("l01_escape", "l04_darkvalley"), "RouteBook adds new route");
}

void test_stage7_wire_and_books()
{
    // Helper to verify truncation and trailing bytes for any codec.
    auto check_bounds = [](const char* label, const xrr::WireBytes& bytes, auto&& decode_fn)
    {
        for (std::size_t n = 0; n < bytes.size(); ++n)
            check(!decode_fn(std::span(bytes).first(n)), label);
        auto extra = bytes;
        extra.push_back(0x42);
        check(!decode_fn(extra), label);
    };

    const xrr::JoinMapSpots jms{true, {{xrr::MapSpotFamily::sterrain, 100u, "circle_stalker", "hint_a", "esc_smart"}}};
    auto jmsw = xrr::encode_join_map_spots(jms);
    check(jmsw && xrr::decode_join_map_spots(*jmsw) == jms, "JOIN_MAP_SPOTS roundtrip");
    check_bounds("JOIN_MAP_SPOTS bounds", *jmsw, xrr::decode_join_map_spots);

    const xrr::MapSpotDelta msd{xrr::MapSpotDeltaOp::add, xrr::MapSpotFamily::stash, 101u, "treasure", "st_stash", "inv_box"};
    auto msdw = xrr::encode_map_spot_delta(msd);
    check(msdw && xrr::decode_map_spot_delta(*msdw) == msd, "MAP_SPOT_DELTA roundtrip");
    check_bounds("MAP_SPOT_DELTA bounds", *msdw, xrr::decode_map_spot_delta);

    const xrr::JoinStashSpots jss{true, {{101u, "treasure", "inv_box", "st_stash"}}};
    auto jssw = xrr::encode_join_stash_spots(jss);
    check(jssw && xrr::decode_join_stash_spots(*jssw) == jss, "JOIN_STASH_SPOTS roundtrip");
    check_bounds("JOIN_STASH_SPOTS bounds", *jssw, xrr::decode_join_stash_spots);

    const xrr::PdaStashReveal psr{101u, "st_secret"};
    auto psrw = xrr::encode_pda_stash_reveal(psr);
    check(psrw && xrr::decode_pda_stash_reveal(*psrw) == psr, "PDA_STASH_REVEAL roundtrip");
    check_bounds("PDA_STASH_REVEAL bounds", *psrw, xrr::decode_pda_stash_reveal);

    const xrr::SquadEntry sq{200u, 201u, "stalker", 77u, 555u, {1.f, 2.f, 3.f}, {201u, 202u}};
    const xrr::JoinSquadRegistry jsr{4u, true, {sq}};
    auto jsrw = xrr::encode_join_squad_registry(jsr);
    check(jsrw && xrr::decode_join_squad_registry(*jsrw) == jsr, "JOIN_SQUAD_REGISTRY roundtrip");
    check_bounds("JOIN_SQUAD_REGISTRY bounds", *jsrw, xrr::decode_join_squad_registry);

    const xrr::SquadDelta sqd{5u, xrr::SquadDeltaOp::move, sq};
    auto sqdw = xrr::encode_squad_registry(sqd);
    check(sqdw && xrr::decode_squad_registry(*sqdw) == sqd, "SQUAD_REGISTRY roundtrip");
    check_bounds("SQUAD_REGISTRY bounds", *sqdw, xrr::decode_squad_registry);

    xrr::MapMarkEvent mm_up;
    mm_up.op = xrr::MapMarkOp::upsert;
    mm_up.mark = {7u, "l01_escape", {3.f, 4.f, 5.f}, 2u, "Camp", 2u, 0xFF55CCFFu};
    auto mmw = xrr::encode_map_mark(mm_up);
    check(mmw && xrr::decode_map_mark(*mmw) == mm_up, "MAP_MARK upsert roundtrip");
    check_bounds("MAP_MARK upsert bounds", *mmw, xrr::decode_map_mark);

    xrr::MapMarkEvent mm_rm;
    mm_rm.op = xrr::MapMarkOp::remove;
    mm_rm.mark.id = 7u;
    auto mmrw = xrr::encode_map_mark(mm_rm);
    check(mmrw && xrr::decode_map_mark(*mmrw) == mm_rm, "MAP_MARK remove roundtrip");

    xrr::MapMarkEvent mm_snap;
    mm_snap.op = xrr::MapMarkOp::snapshot;
    mm_snap.next_id = 8u;
    mm_snap.snapshot = {mm_up.mark};
    auto mmsw = xrr::encode_map_mark(mm_snap);
    check(mmsw && xrr::decode_map_mark(*mmsw) == mm_snap, "MAP_MARK snapshot roundtrip");

    xrr::MapMarkEvent mm_foc;
    mm_foc.op = xrr::MapMarkOp::focus;
    mm_foc.focus = {2u, xrr::PartyFocusKind::task, "esc_task_1"};
    auto mmfw = xrr::encode_map_mark(mm_foc);
    check(mmfw && xrr::decode_map_mark(*mmfw) == mm_foc, "MAP_MARK focus roundtrip");

    const xrr::PlayerTagEvent pte{xrr::PlayerTagOp::place, 2u, "Wolf", xrr::PlayerTagKind::spot,
                                  true, 0xffffu, "l01_escape", {10.f, 1.f, -5.f}, 8000u, 0xFF55CCFFu};
    auto ptew = xrr::encode_player_tag(pte);
    check(ptew && xrr::decode_player_tag(*ptew) == pte, "PLAYER_TAG place roundtrip");
    check_bounds("PLAYER_TAG place bounds", *ptew, xrr::decode_player_tag);
    check(!xrr::encode_player_tag({xrr::PlayerTagOp::place, 0u, "X", xrr::PlayerTagKind::spot, false, 0xffffu, "l01_escape", {}, 0u, 0u}),
          "PLAYER_TAG rejects owner=0");

    const xrr::GameNewsEvent gn{"st_cap", "st_body", "ui_icon", 100u, 5000u, 1u, "snd_beep", true, true};
    auto gnw = xrr::encode_game_news(gn);
    check(gnw && xrr::decode_game_news(*gnw) == gn, "GAME_NEWS roundtrip");
    check_bounds("GAME_NEWS bounds", *gnw, xrr::decode_game_news);

    const xrr::PeerScreenMsgEvent psm{1u, "Stash"};
    auto psmw = xrr::encode_peer_screen_msg(psm);
    check(psmw && xrr::decode_peer_screen_msg(*psmw) == psm, "PEER_SCREEN_MSG roundtrip");
    check_bounds("PEER_SCREEN_MSG bounds", *psmw, xrr::decode_peer_screen_msg);

    const xrr::StatIncrementEvent sti{"killed_stalkers", 2u, 15, -5};
    auto stiw = xrr::encode_stat_increment(sti);
    check(stiw && xrr::decode_stat_increment(*stiw) == sti, "STAT_INCREMENT roundtrip");
    check_bounds("STAT_INCREMENT bounds", *stiw, xrr::decode_stat_increment);

    const xrr::RankingRequest rreq{1234u};
    auto rreqw = xrr::encode_ranking_request(rreq);
    check(rreqw && xrr::decode_ranking_request(*rreqw) == rreq, "RANKING_REQUEST roundtrip");
    check_bounds("RANKING_REQUEST bounds", *rreqw, xrr::decode_ranking_request);

    const xrr::RankingResponse rrsp{3u, {{"Host", 1500u, "stalker", 250, "ui_icon", "veteran", "good"}}};
    auto rrspw = xrr::encode_ranking_response(rrsp);
    check(rrspw && xrr::decode_ranking_response(*rrspw) == rrsp, "RANKING_RESPONSE roundtrip");
    check_bounds("RANKING_RESPONSE bounds", *rrspw, xrr::decode_ranking_response);

    const xrr::StringListBulk achv_bulk{true, {"tourist", "detective"}};
    auto abw = xrr::encode_string_list_bulk(xrr::MessageType::JOIN_ACHIEVEMENTS, achv_bulk);
    check(abw && xrr::decode_string_list_bulk(xrr::MessageType::JOIN_ACHIEVEMENTS, *abw) == achv_bulk,
          "JOIN_ACHIEVEMENTS roundtrip");
    check_bounds("JOIN_ACHIEVEMENTS bounds", *abw,
        [](auto sp) { return xrr::decode_string_list_bulk(xrr::MessageType::JOIN_ACHIEVEMENTS, sp); });

    auto aew = xrr::encode_named_unlock(xrr::MessageType::ACHIEVEMENT_EARNED, "tourist");
    check(aew && xrr::decode_named_unlock(xrr::MessageType::ACHIEVEMENT_EARNED, *aew) == "tourist",
          "ACHIEVEMENT_EARNED roundtrip");

    const xrr::StringListBulk enc_bulk{true, {"encyclopedia__notes_1"}};
    auto ebw = xrr::encode_string_list_bulk(xrr::MessageType::JOIN_ENCYCLOPEDIA, enc_bulk);
    check(ebw && xrr::decode_string_list_bulk(xrr::MessageType::JOIN_ENCYCLOPEDIA, *ebw) == enc_bulk,
          "JOIN_ENCYCLOPEDIA roundtrip");

    auto euw = xrr::encode_named_unlock(xrr::MessageType::ENCYCLOPEDIA_UNLOCKED, "encyclopedia__notes_1");
    check(euw && xrr::decode_named_unlock(xrr::MessageType::ENCYCLOPEDIA_UNLOCKED, *euw) == "encyclopedia__notes_1",
          "ENCYCLOPEDIA_UNLOCKED roundtrip");

    const xrr::RfBindEvent rfb{true, {{"l01_escape", 150u, 240u}}, {{151u, 180u, 250u}}, {152u}};
    auto rfbw = xrr::encode_rf_bind(rfb);
    check(rfbw && xrr::decode_rf_bind(*rfbw) == rfb, "RF_BIND roundtrip");
    check_bounds("RF_BIND bounds", *rfbw, xrr::decode_rf_bind);

    const xrr::RadioChannelState rch{2u, 1u, "ident_01"};
    auto rchw = xrr::encode_radio_channel_state(rch);
    check(rchw && xrr::decode_radio_channel_state(*rchw) == rch, "RADIO_CHANNEL_STATE roundtrip");
    check_bounds("RADIO_CHANNEL_STATE bounds", *rchw, xrr::decode_radio_channel_state);
    check(!xrr::encode_radio_channel_state({0u, 0u, "x"}), "RADIO_CHANNEL_STATE rejects channel=0");

    // Stage 7 books invariants.
    xrr::MapSpotBook spots;
    spots.apply_delta(msd);
    check(spots.has_spot(101u, "treasure"), "MapSpotBook adds stash");
    spots.apply_delta({xrr::MapSpotDeltaOp::remove, xrr::MapSpotFamily::stash, 101u, "treasure", {}, {}});
    check(!spots.has_spot(101u, "treasure") && spots.is_removed(101u, "treasure"), "MapSpotBook tombstones remove");
    check(spots.apply_join_stashes(jss).empty(), "MapSpotBook blocks removed stash resurrection on join");

    xrr::MapMarkBook marks;
    auto added = marks.add({0u, "l01_escape", {1.f, 2.f, 3.f}, 1u, "Base", 0u, 0xFFFFFFFFu}, 2u);
    check(added && added->id == 1u && added->owner == 2u, "MapMarkBook stamps owner");
    auto edited = marks.edit({1u, "l01_escape", {1.f, 2.f, 3.f}, 3u, "Camp", 999u, 0xFF00FF00u});
    check(edited && edited->owner == 2u && edited->text == "Camp", "MapMarkBook preserves original owner on edit");
    check(marks.remove(1u) && marks.snapshot_event().snapshot.empty(), "MapMarkBook removes permanently");

    xrr::PingTagBook pings;
    check(pings.place(pte, 1000u), "PingTagBook places ping");
    check(!pings.place(pte, 1100u), "PingTagBook toggles off same-owner re-ping");
    check(pings.place(pte, 2000u), "PingTagBook re-places after toggle");
    check(pings.tick(10500u).size() == 1 && pings.size() == 0, "PingTagBook expires ping");
    check(pings.place({xrr::PlayerTagOp::place, 2u, "W", xrr::PlayerTagKind::entity, true, 500u, "", {}, 0u, 0u}, 100u),
          "PingTagBook places entity ping");
    check(pings.place({xrr::PlayerTagOp::place, 3u, "G", xrr::PlayerTagKind::spot, false, 0xffffu, "l01_escape", {1.f, 0.f, 1.f}, 0u, 0u}, 100u),
          "PingTagBook places spot ping");
    check(pings.on_level_change().size() == 1 && pings.size() == 1 && pings.get(3u) != nullptr,
          "PingTagBook drops entity ping but keeps spot ping across level change");

    xrr::SquadRegistryBook squads;
    squads.upsert(sq);
    check(!squads.catchup_deltas_for_peer(2u).has_value(), "SquadRegistryBook requires full snapshot for new peer");
    squads.mark_peer_synced(2u);
    auto mv = sq;
    mv.pos.x = 12.f;
    squads.move(mv);
    auto catchup = squads.catchup_deltas_for_peer(2u);
    check(catchup && catchup->size() == 1 && (*catchup)[0].op == xrr::SquadDeltaOp::move,
          "SquadRegistryBook sends delta catchup after level change");
    squads.on_peer_disconnected(2u);
    check(!squads.catchup_deltas_for_peer(2u).has_value(), "SquadRegistryBook resets peer on disconnect");

    xrr::SharedProgressBook prog;
    check(prog.earn_achievement("tourist") && !prog.earn_achievement("tourist"), "SharedProgressBook dedupes achv");
    check(prog.unlock_encyclopedia("encyclopedia__notes_1") && !prog.unlock_encyclopedia("encyclopedia__notes_1"),
          "SharedProgressBook dedupes ency");
    prog.apply_rf_bind(rfb);
    check(prog.rf_stash_count() == 1 && prog.rf_target_count() == 1, "SharedProgressBook applies RF bulk");
    prog.apply_rf_bind({false, {}, {}, {151u}});
    check(prog.rf_target_count() == 0, "SharedProgressBook removes RF target");
    prog.set_radio_channel(rch);
    check(prog.radio_channels().size() == 1, "SharedProgressBook tracks Zone FM channel");
}

void test_stage8_wire_and_books()
{
    // 1. JOIN_DESTROYED_OBJECTS
    const xrr::JoinDestroyedObjects jdo{{2500u, 2501u, 2502u}};
    auto b = xrr::encode_join_destroyed_objects(jdo);
    check(b.has_value(), "encode_join_destroyed_objects");
    auto djdo = xrr::decode_join_destroyed_objects(*b);
    check(djdo && *djdo == jdo, "decode_join_destroyed_objects");

    // 2. DESTROYABLE_DESTROY
    const xrr::DestroyableDestroy dd{2503u, {0.f, 1.f, 0.f}};
    b = xrr::encode_destroyable_destroy(dd);
    check(b.has_value(), "encode_destroyable_destroy");
    auto ddd = xrr::decode_destroyable_destroy(*b);
    check(ddd && *ddd == dd, "decode_destroyable_destroy");

    // 3. EXPLOSIVE_EXPLODE
    const xrr::ExplosiveExplode ex{2504u, 2u, {10.f, 2.f, -3.f}, {0.f, 1.f, 0.f}};
    b = xrr::encode_explosive_explode(ex);
    check(b.has_value(), "encode_explosive_explode");
    auto dex = xrr::decode_explosive_explode(*b);
    check(dex && *dex == ex, "decode_explosive_explode");

    // 4. PEER_DESTROYABLE_HIT
    const xrr::PeerDestroyableHit pdh{2u, 2505u, 3u, 6u, 0.5f, 12.f, {1.f, 0.f, 0.f}, {0.1f, 0.2f, 0.3f}, 0.25f, true};
    b = xrr::encode_peer_destroyable_hit(pdh);
    check(b.has_value(), "encode_peer_destroyable_hit");
    auto dpdh = xrr::decode_peer_destroyable_hit(*b);
    check(dpdh && *dpdh == pdh, "decode_peer_destroyable_hit");
    check(!xrr::encode_peer_destroyable_hit({0u, 2505u, 0u, 0u, 1.f, 1.f, {}, {}, 0.f, false}).has_value(),
          "reject zero sender on PEER_DESTROYABLE_HIT");

    // 5. PHYS_STATE_BULK (quantized quat & vel)
    const xrr::PhysStateBulk psb{1000u, {{2510u, xrr::phys_flag_enabled, {1.f, 2.f, 3.f}, {0.f, 0.f, 0.f, 1.f}, {1.f, 0.f, -2.f}, {0.f, 0.5f, 0.f}}}};
    b = xrr::encode_phys_state_bulk(psb);
    check(b.has_value(), "encode_phys_state_bulk");
    auto dpsb = xrr::decode_phys_state_bulk(*b);
    check(dpsb && dpsb->server_ms == 1000u && dpsb->entries.size() == 1 &&
          dpsb->entries[0].object_id == 2510u &&
          (dpsb->entries[0].flags & xrr::phys_flag_has_linvel) != 0 &&
          (dpsb->entries[0].flags & xrr::phys_flag_has_angvel) != 0,
          "decode_phys_state_bulk");

    // 6. PHYS_IMPULSE
    const xrr::PhysImpulseEvent imp{2510u, {0.f, 0.1f, 0.f}, {0.f, 0.f, 1.f}, 25.f, 0u};
    b = xrr::encode_phys_impulse(imp);
    check(b.has_value(), "encode_phys_impulse");
    auto dimp = xrr::decode_phys_impulse(*b);
    check(dimp && *dimp == imp, "decode_phys_impulse");
    check(!xrr::encode_phys_impulse({2510u, {}, {0.f, 1.f, 0.f}, -5.f, 0u}).has_value(),
          "reject negative impulse");
    check(!xrr::encode_phys_impulse({2510u, {}, {0.f, 1.f, 0.f}, std::numeric_limits<float>::quiet_NaN(), 0u}).has_value(),
          "reject NaN impulse");

    // 7. CORPSE_POSE
    const xrr::CorpsePoseBulk cpb{2000u, {{2520u, xrr::corpse_flag_settled, {{{1.f, 0.f, 2.f}, {0.f, 0.f, 0.f, 1.f}}, {{1.5f, 0.f, 2.f}, {0.f, 0.f, 0.f, 1.f}}}}}};
    b = xrr::encode_corpse_pose(cpb);
    check(b.has_value(), "encode_corpse_pose");
    auto dcpb = xrr::decode_corpse_pose(*b);
    check(dcpb && dcpb->server_ms == 2000u && dcpb->corpses.size() == 1 &&
          dcpb->corpses[0].corpse_id == 2520u && dcpb->corpses[0].flags == xrr::corpse_flag_settled &&
          dcpb->corpses[0].elems.size() == 2,
          "decode_corpse_pose");

    // 8. CORPSE_DRAG
    const xrr::CorpseDragEvent cd{2u, 2520u, true, 7u};
    b = xrr::encode_corpse_drag(cd);
    check(b.has_value(), "encode_corpse_drag");
    auto dcd = xrr::decode_corpse_drag(*b);
    check(dcd && *dcd == cd, "decode_corpse_drag");

    // 9. WORLD_OBJECT_SPAWN
    const xrr::WorldObjectSpawn wos{2530u, "ph_skeleton_object", "physics\\box\\box_wood_01", {4.f, 1.f, -2.f}, {0.f, 0.f, 0.f, 1.f}, 555u, 77u, 2529u, 3u};
    b = xrr::encode_world_object_spawn(wos);
    check(b.has_value(), "encode_world_object_spawn");
    auto dwos = xrr::decode_world_object_spawn(*b);
    check(dwos && *dwos == wos, "decode_world_object_spawn");

    // 10. WORLD_OBJECT_REMOVE
    const xrr::WorldObjectRemove wor{2530u, "ph_skeleton_object"};
    b = xrr::encode_world_object_remove(wor);
    check(b.has_value(), "encode_world_object_remove");
    auto dwor = xrr::decode_world_object_remove(*b);
    check(dwor && *dwor == wor, "decode_world_object_remove");
    check(!xrr::encode_world_object_remove({2530u, ""}).has_value(), "reject empty section WORLD_OBJECT_REMOVE");

    // 11. STATIC_RELEASED
    const xrr::StaticReleasedBulk srb{{{2540u, "physic_object"}, {2541u, "lights_hanging_lamp"}}};
    b = xrr::encode_static_released(srb);
    check(b.has_value(), "encode_static_released");
    auto dsrb = xrr::decode_static_released(*b);
    check(dsrb && *dsrb == srb, "decode_static_released");
    check(!xrr::encode_static_released({{{2540u, ""}}}).has_value(), "reject empty section STATIC_RELEASED");

    // 12. DESPAWN_REQUEST
    const xrr::DespawnRequest dr{2550u, "item_sleepbag"};
    b = xrr::encode_despawn_request(dr);
    check(b.has_value(), "encode_despawn_request");
    auto ddr = xrr::decode_despawn_request(*b);
    check(ddr && *ddr == dr, "decode_despawn_request");
    check(!xrr::encode_despawn_request({0u, "actor"}).has_value(), "reject id=0 DESPAWN_REQUEST");
    check(!xrr::encode_despawn_request({2550u, ""}).has_value(), "reject empty section DESPAWN_REQUEST");

    // 13. PEER_MINE_PLANT
    const xrr::PeerMinePlant pmp{"mine_new", 1u, 5u, {10.f, 0.f, 15.f}, 555u, 77u};
    b = xrr::encode_peer_mine_plant(pmp);
    check(b.has_value(), "encode_peer_mine_plant");
    auto dpmp = xrr::decode_peer_mine_plant(*b);
    check(dpmp && *dpmp == pmp, "decode_peer_mine_plant");

    // --- State books ---
    xrr::DestroyedObjectBook dbook;
    check(dbook.mark_exploded(2504u) && !dbook.mark_exploded(2504u), "DestroyedObjectBook prevents double explosion");
    check(dbook.is_destroyed(2504u) && dbook.is_exploded(2504u), "DestroyedObjectBook records destroyed+exploded");
    dbook.prune(2504u);
    check(!dbook.is_destroyed(2504u) && dbook.mark_exploded(2504u), "DestroyedObjectBook prunes recycled ID");
    check(!dbook.snapshot_chunks().empty(), "DestroyedObjectBook produces join snapshot chunks");

    xrr::PhysKinRingBook kbook;
    check(kbook.push(2510u, 100u, false, {0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 1.f}), "PhysKinRingBook push 1");
    check(!kbook.push(2510u, 90u, false, {9.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 1.f}), "PhysKinRingBook drops reordered stamp");
    check(kbook.push(2510u, 200u, false, {10.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 1.f}), "PhysKinRingBook push 2");
    xrr::Stage8Vec3 sp{}, lv{};
    xrr::Stage8Quat sq{};
    check(kbook.sample(2510u, 270u, 16u, sp, sq, lv) && sp.x > 0.f && sp.x < 10.f && lv.x > 90.f,
          "PhysKinRingBook interpolates position and velocity");

    xrr::CorpseDragBook dragbook;
    auto c1 = dragbook.claim(2u, 2520u);
    check(!c1.displaced_owner && dragbook.holder_of(2520u) == 2u, "CorpseDragBook claim");
    auto c2 = dragbook.claim(3u, 2520u);
    check(c2.displaced_owner == 2u && dragbook.holder_of(2520u) == 3u && !dragbook.corpse_of(2u),
          "CorpseDragBook displaces previous owner");
    check(dragbook.on_peer_disconnected(3u) == 2520u && dragbook.size() == 0,
          "CorpseDragBook releases on disconnect");

    xrr::CorpsePoseRingBook cbook;
    const std::array<xrr::CorpseElemPoseWire, 2> e1{{{{0.f, 0.f, 0.f}, {}}, {{1.f, 0.f, 0.f}, {}}}};
    const std::array<xrr::CorpseElemPoseWire, 2> e2{{{{2.f, 0.f, 0.f}, {}}, {{3.f, 0.f, 0.f}, {}}}};
    check(cbook.push(2520u, 100u, false, e1, 100u) && cbook.push(2520u, 200u, true, e2, 200u),
          "CorpsePoseRingBook pushes awake + settled");
    std::vector<xrr::CorpseElemPoseWire> out_e;
    bool settled_done = false;
    check(cbook.sample(2520u, 250u, out_e, settled_done) && settled_done && out_e.size() == 2 && out_e[0].pos.x == 2.f,
          "CorpsePoseRingBook signals settled completion");

    xrr::WorldObjectTracker wot;
    wot.park_spawn(wos);
    check(wot.has_parked(2530u) && wot.parked_count() == 1, "WorldObjectTracker parks spawn");
    wot.forget(2530u);
    check(wot.parked_count() == 0, "WorldObjectTracker forgets spawn");
    check(xrr::WorldObjectTracker::section_matches("box_a", "box_a") &&
          !xrr::WorldObjectTracker::section_matches("box_a", "box_b"),
          "WorldObjectTracker section fingerprint");
    check(!xrr::WorldObjectTracker::can_despawn_entity(0u, "actor", "actor", false) &&
          !xrr::WorldObjectTracker::can_despawn_entity(2550u, "stalker", "stalker", true) &&
          xrr::WorldObjectTracker::can_despawn_entity(2550u, "sleepbag", "sleepbag", false),
          "WorldObjectTracker despawn guard");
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
    test_combat_and_revive();
    test_npc_behavior_and_factions();
    test_stage6_wire_and_books();
    test_stage7_wire_and_books();
    test_stage8_wire_and_books();
    return 0;
}
