#include "xrr_creation_rows.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"

namespace xrr
{
namespace
{
// Monolith-VK WORLD_FIXTURE actions. A creation carries one parentless save row.
constexpr std::uint16_t create = 0;
constexpr std::uint16_t remove = 1;
}

std::expected<WireBytes, const char*> encode_fixture_delta(const WorldFixtureDelta& delta)
{
    if (!is_leasable_id(delta.id) || delta.row.size() > max_fixture_row_size)
        return std::unexpected("Invalid xrRazom fixture delta");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WORLD_FIXTURE));
    writer.u16(delta.row.empty() ? remove : create);
    writer.u16(delta.id);
    writer.bytes(delta.row);
    return std::move(writer).take();
}

std::expected<WorldFixtureDelta, const char*> decode_fixture_delta(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    const auto type = reader.u8();
    const auto action = reader.u16();
    const auto id = reader.u16();
    if (!reader.good() || type != static_cast<std::uint8_t>(MessageType::WORLD_FIXTURE) || !is_leasable_id(id))
        return std::unexpected("Invalid xrRazom fixture header");
    if (action == remove && reader.finished())
        return WorldFixtureDelta{id, {}};
    if (action != create || reader.remaining() == 0 || reader.remaining() > max_fixture_row_size)
        return std::unexpected("Invalid xrRazom fixture action or size");

    const auto row = reader.bytes(reader.remaining());
    return WorldFixtureDelta{id, WireBytes(row.begin(), row.end())};
}
}
