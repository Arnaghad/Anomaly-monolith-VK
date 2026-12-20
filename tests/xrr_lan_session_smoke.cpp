#include "net/xrr_lan_session.h"

#include <algorithm>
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
        return 0;
    }

    const bool hosting = mode == "serve" || mode == "reject-config";
    const bool mismatch = mode == "connect-different-config" || mode == "reject-config";
    if (!hosting && mode != "connect" && !mismatch)
        return 2;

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
    bool guest_got_host_equipped = false;
    bool host_got_peer_live = false;
    bool host_got_guest_tick = false;
    bool host_got_guest_equipped = false;
    bool host_got_guest_died = false;
    const auto deadline = std::chrono::steady_clock::now() + 8s;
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
            selected = true;
            if (hosting && session.world_rows_state() == WorldRowsState::waiting &&
                !session.send_world_join(target, world, create_bundle))
                return 1;
        }
        if (auto load_level = session.take_load_level())
        {
            if (hosting || !selected || load_level->level_name != target.level_name ||
                load_level->lvid != target.lvid || load_level->gvid != target.gvid ||
                load_level->x != target.x || load_level->y != target.y || load_level->z != target.z ||
                load_level->yaw != target.yaw)
                return 1;
            got_load_level = true;
        }
        if (auto received = session.take_world_rows())
        {
            if (hosting || !selected || !got_load_level || received->raw_size != world.raw_size ||
                received->raw_crc != world.raw_crc || received->packed_crc != world.packed_crc ||
                !std::ranges::equal(received->packed, world.packed) || session.take_world_rows())
                return 1;
            got_world_rows = true;
        }
        if (auto created = session.take_world_create())
        {
            if (hosting || !got_world_rows || created->lease_ids != create_bundle.lease_ids ||
                created->host_game_time_ms != create_bundle.host_game_time_ms ||
                created->host_time_factor != create_bundle.host_time_factor ||
                created->faction != create_bundle.faction || created->join_health != create_bundle.join_health)
                return 1;
            got_world_create = true;
            if (!session.send_lease_refill(16))
                return 1;
            refill_sent = true;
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
        if (auto ready = session.take_client_ready())
        {
            if (!hosting || *ready != ready_msg)
                return 1;
            host_got_ready = true;
            if (!session.send_player_state(host_seed, true) ||
                !session.send_player_equipped(host_equipped) ||
                !session.send_join_bulk_complete() ||
                !session.send_player_state(host_tick, false))
                return 1;
        }
        if (session.take_join_bulk_complete())
        {
            if (hosting || !ready_sent)
                return 1;
            guest_got_bulk = true;
            if (!session.send_peer_live() ||
                !session.send_player_equipped(guest_equipped) ||
                !session.send_player_state(guest_tick, false) ||
                !session.send_player_died())
                return 1;
        }
        if (session.take_peer_live())
        {
            if (!hosting || !host_got_ready)
                return 1;
            host_got_peer_live = true;
        }
        if (auto equipped = session.take_player_equipped())
        {
            if (hosting)
            {
                if (*equipped != guest_equipped)
                    return 1;
                host_got_guest_equipped = true;
            }
            else
            {
                if (*equipped != host_equipped)
                    return 1;
                guest_got_host_equipped = true;
            }
        }
        if (session.take_player_died())
        {
            if (!hosting || !host_got_ready)
                return 1;
            host_got_guest_died = true;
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
        if (!hosting && guest_got_bulk && guest_got_host_seed && guest_got_host_tick && guest_got_host_equipped)
        {
            // Give the host a brief moment to receive PEER_LIVE and the unreliable tick before disconnect.
            const auto flush_until = std::chrono::steady_clock::now() + 200ms;
            while (std::chrono::steady_clock::now() < flush_until)
            {
                session.poll();
                std::this_thread::sleep_for(2ms);
            }
            return 0;
        }
        world_sent |= session.world_rows_state() == WorldRowsState::sent;
        if (mismatch && session.error() == xrr::hello_error_text(xrr::HelloError::config_mismatch))
        {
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
            return world_sent && refill_served && host_got_ready && host_got_peer_live && host_got_guest_tick &&
                host_got_guest_equipped && host_got_guest_died &&
                session.character_state() == CharacterState::unavailable &&
                session.world_rows_state() == WorldRowsState::waiting && session.faction().empty() ? 0 : 1;
        if (session.state() == State::idle)
            break;
        std::this_thread::sleep_for(2ms);
    }
    std::cerr << mode << ": " << session.error() << '\n';
    return 1;
}
