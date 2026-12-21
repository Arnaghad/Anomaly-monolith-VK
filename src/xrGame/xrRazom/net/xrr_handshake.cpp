// Based on xrRazom's xrr_net_handshake.cpp (da09260697f879a6cd72e34c168e12fcc55a18cd).
// Copyright (c) 2026 the xrRazom authors. Distributed under the engine's License.txt.

#include "xrr_handshake.h"
#include "../player/xrr_peer_db.h"

#include <algorithm>

namespace xrr
{
namespace
{
constexpr std::uint32_t max_config_files = 65535;
constexpr std::size_t min_config_entry_size = 2 + 4; // String length and CRC.

bool write_manifest(WireWriter& writer, const std::vector<ConfigFile>& files)
{
    if (files.size() > max_config_files)
        return false;
    writer.u32(static_cast<std::uint32_t>(files.size()));
    for (const auto& file : files)
    {
        writer.string(file.name);
        writer.u32(file.crc);
        if (!writer.good())
            return false;
    }
    return writer.good();
}

bool read_manifest(WireReader& reader, std::vector<ConfigFile>& files)
{
    const auto count = reader.u32();
    if (!reader.good() || count > max_config_files || count > reader.remaining() / min_config_entry_size)
        return false;

    files.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const auto name = reader.string();
        const auto crc = reader.u32();
        if (!reader.good())
            return false;
        files.push_back({std::string(name), crc});
    }
    std::ranges::sort(files, {}, &ConfigFile::name);
    return true;
}

bool valid_nickname(std::string_view name)
{
    return valid_peer_nickname(name);
}

std::expected<WireReader, HelloError> read_message(std::span<const std::uint8_t> packet, MessageType type)
{
    if (packet.empty() || packet.size() > max_wire_message_size)
        return std::unexpected(HelloError::malformed);
    if (packet.front() != static_cast<std::uint8_t>(type))
        return std::unexpected(HelloError::unexpected_message);
    return WireReader(packet.subspan(1));
}
}

std::string_view build_version()
{
    return "1.5" XRR_BUILD_TAG;
}

std::string_view hello_error_text(HelloError error)
{
    switch (error)
    {
    case HelloError::malformed: return "Malformed xrRazom handshake";
    case HelloError::unexpected_message: return "Unexpected xrRazom message";
    case HelloError::protocol_mismatch: return "xrRazom protocol version mismatch";
    case HelloError::build_mismatch: return "xrRazom build mismatch";
    case HelloError::message_table_mismatch: return "xrRazom message table mismatch";
    case HelloError::config_mismatch: return "xrRazom gameplay config mismatch";
    case HelloError::task_mismatch: return "xrRazom task config mismatch";
    case HelloError::world_mismatch: return "xrRazom world mismatch";
    case HelloError::invalid_player: return "Invalid xrRazom player identity";
    case HelloError::duplicate_player_id: return "xrRazom player ID matches the host";
    case HelloError::duplicate_nickname: return "xrRazom player nickname is already in use";
    }
    return "xrRazom handshake rejected";
}

std::expected<WireBytes, HelloError> encode_hello(const Hello& hello)
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::HELLO));
    writer.u8(protocol_version);
    writer.string(hello.build);
    writer.u32(hello.capabilities);
    writer.u64(hello.player_id);
    writer.string(hello.nickname);
    writer.u32(hello.config_crc);
    writer.u32(hello.message_table_crc);
    writer.u32(hello.task_crc);
    writer.u32(hello.world_crc);
    if (!write_manifest(writer, hello.config_files))
        return std::unexpected(HelloError::malformed);
    return std::move(writer).take();
}

std::expected<Hello, HelloError> decode_hello(std::span<const std::uint8_t> packet)
{
    auto message = read_message(packet, MessageType::HELLO);
    if (!message)
        return std::unexpected(message.error());
    auto& reader = *message;

    const auto version = reader.u8();
    if (!reader.good())
        return std::unexpected(HelloError::malformed);
    if (version != protocol_version)
        return std::unexpected(HelloError::protocol_mismatch);

    Hello hello;
    hello.build = reader.string();
    hello.capabilities = reader.u32();
    hello.player_id = reader.u64();
    hello.nickname = reader.string();
    hello.config_crc = reader.u32();
    hello.message_table_crc = reader.u32();
    hello.task_crc = reader.u32();
    hello.world_crc = reader.u32();
    if (!read_manifest(reader, hello.config_files) || !reader.finished())
        return std::unexpected(HelloError::malformed);
    return hello;
}

std::optional<HelloError> check_hello(const Hello& host, const Hello& peer)
{
    if (peer.message_table_crc != host.message_table_crc)
        return HelloError::message_table_mismatch;
    if (peer.build != host.build)
        return HelloError::build_mismatch;
    if (peer.config_crc != host.config_crc)
        return HelloError::config_mismatch;
    if (peer.task_crc != host.task_crc)
        return HelloError::task_mismatch;
    if (peer.world_crc != host.world_crc)
        return HelloError::world_mismatch;
    if (!peer.player_id || !valid_nickname(peer.nickname))
        return HelloError::invalid_player;
    if (peer.player_id == host.player_id)
        return HelloError::duplicate_player_id;
    if (normalize_peer_key(peer.nickname) == normalize_peer_key(host.nickname))
        return HelloError::duplicate_nickname;
    return std::nullopt;
}

std::expected<WireBytes, HelloError> encode_hello_mods_diff(const HelloModsDiff& diff)
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::HELLO_MODS_DIFF));
    writer.u8(static_cast<std::uint8_t>(diff.kind));
    switch (diff.kind)
    {
    case DiffKind::config_rejected:
    case DiffKind::config_waived:
        if (!write_manifest(writer, diff.config_files))
            return std::unexpected(HelloError::malformed);
        break;
    case DiffKind::world_rejected:
        writer.u32(diff.world_crc);
        break;
    default:
        return std::unexpected(HelloError::malformed);
    }
    return std::move(writer).take();
}

std::expected<HelloModsDiff, HelloError> decode_hello_mods_diff(std::span<const std::uint8_t> packet)
{
    auto message = read_message(packet, MessageType::HELLO_MODS_DIFF);
    if (!message)
        return std::unexpected(message.error());
    auto& reader = *message;

    HelloModsDiff diff{.kind = static_cast<DiffKind>(reader.u8()), .config_files = {}};
    switch (diff.kind)
    {
    case DiffKind::config_rejected:
    case DiffKind::config_waived:
        if (!read_manifest(reader, diff.config_files))
            return std::unexpected(HelloError::malformed);
        break;
    case DiffKind::world_rejected:
        diff.world_crc = reader.u32();
        break;
    default:
        return std::unexpected(HelloError::malformed);
    }
    if (!reader.finished())
        return std::unexpected(HelloError::malformed);
    return diff;
}
}
