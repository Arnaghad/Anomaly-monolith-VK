#include "net/xrr_lan_session.h"
#include "sync/xrr_trade_ledger.h"
#include "sync/xrr_pending_item_states.h"
#include "player/xrr_new_character_save.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <thread>

namespace
{
using namespace std::chrono_literals;
using State = xrr::LanSession::State;
using JoinMode = xrr::LanSession::JoinMode;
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

bool delayed_state_and_save()
{
    xrr::PendingItemStates queue;
    xrr::ItemState state{.item_id = 42, .condition = 0.6f,
        .field_mask = xrr::item_state_addons | xrr::item_state_scope | xrr::item_state_se_data,
        .addons_state = 1, .se_data = {0, 7}, .scope_section = "scope_1"};
    queue.push(state);
    queue.push({43, 0.8f});
    queue.push({44, 0.7f});
    queue.erase(44);
    std::vector<xrr::ItemState> applied;
    auto apply = [&](const auto& s) { applied.push_back(s); };
    for (int i = 0; i < 119; ++i)
        queue.tick([](auto) { return false; }, apply);
    queue.push({42, 0.35f});
    queue.tick([](auto id) { return id == 42; }, apply);
    queue.tick([](auto) { return true; }, apply);
    state.condition = 0.35f;
    if (applied != std::vector{state})
        return false;
    queue.push(state);
    queue.clear();
    queue.tick([](auto) { return true; }, apply);
    if (applied.size() != 1)
        return false;

    xrr::NewCharacterSave save;
    const auto now = std::chrono::steady_clock::now();
    if (save.take_due(now)) return false;
    save.schedule(now);
    save.schedule(now + 4s);
    if (!save.covers_autosave(now + 5s) || save.take_due(now + 8999ms) ||
        !save.take_due(now + 9s) || save.take_due(now + 10s) ||
        !save.covers_autosave(now + 10s) || save.covers_autosave(now + 14s))
        return false;
    save.schedule(now + 11s);
    save.reset();
    return !save.covers_autosave(now + 12s) && !save.take_due(now + 20s);
}

struct TestTransport final : xrr::ITransport
{
    std::vector<xrr::TransportStatusEvent> events;
    xrr::WireBytes hello;
    xrr::WireBytes accepted;
    xrr::ConnHandle closed = 0;
    xrr::SendResult result = xrr::SendResult::sent;
    unsigned sends = 0;

    xrr::TransportMode mode() const override { return xrr::TransportMode::steam; }
    bool has_p2p() const override { return true; }
    xrr::ListenHandle listen_ip(std::string_view) override { return 0; }
    xrr::ConnHandle connect_ip(std::string_view) override { return 0; }
    xrr::ListenHandle listen_p2p(int) override { return 1; }
    xrr::ConnHandle connect_p2p(std::uint64_t, int) override { return 2; }
    bool accept_connection(xrr::ConnHandle) override { return true; }
    void close_connection(xrr::ConnHandle conn, int, bool) override { closed = conn; }
    void close_listen_socket(xrr::ListenHandle) override {}
    xrr::SendResult send_message(xrr::ConnHandle, std::span<const std::uint8_t> bytes, bool) override
    {
        if (sends == 0)
            accepted.assign(bytes.begin(), bytes.end());
        ++sends;
        return result;
    }
    bool receive_message(xrr::ConnHandle, xrr::TransportPacket& pkt, std::size_t) override
    {
        if (hello.empty()) return false;
        pkt = {std::exchange(hello, {}), true};
        return true;
    }
    bool query_pending_reliable(xrr::ConnHandle, std::size_t&) override { return false; }
    void apply_net_sim(const xrr::TransportNetSim&) override {}
    void poll(std::vector<xrr::TransportStatusEvent>& out) override { out.swap(events); }
};

bool hold_hello_and_overflow()
{
    TestTransport transport;
    xrr::LanSession session;
    session.attach_external_transport(&transport);
    if (!session.host_steam(make_hello(true, false))) return false;
    transport.events.push_back({2, 1, xrr::ConnState::connecting});
    transport.hello = *xrr::encode_hello(make_hello(false, false));
    session.poll(true);
    session.poll(true);
    if (session.is_connecting() || session.cancel_connect() || session.needs_menu_level_frame() ||
        transport.sends || transport.hello.empty() || session.connected_peer_count())
        return false;
    session.set_returning_peer_lookup([](auto, auto) { return std::optional<std::string>{"dolg"}; });
    session.poll();
    if (!session.needs_menu_level_frame() || session.take_accepted_trial() ||
        !session.is_returning_peer() || session.faction() != "dolg" || transport.sends != 2)
        return false;
    transport.result = xrr::SendResult::failed;
    if (session.send_achievement_earned("test")) return false;
    session.poll();
    if (transport.closed || session.connected_peer_count() != 1) return false;
    transport.result = xrr::SendResult::limit_exceeded;
    if (session.send_achievement_earned("test")) return false;
    session.poll();
    if (transport.closed != 2 || session.state() != State::listening ||
        session.error_key() != "ui_xrr_err_connection_lost") return false;
    session.stop();
    transport.closed = 0;
    transport.result = xrr::SendResult::sent;
    if (!session.join_steam(3, make_hello(false, false), 0, JoinMode::join_trial)) return false;
    transport.events.push_back({2, 0, xrr::ConnState::connected});
    session.poll();
    if (session.state() != State::checking || !session.is_connecting() || session.take_accepted_trial() ||
        !session.cancel_connect() || session.is_connecting() || session.take_accepted_trial())
        return false;
    transport.closed = 0;
    transport.hello = transport.accepted;
    if (!session.join_steam(3, make_hello(false, false), 0, JoinMode::join_trial)) return false;
    transport.events.push_back({2, 0, xrr::ConnState::connected});
    session.poll();
    if (session.state() != State::connected || session.is_connecting() || session.cancel_connect() ||
        !session.take_accepted_trial() || session.take_accepted_trial()) return false;
    transport.result = xrr::SendResult::limit_exceeded;
    const auto previous_sends = transport.sends;
    const xrr::PlayerState tick{.player_id = 2, .seq = 1, .mask = xrr::ai_pos, .pos = {1.f, 2.f, 3.f}};
    if (session.send_player_state(tick, false) || transport.sends != previous_sends + 1)
        return false;
    session.poll();
    if (transport.closed || session.state() != State::connected) return false;
    session.stop();
    transport.closed = 0;
    if (!session.join_steam(3, make_hello(false, false))) return false;
    transport.events.push_back({2, 0, xrr::ConnState::connected});
    session.poll();
    return transport.closed == 2 && session.state() == State::idle &&
        session.error_key() == "ui_xrr_err_connection_lost";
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
        if (!delayed_state_and_save() || !hold_hello_and_overflow())
        {
            std::cerr << "Deferred item, autosave, HELLO or overflow contract failed\n";
            return 1;
        }
        const auto hello = make_hello(false, false);
        for (const auto* invalid : {"127.0.0.1:0", "127.0.0.1:123junk", "256.0.0.1:27015"})
            if (session.join(invalid, hello) || session.state() != State::idle)
                return 1;

        for (int i = 0; i < 2; ++i)
        {
            if (!session.join(address, hello, JoinMode::join_trial) || !session.is_connecting() ||
                session.take_accepted_trial() || !session.cancel_connect() || session.cancel_connect())
                return 1;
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

    if (mode == "serve-char" || mode == "connect-char")
    {
        const bool is_char_host = (mode == "serve-char");
        const xrr::Hello char_hello{
            .build = std::string(xrr::build_version()),
            .player_id = is_char_host ? 1u : 2u,
            .nickname = is_char_host ? "Host" : "InitialGuest",
            .config_crc = 206u,
            .task_crc = 34,
            .world_crc = 42,
            .config_files = {{"system.ltx", 195}},
        };
        const xrr::ShowStartInfo expected_start{
            .level_name = "l05_bar",
            .faction = "dolg",
            .difficulty = 2,
            .economy = 3,
            .mode_flags = xrr::show_start_mode_story | xrr::show_start_mode_hardcore | xrr::show_start_mode_routes,
            .hardcore_lives = 3,
            .hardcore_regen_hrs = 72,
            .timer_minutes = 20,
        };
        const xrr::PeerCharacterChoice expected_choice{
            .faction = "dolg",
            .name = "Вовк",
            .icon = "ui_inGame2_dolg_1",
            .money = 1400,
            .loadout = {"dolg_novice_outfit", "wpn_fort", "medkit"},
        };
        if (is_char_host)
        {
            session.set_show_start_provider([&]() { return expected_start; });
            if (!session.host(std::string("0.0.0.0:") + argv[2], char_hello))
            {
                std::cerr << session.error() << '\n';
                return 1;
            }
            std::cout << "Listening" << std::endl;
        }
        else if (!session.join(address, char_hello, JoinMode::join_trial))
        {
            std::cerr << session.error() << '\n';
            return 1;
        }

        bool local_world = true;
        bool sent_dup_name = false;
        bool saw_dup_err = false;
        bool sent_valid = false;
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            session.poll();
            if (is_char_host)
            {
                if (session.is_connecting() || session.cancel_connect() ||
                    session.needs_menu_level_frame() != (session.connected_peer_count() != 0))
                    return 1;
            }
            else if (session.take_accepted_trial())
            {
                if (!local_world || session.state() != State::connected || session.is_connecting() ||
                    session.cancel_connect() || session.take_accepted_trial()) return 1;
                local_world = false;
            }
            if (!is_char_host && session.character_state() == CharacterState::choosing)
            {
                if (local_world) return 1;
                const auto& got_start = session.show_start_info();
                if (!got_start || *got_start != expected_start)
                    return 1;
                if (!sent_dup_name)
                {
                    if (session.select_character("stalker"))
                        return 1;
                    xrr::PeerCharacterChoice bad_dup = expected_choice;
                    bad_dup.name = "Host";
                    if (!session.select_character(bad_dup))
                        return 1;
                    sent_dup_name = true;
                }
                else if (session.character_error_key() == "ui_xrr_err_duplicate_nickname" && !sent_valid)
                {
                    saw_dup_err = true;
                    session.clear_character_error_key();
                    if (!session.select_character(expected_choice))
                        return 1;
                    sent_valid = true;
                }
            }
            if (!is_char_host && sent_valid && session.character_state() == CharacterState::selected)
            {
                auto confirmed = session.take_confirmed_character_choice();
                if (!confirmed || *confirmed != expected_choice ||
                    session.take_confirmed_character_choice().has_value() ||
                    session.local_nickname() != "Вовк" ||
                    session.faction() != "dolg" || !saw_dup_err)
                    return 1;
                const auto flush_until = std::chrono::steady_clock::now() + 150ms;
                while (std::chrono::steady_clock::now() < flush_until)
                {
                    session.poll();
                    std::this_thread::sleep_for(2ms);
                }
                return 0;
            }
            if (is_char_host && session.character_state() == CharacterState::selected)
            {
                if (session.faction() != "dolg" || session.peer_nickname() != "Вовк")
                    return 1;
                const auto flush_until = std::chrono::steady_clock::now() + 200ms;
                while (std::chrono::steady_clock::now() < flush_until)
                {
                    session.poll();
                    std::this_thread::sleep_for(2ms);
                }
                return 0;
            }
            if (session.state() == State::idle)
                return 1;
            std::this_thread::sleep_for(2ms);
        }
        return 1;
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
        if (is_multi_host)
            session.set_local_rules({false, false});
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
        xrr::NpcLockBook locks;
        const xrr::NpcLock talk{500, xrr::NpcPurpose::talk, 1};
        const xrr::NpcLock trade{500, xrr::NpcPurpose::trade, 2};
        bool got_lock_result = false, got_retry = false;
        bool talk_requested = false, trade_requested = false, replied = false;
        bool host_saw_money = false, got_cont_denied = false, got_cont_ready = false, got_money_ok = false;
        bool host_saw_q_list = false, host_saw_q_accept = false, host_saw_q_skip = false;
        bool got_q_list = false;
        int guest_q_rewards_paid = 0;
        xrr::QuestRewardLedger guest_q_ledger;
        const xrr::QuestListRequest q_list_req{500};
        const xrr::QuestListResponse q_list_rsp{500, {"esc_m_task_1"}, {"esc_main_1"}};
        const xrr::QuestAccept q_accept_req{500, "esc_m_task_1", 21u};
        const xrr::QuestSkip q_skip_req{500, "esc_m_task_2", 22u};
        const xrr::QuestReward q_reward{1u, 0u, "esc_m_task_1", 2500, {"medkit"}};
        const xrr::ActorShots g1_shots{2u, 1u, 2u, {1.f, 2.f, 3.f}, {0.f, 0.f, 1.f}, "wpn_ak74"};
        const xrr::PlayerGrenadeThrow g1_gren{2u, 5u, "grenade_f1", {1.f, 2.f, 3.f}, {0.f, 0.f, 1.f}, 15.f};
        const xrr::PeerActorHit g1_hit{2u, 3u, 8u, 0.25f, 6u, 5.f, {0.f, 0.f, 1.f}, 10u};
        xrr::WoundedStateEvent g1_enter{};
        g1_enter.sub = xrr::WoundedSub::enter;
        g1_enter.target_id = 2u;
        g1_enter.bleedout_ms = 5000u;
        xrr::WoundedStateEvent g2_rescue{};
        g2_rescue.sub = xrr::WoundedSub::rescue_request;
        g2_rescue.target_id = 2u;
        g2_rescue.actor_id = 3u;
        g2_rescue.medkit_section = "medkit";
        xrr::WoundedStateEvent g2_camp_req{};
        g2_camp_req.sub = xrr::WoundedSub::camp_set_request;
        g2_camp_req.actor_id = 3u;
        g2_camp_req.campfire_id = 8281u;
        xrr::WoundedStateEvent host_camp_sync{};
        host_camp_sync.sub = xrr::WoundedSub::camp_sync;
        host_camp_sync.actor_id = 3u;
        host_camp_sync.campfire_id = 8281u;
        host_camp_sync.level_name = "l01_escape";
        host_camp_sync.gvid = 55u;
        host_camp_sync.lvid = 9999u;
        host_camp_sync.pos = {1.f, 2.f, 3.f};
        host_camp_sync.yaw = 0.5f;
        xrr::WoundedStateEvent g1_finish_off{};
        g1_finish_off.sub = xrr::WoundedSub::finish_off;
        g1_finish_off.target_id = 2u;
        xrr::WoundedStateEvent host_respawn_wait{};
        host_respawn_wait.sub = xrr::WoundedSub::respawn_wait;
        host_respawn_wait.target_id = 2u;
        host_respawn_wait.dest_kind = xrr::RespawnDestKind::camp;
        host_respawn_wait.respawn_ms = 30'000u;
        xrr::WoundedStateEvent host_respawn_exec{};
        host_respawn_exec.sub = xrr::WoundedSub::respawn_execute;
        host_respawn_exec.target_id = 2u;
        host_respawn_exec.dest_kind = xrr::RespawnDestKind::camp;
        host_respawn_exec.gvid = 55u;
        host_respawn_exec.lvid = 9999u;
        host_respawn_exec.pos = {1.f, 2.f, 3.f};
        host_respawn_exec.yaw = 0.5f;
        xrr::RescueArbiter host_arbiter;
        bool host_saw_shots = false, host_saw_gren = false, host_saw_ff = false;
        bool host_rescue_ok = false, got_rescue_res = false, got_ff_hit = false;
        bool host_saw_scripted_exit = false, got_script_rescue = false;
        bool host_saw_phased_anim = false, got_phased_anim = false;
        const xrr::PeerAnim g1_phased_anim{2u, xrr::encode_phased_gesture_tag("xrr_leer_wave", xrr::GestureEdge::enter), ""};
        xrr::WoundedStateEvent host_script_rescue{};
        host_script_rescue.sub = xrr::WoundedSub::script_rescue;
        host_script_rescue.target_id = 3u;
        host_script_rescue.rescuer_name = "Test medic";
        xrr::WoundedStateEvent g2_scripted_exit{};
        g2_scripted_exit.sub = xrr::WoundedSub::exit;
        g2_scripted_exit.target_id = 3u;
        g2_scripted_exit.actor_id = 0u;
        g2_scripted_exit.exit_reason = xrr::WoundedExitReason::rescued;
        g2_scripted_exit.rescuer_name = "Test medic";
        bool host_saw_camp_req = false, got_camp_sync = false;
        bool host_saw_finish_off = false, got_respawn_wait = false, got_respawn_exec = false;
        const xrr::NpcScriptAnim npc_anim{1200u, 1u, "sit_ass"};
        const xrr::NpcShots npc_shots{1200u, 2u, {1.f, 2.f, 3.f}, {0.f, 0.f, 1.f}};
        const xrr::NpcGrenadeThrow npc_gren{1200u, 77u, "grenade_f1", {1.f, 2.f, 3.f}, {2.f, 4.f, 6.f}};
        const xrr::NpcStateEdge npc_edge{1200u, xrr::NpcEdgeAction::reload, 1u};
        const xrr::MonsterAbilityEffect ctrl_psy{1300u, 3u, xrr::MonsterAbilityKind::controller_psy, 1.2f, 2000u};
        const xrr::NpcSound npc_snd{1200u, "npc\\talk_1", {1.f, 2.f, 3.f}, 1.f};
        const xrr::NpcFlags npc_flg{1200u, true, false};
        const xrr::NpcInfoPortion npc_info{1200u, "esc_seen", true};
        const xrr::CommunityRelations comm_rels{true, {{"stalker", "bandit", -1000}}};
        const xrr::NpcCommunityChange npc_comm{1200u, "dolg"};
        const xrr::PeerDisguise g1_disg{2u, "bandit", true};
        const xrr::DisguiseExpose g1_expose{2u, 1200u};
        const xrr::PeerFactionChange g1_faction{2u, "dolg"};
        const xrr::TeleEvent tele_grab{false, 1301u, 2005u, {1.f, 2.f, 3.f}, {0.f, 1.f, 0.f}};
        const xrr::TeleEvent tele_rel{true, 1301u, 2005u, {1.f, 3.f, 3.f}, {5.f, 0.f, 1.f}};
        xrr::TelekinesisBook host_tele;
        xrr::DisguiseBook host_disguise;
        bool host_stage5_sent = false, host_saw_disguise = false, host_saw_faction = false;
        bool got_npc_anim = false, got_npc_shots = false, got_npc_gren = false, got_npc_edge = false;
        bool got_ctrl_psy = false, got_npc_snd = false, got_npc_flg = false, got_npc_info = false;
        bool got_comm_rels = false, got_npc_comm = false, got_disg_mirror_on = false, got_disg_mirror_off = false;
        bool got_g1_expose = false, got_g1_tele_release = false, got_g2_tele_release = false;
        const xrr::TimeAdvanceRequest g1_time_req{11u, 1800u};
        const xrr::SleepRequest g1_sleep_req{12u, 8u, true};
        const xrr::SleepRequest g2_sleep_req{13u, 6u, true};
        const xrr::SleepBegin host_sleep_begin{6u, 555666777ULL};
        const xrr::EmissionState host_em{xrr::EmissionKind::surge, xrr::EmissionPhase::active, 5000u, 60000u, 42u};
        const xrr::EmissionState host_em_sync{xrr::EmissionKind::psi_storm, xrr::EmissionPhase::starting, 1000u, 45000u, 99u};
        const xrr::AnomalyZonesSync host_anom{2u, true, {{1200u, "zone_mine_acidic", 1u, true}}};
        const xrr::ZoneStateEvent host_zone_st{1200u, 4u};
        const xrr::PulseAnomalyEvent g1_pulse{1200u, {3.f, 1.f, -2.f}, 1.25f};
        const xrr::WorldEffectorEvent host_eff{xrr::WorldEffectorKind::pp, "surge_fade.ppe", 0.5f, 2000u, false, false};
        const xrr::LevelMusicEvent host_music{"music\\wasteland2", 1234u, false};
        const xrr::JoinTorridZones host_torrid{{{1210u, 2.5f}}};
        const xrr::JoinArtifactPaths host_art_paths{{{1300u, "esc_af_path_1", 1u, {0.f, 1.f, 0.f}}}};
        const xrr::ArtifactPosEvent host_art_pos{1300u, 1u, {4.f, 2.f, -1.f}};
        const xrr::ArtifactRevealEvent g1_art_rev{1300u, true};
        const xrr::DetectorBeepEvent g1_beep{2u, 1300u, 3.5f};
        const xrr::PeerTeleportRequest g2_tp_req{14u, "l01_escape", 77u, 555u, {10.f, 1.f, 20.f}, 0.5f};
        const xrr::TeleportAllEvent host_tp_all{14u, 77u, 555u, {10.f, 1.f, 20.f}, 0.5f, 25.f};
        const xrr::AlifeTeleportEvent g2_alife_tp{1400u, "wpn_ak74", 77u, 555u, {11.f, 1.f, 21.f}};
        const xrr::RestrictorEffectEvent host_restr{1450u, 1u, "%+esc_done%"};
        const xrr::JoinRoutes host_join_routes{true, {{"l01_escape", "l02_garbage"}}};
        const xrr::RoutePair g1_route{"l02_garbage", "l03_agroprom"};
        xrr::SleepVoteBook host_sleep_book;
        bool host_stage6_sent = false, host_saw_time_adv = false, host_saw_sleep_done = false;
        bool host_saw_pulse = false, host_saw_art_rev = false, host_saw_beep = false;
        bool host_saw_tp_req = false, host_saw_alife_tp = false, host_saw_route = false;
        bool got_sleep_begin = false, got_em = false, got_em_sync = false, got_anom_sync = false, got_zone_st = false;
        bool got_pulse = false, got_eff = false, got_music = false, got_torrid = false, got_art_paths = false;
        bool got_art_pos = false, got_art_rev = false, got_beep = false, got_tp_all = false;
        bool got_alife_tp = false, got_restr = false, got_join_routes = false, got_route = false;
        // Stage 7 fixtures & flags
        const xrr::JoinMapSpots host_join_spots{true, {{xrr::MapSpotFamily::sterrain, 2100u, "esc_smart", "Rookie Village", "smart_terrain"}}};
        const xrr::MapSpotDelta host_spot_delta{xrr::MapSpotDeltaOp::add, xrr::MapSpotFamily::role, 2101u, "trader_spot", "Sidorovich", "esc_trader"};
        const xrr::JoinStashSpots host_join_stashes{true, {{2200u, "treasure", "inv_box", "Old stash"}}};
        const xrr::PdaStashReveal g1_stash_reveal{2200u, "Revealed via PDA"};
        const xrr::SquadEntry s7_squad{2300u, 2301u, "stalker", 77u, 555u, {1.f, 2.f, 3.f}, {2301u, 2302u}};
        const xrr::JoinSquadRegistry host_join_squads{1u, true, {s7_squad}};
        const xrr::SquadDelta host_squad_delta{2u, xrr::SquadDeltaOp::move, s7_squad};
        const xrr::MapMarkWire g1_mark_wire{0u, "l01_escape", {10.f, 1.f, 20.f}, 2u, "Camp", 99u, 0xFF55CCFFu};
        const xrr::MapMarkEvent g1_mark_upsert{xrr::MapMarkOp::upsert, g1_mark_wire, 1u, {}, {}};
        const xrr::MapMarkEvent g1_mark_remove{xrr::MapMarkOp::remove, {1u, "l01_escape", {}, 0u, "", 99u, 0u}, 2u, {}, {}};
        const xrr::PlayerTagEvent g1_tag_place{xrr::PlayerTagOp::place, 2u, "Ghost", xrr::PlayerTagKind::spot, true, 0xffffu, "l01_escape", {5.f, 1.f, 6.f}, 8000u, 0xFF55CCFFu};
        const xrr::GameNewsEvent host_news{"PDA", "Emission passed", "ui_iconsTotal_grouping", 0u, 4000u, 1u, "pda_tips", false, false};
        const xrr::PeerScreenMsgEvent host_screen_msg{2u, "st_xrr_stash_revealed"};
        const xrr::StatIncrementEvent host_stat{"killed_stalkers", 1u, 10, 5};
        const xrr::RankingRequest g2_rank_req{420u};
        const xrr::RankingResponse host_rank_rsp{3u, {{"Marked One", 420u, "stalker", 50, "ui_inGame2_Stalker_1", "experienced", "neutral"}}};
        const xrr::StringListBulk host_join_ach{true, {"well_dressed"}};
        const std::string g1_ach_earned{"tourist"};
        const xrr::StringListBulk host_join_enc{true, {"encyclopedia_zones_burner"}};
        const std::string g1_enc_unlocked{"encyclopedia_mutants_boar"};
        const xrr::RfBindEvent host_rf_bind{true, {{"l01_escape", 2400u, 120u}}, {{2401u, 145u, 180u}}, {}};
        const xrr::RadioChannelState host_radio{2u, 0u, "track_01"};
        xrr::MapMarkBook host_mark_book;
        bool host_stage7_sent = false, host_saw_stash_rev = false, host_saw_mark_upsert = false, host_saw_mark_remove = false;
        bool host_saw_tag = false, host_saw_rank_req = false, host_saw_ach = false, host_saw_enc = false;
        bool got_join_spots = false, got_spot_delta = false, got_join_stashes = false, got_join_squads = false, got_squad_delta = false;
        bool got_mark_upsert = false, got_mark_remove = false, got_tag = false, got_news = false, got_screen_msg = false;
        bool got_stat = false, got_rank_rsp = false, got_join_ach = false, got_ach = false, got_join_enc = false, got_enc = false;
        bool got_rf_bind = false, got_radio = false;
        // Stage 8 fixtures & flags
        const xrr::JoinDestroyedObjects host_join_dest{{2500u, 2501u}};
        const xrr::DestroyableDestroy host_dest_ev{2502u, {0.f, 1.f, 0.f}};
        const xrr::ExplosiveExplode host_expl_ev{2503u, 2u, {4.f, 1.f, -2.f}, {0.f, 1.f, 0.f}};
        const xrr::PeerDestroyableHit g1_dest_hit{2u, 2502u, 1u, 6u, 0.5f, 10.f, {1.f, 0.f, 0.f}, {0.f, 0.f, 0.f}, 0.2f, false};
        const xrr::PhysStateBulk host_phys_bulk{5000u, {{2510u, xrr::phys_flag_enabled, {1.f, 2.f, 3.f}, {0.f, 0.f, 0.f, 1.f}, {1.f, 0.f, 0.f}, {}}}};
        const xrr::PhysImpulseEvent g1_phys_imp{2510u, {0.f, 0.f, 0.f}, {0.f, 0.f, 1.f}, 15.f, 0u};
        const xrr::CorpsePoseBulk host_corpse_awake{5010u, {{2520u, 0u, {{{0.f, 0.f, 0.f}, {}}, {{1.f, 0.f, 0.f}, {}}}}}};
        const xrr::CorpsePoseBulk host_corpse_settled{5050u, {{2520u, xrr::corpse_flag_settled, {{{2.f, 0.f, 0.f}, {}}, {{3.f, 0.f, 0.f}, {}}}}}};
        const xrr::CorpseDragEvent g1_corpse_drag{2u, 2520u, true, 5u};
        const xrr::WorldObjectSpawn host_wobj_spawn{2530u, "ph_skeleton_object", "physics\\box\\box_wood_01", {5.f, 1.f, 6.f}, {0.f, 0.f, 0.f, 1.f}, 555u, 77u, 2529u, 3u};
        const xrr::WorldObjectRemove host_wobj_remove{2530u, "ph_skeleton_object"};
        const xrr::StaticReleasedBulk host_static_rel{{{2540u, "physic_object"}}};
        const xrr::DespawnRequest g2_despawn_req{2550u, "item_sleepbag"};
        const xrr::PeerMinePlant g2_mine_plant{"mine_new", 1u, 5u, {10.f, 0.f, 15.f}, 555u, 77u};
        xrr::DestroyedObjectBook host_dest_book;
        xrr::CorpseDragBook host_drag_book;
        bool host_stage8_sent = false, host_saw_dest_hit = false, host_saw_phys_imp = false;
        bool host_saw_corpse_drag = false, host_saw_despawn = false, host_saw_mine = false;
        bool got_join_dest = false, got_dest_ev = false, got_expl_ev = false, got_phys_bulk = false, got_phys_imp = false;
        bool got_corpse_awake = false, got_corpse_settled = false;
        bool got_wobj_spawn = false, got_wobj_remove = false, got_static_rel = false;
        // Stage 10 voice fixtures & flags
        const xrr::VoicePacket g1_voice_pkt{2u, 1u, 0u, 120u, 25u, {std::vector<std::uint8_t>(20, 0x22), std::vector<std::uint8_t>(20, 0x33)}};
        const xrr::VoicePacket host_voice_pkt{0u, 7u, xrr::voice_flag_end, 140u, 10u, {std::vector<std::uint8_t>(16, 0x77)}};
        bool host_saw_g1_voice = false, host_sent_voice = false;
        bool host_saw_voice_invalid = false, host_saw_voice_capped = false;
        bool got_host_voice = false, got_g1_voice_relay = false;
        bool last_item_available = true;
        int host_sales_count = 0, host_replays_count = 0;
        std::uint64_t last_item_winner = 0;
        xrr::TradeRequestLedger trade_ledger;
        bool g1_buy_sent = false, g2_buy_sent = false, g1_buy_result = false, g2_buy_result = false;
        bool host_saw_peer_give = false, got_peer_gift = false;
        xrr::PeerGiftData g1_gift_data;
        g1_gift_data.target_player_id = 3u;
        g1_gift_data.section = "wpn_ak74";
        g1_gift_data.condition = 0.8f;
        g1_gift_data.field_mask = xrr::item_state_addons | xrr::item_state_scope | xrr::item_state_se_data | xrr::peer_gift_ammo_box;
        g1_gift_data.addons_state = 1;
        g1_gift_data.ammo_in_box = 19;
        g1_gift_data.se_data = {0x5a, 0xa5};
        g1_gift_data.scope_section = "wpn_addon_scope";
        const xrr::ItemIntent g1_peer_give{xrr::ItemIntentOp::peer_give, xrr::no_entity_id, xrr::no_entity_id, {}, 0u, 0u, g1_gift_data};
        xrr::PeerGiftData expected_g2_gift = g1_gift_data;
        expected_g2_gift.sender_nick = "Strelok";
        const xrr::ItemIntent buy_last_g1{xrr::ItemIntentOp::buy, 501, 500, {}, 77u, 500u};
        const xrr::ItemIntent buy_last_g2{xrr::ItemIntentOp::buy, 501, 500, {}, 77u, 500u};
        const xrr::ContainerOpen open_npc{xrr::ContainerKind::npc, 500};
        const xrr::MoneyTransfer xfer_req{9u, 1u, 250u, xrr::MoneyTransferKind::transfer_request, false};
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
                    session.set_local_rules({true, false, true, false, false, 55});
                    if (!session.send_player_roster(expected_roster3))
                        return 1;
                    sent_roster3 = true;
                }
                if (sent_roster3 && !host_stage5_sent)
                {
                    host_disguise.set_faction(2u, "stalker");
                    if (!host_tele.try_grab(tele_grab.caster_id, tele_grab.object_id) ||
                        host_tele.try_grab(1302u, tele_grab.object_id) ||
                        !host_tele.release(tele_rel.caster_id, tele_rel.object_id))
                        return 1;
                    if (!session.send_npc_script_anim(npc_anim) ||
                        !session.send_npc_shots(npc_shots) ||
                        !session.send_npc_grenade_throw(npc_gren) ||
                        !session.send_npc_state_edge(npc_edge) ||
                        !session.send_monster_ability_to(3u, ctrl_psy) ||
                        !session.send_npc_sound(npc_snd) ||
                        !session.send_npc_flags(npc_flg) ||
                        !session.send_npc_info_portion(npc_info) ||
                        !session.send_community_relations(comm_rels) ||
                        !session.send_npc_community_change(npc_comm) ||
                        !session.send_tele_event(tele_grab) ||
                        !session.send_tele_event(tele_rel))
                        return 1;
                    host_stage5_sent = true;
                }
                if (sent_roster3 && !host_stage6_sent)
                {
                    if (!session.send_emission_sync_to(3u, host_em_sync) ||
                        !session.send_emission(host_em) ||
                        !session.send_anomaly_zones_sync(host_anom) ||
                        !session.send_zone_state(host_zone_st) ||
                        !session.send_world_effector(host_eff) ||
                        !session.send_level_music(host_music) ||
                        !session.send_join_torrid_zones_to(3u, host_torrid) ||
                        !session.send_join_artifact_paths_to(3u, host_art_paths) ||
                        !session.send_artifact_pos(host_art_pos) ||
                        !session.send_teleport_all(host_tp_all) ||
                        !session.send_restrictor_effect(host_restr) ||
                        !session.send_join_routes_to(3u, host_join_routes))
                        return 1;
                    host_stage6_sent = true;
                }
                if (sent_roster3 && !host_stage7_sent)
                {
                    if (!session.send_join_map_spots_to(3u, host_join_spots) ||
                        !session.send_map_spot_delta(host_spot_delta) ||
                        !session.send_join_stash_spots_to(3u, host_join_stashes) ||
                        !session.send_join_squad_registry_to(3u, host_join_squads) ||
                        !session.send_squad_registry(host_squad_delta) ||
                        !session.send_game_news(host_news) ||
                        !session.send_peer_screen_msg_to(3u, host_screen_msg) ||
                        !session.send_stat_increment(host_stat) ||
                        !session.send_join_achievements_to(3u, host_join_ach) ||
                        !session.send_join_encyclopedia_to(3u, host_join_enc) ||
                        !session.send_rf_bind(host_rf_bind) ||
                        !session.send_radio_channel_state(host_radio))
                        return 1;
                    host_stage7_sent = true;
                }
                for (const auto& [owner, rev] : session.take_pda_stash_reveals())
                {
                    if (owner != 2u || rev != g1_stash_reveal) return 1;
                    host_saw_stash_rev = true;
                }
                for (const auto& [owner, ev] : session.take_map_marks())
                {
                    if (owner != 2u) return 1;
                    if (ev.op == xrr::MapMarkOp::snapshot) return 1;
                    if (ev.op == xrr::MapMarkOp::upsert)
                    {
                        const auto added = host_mark_book.add(ev.mark, owner);
                        if (!added || added->owner != owner || added->id == 0) return 1;
                        const xrr::MapMarkEvent out{xrr::MapMarkOp::upsert, *added, host_mark_book.next_id(), {}, {}};
                        if (!session.send_map_mark(out, 0)) return 1;
                        host_saw_mark_upsert = true;
                    }
                    else if (ev.op == xrr::MapMarkOp::remove)
                    {
                        if (!host_mark_book.remove(ev.mark.id) || host_mark_book.get(ev.mark.id) != nullptr) return 1;
                        if (!session.send_map_mark(ev, 0)) return 1;
                        host_saw_mark_remove = true;
                    }
                }
                for (const auto& [owner, ev] : session.take_player_tags())
                {
                    if (owner != 2u || ev.owner != 2u || ev.kind != xrr::PlayerTagKind::spot || !ev.hostile) return 1;
                    if (!session.send_player_tag(ev, owner)) return 1;
                    host_saw_tag = true;
                }
                for (const auto& [owner, req] : session.take_ranking_requests())
                {
                    if (owner != 3u || req != g2_rank_req) return 1;
                    if (!session.send_ranking_response_to(owner, host_rank_rsp)) return 1;
                    host_saw_rank_req = true;
                }
                for (const auto& [owner, name] : session.take_achievement_earneds())
                {
                    if (owner != 2u || name != g1_ach_earned) return 1;
                    if (!session.send_achievement_earned(name, owner)) return 1;
                    host_saw_ach = true;
                }
                for (const auto& [owner, section] : session.take_encyclopedia_unlockeds())
                {
                    if (owner != 2u || section != g1_enc_unlocked) return 1;
                    if (!session.send_encyclopedia_unlocked(section, owner)) return 1;
                    host_saw_enc = true;
                }
                if (sent_roster3 && !host_stage8_sent)
                {
                    if (!host_dest_book.mark_exploded(host_expl_ev.object_id) ||
                        host_dest_book.mark_exploded(host_expl_ev.object_id))
                        return 1;
                    if (!session.send_join_destroyed_objects_to(3u, host_join_dest) ||
                        !session.send_destroyable_destroy(host_dest_ev) ||
                        !session.send_explosive_explode(host_expl_ev) ||
                        !session.send_phys_state_bulk(host_phys_bulk, false) ||
                        !session.send_corpse_pose(host_corpse_awake, false) ||
                        !session.send_corpse_pose(host_corpse_settled, true) ||
                        !session.send_world_object_spawn(host_wobj_spawn) ||
                        !session.send_world_object_remove(host_wobj_remove) ||
                        !session.send_static_released(host_static_rel))
                        return 1;
                    host_stage8_sent = true;
                }
                for (const auto& [owner, hit] : session.take_peer_destroyable_hits())
                {
                    if (owner != 2u || hit.sender_id != 2u || hit != g1_dest_hit) return 1;
                    host_saw_dest_hit = true;
                }
                for (const auto& [owner, imp] : session.take_phys_impulses())
                {
                    if (owner != 2u || imp != g1_phys_imp) return 1;
                    if (!session.send_phys_impulse(imp, owner)) return 1;
                    host_saw_phys_imp = true;
                }
                for (const auto& [owner, drag] : session.take_corpse_drags())
                {
                    if (owner != 2u || drag.sender_id != 2u || drag != g1_corpse_drag) return 1;
                    host_drag_book.claim(owner, drag.corpse_id);
                    host_saw_corpse_drag = true;
                }
                for (const auto& [owner, req] : session.take_despawn_requests())
                {
                    if (owner != 3u || req != g2_despawn_req) return 1;
                    host_saw_despawn = true;
                }
                for (const auto& [owner, mine] : session.take_peer_mine_plants())
                {
                    if (owner != 3u || mine != g2_mine_plant) return 1;
                    host_saw_mine = true;
                }
                for (const auto& [owner, timed] : session.take_host_voice_packets())
                {
                    if (owner != 2u || timed.packet.speaker_id != 2u)
                        return 1;
                    if (timed.packet == g1_voice_pkt)
                    {
                        host_saw_g1_voice = true;
                        if (!session.send_voice_to(3u, timed.packet))
                            return 1;
                    }
                }
                if (session.voice_invalid_count() >= 2u)
                    host_saw_voice_invalid = true;
                if (session.voice_capped_count() >= 1u)
                    host_saw_voice_capped = true;
                if (sent_roster3 && !host_sent_voice)
                {
                    if (!session.send_voice_to(2u, host_voice_pkt) ||
                        !session.send_voice_to(3u, host_voice_pkt))
                        return 1;
                    host_sent_voice = true;
                }
                for (const auto& [owner, req] : session.take_time_advance_requests())
                {
                    if (owner != 2u || req != g1_time_req) return 1;
                    host_saw_time_adv = true;
                }
                for (const auto& [owner, req] : session.take_sleep_requests())
                {
                    const std::array<std::uint64_t, 2> sleep_req_peers{2u, 3u};
                    const auto res = host_sleep_book.set_vote(owner, req.hours, req.ready, sleep_req_peers);
                    if (res)
                    {
                        if (*res != 6u || !session.send_sleep_begin(host_sleep_begin))
                            return 1;
                        host_saw_sleep_done = true;
                    }
                }
                for (const auto& [owner, ev] : session.take_pulse_anomalies())
                {
                    if (owner != 2u || ev != g1_pulse) return 1;
                    if (!session.send_pulse_anomaly(ev, owner)) return 1;
                    host_saw_pulse = true;
                }
                for (const auto& [owner, ev] : session.take_artifact_reveals())
                {
                    if (owner != 2u || ev != g1_art_rev) return 1;
                    if (!session.send_artifact_reveal(ev, owner)) return 1;
                    host_saw_art_rev = true;
                }
                for (const auto& [owner, ev] : session.take_detector_beeps())
                {
                    if (owner != 2u || ev != g1_beep) return 1;
                    if (!session.send_detector_beep(ev, owner)) return 1;
                    host_saw_beep = true;
                }
                for (const auto& [owner, req] : session.take_peer_teleport_requests())
                {
                    if (owner != 3u || req != g2_tp_req) return 1;
                    host_saw_tp_req = true;
                }
                for (const auto& [owner, ev] : session.take_alife_teleports())
                {
                    if (owner != 3u || ev != g2_alife_tp) return 1;
                    if (!session.send_alife_teleport(ev, owner)) return 1;
                    host_saw_alife_tp = true;
                }
                for (const auto& [owner, rp] : session.take_route_openeds())
                {
                    if (owner != 2u || rp != g1_route) return 1;
                    if (!session.send_route_opened(rp, owner)) return 1;
                    host_saw_route = true;
                }
                for (const auto& [owner, disg] : session.take_peer_disguises())
                {
                    if (owner != 2u || disg != g1_disg)
                        return 1;
                    if (!host_disguise.set_disguise(owner, disg.active, disg.community) ||
                        !session.send_disguise_mirror(disg, owner) ||
                        !host_disguise.expose(owner) ||
                        !session.send_disguise_expose_to(owner, g1_expose) ||
                        !session.send_disguise_mirror({owner, {}, false}, owner))
                        return 1;
                    host_saw_disguise = true;
                }
                for (const auto& [owner, fac] : session.take_peer_faction_changes())
                {
                    if (owner != 2u || fac != g1_faction)
                        return 1;
                    host_disguise.set_faction(owner, fac.faction);
                    session.set_peer_faction(owner, fac.faction);
                    if (host_disguise.effective_community(owner) != "dolg")
                        return 1;
                    bool found_updated = false;
                    for (const auto& snap : session.connected_peers())
                        if (snap.peer_id == owner && snap.faction == "dolg")
                            found_updated = true;
                    if (!found_updated)
                        return 1;
                    host_saw_faction = true;
                }
                for (const auto& st : session.take_player_states())
                    session.send_player_state(st, true, st.player_id);
                for (const auto& [owner, event] : session.take_npc_lock_events())
                {
                    if (event.type == xrr::MessageType::NPC_UNLOCK)
                    {
                        if (owner != 3 || !locks.release(owner, event.lock))
                            return 1;
                    }
                    else if (owner == 2 && event.lock == talk)
                        talk_requested = true;
                    else if (owner == 3 && event.lock == trade && !host_saw_g1_disc)
                        trade_requested = true;
                    else if (owner == 3 && event.lock == trade && host_saw_g1_disc)
                    {
                        if (!locks.acquire(3, trade) ||
                            !session.send_npc_lock_event({xrr::MessageType::NPC_LOCK_RESULT, trade, true}, 3))
                            return 1;
                    }
                    else
                        return 1;
                }
                if (talk_requested && trade_requested && !replied)
                {
                    if (!locks.acquire(2, talk) || locks.acquire(3, trade) || locks.release(3, talk) ||
                        !session.send_npc_lock_event({xrr::MessageType::NPC_LOCK_RESULT, talk, true}, 2) ||
                        !session.send_npc_lock_event({xrr::MessageType::NPC_LOCK_RESULT, trade, false}, 3))
                        return 1;
                    replied = true;
                }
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
                    if (intent->value.op == xrr::ItemIntentOp::peer_give)
                    {
                        if (intent->peer_id != 2u || !intent->value.gift ||
                            intent->value.gift->target_player_id != 3u ||
                            intent->value.gift->section != g1_gift_data.section ||
                            intent->value.gift->scope_section != g1_gift_data.scope_section ||
                            intent->value.gift->ammo_in_box != g1_gift_data.ammo_in_box ||
                            intent->value.gift->se_data != g1_gift_data.se_data)
                            return 1;
                        xrr::PeerGiftData fwd = *intent->value.gift;
                        fwd.sender_nick = "Strelok";
                        if (!session.send_item_intent_to(3u, {
                                xrr::ItemIntentOp::peer_give, xrr::no_entity_id, xrr::no_entity_id,
                                {}, 0u, 0u, std::move(fwd)}))
                            return 1;
                        host_saw_peer_give = true;
                        session.pop_item_intent();
                        continue;
                    }
                    if (intent->value.op == xrr::ItemIntentOp::buy)
                    {
                        if (intent->value.item_id != 501 || intent->value.container_id != 500)
                            return 1;
                        if (const auto cached = trade_ledger.find(intent->peer_id, intent->value.request_id))
                        {
                            ++host_replays_count;
                            if (!session.send_money_transfer_to(intent->peer_id, {
                                    intent->value.request_id, intent->peer_id, cached->price,
                                    xrr::MoneyTransferKind::transfer_result, cached->accepted}))
                                return 1;
                        }
                        else
                        {
                            const bool sold = last_item_available;
                            if (sold)
                            {
                                last_item_available = false;
                                last_item_winner = intent->peer_id;
                                ++host_sales_count;
                            }
                            const xrr::TradeOutcome out{
                                sold, sold ? intent->value.price : 0u, xrr::ItemRemoveCause::denied};
                            trade_ledger.record(intent->peer_id, intent->value.request_id, out);
                            if (!session.send_money_transfer_to(intent->peer_id, {
                                    intent->value.request_id, intent->peer_id, out.price,
                                    xrr::MoneyTransferKind::transfer_result, out.accepted}))
                                return 1;
                        }
                        session.pop_item_intent();
                        continue;
                    }
                    if (intent->value.item_id != 500)
                        return 1;
                    if (intent->peer_id == 2u) host_intent_2 = true;
                    if (intent->peer_id == 3u) host_intent_3 = true;
                    session.pop_item_intent();
                }
                for (const auto& [owner, req] : session.take_container_opens())
                {
                    if (req != open_npc)
                        return 1;
                    const bool ok = locks.holds_npc(owner, req.id);
                    const xrr::ContainerReady reply{
                        req.kind, ok ? xrr::container_ready_nonempty : xrr::container_ready_denied,
                        req.id, ok ? 7500u : 0u, {}};
                    if (!session.send_container_ready_to(owner, reply))
                        return 1;
                }
                for (const auto& [owner, xfer] : session.take_money_transfers())
                {
                    if (owner != 3u || xfer != xfer_req)
                        return 1;
                    host_saw_money = true;
                    if (!session.send_money_transfer_to(owner, {
                            xfer.request_id, xfer.target_player_id, xfer.amount,
                            xrr::MoneyTransferKind::trade_debit, false}) ||
                        !session.send_money_transfer_to(owner, {
                            xfer.request_id, xfer.target_player_id, xfer.amount,
                            xrr::MoneyTransferKind::transfer_result, true}))
                        return 1;
                }
                for (const auto& [owner, req] : session.take_quest_list_requests())
                {
                    if (owner != 3u || req != q_list_req)
                        return 1;
                    host_saw_q_list = true;
                    if (!session.send_quest_list_response_to(owner, q_list_rsp))
                        return 1;
                }
                for (const auto& [owner, req] : session.take_quest_accepts())
                {
                    if (owner != 3u || req != q_accept_req)
                        return 1;
                    host_saw_q_accept = true;
                    if (!session.send_quest_reward(q_reward) ||
                        !session.send_quest_reward(q_reward))
                        return 1;
                }
                for (const auto& [owner, req] : session.take_quest_skips())
                {
                    if (owner != 3u || req != q_skip_req)
                        return 1;
                    host_saw_q_skip = true;
                }
                for (const auto& [owner, shots] : session.take_actor_shots())
                {
                    if (owner != 2u || shots != g1_shots)
                        return 1;
                    host_saw_shots = true;
                }
                for (const auto& [owner, gren] : session.take_player_grenade_throws())
                {
                    if (owner != 2u || gren != g1_gren)
                        return 1;
                    host_saw_gren = true;
                }
                for (const auto& [owner, hit] : session.take_peer_actor_hits())
                {
                    if (owner != 2u || hit != g1_hit)
                        return 1;
                    host_saw_ff = true;
                    if (!session.send_peer_actor_hit_to(hit.victim_id, hit))
                        return 1;
                }
                for (const auto& [owner, ev] : session.take_wounded_state_events())
                {
                    if (ev.sub == xrr::WoundedSub::enter && owner == 2u)
                    {
                        if (!host_arbiter.enter_downed(ev.target_id, ev.bleedout_ms) ||
                            !session.send_wounded_state(ev, owner))
                            return 1;
                    }
                    else if (ev.sub == xrr::WoundedSub::rescue_request && owner == 3u)
                    {
                        const bool g_ok = host_arbiter.request_rescue(ev.target_id, 3u, ev.medkit_section);
                        const bool second_denied = !host_arbiter.request_rescue(ev.target_id, 1u, ev.medkit_section);
                        if (!g_ok || !second_denied)
                            return 1;
                        host_rescue_ok = true;
                        xrr::WoundedStateEvent res = ev;
                        res.sub = xrr::WoundedSub::rescue_result;
                        res.granted = true;
                        if (!session.send_wounded_state_to(3u, res))
                            return 1;
                    }
                    else if (ev.sub == xrr::WoundedSub::camp_set_request && owner == 3u && ev == g2_camp_req)
                    {
                        host_saw_camp_req = true;
                        if (!session.send_wounded_state(host_camp_sync))
                            return 1;
                    }
                    else if (ev.sub == xrr::WoundedSub::finish_off && owner == 2u && ev == g1_finish_off)
                    {
                        host_saw_finish_off = true;
                        if (!session.send_wounded_state(host_respawn_wait) ||
                            !session.send_wounded_state(host_respawn_exec) ||
                            !session.send_wounded_state_to(3u, host_script_rescue))
                            return 1;
                    }
                    else if (ev.sub == xrr::WoundedSub::exit && owner == 3u && ev == g2_scripted_exit)
                    {
                        host_saw_scripted_exit = true;
                    }
                    else
                        return 1;
                }
                for (const auto& [owner, anim] : session.take_peer_anims())
                {
                    if (owner != 2u || anim != g1_phased_anim)
                        return 1;
                    host_saw_phased_anim = true;
                    if (!session.send_peer_anim(anim, owner))
                        return 1;
                }
                for (const auto dropped : session.take_disconnected_peers())
                {
                    if (dropped == 2u)
                    {
                        locks.disconnect(dropped);
                        host_drag_book.on_peer_disconnected(dropped);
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
                             host_intent_2 && host_intent_3 && host_chat_2 && host_chat_3 &&
                             host_saw_money && host_sales_count == 1 && host_replays_count == 1 &&
                             host_saw_peer_give &&
                             last_item_winner != 0 && host_saw_q_list && host_saw_q_accept && host_saw_q_skip &&
                             host_saw_shots && host_saw_gren && host_saw_ff && host_rescue_ok &&
                             host_saw_scripted_exit && host_saw_phased_anim &&
                             host_saw_camp_req && host_saw_finish_off &&
                             host_stage5_sent && host_saw_disguise && host_saw_faction &&
                             host_stage6_sent && host_saw_time_adv && host_saw_sleep_done &&
                             host_saw_pulse && host_saw_art_rev && host_saw_beep &&
                             host_saw_tp_req && host_saw_alife_tp && host_saw_route &&
                             host_stage7_sent && host_saw_stash_rev && host_saw_mark_upsert &&
                             host_saw_mark_remove && host_saw_tag && host_saw_rank_req &&
                             host_saw_ach && host_saw_enc &&
                             host_stage8_sent && host_saw_dest_hit && host_saw_phys_imp &&
                             host_saw_corpse_drag && host_saw_despawn && host_saw_mine &&
                             host_drag_book.size() == 0 &&
                             host_saw_g1_voice && host_sent_voice &&
                             host_saw_voice_invalid && host_saw_voice_capped)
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
                if (session.take_world_create())
                {
                    if (session.rules() != xrr::HostRules{false, false, false} ||
                        session.send_peer_quicksave_request({"blocked"}) ||
                        session.send_peer_load_last_save_request({"blocked"}) ||
                        session.send_peer_level_request({.gvid = 10, .lvid = 100}) ||
                        session.send_peer_actor_hit(g1_hit))
                        return 1;
                    got_create = true;
                }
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
                        if (session.rules() != xrr::HostRules{true, false, true, false, false, 55})
                            return 1;
                        got_roster3 = true;
                        if (!session.send_npc_lock_event({xrr::MessageType::NPC_LOCK, is_g1 ? talk : trade}))
                            return 1;
                        if (is_g1)
                        {
                            if (!session.send_player_state(g1_state, true) ||
                                !session.send_player_equipped(g1_eq) ||
                                !session.send_player_chat(g1_chat) ||
                                !session.send_item_intent(shared_intent) ||
                                !session.send_item_intent(buy_last_g1) ||
                                !session.send_item_intent(buy_last_g1) ||
                                !session.send_item_intent(g1_peer_give) ||
                                !session.send_peer_anim(g1_phased_anim) ||
                                !session.send_actor_shots(g1_shots) ||
                                !session.send_player_grenade_throw(g1_gren) ||
                                !session.send_peer_actor_hit(g1_hit) ||
                                !session.send_wounded_state(g1_enter) ||
                                !session.send_wounded_state(g1_finish_off) ||
                                !session.send_peer_disguise(g1_disg) ||
                                !session.send_peer_faction_change(g1_faction) ||
                                !session.send_time_advance_request(g1_time_req) ||
                                !session.send_sleep_request(g1_sleep_req) ||
                                !session.send_pulse_anomaly(g1_pulse) ||
                                !session.send_artifact_reveal(g1_art_rev) ||
                                !session.send_detector_beep(g1_beep) ||
                                !session.send_route_opened(g1_route) ||
                                !session.send_pda_stash_reveal(g1_stash_reveal) ||
                                !session.send_map_mark(g1_mark_upsert) ||
                                !session.send_map_mark(g1_mark_remove) ||
                                !session.send_player_tag(g1_tag_place) ||
                                !session.send_achievement_earned(g1_ach_earned) ||
                                !session.send_encyclopedia_unlocked(g1_enc_unlocked) ||
                                !session.send_peer_destroyable_hit(g1_dest_hit) ||
                                !session.send_phys_impulse(g1_phys_imp) ||
                                !session.send_corpse_drag(g1_corpse_drag) ||
                                !session.send_voice(g1_voice_pkt))
                                return 1;
                            // Anti-spoof checks: mismatched speaker_id & reserved 0 must be dropped without disconnecting.
                            xrr::VoicePacket spoof_peer = g1_voice_pkt;
                            spoof_peer.speaker_id = 3u;
                            spoof_peer.seq = 2u;
                            xrr::VoicePacket spoof_zero = g1_voice_pkt;
                            spoof_zero.speaker_id = 0u;
                            spoof_zero.seq = 3u;
                            if (!session.send_voice(spoof_peer) || !session.send_voice(spoof_zero))
                                return 1;
                            // Rate-limit burst check: >60 packets inside 1 second must cap without disconnecting.
                            for (std::uint16_t s = 10u; s < 75u; ++s)
                            {
                                xrr::VoicePacket burst = g1_voice_pkt;
                                burst.seq = s;
                                if (!session.send_voice(burst))
                                    return 1;
                            }
                            g1_buy_sent = true;
                        }
                        else
                        {
                            if (!session.send_player_state(g2_state, true) ||
                                !session.send_player_chat(g2_chat) ||
                                !session.send_item_intent(shared_intent) ||
                                !session.send_item_intent(buy_last_g2) ||
                                !session.send_container_open(open_npc) ||
                                !session.send_money_transfer(xfer_req) ||
                                !session.send_quest_list_request(q_list_req) ||
                                !session.send_quest_accept(q_accept_req) ||
                                !session.send_quest_skip(q_skip_req) ||
                                !session.send_sleep_request(g2_sleep_req) ||
                                !session.send_peer_teleport_request(g2_tp_req) ||
                                !session.send_alife_teleport(g2_alife_tp) ||
                                !session.send_ranking_request(g2_rank_req) ||
                                !session.send_despawn_request(g2_despawn_req) ||
                                !session.send_peer_mine_plant(g2_mine_plant) ||
                                !session.send_wounded_state(g2_camp_req))
                                return 1;
                            g2_buy_sent = true;
                        }
                    }
                    else if (!is_g1 && *r == expected_roster2)
                    {
                        got_roster2 = true;
                        if (!session.send_npc_lock_event({xrr::MessageType::NPC_LOCK, trade}))
                            return 1;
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
                for (const auto& [sender, event] : session.take_npc_lock_events())
                {
                    if (sender != 1 || event.type != xrr::MessageType::NPC_LOCK_RESULT ||
                        event.lock != (is_g1 ? talk : trade))
                        return 1;
                    if (!got_lock_result && event.granted == is_g1)
                        got_lock_result = true;
                    else if (!is_g1 && got_lock_result && got_roster2 && event.granted)
                    {
                        got_retry = session.send_container_open(open_npc);
                    }
                    else
                        return 1;
                }
                for (const auto& ready : session.take_container_readies())
                {
                    if (is_g1 || ready.id != 500 || ready.kind != xrr::ContainerKind::npc)
                        return 1;
                    if (ready.flags == xrr::container_ready_denied)
                        got_cont_denied = true;
                    else if (ready.flags == xrr::container_ready_nonempty && ready.money == 7500u)
                        got_cont_ready = session.send_npc_lock_event({xrr::MessageType::NPC_UNLOCK, trade});
                    else
                        return 1;
                }
                for (const auto& [sender, xfer] : session.take_money_transfers())
                {
                    if (sender != 1u)
                        return 1;
                    if (xfer.request_id == 77u && xfer.kind == xrr::MoneyTransferKind::transfer_result)
                    {
                        if (is_g1 && g1_buy_sent)
                            g1_buy_result = true;
                        if (!is_g1 && g2_buy_sent)
                            g2_buy_result = true;
                        continue;
                    }
                    if (is_g1 || xfer.request_id != 9u || xfer.amount != 250u)
                        return 1;
                    if (xfer.kind == xrr::MoneyTransferKind::transfer_result && xfer.accepted)
                        got_money_ok = true;
                }
                for (const auto& v : session.take_npc_script_anims())
                {
                    if (v != npc_anim) return 1;
                    got_npc_anim = true;
                }
                for (const auto& v : session.take_npc_shots())
                {
                    if (v != npc_shots) return 1;
                    got_npc_shots = true;
                }
                for (const auto& v : session.take_npc_grenade_throws())
                {
                    if (v != npc_gren) return 1;
                    got_npc_gren = true;
                }
                for (const auto& v : session.take_npc_state_edges())
                {
                    if (v != npc_edge) return 1;
                    got_npc_edge = true;
                }
                for (const auto& v : session.take_monster_abilities())
                {
                    if (is_g1 || v != ctrl_psy) return 1; // G1 must NOT receive G2's controller psy hit
                    got_ctrl_psy = true;
                }
                for (const auto& v : session.take_npc_sounds())
                {
                    if (v != npc_snd) return 1;
                    got_npc_snd = true;
                }
                for (const auto& v : session.take_npc_flags())
                {
                    if (v != npc_flg) return 1;
                    got_npc_flg = true;
                }
                for (const auto& gift_msg : session.take_peer_gifts())
                {
                    if (is_g1 || !gift_msg.gift || *gift_msg.gift != expected_g2_gift)
                        return 1;
                    got_peer_gift = true;
                }
                for (const auto& v : session.take_npc_info_portions())
                {
                    if (v != npc_info) return 1;
                    got_npc_info = true;
                }
                for (const auto& v : session.take_community_relations())
                {
                    if (v != comm_rels) return 1;
                    got_comm_rels = true;
                }
                for (const auto& v : session.take_npc_community_changes())
                {
                    if (v != npc_comm) return 1;
                    got_npc_comm = true;
                }
                for (const auto& v : session.take_disguise_mirrors())
                {
                    if (is_g1) return 1;
                    if (v == g1_disg) got_disg_mirror_on = true;
                    else if (v == xrr::PeerDisguise{2u, {}, false}) got_disg_mirror_off = true;
                    else return 1;
                }
                for (const auto& v : session.take_disguise_exposes())
                {
                    if (!is_g1 || v != g1_expose) return 1;
                    got_g1_expose = true;
                }
                for (const auto& v : session.take_tele_events())
                {
                    if (v == tele_rel)
                    {
                        if (is_g1) got_g1_tele_release = true;
                        else got_g2_tele_release = true;
                    }
                    else if (v != tele_grab)
                    {
                        return 1;
                    }
                }
                for (const auto& v : session.take_sleep_begins())
                {
                    if (v != host_sleep_begin) return 1;
                    got_sleep_begin = true;
                }
                for (const auto& v : session.take_emissions())
                {
                    if (v != host_em) return 1;
                    got_em = true;
                }
                for (const auto& v : session.take_emission_syncs())
                {
                    if (is_g1 || v != host_em_sync) return 1;
                    got_em_sync = true;
                }
                for (const auto& v : session.take_anomaly_zones_syncs())
                {
                    if (v != host_anom) return 1;
                    got_anom_sync = true;
                }
                for (const auto& v : session.take_zone_states())
                {
                    if (v != host_zone_st) return 1;
                    got_zone_st = true;
                }
                for (const auto& [sender, v] : session.take_pulse_anomalies())
                {
                    if (is_g1 || sender != 1u || v != g1_pulse) return 1;
                    got_pulse = true;
                }
                for (const auto& v : session.take_world_effectors())
                {
                    if (v != host_eff) return 1;
                    got_eff = true;
                }
                for (const auto& v : session.take_level_musics())
                {
                    if (v != host_music) return 1;
                    got_music = true;
                }
                for (const auto& v : session.take_join_torrid_zones())
                {
                    if (is_g1 || v != host_torrid) return 1;
                    got_torrid = true;
                }
                for (const auto& v : session.take_join_artifact_paths())
                {
                    if (is_g1 || v != host_art_paths) return 1;
                    got_art_paths = true;
                }
                for (const auto& v : session.take_artifact_positions())
                {
                    if (v != host_art_pos) return 1;
                    got_art_pos = true;
                }
                for (const auto& [sender, v] : session.take_artifact_reveals())
                {
                    if (is_g1 || sender != 1u || v != g1_art_rev) return 1;
                    got_art_rev = true;
                }
                for (const auto& [sender, v] : session.take_detector_beeps())
                {
                    if (is_g1 || sender != 1u || v != g1_beep) return 1;
                    got_beep = true;
                }
                for (const auto& v : session.take_teleport_alls())
                {
                    if (v != host_tp_all) return 1;
                    got_tp_all = true;
                }
                for (const auto& [sender, v] : session.take_alife_teleports())
                {
                    if (!is_g1 || sender != 1u || v != g2_alife_tp) return 1;
                    got_alife_tp = true;
                }
                for (const auto& v : session.take_restrictor_effects())
                {
                    if (v != host_restr) return 1;
                    got_restr = true;
                }
                for (const auto& v : session.take_join_routes())
                {
                    if (is_g1 || v != host_join_routes) return 1;
                    got_join_routes = true;
                }
                for (const auto& [sender, v] : session.take_route_openeds())
                {
                    if (is_g1 || sender != 1u || v != g1_route) return 1;
                    got_route = true;
                }
                for (const auto& v : session.take_join_map_spots())
                {
                    if (is_g1 || v != host_join_spots) return 1;
                    got_join_spots = true;
                }
                for (const auto& [sender, v] : session.take_map_spot_deltas())
                {
                    if (sender != 1u || v != host_spot_delta) return 1;
                    got_spot_delta = true;
                }
                for (const auto& v : session.take_join_stash_spots())
                {
                    if (is_g1 || v != host_join_stashes) return 1;
                    got_join_stashes = true;
                }
                for (const auto& v : session.take_join_squad_registries())
                {
                    if (is_g1 || v != host_join_squads) return 1;
                    got_join_squads = true;
                }
                for (const auto& v : session.take_squad_deltas())
                {
                    if (v != host_squad_delta) return 1;
                    got_squad_delta = true;
                }
                for (const auto& [sender, v] : session.take_map_marks())
                {
                    if (sender != 1u) return 1;
                    if (v.op == xrr::MapMarkOp::upsert && v.mark.owner == 2u && v.mark.text == "Camp")
                        got_mark_upsert = true;
                    else if (v.op == xrr::MapMarkOp::remove && v.mark.id == 1u)
                        got_mark_remove = true;
                    else
                        return 1;
                }
                for (const auto& [sender, v] : session.take_player_tags())
                {
                    if (is_g1 || sender != 1u || v.owner != 2u || !v.hostile) return 1;
                    got_tag = true;
                }
                for (const auto& v : session.take_game_news())
                {
                    if (v != host_news) return 1;
                    got_news = true;
                }
                for (const auto& v : session.take_peer_screen_msgs())
                {
                    if (is_g1 || v != host_screen_msg) return 1;
                    got_screen_msg = true;
                }
                for (const auto& v : session.take_stat_increments())
                {
                    if (v != host_stat) return 1;
                    got_stat = true;
                }
                for (const auto& v : session.take_ranking_responses())
                {
                    if (is_g1 || v != host_rank_rsp) return 1;
                    got_rank_rsp = true;
                }
                for (const auto& v : session.take_join_achievements())
                {
                    if (is_g1 || v != host_join_ach) return 1;
                    got_join_ach = true;
                }
                for (const auto& [sender, name] : session.take_achievement_earneds())
                {
                    if (is_g1 || sender != 1u || name != g1_ach_earned) return 1;
                    got_ach = true;
                }
                for (const auto& v : session.take_join_encyclopedias())
                {
                    if (is_g1 || v != host_join_enc) return 1;
                    got_join_enc = true;
                }
                for (const auto& [sender, section] : session.take_encyclopedia_unlockeds())
                {
                    if (is_g1 || sender != 1u || section != g1_enc_unlocked) return 1;
                    got_enc = true;
                }
                for (const auto& v : session.take_rf_binds())
                {
                    if (v != host_rf_bind) return 1;
                    got_rf_bind = true;
                }
                for (const auto& v : session.take_radio_channel_states())
                {
                    if (v != host_radio) return 1;
                    got_radio = true;
                }
                for (const auto& v : session.take_join_destroyed_objects())
                {
                    if (is_g1 || v != host_join_dest) return 1;
                    got_join_dest = true;
                }
                for (const auto& v : session.take_destroyable_destroys())
                {
                    if (v != host_dest_ev) return 1;
                    got_dest_ev = true;
                }
                for (const auto& v : session.take_explosive_explodes())
                {
                    if (v != host_expl_ev) return 1;
                    got_expl_ev = true;
                }
                for (const auto& v : session.take_phys_state_bulks())
                {
                    if (v.server_ms != host_phys_bulk.server_ms || v.entries.size() != 1 ||
                        v.entries[0].object_id != 2510u) return 1;
                    got_phys_bulk = true;
                }
                for (const auto& [sender, v] : session.take_phys_impulses())
                {
                    if (is_g1 || sender != 1u || v != g1_phys_imp) return 1;
                    got_phys_imp = true;
                }
                for (const auto& v : session.take_corpse_poses())
                {
                    if (v.corpses.size() != 1 || v.corpses[0].corpse_id != 2520u) return 1;
                    if (v.corpses[0].flags == xrr::corpse_flag_settled) got_corpse_settled = true;
                    else got_corpse_awake = true;
                }
                for (const auto& v : session.take_world_object_spawns())
                {
                    if (v != host_wobj_spawn) return 1;
                    got_wobj_spawn = true;
                }
                for (const auto& v : session.take_world_object_removes())
                {
                    if (v != host_wobj_remove) return 1;
                    got_wobj_remove = true;
                }
                for (const auto& v : session.take_static_releaseds())
                {
                    if (v != host_static_rel) return 1;
                    got_static_rel = true;
                }
                for (const auto& timed : session.take_peer_voice_packets())
                {
                    if (timed.packet == host_voice_pkt)
                        got_host_voice = true;
                    else if (!is_g1 && timed.packet == g1_voice_pkt)
                        got_g1_voice_relay = true;
                }
                if (is_g1 && got_lock_result && got_roster3 && got_peer_state && got_peer_chat && g1_buy_result &&
                    got_g1_expose && got_g1_tele_release && got_npc_anim && got_npc_shots && got_npc_gren &&
                    got_npc_edge && got_npc_snd && got_npc_flg && got_npc_info && got_comm_rels && got_npc_comm &&
                    got_sleep_begin && got_em && got_anom_sync && got_zone_st && got_eff && got_music &&
                    got_art_pos && got_tp_all && got_alife_tp && got_restr &&
                    got_spot_delta && got_squad_delta && got_mark_upsert && got_mark_remove &&
                    got_news && got_stat && got_rf_bind && got_radio &&
                    got_dest_ev && got_expl_ev && got_phys_bulk && got_corpse_awake && got_corpse_settled &&
                    got_wobj_spawn && got_wobj_remove && got_static_rel && got_host_voice)
                {
                    const auto flush_until = std::chrono::steady_clock::now() + 150ms;
                    while (std::chrono::steady_clock::now() < flush_until)
                    {
                        session.poll();
                        std::this_thread::sleep_for(2ms);
                    }
                    return 0;
                }
                for (const auto& rsp : session.take_quest_list_responses())
                {
                    if (is_g1 || rsp != q_list_rsp)
                        return 1;
                    got_q_list = true;
                }
                for (const auto& rew : session.take_quest_rewards())
                {
                    if (rew != q_reward)
                        return 1;
                    if (!is_g1 && guest_q_ledger.claim(rew.task_id, rew.run_id, rew.part_index))
                        ++guest_q_rewards_paid;
                }
                for (const auto& [sender, hit] : session.take_peer_actor_hits())
                {
                    if (is_g1 || sender != 1u || hit != g1_hit)
                        return 1;
                    got_ff_hit = true;
                }
                for (const auto& [sender, ev] : session.take_wounded_state_events())
                {
                    if (sender != 1u)
                        return 1;
                    if (is_g1)
                    {
                        if (ev.sub != xrr::WoundedSub::camp_sync &&
                            ev.sub != xrr::WoundedSub::respawn_wait &&
                            ev.sub != xrr::WoundedSub::respawn_execute)
                            return 1;
                        continue;
                    }
                    if (ev.sub == xrr::WoundedSub::enter && ev == g1_enter)
                    {
                        if (!session.send_wounded_state(g2_rescue))
                            return 1;
                    }
                    else if (ev.sub == xrr::WoundedSub::rescue_result && ev.granted)
                    {
                        got_rescue_res = true;
                    }
                    else if (ev.sub == xrr::WoundedSub::camp_sync && ev == host_camp_sync)
                    {
                        got_camp_sync = true;
                    }
                    else if (ev.sub == xrr::WoundedSub::respawn_wait && ev == host_respawn_wait)
                    {
                        got_respawn_wait = true;
                    }
                    else if (ev.sub == xrr::WoundedSub::respawn_execute && ev == host_respawn_exec)
                    {
                        got_respawn_exec = true;
                    }
                    else if (ev.sub == xrr::WoundedSub::script_rescue && ev == host_script_rescue)
                    {
                        got_script_rescue = true;
                        if (!session.send_wounded_state(g2_scripted_exit))
                            return 1;
                    }
                    else
                    {
                        return 1;
                    }
                }
                for (const auto& [from, anim] : session.take_peer_anims())
                {
                    (void)from;
                    if (is_g1 || anim != g1_phased_anim)
                        return 1;
                    got_phased_anim = true;
                }
                if (!is_g1 && got_retry && got_cont_denied && got_cont_ready && got_money_ok &&
                    g2_buy_result && got_peer_gift && got_q_list && guest_q_rewards_paid == 1 && got_ff_hit && got_rescue_res &&
                    got_script_rescue && got_phased_anim &&
                    got_camp_sync && got_respawn_wait && got_respawn_exec &&
                    got_roster3 && got_roster2 && got_peer_state && got_g1_eq && got_peer_chat && got_final_chat &&
                    got_npc_anim && got_npc_shots && got_npc_gren && got_npc_edge && got_ctrl_psy && got_npc_snd &&
                    got_npc_flg && got_npc_info && got_comm_rels && got_npc_comm &&
                    got_disg_mirror_on && got_disg_mirror_off && got_g2_tele_release &&
                    got_sleep_begin && got_em && got_em_sync && got_anom_sync && got_zone_st && got_pulse &&
                    got_eff && got_music && got_torrid && got_art_paths && got_art_pos && got_art_rev &&
                    got_beep && got_tp_all && got_restr && got_join_routes && got_route &&
                    got_join_spots && got_spot_delta && got_join_stashes && got_join_squads && got_squad_delta &&
                    got_mark_upsert && got_mark_remove && got_tag && got_news && got_screen_msg &&
                    got_stat && got_rank_rsp && got_join_ach && got_ach && got_join_enc && got_enc &&
                    got_rf_bind && got_radio &&
                    got_join_dest && got_dest_ev && got_expl_ev && got_phys_bulk && got_phys_imp &&
                    got_corpse_awake && got_corpse_settled && got_wobj_spawn && got_wobj_remove && got_static_rel &&
                    got_host_voice && got_g1_voice_relay)
                {
                    session.stop();
                    return session.rules() == xrr::HostRules{} ? 0 : 1;
                }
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
    if (hosting ? !session.host(std::string("0.0.0.0:") + argv[2], hello)
                : !session.join(address, hello, mismatch ? JoinMode::join_trial : JoinMode::from_menu))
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
    xrr::PeerProgress expected_peer_prog{54321, 777, 333};
    auto& personal = expected_peer_prog.personal.emplace();
    personal.quick_slots[0] = "medkit";
    personal.wounds.push_back({2, {0.25f}});
    personal.boosters.push_back({1, 120.f, 0.2f});
    personal.script_state = "c:killed_monsters:15\n";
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
    const xrr::TaskSnapshotEntry smoke_task_a{"xrr_smoke_task_a", 0, 1124, 0, "Title A", "Descr A", "ui_iconsTotal_find_item", "primary_task_location", 12, 1.5f, 2.5f, -3.5f};
    const xrr::TaskSnapshotEntry smoke_task_b{"xrr_smoke_task_b", 1, xrr::no_entity_id, xrr::no_entity_id, "", "", "", "", xrr::no_entity_id, 0.0f, 0.0f, 0.0f};
    const std::array<xrr::TaskSyncEvent, 3> expected_guest_tasks{
        xrr::JoinTaskBulk{{smoke_task_a}},
        xrr::TaskUpdate{smoke_task_b},
        xrr::ForcedTaskEvent{"xrr_smoke_task_b", xrr::ForcedTaskStatus::completed},
    };
    const xrr::ForcedTaskEvent guest_forced_task{"xrr_smoke_task_a", xrr::ForcedTaskStatus::cancelled};
    const xrr::ForcedTaskEvent transition_task{"xrr_smoke_task_a", xrr::ForcedTaskStatus::completed};
    const xrr::AnomalyZonesSync transition_anom_world{5u, true, {{1205u, "zone_gravi", 2u, true}}};
    const xrr::AlifeTeleportEvent transition_alife_tp{1405u, "wpn_ak74", 300u, 99999u, {5.f, 1.f, -12.f}};
    const xrr::MapSpotDelta transition_spot_delta{xrr::MapSpotDeltaOp::add, xrr::MapSpotFamily::custom, 2105u, "xrr_test", "Survives reset", ""};
    const xrr::SquadDelta transition_squad_delta{9u, xrr::SquadDeltaOp::upsert, {2305u, 2306u, "stalker", 300u, 99999u, {5.f, 1.f, -12.f}, {2306u}}};
    const xrr::StatIncrementEvent transition_stat{"killed_mutants", 2u, 20, 0};
    const xrr::QuestReward transition_reward{5u, 0u, "esc_m_task_1", 2500, {"medkit"}};
    const xrr::MoneyTransfer transition_credit{8u, 2u, 250u, xrr::MoneyTransferKind::trade_credit, false};
    const std::string transition_ach{"transition_hero"};
    const xrr::DestroyableDestroy transition_dest{2590u, {0.f, 1.f, 0.f}};
    const xrr::ExplosiveExplode transition_expl{2591u, 1u, {1.f, 2.f, 3.f}, {0.f, 1.f, 0.f}};
    const xrr::WorldObjectSpawn transition_wobj_sp{2592u, "ph_skeleton_object", "", {1.f, 2.f, 3.f}, {0.f, 0.f, 0.f, 1.f}, 1u, 1u, 0xffffu, 0xffffu};
    const xrr::WorldObjectRemove transition_wobj_rm{2592u, "ph_skeleton_object"};
    const xrr::StaticReleasedBulk transition_static_rel{{{2593u, "physic_object"}}};
    bool guest_got_transition_anom = false;
    bool guest_got_transition_alife_tp = false;
    bool guest_got_transition_spot = false;
    bool guest_got_transition_squad = false;
    bool guest_got_transition_stat = false;
    bool guest_got_transition_ach = false;
    bool guest_got_transition_dest = false;
    bool guest_got_transition_expl = false;
    bool guest_got_transition_wobj_sp = false;
    bool guest_got_transition_wobj_rm = false;
    bool guest_got_transition_static_rel = false;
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
        if (session.take_accepted_trial()) return 1; // No trial is allowed to commit in this scenario.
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
                // Events both before and after the reset must wait for restoration.
                if (!session.take_stat_increments().empty() || !session.take_achievement_earneds().empty() ||
                    !session.take_quest_rewards().empty() || !session.take_money_transfers().empty() ||
                    !session.send_peer_live())
                    return 1;
                const auto rewards = session.take_quest_rewards();
                const auto transfers = session.take_money_transfers();
                if (rewards.size() != 1 || rewards.front() != transition_reward ||
                    transfers.size() != 1 || transfers.front().value != transition_credit ||
                    !session.take_quest_rewards().empty() || !session.take_money_transfers().empty())
                    return 1;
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
            for (const auto& sync : session.take_anomaly_zones_syncs())
            {
                if (!guest_got_reset || guest_got_transition_anom || sync != transition_anom_world)
                    return 1;
                guest_got_transition_anom = true;
            }
            for (const auto& [sender, tp] : session.take_alife_teleports())
            {
                if (hosting || sender != 1u || !guest_got_reset || guest_got_transition_alife_tp ||
                    tp != transition_alife_tp)
                    return 1;
                guest_got_transition_alife_tp = true;
            }
            for (const auto& [sender, d] : session.take_map_spot_deltas())
            {
                if (hosting || sender != 1u || !guest_got_reset || guest_got_transition_spot || d != transition_spot_delta)
                    return 1;
                guest_got_transition_spot = true;
            }
            for (const auto& d : session.take_squad_deltas())
            {
                if (hosting || !guest_got_reset || guest_got_transition_squad || d != transition_squad_delta)
                    return 1;
                guest_got_transition_squad = true;
            }
            for (const auto& st : session.take_stat_increments())
            {
                if (hosting || !guest_got_reset || guest_got_transition_stat || st != transition_stat)
                    return 1;
                guest_got_transition_stat = true;
            }
            for (const auto& [sender, a] : session.take_achievement_earneds())
            {
                if (hosting || sender != 1u || !guest_got_reset || guest_got_transition_ach || a != transition_ach)
                    return 1;
                guest_got_transition_ach = true;
            }
            for (const auto& d : session.take_destroyable_destroys())
            {
                if (hosting || !guest_got_reset || guest_got_transition_dest || d != transition_dest)
                    return 1;
                guest_got_transition_dest = true;
            }
            for (const auto& ex : session.take_explosive_explodes())
            {
                if (hosting || !guest_got_reset || guest_got_transition_expl || ex != transition_expl)
                    return 1;
                guest_got_transition_expl = true;
            }
            for (const auto& sp : session.take_world_object_spawns())
            {
                if (hosting || !guest_got_reset || guest_got_transition_wobj_sp || sp != transition_wobj_sp)
                    return 1;
                guest_got_transition_wobj_sp = true;
            }
            for (const auto& rm : session.take_world_object_removes())
            {
                if (hosting || !guest_got_reset || guest_got_transition_wobj_rm || rm != transition_wobj_rm)
                    return 1;
                guest_got_transition_wobj_rm = true;
            }
            for (const auto& rel : session.take_static_releaseds())
            {
                if (hosting || !guest_got_reset || guest_got_transition_static_rel || rel != transition_static_rel)
                    return 1;
                guest_got_transition_static_rel = true;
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
                !session.send_anomaly_zones_sync(transition_anom_world) ||
                !session.send_alife_teleport(transition_alife_tp) ||
                !session.send_map_spot_delta(transition_spot_delta) ||
                !session.send_squad_registry(transition_squad_delta) ||
                !session.send_stat_increment(transition_stat) ||
                !session.send_achievement_earned(transition_ach) ||
                !session.send_destroyable_destroy(transition_dest) ||
                !session.send_explosive_explode(transition_expl) ||
                !session.send_world_object_spawn(transition_wobj_sp) ||
                !session.send_world_object_remove(transition_wobj_rm) ||
                !session.send_static_released(transition_static_rel) ||
                !session.send_session_reset(xrr::SessionResetKind::level_transition) ||
                !session.send_quest_reward(transition_reward) ||
                !session.send_money_transfer_to(2, transition_credit))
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
        if (!hosting && guest_sent_stage6b && guest_got_game_saved && guest_got_chat && guest_got_reset &&
            guest_got_transition_task && guest_got_transition_anom && guest_got_transition_alife_tp &&
            guest_got_transition_spot && guest_got_transition_squad && guest_got_transition_stat && guest_got_transition_ach &&
            guest_got_transition_dest && guest_got_transition_expl && guest_got_transition_wobj_sp &&
            guest_got_transition_wobj_rm && guest_got_transition_static_rel &&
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
            if (session.is_connecting() || session.cancel_connect() || session.needs_menu_level_frame())
                return 1;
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
