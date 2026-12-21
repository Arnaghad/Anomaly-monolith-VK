#pragma once

#include "../core/xrr_wire.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_weather_name_len = 64;
inline constexpr std::size_t max_info_portion_len = 128;
inline constexpr std::size_t max_info_portions_per_packet = 512;

struct TimeSync
{
    std::uint64_t game_time_ms = 0;
    float time_factor = 1.f;

    bool operator==(const TimeSync&) const = default;
};

struct WeatherSync
{
    std::string weather;
    bool forced = false;

    bool operator==(const WeatherSync&) const = default;
};

struct InfoPortionBatch
{
    std::vector<std::string> infos;

    bool operator==(const InfoPortionBatch&) const = default;
};

struct InfoPortionDisable
{
    std::string info;

    bool operator==(const InfoPortionDisable&) const = default;
};

using InfoPortionEvent = std::variant<InfoPortionBatch, InfoPortionDisable>;

std::expected<WireBytes, const char*> encode_time_sync(const TimeSync& sync);
std::expected<TimeSync, const char*> decode_time_sync(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_weather_sync(const WeatherSync& sync);
std::expected<WeatherSync, const char*> decode_weather_sync(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_info_portions(const InfoPortionBatch& batch);
std::expected<InfoPortionBatch, const char*> decode_info_portions(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_info_portion_disable(const InfoPortionDisable& disable);
std::expected<InfoPortionDisable, const char*> decode_info_portion_disable(std::span<const std::uint8_t> packet);
}
