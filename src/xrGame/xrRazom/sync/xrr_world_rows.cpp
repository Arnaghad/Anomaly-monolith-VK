#include "xrr_world_rows.h"
#include "../net/xrr_messages.h"

namespace xrr
{
namespace
{
constexpr std::uint16_t begin = 0xffff;
constexpr std::uint16_t chunk = 0xfffc;
constexpr std::uint16_t end = 0xfffb;
constexpr std::uint8_t lzo1x = 0;

WireWriter header(std::uint16_t action)
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WORLD_ROWS));
    writer.u16(action);
    return writer;
}
}

WireBytes world_rows_begin()
{
    auto packet = header(begin);
    packet.u8(lzo1x);
    packet.u8(0); // No dictionary for LZO1X-1.
    return std::move(packet).take();
}

WireBytes world_rows_chunk(std::uint16_t index, std::span<const std::uint8_t> bytes)
{
    auto packet = header(chunk);
    packet.u16(index);
    packet.bytes(bytes);
    return std::move(packet).take();
}

WireBytes world_rows_end(const PackedWorldRows& cut, std::uint16_t chunks)
{
    auto packet = header(end);
    packet.u16(chunks);
    packet.u32(static_cast<std::uint32_t>(cut.packed.size()));
    packet.u32(cut.packed_crc);
    packet.u32(cut.raw_size);
    packet.u32(cut.raw_crc);
    return std::move(packet).take();
}

std::expected<std::optional<PackedWorldRows>, const char*> WorldRowsReceiver::receive(
    std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::WORLD_ROWS))
        return std::unexpected("Expected an xrRazom WORLD_ROWS packet");

    const auto action = reader.u16();
    if (action == begin)
    {
        if (receiving_ || reader.u8() != lzo1x || reader.u8() != 0 || !reader.finished())
            return std::unexpected("Invalid xrRazom WORLD_ROWS BEGIN");
        receiving_ = true;
        return std::nullopt;
    }
    if (!receiving_)
        return std::unexpected("xrRazom WORLD_ROWS arrived before BEGIN");

    if (action == chunk)
    {
        const auto index = reader.u16();
        const auto bytes = reader.bytes(reader.remaining());
        if (!reader.finished() || index != chunks_ || bytes.empty() || bytes.size() > world_rows_chunk_size ||
            packed_.size() % world_rows_chunk_size != 0 || bytes.size() > max_packed_world_rows_size - packed_.size())
            return std::unexpected("Invalid xrRazom WORLD_ROWS chunk order or size");
        packed_.insert(packed_.end(), bytes.begin(), bytes.end());
        ++chunks_;
        return std::nullopt;
    }
    if (action != end)
        return std::unexpected("Unknown xrRazom WORLD_ROWS action");

    const auto chunks = reader.u16();
    const auto packed_size = reader.u32();
    const auto packed_crc = reader.u32();
    const auto raw_size = reader.u32();
    const auto raw_crc = reader.u32();
    if (!reader.finished() || chunks == 0 || chunks != chunks_ || packed_size != packed_.size() ||
        raw_size < 12 || raw_size > max_world_rows_size)
        return std::unexpected("Incomplete or oversized xrRazom WORLD_ROWS transfer");

    PackedWorldRows result{std::move(packed_), raw_size, packed_crc, raw_crc};
    *this = {};
    return result;
}
}
