#include "net/xrr_handshake.h"

#include <algorithm>
#include <array>
#include <iostream>

namespace
{
using namespace xrr;

constexpr std::array<std::uint8_t, 56> reference_hello{
    0x00, 0xA2, 0x03, 0x00, 'v', 'k', '1',
    0x04, 0x03, 0x02, 0x01,
    0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
    0x02, 0x00, 0xD0, 0x9B,
    0x04, 0x03, 0x02, 0x01,
    0x06, 0xB5, 0x5F, 0xFE,
    0x14, 0x13, 0x12, 0x11,
    0x24, 0x23, 0x22, 0x21,
    0x01, 0x00, 0x00, 0x00,
    0x07, 0x00, 'a', '.', 'l', 't', 'x', '/', 'b', 0x34, 0x33, 0x32, 0x31,
};

Hello fixture()
{
    return Hello{
        .build = "vk1",
        .capabilities = 0x01020304,
        .player_id = 0x0102030405060708,
        .nickname = "\xD0\x9B",
        .config_crc = 0x01020304,
        .task_crc = 0x11121314,
        .world_crc = 0x21222324,
        .config_files = {{"a.ltx/b", 0x31323334}},
    };
}

bool reference_roundtrip()
{
    const auto original = fixture();
    const auto wire = encode_hello(original);
    if (!wire || !std::ranges::equal(*wire, reference_hello))
        return false;
    const auto decoded = decode_hello(reference_hello);
    return decoded && decoded->build == original.build && decoded->capabilities == original.capabilities &&
        decoded->player_id == original.player_id && decoded->nickname == original.nickname &&
        decoded->config_crc == original.config_crc && decoded->message_table_crc == original.message_table_crc &&
        decoded->task_crc == original.task_crc && decoded->world_crc == original.world_crc &&
        decoded->config_files == original.config_files;
}

bool incomplete_messages()
{
    const std::span packet(reference_hello);
    for (std::size_t size = 0; size < packet.size(); ++size)
    {
        const auto result = decode_hello(packet.first(size));
        if (result || result.error() != HelloError::malformed)
            return false;
    }

    constexpr std::array version_mismatch{std::uint8_t{0}, std::uint8_t{161}};
    const auto mismatch = decode_hello(version_mismatch);
    if (mismatch || mismatch.error() != HelloError::protocol_mismatch)
        return false;

    auto packet_with_extra = WireBytes(packet.begin(), packet.end());
    packet_with_extra.push_back(0);
    if (decode_hello(packet_with_extra))
        return false;

    auto too_large = fixture();
    too_large.config_files.assign(9, {std::string(65535, 'a'), 0});
    return !encode_hello(too_large) && !decode_hello(WireBytes(max_wire_message_size + 1));
}

bool compatibility()
{
    const auto host = fixture();
    auto peer = host;
    peer.player_id = 7;
    peer.nickname = "Guest";
    if (check_hello(host, peer))
        return false;

    peer.nickname = "\xD0\xBB"; // Lowercase Cyrillic 'л' matches host's 'Л' (0xD0 0x9B).
    if (check_hello(host, peer) != HelloError::duplicate_nickname)
        return false;
    peer.nickname = "Guest";

    ++peer.message_table_crc;
    if (check_hello(host, peer) != HelloError::message_table_mismatch)
        return false;
    peer.message_table_crc = host.message_table_crc;
    peer.build += "-other";
    if (check_hello(host, peer) != HelloError::build_mismatch)
        return false;
    peer.build = host.build;
    ++peer.config_crc;
    if (check_hello(host, peer) != HelloError::config_mismatch)
        return false;
    peer.config_crc = host.config_crc;
    ++peer.task_crc;
    if (check_hello(host, peer) != HelloError::task_mismatch)
        return false;
    peer.task_crc = host.task_crc;
    peer.world_crc = 0;
    if (check_hello(host, peer) != HelloError::world_mismatch)
        return false;
    peer.world_crc = host.world_crc;
    peer.nickname.assign("Guest\0suffix", 12);
    if (check_hello(host, peer) != HelloError::invalid_player)
        return false;
    peer.nickname = "Guest";
    peer.player_id = host.player_id;
    return check_hello(host, peer) == HelloError::duplicate_player_id;
}

bool build_tag_check()
{
    if (build_version() != "1.6-mvk.33")
        return false;
    const auto host = fixture();
    Hello old_host = host;
    old_host.build = "1.6-mvk.33";
    Hello old_peer = old_host;
    old_peer.player_id = 7;
    old_peer.nickname = "Guest";
    old_peer.build = "1.5-mvk.32";
    return check_hello(old_host, old_peer) == HelloError::build_mismatch;
}

bool differences()
{
    auto config = HelloModsDiff{DiffKind::config_rejected, {{"z.ltx", 17}, {"a.ltx", 37}}};
    const auto encoded = encode_hello_mods_diff(config);
    if (!encoded)
        return false;
    const auto decoded = decode_hello_mods_diff(*encoded);
    std::ranges::reverse(config.config_files);
    if (!decoded || decoded->kind != config.kind || decoded->config_files != config.config_files)
        return false;

    constexpr std::array<std::uint8_t, 6> expected_world_diff{1, 2, 4, 3, 2, 1};
    const auto world = encode_hello_mods_diff({DiffKind::world_rejected, {}, 0x01020304});
    if (!world || !std::ranges::equal(*world, expected_world_diff))
        return false;
    const auto world_diff = decode_hello_mods_diff(expected_world_diff);
    const auto wrong_message = decode_hello(expected_world_diff);
    return world_diff && world_diff->kind == DiffKind::world_rejected && world_diff->world_crc == 0x01020304 &&
        !wrong_message && wrong_message.error() == HelloError::unexpected_message;
}

static_assert(message_table_fingerprint() == 0xFE5FB506);
static_assert(accepts_message(Role::peer, 177) && !accepts_message(Role::host, 177));
static_assert(static_cast<std::uint8_t>(MessageType::HELLO_MODS_DIFF) == 1);
static_assert(static_cast<std::uint8_t>(MessageType::WORLD_ROWS) == 32);
static_assert(static_cast<std::uint8_t>(MessageType::HELLO_ACCEPTED) == 175);
static_assert(static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_ACCEPTED) == 176);
static_assert(message_info(32)->join_flow && message_info(32)->direction == Direction::DOWN);
static_assert(accepts_message(Role::host, 0) && !accepts_message(Role::peer, 0));
static_assert(accepts_message(Role::peer, 1) && !accepts_message(Role::host, 1));
static_assert(!accepts_message(Role::host, 255));
}

int main()
{
    if (!reference_roundtrip() || !incomplete_messages() || !compatibility() || !build_tag_check() || !differences())
    {
        std::cerr << "xrRazom handshake contract failed\n";
        return 1;
    }
    return 0;
}
