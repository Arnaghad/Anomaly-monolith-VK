#include "xrr_world_join.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"

#include <bitset>
#include <cmath>

namespace xrr
{
namespace
{
bool valid_text(std::string_view text, std::size_t max_size)
{
    return !text.empty() && text.size() <= max_size && text.find('\0') == std::string_view::npos;
}

bool valid_lease_ids(std::span<const std::uint16_t> ids)
{
    if (ids.size() > id_lease_max_grant)
        return false;
    std::bitset<no_entity_id> seen;
    for (const std::uint16_t id : ids)
    {
        if (!is_leasable_id(id) || seen[id])
            return false;
        seen.set(id);
    }
    return true;
}

bool valid_load_level(const LoadLevelTarget& target)
{
    return valid_text(target.level_name, 128) &&
        target.kind <= load_level_save_load_detach &&
        std::isfinite(target.x) && std::isfinite(target.y) &&
        std::isfinite(target.z) && std::isfinite(target.yaw);
}

bool valid_world_create(const WorldCreateBundle& bundle)
{
    return valid_lease_ids(bundle.lease_ids) &&
        std::isfinite(bundle.host_time_factor) && bundle.host_time_factor > 0.f &&
        valid_text(bundle.faction, 64) &&
        std::isfinite(bundle.join_health) && bundle.join_health >= 0.f;
}
}

std::expected<WireBytes, const char*> encode_load_level(const LoadLevelTarget& target)
{
    if (!valid_load_level(target))
        return std::unexpected("Invalid xrRazom LOAD_LEVEL target");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::LOAD_LEVEL));
    writer.string(target.level_name);
    writer.u32(target.lvid);
    writer.u32(target.gvid);
    writer.f32(target.x);
    writer.f32(target.y);
    writer.f32(target.z);
    writer.u8(target.kind);
    writer.f32(target.yaw);
    if (!writer.good())
        return std::unexpected("xrRazom LOAD_LEVEL exceeds wire limit");
    return std::move(writer).take();
}

std::expected<LoadLevelTarget, const char*> decode_load_level(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::LOAD_LEVEL))
        return std::unexpected("Expected an xrRazom LOAD_LEVEL packet");

    LoadLevelTarget target;
    target.level_name = reader.string();
    target.lvid = reader.u32();
    target.gvid = reader.u32();
    target.x = reader.f32();
    target.y = reader.f32();
    target.z = reader.f32();
    target.kind = reader.u8();
    target.yaw = reader.f32();
    if (!reader.finished() || !valid_load_level(target))
        return std::unexpected("Invalid xrRazom LOAD_LEVEL packet");
    return target;
}

std::expected<WireBytes, const char*> encode_world_create(const WorldCreateBundle& bundle)
{
    if (!valid_world_create(bundle))
        return std::unexpected("Invalid xrRazom WORLD_CREATE bundle");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WORLD_CREATE));
    writer.u16(static_cast<std::uint16_t>(bundle.lease_ids.size()));
    for (const std::uint16_t id : bundle.lease_ids)
        writer.u16(id);
    writer.u64(bundle.host_game_time_ms);
    writer.f32(bundle.host_time_factor);
    writer.string(bundle.faction);
    writer.f32(bundle.join_health);
    writer.u8(bundle.world_modes);
    writer.u32(0); // Empty m_data block for initial world join.
    writer.u64(0); // mdata_at timestamp.
    if (!writer.good())
        return std::unexpected("xrRazom WORLD_CREATE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<WorldCreateBundle, const char*> decode_world_create(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::WORLD_CREATE))
        return std::unexpected("Expected an xrRazom WORLD_CREATE packet");

    const std::uint16_t lease_count = reader.u16();
    if (!reader.good() || lease_count > id_lease_max_grant)
        return std::unexpected("Invalid xrRazom WORLD_CREATE lease count");

    WorldCreateBundle bundle;
    bundle.lease_ids.reserve(lease_count);
    std::bitset<no_entity_id> seen;
    for (std::uint16_t i = 0; i < lease_count; ++i)
    {
        const std::uint16_t id = reader.u16();
        if (!reader.good() || !is_leasable_id(id) || seen[id])
            return std::unexpected("Invalid or duplicate lease ID in xrRazom WORLD_CREATE");
        seen.set(id);
        bundle.lease_ids.push_back(id);
    }
    bundle.host_game_time_ms = reader.u64();
    bundle.host_time_factor = reader.f32();
    bundle.faction = reader.string();
    bundle.join_health = reader.f32();
    bundle.world_modes = reader.u8();
    const std::uint32_t mdata_len = reader.u32();
    const std::uint64_t mdata_at = reader.u64();
    if (!reader.finished() || mdata_len != 0 || mdata_at != 0 || !valid_world_create(bundle))
        return std::unexpected("Invalid xrRazom WORLD_CREATE packet");
    return bundle;
}
}
