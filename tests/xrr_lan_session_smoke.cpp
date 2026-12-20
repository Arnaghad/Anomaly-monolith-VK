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
    bool world_sent = false;
    bool got_load_level = false;
    bool got_world_rows = false;
    bool got_world_create = false;
    bool refill_sent = false;
    bool refill_served = false;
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
            return !hosting && got_world_create && refill_sent && *grant == refill_ids ? 0 : 1;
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
            return world_sent && refill_served && session.character_state() == CharacterState::unavailable &&
                session.world_rows_state() == WorldRowsState::waiting && session.faction().empty() ? 0 : 1;
        if (session.state() == State::idle)
            break;
        std::this_thread::sleep_for(2ms);
    }
    std::cerr << mode << ": " << session.error() << '\n';
    return 1;
}
