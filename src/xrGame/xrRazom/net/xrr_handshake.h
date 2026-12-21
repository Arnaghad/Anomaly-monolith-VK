#pragma once

#include "../core/xrr_wire.h"
#include "xrr_messages.h"

#include <expected>
#include <optional>
#include <string>

namespace xrr
{
inline constexpr std::uint8_t protocol_version = 162;

struct ConfigFile
{
    std::string name;
    std::uint32_t crc = 0;

    bool operator==(const ConfigFile&) const = default;
};

struct Hello
{
    std::string build;
    std::uint32_t capabilities = 0;
    std::uint64_t player_id = 0;
    std::string nickname;
    std::uint32_t config_crc = 0;
    std::uint32_t message_table_crc = message_table_fingerprint();
    std::uint32_t task_crc = 0;
    std::uint32_t world_crc = 0;
    std::vector<ConfigFile> config_files;
};

enum class HelloError
{
    malformed,
    unexpected_message,
    protocol_mismatch,
    build_mismatch,
    message_table_mismatch,
    config_mismatch,
    task_mismatch,
    world_mismatch,
    invalid_player,
    duplicate_player_id,
    duplicate_nickname,
};

enum class DiffKind : std::uint8_t { config_rejected, config_waived, world_rejected };

struct HelloModsDiff
{
    DiffKind kind;
    std::vector<ConfigFile> config_files;
    std::uint32_t world_crc = 0;
};

std::string_view build_version();
std::string_view hello_error_text(HelloError error);
std::expected<WireBytes, HelloError> encode_hello(const Hello& hello);
std::expected<Hello, HelloError> decode_hello(std::span<const std::uint8_t> packet);
std::optional<HelloError> check_hello(const Hello& host, const Hello& peer);
std::expected<WireBytes, HelloError> encode_hello_mods_diff(const HelloModsDiff& diff);
std::expected<HelloModsDiff, HelloError> decode_hello_mods_diff(std::span<const std::uint8_t> packet);
}
