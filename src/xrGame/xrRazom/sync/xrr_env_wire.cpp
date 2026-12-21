#include "xrr_env_wire.h"
#include "../net/xrr_messages.h"

#include <cmath>
#include <string_view>

namespace xrr
{
namespace
{
bool valid_name(std::string_view text, std::size_t max_len)
{
    return !text.empty() && text.size() <= max_len && text.find('\0') == std::string_view::npos;
}

bool valid_time_sync(const TimeSync& sync)
{
    return sync.game_time_ms > 0 && std::isfinite(sync.time_factor) &&
        sync.time_factor > 0.f && sync.time_factor <= 10000.f;
}

bool valid_weather_sync(const WeatherSync& sync)
{
    return valid_name(sync.weather, max_weather_name_len);
}

bool valid_info_batch(const InfoPortionBatch& batch)
{
    if (batch.infos.empty() || batch.infos.size() > max_info_portions_per_packet)
        return false;
    for (const auto& info : batch.infos)
    {
        if (!valid_name(info, max_info_portion_len))
            return false;
    }
    return true;
}

bool valid_info_disable(const InfoPortionDisable& disable)
{
    return valid_name(disable.info, max_info_portion_len);
}
}

std::expected<WireBytes, const char*> encode_time_sync(const TimeSync& sync)
{
    if (!valid_time_sync(sync))
        return std::unexpected("Invalid xrRazom TIME_SYNC");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::TIME_SYNC));
    writer.u64(sync.game_time_ms);
    writer.f32(sync.time_factor);
    if (!writer.good())
        return std::unexpected("xrRazom TIME_SYNC exceeds wire limit");
    return std::move(writer).take();
}

std::expected<TimeSync, const char*> decode_time_sync(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::TIME_SYNC))
        return std::unexpected("Expected an xrRazom TIME_SYNC packet");
    TimeSync sync;
    sync.game_time_ms = reader.u64();
    sync.time_factor = reader.f32();
    if (!reader.finished() || !valid_time_sync(sync))
        return std::unexpected("Invalid xrRazom TIME_SYNC fields");
    return sync;
}

std::expected<WireBytes, const char*> encode_weather_sync(const WeatherSync& sync)
{
    if (!valid_weather_sync(sync))
        return std::unexpected("Invalid xrRazom WEATHER_SYNC");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WEATHER_SYNC));
    writer.string(sync.weather);
    writer.u8(sync.forced ? 1 : 0);
    if (!writer.good())
        return std::unexpected("xrRazom WEATHER_SYNC exceeds wire limit");
    return std::move(writer).take();
}

std::expected<WeatherSync, const char*> decode_weather_sync(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::WEATHER_SYNC))
        return std::unexpected("Expected an xrRazom WEATHER_SYNC packet");
    const auto weather = reader.string();
    const auto forced_raw = reader.u8();
    if (!reader.finished() || forced_raw > 1 || !valid_name(weather, max_weather_name_len))
        return std::unexpected("Invalid xrRazom WEATHER_SYNC fields");
    return WeatherSync{std::string(weather), forced_raw != 0};
}

std::expected<WireBytes, const char*> encode_info_portions(const InfoPortionBatch& batch)
{
    if (!valid_info_batch(batch))
        return std::unexpected("Invalid xrRazom JOIN_INFO_PORTIONS");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::JOIN_INFO_PORTIONS));
    writer.u16(static_cast<std::uint16_t>(batch.infos.size()));
    for (const auto& info : batch.infos)
        writer.string(info);
    if (!writer.good())
        return std::unexpected("xrRazom JOIN_INFO_PORTIONS exceeds wire limit");
    return std::move(writer).take();
}

std::expected<InfoPortionBatch, const char*> decode_info_portions(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::JOIN_INFO_PORTIONS))
        return std::unexpected("Expected an xrRazom JOIN_INFO_PORTIONS packet");
    const auto count = reader.u16();
    if (!reader.good() || count == 0 || count > max_info_portions_per_packet)
        return std::unexpected("Invalid xrRazom JOIN_INFO_PORTIONS count");
    InfoPortionBatch batch;
    batch.infos.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        const auto info = reader.string();
        if (!reader.good() || !valid_name(info, max_info_portion_len))
            return std::unexpected("Invalid xrRazom JOIN_INFO_PORTIONS entry");
        batch.infos.emplace_back(info);
    }
    if (!reader.finished())
        return std::unexpected("Trailing bytes in xrRazom JOIN_INFO_PORTIONS");
    return batch;
}

std::expected<WireBytes, const char*> encode_info_portion_disable(const InfoPortionDisable& disable)
{
    if (!valid_info_disable(disable))
        return std::unexpected("Invalid xrRazom INFO_PORTION_DISABLE");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::INFO_PORTION_DISABLE));
    writer.string(disable.info);
    if (!writer.good())
        return std::unexpected("xrRazom INFO_PORTION_DISABLE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<InfoPortionDisable, const char*> decode_info_portion_disable(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::INFO_PORTION_DISABLE))
        return std::unexpected("Expected an xrRazom INFO_PORTION_DISABLE packet");
    const auto info = reader.string();
    if (!reader.finished() || !valid_name(info, max_info_portion_len))
        return std::unexpected("Invalid xrRazom INFO_PORTION_DISABLE fields");
    return InfoPortionDisable{std::string(info)};
}
}
