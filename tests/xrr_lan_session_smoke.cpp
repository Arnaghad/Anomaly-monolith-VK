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
    bool world_sent = false;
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
            if (hosting && session.world_rows_state() == WorldRowsState::waiting && !session.send_world_rows(world))
                return 1;
        }
        if (auto received = session.take_world_rows())
        {
            return !hosting && selected && received->raw_size == world.raw_size &&
                received->raw_crc == world.raw_crc && received->packed_crc == world.packed_crc &&
                std::ranges::equal(received->packed, world.packed) && !session.take_world_rows() ? 0 : 1;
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
            return world_sent && session.character_state() == CharacterState::unavailable &&
                session.world_rows_state() == WorldRowsState::waiting && session.faction().empty() ? 0 : 1;
        if (session.state() == State::idle)
            break;
        std::this_thread::sleep_for(2ms);
    }
    std::cerr << mode << ": " << session.error() << '\n';
    return 1;
}
