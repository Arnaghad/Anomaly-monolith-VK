#include "net/xrr_lan_session.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <thread>

namespace
{
using namespace std::chrono_literals;
using State = xrr::LanSession::State;
using CharacterState = xrr::LanSession::CharacterState;
using WorldRowsState = xrr::LanSession::WorldRowsState;

xrr::PackedWorldRows world_rows_fixture()
{
    xrr::PackedWorldRows cut;
    cut.packed.resize(9 * xrr::world_rows_chunk_size + 23);
    for (std::size_t i = 0; i < cut.packed.size(); ++i)
        cut.packed[i] = static_cast<std::uint8_t>(i % 251);
    cut.raw_size = 1000000;
    cut.raw_crc = 0x12345678;
    cut.packed_crc = 0x87654321;
    return cut;
}

xrr::Hello make_hello(bool hosting, bool incompatible_config)
{
    return xrr::Hello{
        .build = std::string(xrr::build_version()),
        .player_id = hosting ? 1u : 2u,
        .nickname = hosting ? "Host" : "Guest",
        .config_crc = incompatible_config ? 207u : 206u,
        .task_crc = 34,
        .world_crc = 42,
        .config_files = {{"system.ltx", 195}},
    };
}
}

int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;
    const std::string_view mode = argv[1];
    xrr::LanSession session;
    const std::string address = std::string("127.0.0.1:") + argv[2];
    if (mode == "cancel")
    {
        const auto hello = make_hello(false, false);
        for (const auto* invalid : {"127.0.0.1:0", "127.0.0.1:123junk", "256.0.0.1:27015"})
            if (session.join(invalid, hello) || session.state() != State::idle)
                return 1;

        for (int i = 0; i < 2; ++i)
        {
            if (!session.join(address, hello) || session.state() != State::connecting)
                return 1;
            session.stop();
            session.poll();
            if (session.state() != State::idle || session.character_state() != CharacterState::unavailable ||
                !session.error().empty())
                return 1;
        }
        if (session.set_net_sim({-1, 0.f, 0.f, 25}) ||
            session.set_net_sim({5000, 0.f, 0.f, 25}) ||
            session.set_net_sim({0, 101.f, 0.f, 25}) ||
            session.set_net_sim({0, 0.f, -5.f, 25}) ||
            !session.set_net_sim({50, 2.f, 0.f, 25}) ||
            !session.net_sim().active() ||
            !session.set_net_sim({}) ||
            session.net_sim().active())
            return 1;
        return 0;
    }

    if (mode == "serve-multi" || mode == "connect-multi-1" || mode == "connect-multi-2" ||
        mode == "connect-multi-dup-nick")
    {
        const bool is_multi_host = (mode == "serve-multi");
        const std::uint64_t my_id = is_multi_host ? 1u : (mode == "connect-multi-1" ? 2u : (mode == "connect-multi-2" ? 3u : 99u));
        const std::string my_nick = is_multi_host ? "Хост" : (mode == "connect-multi-1" ? "Вовк" : (mode == "connect-multi-2" ? "Стрілець" : "вовк"));
        const xrr::Hello multi_hello{
            .build = std::string(xrr::build_version()),
            .player_id = my_id,
            .nickname = my_nick,
            .config_crc = 206u,
            .task_crc = 34,
            .world_crc = 42,
            .config_files = {{"system.ltx", 195}},
        };
        if (is_multi_host ? !session.host(std::string("0.0.0.0:") + argv[2], multi_hello)
                          : !session.join(address, multi_hello))
        {
            std::cerr << session.error() << '\n';
            return 1;
        }
        if (is_multi_host)
            std::cout << "Listening" << std::endl;

        const auto world = world_rows_fixture();
        const xrr::LoadLevelTarget target{.level_name = "l01_escape", .lvid = 100, .gvid = 10};
        const xrr::WorldCreateBundle create_bundle{
            .lease_ids = {101, 102}, .host_game_time_ms = 1000, .host_time_factor = 1.f,
            .faction = "stalker", .join_health = 1.f, .m_data = {1}, .mdata_at = 1000,
        };
        const xrr::PlayerRoster expected_roster3{{
            {1u, "Хост", "stalker", true},
            {2u, "Вовк", "stalker", false},
            {3u, "Стрілець", "csky", false},
        }};
        const xrr::PlayerRoster expected_roster2{{
            {1u, "Хост", "stalker", true},
            {3u, "Стрілець", "csky", false},
        }};
        const xrr::PlayerState g1_state{.player_id = 2u, .seq = 1, .mask = xrr::ai_pos, .pos = {1.f, 2.f, 3.f}};
        const xrr::PlayerState g2_state{.player_id = 3u, .seq = 1, .mask = xrr::ai_pos, .pos = {4.f, 5.f, 6.f}};
        const xrr::PlayerEquipped g1_eq{.player_id = 2u, .weapon = "wpn_ak74", .active_slot = 2};
        const xrr::PlayerChat g1_chat{2u, "Вовк", "Привіт, Стрілець!"};
        const xrr::PlayerChat g2_chat{3u, "Стрілець", "Здоров, Вовк!"};
        const xrr::PlayerChat h_final_chat{1u, "Хост", "Гість 1 вийшов"};
        const xrr::ItemIntent shared_intent{xrr::ItemIntentOp::take, 500, 0xffff, {}};

        bool sent_join_2 = false, sent_join_3 = false, sent_roster3 = false, sent_roster2 = false;
        bool g1_ready = false, g2_ready = false;
        bool host_intent_2 = false, host_intent_3 = false;
        bool host_chat_2 = false, host_chat_3 = false;
        bool host_saw_g1_disc = false;
        bool sent_g1 = false, sent_g2 = false, selected_local = false;
        bool got_roster3 = false, got_roster2 = false;
        bool got_peer_state = false, got_peer_chat = false, got_g1_eq = false, got_final_chat = false;
        bool got_load = false, got_rows = false, got_create = false;

        const auto deadline = std::chrono::steady_clock::now() + 20s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            session.poll();
            if (mode == "connect-multi-dup-nick")
            {
                if (session.error() == xrr::hello_error_text(xrr::HelloError::duplicate_nickname) &&
                    session.error_key() == "ui_xrr_err_duplicate_nickname")
                    return 0;
                if (session.state() == State::idle && !session.error().empty())
                {
                    std::cerr << "dup-nick unexpected error: " << session.error() << '\n';
                    return 1;
                }
                std::this_thread::sleep_for(2ms);
                continue;
            }
            if (is_multi_host)
            {
                for (const auto& p : session.connected_peers())
                {
                    if (p.peer_id == 2u && p.character_state == CharacterState::selected &&
                        p.world_rows_state == WorldRowsState::waiting && !sent_join_2)
                    {
                        if (!session.send_world_join_to(2u, target, world, create_bundle))
                            return 1;
                        sent_join_2 = true;
                    }
                    if (p.peer_id == 3u && p.character_state == CharacterState::selected &&
                        p.world_rows_state == WorldRowsState::waiting && !sent_join_3)
                    {
                        if (!session.send_world_join_to(3u, target, world, create_bundle))
                            return 1;
                        sent_join_3 = true;
                    }
                }
                for (const auto id : session.take_peer_lives())
                {
                    if (id == 2u) g1_ready = true;
                    if (id == 3u) g2_ready = true;
                }
                if (g1_ready && g2_ready && !sent_roster3)
                {
                    if (!session.send_player_roster(expected_roster3))
                        return 1;
                    sent_roster3 = true;
                }
                for (const auto& st : session.take_player_states())
                    session.send_player_state(st, true, st.player_id);
                for (const auto& act : session.take_player_actions())
                {
                    if (const auto* eq = std::get_if<xrr::PlayerEquipped>(&act))
                        session.send_player_equipped(*eq, eq->player_id);
                }
                for (const auto& chat : session.take_player_chats())
                {
                    if (chat == g1_chat) host_chat_2 = true;
                    if (chat == g2_chat) host_chat_3 = true;
                    session.send_player_chat(chat, chat.player_id);
                }
                while (const auto* intent = session.next_peer_item_intent())
                {
                    if (intent->value.item_id != 500)
                        return 1;
                    if (intent->peer_id == 2u) host_intent_2 = true;
                    if (intent->peer_id == 3u) host_intent_3 = true;
                    session.pop_item_intent();
                }
                for (const auto dropped : session.take_disconnected_peers())
                {
                    if (dropped == 2u)
                    {
                        host_saw_g1_disc = true;
                        if (session.connected_peer_count() == 1 && !sent_roster2)
                        {
                            if (!session.send_player_roster(expected_roster2) ||
                                !session.send_player_chat(h_final_chat))
                                return 1;
                            sent_roster2 = true;
                        }
                    }
                    else if (dropped == 3u && host_saw_g1_disc && sent_roster2 &&
                             host_intent_2 && host_intent_3 && host_chat_2 && host_chat_3)
                    {
                        return session.connected_peer_count() == 0 ? 0 : 1;
                    }
                }
            }
            else
            {
                const bool is_g1 = (mode == "connect-multi-1");
                if (is_g1 && !selected_local && session.state() == State::connected &&
                    session.character_state() == CharacterState::choosing)
                    std::cout << "G1_CONNECTED" << std::endl;
                if (session.character_state() == CharacterState::choosing)
                    session.select_character(is_g1 ? "stalker" : "csky");
                if (session.character_state() == CharacterState::selected)
                    selected_local = true;
                if (session.take_load_level()) got_load = true;
                if (session.take_world_rows()) got_rows = true;
                if (session.take_world_create()) got_create = true;
                if (selected_local && got_load && got_rows && got_create && !sent_g1 && is_g1)
                {
                    if (!session.send_peer_live())
                        return 1;
                    sent_g1 = true;
                }
                if (selected_local && got_load && got_rows && got_create && !sent_g2 && !is_g1)
                {
                    if (!session.send_peer_live())
                        return 1;
                    sent_g2 = true;
                }
                if (auto r = session.take_player_roster())
                {
                    if (*r == expected_roster3 && !got_roster3)
                    {
                        got_roster3 = true;
                        if (is_g1)
                        {
                            if (!session.send_player_state(g1_state, true) ||
                                !session.send_player_equipped(g1_eq) ||
                                !session.send_player_chat(g1_chat) ||
                                !session.send_item_intent(shared_intent))
                                return 1;
                        }
                        else
                        {
                            if (!session.send_player_state(g2_state, true) ||
                                !session.send_player_chat(g2_chat) ||
                                !session.send_item_intent(shared_intent))
                                return 1;
                        }
                    }
                    else if (!is_g1 && *r == expected_roster2)
                    {
                        got_roster2 = true;
                    }
                }
                for (const auto& st : session.take_player_states())
                {
                    if (is_g1 && st == g2_state) got_peer_state = true;
                    if (!is_g1 && st == g1_state) got_peer_state = true;
                }
                for (const auto& act : session.take_player_actions())
                {
                    if (!is_g1)
                        if (const auto* eq = std::get_if<xrr::PlayerEquipped>(&act); eq && *eq == g1_eq)
                            got_g1_eq = true;
                }
                for (const auto& chat : session.take_player_chats())
                {
                    if (is_g1 && chat == g2_chat) got_peer_chat = true;
                    if (!is_g1 && chat == g1_chat) got_peer_chat = true;
                    if (!is_g1 && chat == h_final_chat) got_final_chat = true;
                }
                if (is_g1 && got_roster3 && got_peer_state && got_peer_chat)
                {
                    const auto flush_until = std::chrono::steady_clock::now() + 150ms;
                    while (std::chrono::steady_clock::now() < flush_until)
                    {
                        session.poll();
                        std::this_thread::sleep_for(2ms);
                    }
                    return 0;
                }
                if (!is_g1 && got_roster3 && got_roster2 && got_peer_state && got_g1_eq && got_peer_chat && got_final_chat)
                    return 0;
            }
            std::this_thread::sleep_for(2ms);
        }
        std::cerr << mode << " timed out: " << session.error() << '\n';
        return 1;
    }

    const bool lag_loss = mode == "serve-lag-loss" || mode == "connect-lag-loss";
    const bool reorder = mode == "serve-reorder" || mode == "connect-reorder";
    const bool hosting = mode == "serve" || mode == "reject-config" ||
        mode == "serve-lag-loss" || mode == "serve-reorder";
    const bool mismatch = mode == "connect-different-config" || mode == "reject-config";
    if (!hosting && mode != "connect" && !mismatch && !lag_loss && !reorder)
        return 2;

    if (lag_loss && !session.set_net_sim({.lag_ms = 50, .loss_pct = 2.f}))
        return 1;
    if (reorder && !session.set_net_sim({.lag_ms = 20, .loss_pct = 0.f, .reorder_pct = 15.f, .reorder_ms = 25}))
        return 1;

    const auto hello = make_hello(hosting, !hosting && mismatch);
    if (hosting ? !session.host(std::string("0.0.0.0:") + argv[2], hello) : !session.join(address, hello))
    {
        std::cerr << session.error() << '\n';
        return 1;
    }
    if (hosting)
        std::cout << "Listening" << std::endl;

    bool selected = false;
    const auto world = world_rows_fixture();
    const xrr::LoadLevelTarget target{
        .level_name = "l01_escape",
        .lvid = 55555,
        .gvid = 77,
        .x = -10.5f,
        .y = 2.0f,
        .z = 30.25f,
        .yaw = 0.75f,
    };
    const xrr::WorldCreateBundle create_bundle{
        .lease_ids = {101, 102, 103},
        .host_game_time_ms = 987654321ULL,
        .host_time_factor = 6.f,
        .faction = "csky",
        .join_health = 0.9f,
        .m_data = {0x01, 0x00, 0x42, 0xff},
        .mdata_at = 987654321ULL,
    };
    const std::vector<std::uint16_t> refill_ids{201, 202, 203, 204};
    const xrr::ClientReady ready_msg{
        .player_id = 2u,
        .visual = "actors\\stalker_hero\\stalker_hero_novice_1",
        .faction = "csky",
        .pos = {-9.5f, 2.0f, 31.0f},
        .lvid = 55555,
        .gvid = 77,
        .weapon = "wpn_ak74",
        .slot = 3,
        .reputation = 12,
        .rank = 340,
    };
    const xrr::PlayerState host_seed{
        .player_id = 1u,
        .seq = 1,
        .mask = xrr::player_join_seed_mask,
        .pos = {-10.5f, 2.0f, 30.25f},
        .body_yaw = 0.75f,
        .torso_yaw = 0.75f,
        .torso_pitch = -0.1f,
        .health = 1.0f,
        .flags = xrr::flag_safe,
        .slot = 0,
        .mstate = 0x10u,
    };
    const xrr::PlayerState host_tick{
        .player_id = 1u,
        .seq = 2,
        .mask = xrr::player_full_tick_mask,
        .pos = {-10.0f, 2.0f, 30.5f},
        .body_yaw = 0.8f,
        .torso_yaw = 0.8f,
        .torso_pitch = 0.0f,
        .health = 0.98f,
        .flags = xrr::flag_crouch,
        .slot = 3,
        .mstate = 0x20u,
        .phys_lin_vel = {0.5f, 0.f, 0.25f},
        .phys_quat = {0.f, 0.f, 0.f, 1.f},
    };
    const xrr::PlayerState guest_tick{
        .player_id = 2u,
        .seq = 1,
        .mask = xrr::player_full_tick_mask,
        .pos = {-9.0f, 2.0f, 31.5f},
        .body_yaw = -0.5f,
        .torso_yaw = -0.4f,
        .torso_pitch = 0.1f,
        .health = 0.9f,
        .flags = xrr::flag_aim,
        .slot = 2,
        .mstate = 0x40u,
        .phys_lin_vel = {-0.2f, 0.f, 0.4f},
        .phys_quat = {0.f, 0.f, 0.f, 1.f},
    };
    const xrr::PlayerEquipped host_equipped{
        .player_id = 1u,
        .visual = "actors\\stalker_hero\\stalker_hero_stalker_1",
        .armor = "stalker_outfit",
        .weapon = "wpn_ak74",
        .helmet = "helm_respirator",
        .active_slot = 3,
        .addon_state = 0x01,
        .fire_mode = 1,
        .gl_mode = 0,
        .lights = xrr::xrr_light_head_torch,
        .weapon_item_id = 512,
        .outfit_item_id = 513,
    };
    const xrr::PlayerEquipped guest_equipped{
        .player_id = 2u,
        .visual = "actors\\stalker_hero\\stalker_hero_csky_1",
        .armor = "cs_novice_outfit",
        .weapon = "wpn_pm",
        .active_slot = 2,
        .fire_mode = 0,
        .weapon_item_id = 612,
    };
    const xrr::WeaponStateEdge host_reload{1u, xrr::WeaponEdgeState::reload, 0, 0, 0, 0xff};
    const xrr::WeaponStateEdge host_idle{1u, xrr::WeaponEdgeState::idle};
    const xrr::WeaponStateEdge guest_reload{2u, xrr::WeaponEdgeState::reload, 1, 0, 3, 0xff};
    const std::vector<xrr::PlayerAction> expected_actions = hosting ?
        std::vector<xrr::PlayerAction>{guest_equipped, guest_reload, xrr::PlayerDied{2u}} :
        std::vector<xrr::PlayerAction>{host_equipped, host_reload, host_idle};
    std::size_t next_action = 0;
    const std::array fixture_deltas{
        xrr::WorldFixtureDelta{211, {1, 2, 3}},
        xrr::WorldFixtureDelta{211, {}},
        xrr::WorldFixtureDelta{211, {4, 5, 6}},
    };
    std::size_t next_fixture = 0;
    const std::array creature_edges{
        xrr::CreatureEdge{xrr::CreatureEdgeKind::online, 212, {1, 2, 3}},
        xrr::CreatureEdge{xrr::CreatureEdgeKind::died, 212, {}, 0, {12.5f, 1.f, 22.f}},
        xrr::CreatureEdge{xrr::CreatureEdgeKind::offline, 212, {}},
        xrr::CreatureEdge{xrr::CreatureEdgeKind::online, 212, {4, 5, 6}},
        xrr::CreatureEdge{xrr::CreatureEdgeKind::release, 212, {}},
    };
    const std::array world_mdata_updates{
        xrr::WorldMDataEntry{"dyn_anomalies", {0x01, 0x00, 0x7a, 0xfe}},
        xrr::WorldMDataEntry{"player_created_stashes", {}},
    };
    xrr::CreatureStateSample stalker_sample;
    stalker_sample.id = 211;
    stalker_sample.pos = {10.f, 1.f, 20.f};
    stalker_sample.body_yaw = 0.5f;
    stalker_sample.health = 0.9f;
    stalker_sample.anim_mask = 0x03;
    stalker_sample.part_motions[0] = 0x00010002u;
    stalker_sample.part_speeds[0] = 1.0f;
    stalker_sample.part_motions[1] = 0x00010003u;
    stalker_sample.part_speeds[1] = 1.2f;
    xrr::CreatureStateSample dog_sample;
    dog_sample.id = 212;
    dog_sample.pos = {15.f, 1.f, 25.f};
    dog_sample.body_yaw = -0.75f;
    dog_sample.health = 1.0f;
    dog_sample.anim_mask = 0x01;
    dog_sample.part_motions[0] = 0x00020001u;
    dog_sample.part_speeds[0] = 1.5f;
    const xrr::CreatureStateBulk creature_bulk{.seq = 7, .samples = {stalker_sample, dog_sample}};
    const std::array creature_weapons{
        xrr::CreatureWeaponChange{211, "wpn_ak74", 3, 0x05, true},
        xrr::CreatureWeaponChange{211, "", 0, 0, false},
    };
    std::size_t next_creature_weapon = 0;
    bool guest_got_creature_bulk = false;
    const xrr::PeerProgress expected_peer_prog{54321, 777, 333};
    const xrr::PeerInventorySnapshot expected_peer_inv{
        .faction = "stalker",
        .visual = "actors\\stalker_neutral\\stalker_neutral_1",
        .active_slot = 2,
        .items = {xrr::PeerSavedItem{
            .id = 12011, .section = "wpn_ak74", .condition = 0.81f, .slot = 2,
            .ammo_elapsed = 17, .ammo_type = 0, .addons = 1, .cur_scope = 2,
            .ammo_in_box = 0, .uses = 0, .upgrades = {"up_firsta_ak74"},
        }},
    };
    const xrr::PlayerNameChange expected_nc_req{xrr::NameChangeKind::request, "Вовк"};
    const xrr::PlayerNameChange expected_nc_notify{xrr::NameChangeKind::notify, "Вовк"};
    bool guest_sent_peerdb = false;
    bool host_got_peer_prog = false, host_got_peer_inv = false, host_got_nc = false;
    bool guest_got_peer_prog = false, guest_got_req_inv = false, guest_got_inv_restore = false, guest_got_nc = false;
    const xrr::PeerLevelRequest expected_lvl_req{123, 456789, 10.5f, -2.25f, 33.0f, 1.75f};
    const xrr::PeerSaveRequest expected_save_req{"xrr_smoke_save"};
    const xrr::PeerLoadRequest expected_load_req{"xrr_smoke_save"};
    const xrr::HostGameSaved expected_game_saved{"xrr_smoke_save"};
    const xrr::LoadLevelTarget target2{
        .level_name = "l02_garbage",
        .lvid = 99999,
        .gvid = 300,
        .x = 5.0f,
        .y = 1.0f,
        .z = -12.0f,
        .yaw = 0.5f,
        .kind = xrr::load_level_transition,
    };
    bool host_got_lvl_req = false;
    bool host_got_save_req = false;
    bool host_got_load_req = false;
    bool host_sent_reset = false;
    bool host_sent_world2 = false;
    bool guest_got_game_saved = false;
    bool guest_got_reset = false;
    bool guest_got_world2 = false;
    bool guest_got_second_load_level = false;
    bool guest_got_second_world_create = false;
    bool guest_sent_save = false;
    bool guest_sent_stage6b = false;
    const xrr::CreatureHit peer_npc_hit{
        .entity_id = 211, .bone_id = 7, .hit_type = 6, .power = 0.25f,
        .impulse = 10.f, .dir = {0.f, 0.f, 1.f}, .pos_in_bone = {0.05f, 0.1f, 0.f},
        .armor_piercing = 0.3f, .aim_bullet = false,
    };
    const xrr::CreatureHitEcho peer_npc_hit_echo{peer_npc_hit, 0.75f};
    const xrr::CreatureHit npc_hit_peer{
        .entity_id = 0, .bone_id = 0xffff, .hit_type = 5, .power = 0.2f,
        .impulse = 5.f, .dir = {1.f, 0.f, 0.f}, .pos_in_bone = {},
        .armor_piercing = 0.f, .aim_bullet = false,
    };
    bool host_got_peer_hit = false;
    bool guest_got_hit_echo = false;
    bool guest_got_npc_hit_peer = false;
    const std::array item_intents{
        xrr::ItemIntent{xrr::ItemIntentOp::take, 305, 405, {}},
        xrr::ItemIntent{xrr::ItemIntentOp::drop, 305, 405, {0x01, 0x02, 0x03, 0x04}},
    };
    const std::array<xrr::HostItemEvent, 4> item_events{
        xrr::ItemState{305, 0.6f},
        xrr::ItemMove{305, xrr::ItemMoveTarget::to_peer_actor, xrr::no_entity_id},
        xrr::ItemSpawn{305, 405, {0x05, 0x06, 0x07}},
        xrr::ItemRemove{305, xrr::ItemRemoveCause::taken},
    };
    std::size_t next_item_intent = 0;
    std::size_t next_item_event = 0;
    const xrr::TimeSync host_time_sync{1234567890ULL, 6.f};
    const xrr::WeatherSync host_weather_sync_forced{"w_storm1", true};
    const xrr::WeatherSync host_weather_sync_soft{"w_storm1", false};
    const std::array<xrr::InfoPortionEvent, 2> host_info_events{
        xrr::InfoPortionBatch{{"xrr_smoke_seed_1", "xrr_smoke_seed_2"}},
        xrr::InfoPortionDisable{"xrr_smoke_seed_1"},
    };
    const std::array<xrr::InfoPortionEvent, 2> guest_info_events{
        xrr::InfoPortionBatch{{"xrr_smoke_guest_1"}},
        xrr::InfoPortionDisable{"xrr_smoke_seed_2"},
    };
    bool guest_got_time_sync = false;
    bool guest_got_weather_sync = false;
    std::size_t next_host_info = 0;
    std::size_t next_guest_info = 0;
    const xrr::JoinInteractables host_join_fires{{{8278, xrr::InteractKind::campfire, 1}, {8279, xrr::InteractKind::campfire, 0}}};
    const xrr::InteractEvent host_live_fire{8278, xrr::InteractKind::campfire, 0};
    const std::array<xrr::InteractEvent, 3> expected_guest_fires{host_join_fires.entries[0], host_join_fires.entries[1], host_live_fire};
    const xrr::InteractEvent guest_live_fire{8279, xrr::InteractKind::campfire, 1};
    const xrr::LogicSectionEvent host_logic{8430, "ph_door@open"};
    const xrr::LogicSectionEvent guest_logic{8430, "ph_door@closed"};
    const xrr::TaskSnapshotEntry smoke_task_a{"xrr_smoke_task_a", 0, 1124, 0, "Title A", "Descr A"};
    const xrr::TaskSnapshotEntry smoke_task_b{"xrr_smoke_task_b", 1, xrr::no_entity_id, xrr::no_entity_id, "", ""};
    const std::array<xrr::TaskSyncEvent, 3> expected_guest_tasks{
        xrr::JoinTaskBulk{{smoke_task_a}},
        xrr::TaskUpdate{smoke_task_b},
        xrr::ForcedTaskEvent{"xrr_smoke_task_b", xrr::ForcedTaskStatus::completed},
    };
    const xrr::ForcedTaskEvent guest_forced_task{"xrr_smoke_task_a", xrr::ForcedTaskStatus::cancelled};
    const xrr::ForcedTaskEvent transition_task{"xrr_smoke_task_a", xrr::ForcedTaskStatus::completed};
    const xrr::PlayerChat host_chat{1u, "Хост", "Здоров, йдемо на Звалище!"};
    const xrr::PlayerChat guest_chat{2u, "Гість", "Привіт, брате! Як справи?"};
    bool host_sent_chat = false;
    bool guest_sent_chat = false;
    bool host_got_chat = false;
    bool guest_got_chat = false;
    std::size_t next_guest_fire = 0;
    bool host_got_fire = false;
    bool guest_got_logic = false;
    bool host_got_logic = false;
    std::size_t next_guest_task = 0;
    bool host_got_forced_task = false;
    bool guest_got_transition_task = false;
    std::size_t next_world_mdata = 0;
    std::size_t next_creature = 0;
    bool fixtures_sent = false;
    bool world_sent = false;
    bool got_load_level = false;
    bool got_world_rows = false;
    bool got_world_create = false;
    bool refill_sent = false;
    bool refill_served = false;
    bool ready_sent = false;
    bool host_got_ready = false;
    bool guest_got_bulk = false;
    bool guest_got_host_seed = false;
    bool guest_got_host_tick = false;
    bool host_got_peer_live = false;
    bool host_got_guest_tick = false;
    auto next_snapshot = std::chrono::steady_clock::time_point::max();
    const auto deadline = std::chrono::steady_clock::now() + ((lag_loss || reorder) ? 18s : 8s);
    while (std::chrono::steady_clock::now() < deadline)
    {
        session.poll();
        if (!hosting && session.character_state() == CharacterState::choosing)
        {
            if (session.select_character("not-a-faction") || !session.select_character("csky") ||
                session.select_character("stalker"))
                return 1;
        }
        if (session.character_state() == CharacterState::selected)
        {
            if (session.faction() != "csky" || mismatch)
                return 1;
            if (hosting ? (session.peer_id() != 2u || session.peer_nickname() != "Guest")
                        : (session.peer_id() != 1u || session.peer_nickname() != "Host"))
                return 1;
            selected = true;
            if (hosting && session.world_rows_state() == WorldRowsState::waiting &&
                !session.send_world_join(target, world, create_bundle))
                return 1;
        }
        if (auto reset_kind = session.take_session_reset())
        {
            if (hosting || *reset_kind != xrr::SessionResetKind::level_transition || !session.is_returning_peer())
                return 1;
            guest_got_reset = true;
        }
        if (auto load_level = session.take_load_level())
        {
            if (hosting || !selected)
                return 1;
            if (!got_load_level)
            {
                if (load_level->level_name != target.level_name ||
                    load_level->lvid != target.lvid || load_level->gvid != target.gvid ||
                    load_level->x != target.x || load_level->y != target.y || load_level->z != target.z ||
                    load_level->yaw != target.yaw)
                    return 1;
                got_load_level = true;
            }
            else if (guest_got_reset && !guest_got_second_load_level)
            {
                if (load_level->level_name != target2.level_name ||
                    load_level->lvid != target2.lvid || load_level->gvid != target2.gvid)
                    return 1;
                guest_got_second_load_level = true;
            }
            else
            {
                return 1;
            }
        }
        if (hosting && !fixtures_sent && session.world_rows_state() == WorldRowsState::sent)
        {
            for (const auto& delta : fixture_deltas)
                if (!session.send_fixture_delta(delta))
                    return 1;
            fixtures_sent = true;
        }
        if (auto received = session.take_world_rows())
        {
            if (hosting || !selected || received->raw_size != world.raw_size ||
                received->raw_crc != world.raw_crc || received->packed_crc != world.packed_crc ||
                !std::ranges::equal(received->packed, world.packed) || session.take_world_rows())
                return 1;
            if (!got_world_rows)
            {
                if (!got_load_level)
                    return 1;
                got_world_rows = true;
            }
            else if (guest_got_second_load_level && !guest_got_world2)
            {
                guest_got_world2 = true;
            }
            else
            {
                return 1;
            }
        }
        if (auto created = session.take_world_create())
        {
            if (hosting)
                return 1;
            if (!got_world_create)
            {
                if (!got_world_rows || created->lease_ids != create_bundle.lease_ids ||
                    created->host_game_time_ms != create_bundle.host_game_time_ms ||
                    created->host_time_factor != create_bundle.host_time_factor ||
                    created->faction != create_bundle.faction || created->join_health != create_bundle.join_health ||
                    created->m_data != create_bundle.m_data || created->mdata_at != create_bundle.mdata_at)
                    return 1;
                got_world_create = true;
                if (!session.send_lease_refill(16))
                    return 1;
                refill_sent = true;
            }
            else if (guest_got_world2 && !guest_got_second_world_create)
            {
                guest_got_second_world_create = true;
            }
            else
            {
                return 1;
            }
        }
        if (auto refill = session.take_lease_refill())
        {
            if (!hosting || refill->claimed_player_id != 2u || refill->wanted != 16 ||
                !session.send_lease_grant(refill_ids))
                return 1;
            refill_served = true;
        }
        if (auto grant = session.take_lease_grant())
        {
            if (hosting || !got_world_create || !refill_sent || *grant != refill_ids)
                return 1;
            if (!session.send_client_ready(ready_msg))
                return 1;
            ready_sent = true;
        }
        while (const auto* delta = session.next_fixture_delta())
        {
            if (hosting || !got_world_create || next_fixture == fixture_deltas.size() ||
                *delta != fixture_deltas[next_fixture++])
                return 1;
            session.pop_fixture_delta();
        }
        if (auto ready = session.take_client_ready())
        {
            if (!hosting || *ready != ready_msg)
                return 1;
            host_got_ready = true;
            for (const auto& edge : creature_edges)
                if (!session.send_creature_edge(edge))
                    return 1;
            for (const auto& entry : world_mdata_updates)
                if (!session.send_world_mdata(entry))
                    return 1;
            if (!session.send_time_sync(host_time_sync) ||
                !session.send_weather_sync(host_weather_sync_forced) ||
                !session.send_weather_sync(host_weather_sync_soft) ||
                !session.send_info_portions(std::get<xrr::InfoPortionBatch>(host_info_events[0])) ||
                !session.send_info_portion_disable(std::get<xrr::InfoPortionDisable>(host_info_events[1])) ||
                !session.send_join_interactables(host_join_fires) ||
                !session.send_interact(host_live_fire) ||
                !session.send_logic_section(host_logic) ||
                !session.send_join_task_bulk(std::get<xrr::JoinTaskBulk>(expected_guest_tasks[0])) ||
                !session.send_task_update(std::get<xrr::TaskUpdate>(expected_guest_tasks[1])) ||
                !session.send_forced_task(std::get<xrr::ForcedTaskEvent>(expected_guest_tasks[2])))
                return 1;
            if (!session.send_creature_state_bulk(creature_bulk))
                return 1;
            for (const auto& change : creature_weapons)
                if (!session.send_creature_weapon_change(change))
                    return 1;
            if (!session.send_player_state(host_seed, true) ||
                !session.send_player_equipped(host_equipped) ||
                session.send_weapon_state_edge(guest_reload) ||
                !session.send_weapon_state_edge(host_reload) ||
                !session.send_weapon_state_edge(host_idle) ||
                !session.send_join_bulk_complete() ||
                !session.send_player_state(host_tick, false))
                return 1;
            next_snapshot = std::chrono::steady_clock::now() + 100ms;
        }
        while (const auto* edge = session.next_creature_edge())
        {
            if (hosting || !ready_sent || next_creature == creature_edges.size() ||
                *edge != creature_edges[next_creature++])
                return 1;
            session.pop_creature_edge();
        }
        while (auto entry = session.take_world_mdata())
        {
            if (hosting || !got_world_create || next_world_mdata == world_mdata_updates.size() ||
                *entry != world_mdata_updates[next_world_mdata++])
                return 1;
        }
        for (const auto& bulk : session.take_creature_state_bulks())
        {
            if (hosting || !got_world_create || bulk != creature_bulk)
                return 1;
            guest_got_creature_bulk = true;
        }
        for (const auto& change : session.take_creature_weapon_changes())
        {
            if (hosting || !got_world_create || next_creature_weapon == creature_weapons.size() ||
                change != creature_weapons[next_creature_weapon++])
                return 1;
        }
        if (session.take_join_bulk_complete())
        {
            if (hosting || !ready_sent || next_creature != creature_edges.size())
                return 1;
            guest_got_bulk = true;
            if (session.send_creature_edge(creature_edges.front()) || !session.send_peer_live() ||
                !session.send_peer_npc_hit(peer_npc_hit) ||
                !session.send_item_intent(item_intents[0]) ||
                !session.send_item_intent(item_intents[1]) ||
                !session.send_info_portions(std::get<xrr::InfoPortionBatch>(guest_info_events[0])) ||
                !session.send_info_portion_disable(std::get<xrr::InfoPortionDisable>(guest_info_events[1])) ||
                !session.send_interact(guest_live_fire) ||
                !session.send_logic_section(guest_logic) ||
                !session.send_forced_task(guest_forced_task) ||
                !session.send_player_equipped(guest_equipped) ||
                !session.send_weapon_state_edge(guest_reload) ||
                !session.send_player_state(guest_tick, false) ||
                !session.send_player_died())
                return 1;
            next_snapshot = std::chrono::steady_clock::now() + 100ms;
        }
        while (const auto* intent = session.next_item_intent())
        {
            if (!hosting || !host_got_ready || next_item_intent == item_intents.size() ||
                *intent != item_intents[next_item_intent++])
                return 1;
            session.pop_item_intent();
            if (next_item_intent == item_intents.size())
            {
                if (!session.send_item_state(std::get<xrr::ItemState>(item_events[0])) ||
                    !session.send_item_move(std::get<xrr::ItemMove>(item_events[1])) ||
                    !session.send_item_spawn(std::get<xrr::ItemSpawn>(item_events[2])) ||
                    !session.send_item_remove(std::get<xrr::ItemRemove>(item_events[3])))
                    return 1;
            }
        }
        while (const auto* ev = session.next_item_event())
        {
            if (hosting || !got_world_create || next_item_event == item_events.size() ||
                *ev != item_events[next_item_event++])
                return 1;
            session.pop_item_event();
        }
        if (auto ts = session.take_time_sync())
        {
            if (hosting || !got_world_create || *ts != host_time_sync)
                return 1;
            guest_got_time_sync = true;
        }
        if (auto ws = session.take_weather_sync())
        {
            // Forced flag must be preserved when overwritten by the same weather with forced=false.
            if (hosting || !got_world_create || *ws != host_weather_sync_forced)
                return 1;
            guest_got_weather_sync = true;
        }
        for (const auto& ev : session.take_info_portion_events())
        {
            if (hosting)
            {
                if (!host_got_ready || next_guest_info == guest_info_events.size() ||
                    ev != guest_info_events[next_guest_info++])
                    return 1;
            }
            else
            {
                if (!got_world_create || next_host_info == host_info_events.size() ||
                    ev != host_info_events[next_host_info++])
                    return 1;
            }
        }
        for (const auto& ev : session.take_interact_events())
        {
            if (hosting)
            {
                if (!host_got_ready || host_got_fire || ev != guest_live_fire)
                    return 1;
                host_got_fire = true;
            }
            else if (!got_world_create || next_guest_fire == expected_guest_fires.size() ||
                ev != expected_guest_fires[next_guest_fire++])
                return 1;
        }
        for (const auto& ev : session.take_logic_sections())
        {
            if (hosting)
            {
                if (!host_got_ready || host_got_logic || ev != guest_logic)
                    return 1;
                host_got_logic = true;
            }
            else
            {
                if (!got_world_create || guest_got_logic || ev != host_logic)
                    return 1;
                guest_got_logic = true;
            }
        }
        // Keep the messages sent just before SESSION_RESET queued until the guest sees the reset.
        if (hosting || !guest_sent_stage6b || guest_got_reset)
        {
            for (const auto& ev : session.take_task_events())
            {
                if (hosting)
                {
                    if (!host_got_ready || host_got_forced_task || ev != xrr::TaskSyncEvent{guest_forced_task})
                        return 1;
                    host_got_forced_task = true;
                }
                else if (guest_got_reset)
                {
                    if (guest_got_transition_task || ev != xrr::TaskSyncEvent{transition_task})
                        return 1;
                    guest_got_transition_task = true;
                }
                else if (!got_world_create || next_guest_task == expected_guest_tasks.size() ||
                    ev != expected_guest_tasks[next_guest_task++])
                    return 1;
            }
        }
        for (const auto& hit : session.take_peer_npc_hits())
        {
            if (!hosting || !host_got_ready || host_got_peer_hit || hit != peer_npc_hit)
                return 1;
            host_got_peer_hit = true;
            if (!session.send_peer_npc_hit_echo(peer_npc_hit_echo) ||
                !session.send_npc_hit_peer(npc_hit_peer))
                return 1;
        }
        for (const auto& echo : session.take_peer_npc_hit_echoes())
        {
            if (hosting || !got_world_create || guest_got_hit_echo || echo != peer_npc_hit_echo)
                return 1;
            guest_got_hit_echo = true;
        }
        for (const auto& hit : session.take_npc_hit_peers())
        {
            if (hosting || !got_world_create || guest_got_npc_hit_peer || hit != npc_hit_peer)
                return 1;
            guest_got_npc_hit_peer = true;
        }
        if (session.take_peer_live())
        {
            if (!hosting || !host_got_ready)
                return 1;
            host_got_peer_live = true;
        }
        if (!hosting && guest_got_bulk && !guest_sent_peerdb)
        {
            if (!session.send_peer_progress(expected_peer_prog) ||
                !session.send_player_inventory(expected_peer_inv) ||
                !session.send_player_name_change(expected_nc_req))
                return 1;
            guest_sent_peerdb = true;
        }
        if (auto prog = session.take_peer_progress())
        {
            if (*prog != expected_peer_prog)
                return 1;
            if (hosting)
            {
                host_got_peer_prog = true;
                if (!session.send_peer_progress(expected_peer_prog))
                    return 1;
            }
            else
                guest_got_peer_prog = true;
        }
        if (auto inv = session.take_player_inventory())
        {
            if (!hosting || *inv != expected_peer_inv)
                return 1;
            host_got_peer_inv = true;
            if (!session.send_request_inventory() ||
                !session.send_peer_inventory_restore(expected_peer_inv))
                return 1;
        }
        if (session.take_request_inventory())
        {
            if (hosting)
                return 1;
            guest_got_req_inv = true;
        }
        if (auto rst = session.take_peer_inventory_restore())
        {
            if (hosting || *rst != expected_peer_inv)
                return 1;
            guest_got_inv_restore = true;
        }
        for (const auto& nc : session.take_player_name_changes())
        {
            if (hosting)
            {
                if (nc != expected_nc_req)
                    return 1;
                host_got_nc = true;
                if (!session.send_player_name_change(expected_nc_notify))
                    return 1;
            }
            else
            {
                if (nc != expected_nc_notify)
                    return 1;
                guest_got_nc = true;
            }
        }
        for (const auto& action : session.take_player_actions())
        {
            if (next_action == expected_actions.size() || action != expected_actions[next_action])
                return 1;
            ++next_action;
        }
        for (const auto& state : session.take_player_states())
        {
            if (hosting)
            {
                if (state != guest_tick)
                    return 1;
                host_got_guest_tick = true;
            }
            else if (state == host_seed)
                guest_got_host_seed = true;
            else if (state == host_tick)
                guest_got_host_tick = true;
            else
                return 1;
        }
        if (auto lvl_req = session.take_peer_level_request())
        {
            if (!hosting || *lvl_req != expected_lvl_req)
                return 1;
            host_got_lvl_req = true;
        }
        if (auto save_req = session.take_peer_quicksave_request())
        {
            if (!hosting || *save_req != expected_save_req)
                return 1;
            host_got_save_req = true;
            if (!session.send_host_game_saved(expected_game_saved))
                return 1;
        }
        if (auto load_req = session.take_peer_load_last_save_request())
        {
            if (!hosting || *load_req != expected_load_req)
                return 1;
            host_got_load_req = true;
        }
        if (auto saved = session.take_host_game_saved())
        {
            if (hosting || *saved != expected_game_saved)
                return 1;
            guest_got_game_saved = true;
        }
        for (const auto& chat : session.take_player_chats())
        {
            if (hosting)
            {
                if (chat != guest_chat || host_got_chat)
                    return 1;
                host_got_chat = true;
            }
            else
            {
                if (chat != host_chat || guest_got_chat)
                    return 1;
                guest_got_chat = true;
            }
        }
        if (hosting && host_got_peer_live && !host_sent_chat)
        {
            if (!session.send_player_chat(host_chat))
                return 1;
            host_sent_chat = true;
        }
        if (!hosting && guest_got_bulk && !guest_sent_chat)
        {
            if (!session.send_player_chat(guest_chat))
                return 1;
            guest_sent_chat = true;
        }
        // The game streams these snapshots unreliably. With simulated loss a
        // single send cannot establish delivery. Keep streaming until the peer
        // advances past the checks for these snapshots.
        const auto now = std::chrono::steady_clock::now();
        if (lag_loss && now >= next_snapshot && session.state() == State::connected)
        {
            if (hosting && !host_got_save_req &&
                (!session.send_creature_state_bulk(creature_bulk) || !session.send_player_state(host_tick, false)))
                return 1;
            if (!hosting && !guest_got_reset && !session.send_player_state(guest_tick, false))
                return 1;
            next_snapshot = now + 100ms;
        }
        if (hosting && host_got_guest_tick && host_got_lvl_req && host_got_save_req && host_got_load_req &&
            host_got_peer_live && host_got_chat && !host_sent_reset)
        {
            if (!session.send_task_update(xrr::TaskUpdate{smoke_task_a}) ||
                !session.send_forced_task(transition_task) ||
                !session.send_session_reset(xrr::SessionResetKind::level_transition))
                return 1;
            host_sent_reset = true;
            if (session.world_rows_state() != WorldRowsState::waiting)
                return 1;
            if (!session.send_world_join(target2, world, create_bundle))
                return 1;
            host_sent_world2 = true;
        }
        if (!hosting && !guest_sent_save && guest_got_bulk && guest_got_host_seed && guest_got_host_tick &&
            guest_got_creature_bulk && next_creature_weapon == creature_weapons.size() &&
            guest_got_hit_echo && guest_got_npc_hit_peer &&
            next_item_event == item_events.size() &&
            guest_got_time_sync && guest_got_weather_sync && next_host_info == host_info_events.size() &&
            next_guest_fire == expected_guest_fires.size() && guest_got_logic &&
            next_guest_task == expected_guest_tasks.size() &&
            next_action == expected_actions.size() && next_fixture == fixture_deltas.size() &&
            next_world_mdata == world_mdata_updates.size() &&
            guest_got_peer_prog && guest_got_req_inv && guest_got_inv_restore && guest_got_nc)
        {
            if (!session.send_peer_quicksave_request(expected_save_req))
                return 1;
            guest_sent_save = true;
        }
        if (!hosting && guest_sent_save && guest_got_game_saved && !guest_sent_stage6b)
        {
            if (!session.send_peer_level_request(expected_lvl_req) ||
                !session.send_peer_load_last_save_request(expected_load_req))
                return 1;
            guest_sent_stage6b = true;
        }
        if (!hosting && guest_sent_stage6b && guest_got_game_saved && guest_got_chat && guest_got_reset && guest_got_transition_task &&
            guest_got_second_load_level && guest_got_world2 && guest_got_second_world_create)
        {
            // Give the host a brief moment to finish pumping the second world join before disconnect.
            const auto flush_until = std::chrono::steady_clock::now() + 200ms;
            while (std::chrono::steady_clock::now() < flush_until)
            {
                session.poll();
                std::this_thread::sleep_for(2ms);
            }
            session.set_net_sim({});
            return 0;
        }
        world_sent |= session.world_rows_state() == WorldRowsState::sent;
        if (mismatch && session.error() == xrr::hello_error_text(xrr::HelloError::config_mismatch))
        {
            if (session.error_key() != "ui_xrr_err_config_mismatch")
                return 1;
            if (hosting)
            {
                // Keep GNS alive briefly to flush the diagnostic before process exit.
                const auto flush_until = std::chrono::steady_clock::now() + 250ms;
                while (std::chrono::steady_clock::now() < flush_until)
                {
                    session.poll();
                    std::this_thread::sleep_for(2ms);
                }
                return session.state() == State::listening ? 0 : 1;
            }
            const auto& diff = session.mods_diff();
            return diff && diff->kind == xrr::DiffKind::config_rejected && diff->config_files == hello.config_files
                ? 0 : 1;
        }
        if (hosting && selected && session.state() == State::listening)
        {
            session.set_net_sim({});
            return world_sent && fixtures_sent && refill_served && host_got_ready && host_got_peer_live && host_got_guest_tick &&
                next_guest_info == guest_info_events.size() &&
                host_got_fire && host_got_logic && host_got_forced_task &&
                next_action == expected_actions.size() &&
                host_got_peer_prog && host_got_peer_inv && host_got_nc &&
                host_got_lvl_req && host_got_save_req && host_got_load_req && host_got_chat &&
                host_sent_reset && host_sent_world2 &&
                session.character_state() == CharacterState::unavailable &&
                session.world_rows_state() == WorldRowsState::waiting && session.faction().empty() ? 0 : 1;
        }
        if (session.state() == State::idle)
            break;
        std::this_thread::sleep_for(2ms);
    }
    std::cerr << mode << ": " << session.error() << " state=" << static_cast<int>(session.state())
              << " selected=" << selected << " ready=" << (hosting ? host_got_ready : ready_sent)
              << " tick=" << (hosting ? host_got_guest_tick : guest_got_host_tick)
              << " creature_bulk=" << guest_got_creature_bulk
              << " save=" << (hosting ? host_got_save_req : guest_sent_save)
              << " reset=" << (hosting ? host_sent_reset : guest_got_reset) << '\n';
    return 1;
}
