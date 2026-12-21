#include "xrr_world_rows_codec.h"
#include "xrCore/xrCore.h"
#include "xrCore/net_utils.h"
#include "xrCore/rt_compressor.h"
#include "xrServerEntities/xrMessages.h"

#include <algorithm>
#include <bitset>
#include <optional>

namespace xrr
{
namespace
{
constexpr std::uint16_t no_entity = 0xffff;

bool skip_stringz(std::span<const std::uint8_t>& bytes, std::size_t capacity, bool allow_empty)
{
    const auto str = bytes.first(std::min(bytes.size(), capacity));
    const auto terminator = std::ranges::find(str, std::uint8_t{0});
    if (terminator == str.end() || (!allow_empty && terminator == str.begin()))
        return false;
    bytes = bytes.subspan(static_cast<std::size_t>(terminator - str.begin()) + 1);
    return true;
}

struct SpawnIdentity
{
    std::uint16_t id;
    std::uint16_t parent;
};

std::optional<SpawnIdentity> verify_spawn(std::span<const std::uint8_t> bytes)
{
    WireReader type(bytes);
    if (bytes.size() > NET_PacketSizeLimit || type.u16() != M_SPAWN)
        return std::nullopt;
    bytes = bytes.subspan(2);
    if (!skip_stringz(bytes, 64, false) || !skip_stringz(bytes, 256, true))
        return std::nullopt;

    WireReader spawn(bytes);
    spawn.bytes(28); // Game ID, respawn point, position, angles and respawn time.
    const auto id = spawn.u16();
    const auto parent = spawn.u16();
    spawn.u16(); // Phantom ID.
    const auto flags = spawn.u16();
    if ((flags & M_SPAWN_VERSION) == 0 || (flags & (M_SPAWN_OBJECT_ASPLAYER | M_SPAWN_OBJECT_PHANTOM)) != 0 ||
        spawn.u16() != world_rows_spawn_version || id == 0 || id == no_entity)
        return std::nullopt;

    spawn.bytes(4); // Game type and script version.
    spawn.bytes(spawn.u16()); // Saved client data.
    spawn.u16(); // Spawn point ID.
    const auto state_size = spawn.u16();
    if (!spawn.good() || state_size <= 2 || static_cast<std::size_t>(state_size - 2) != spawn.remaining())
        return std::nullopt;
    return SpawnIdentity{id, parent};
}

bool verify_update(std::span<const std::uint8_t> bytes)
{
    WireReader type(bytes);
    return bytes.size() <= NET_PacketSizeLimit && type.u16() == M_UPDATE && type.good();
}

std::expected<std::uint32_t, const char*> verify_raw_rows(std::span<const std::uint8_t> raw)
{
    WireReader reader(raw);
    const auto count = reader.u32();
    if (!reader.good() || count >= no_entity)
        return std::unexpected("Invalid xrRazom world row count");

    std::bitset<no_entity> seen;
    for (std::uint32_t row = 0; row < count; ++row)
    {
        const auto spawn = reader.bytes(reader.u16());
        const auto update = reader.bytes(reader.u16());
        const auto identity = verify_spawn(spawn);
        if (!reader.good() || !identity || !verify_update(update) || seen[identity->id] ||
            (identity->parent != no_entity && !seen[identity->parent]))
            return std::unexpected("Invalid xrRazom world row or parent order");
        seen.set(identity->id);
    }
    // The donor's two extension tables are reserved for later replication work.
    if (reader.u32() != 0 || reader.u32() != 0 || !reader.finished())
        return std::unexpected("Unsupported xrRazom world row extensions or trailing data");
    return count;
}
}

std::expected<RootSaveRow, const char*> verify_root_save_row(std::span<const std::uint8_t> row, std::uint16_t id)
{
    return verify_item_save_row(row, id, no_entity);
}

std::expected<RootSaveRow, const char*> verify_item_save_row(
    std::span<const std::uint8_t> row, std::uint16_t id, std::uint16_t expected_parent)
{
    WireReader reader(row);
    const auto spawn = reader.bytes(reader.u16());
    const auto update = reader.bytes(reader.u16());
    const auto identity = verify_spawn(spawn);
    if (!reader.finished() || !identity || identity->id != id || identity->parent != expected_parent || !verify_update(update))
        return std::unexpected("Invalid xrRazom item save row");
    return RootSaveRow{spawn, update};
}

std::expected<PackedWorldRows, const char*> pack_world_rows(std::span<const std::uint8_t> raw)
{
    if (raw.size() < 12 || raw.size() > max_world_rows_size)
        return std::unexpected("Invalid xrRazom world snapshot size");
    const auto checked = verify_raw_rows(raw);
    if (!checked)
        return std::unexpected(checked.error());

    PackedWorldRows result;
    result.raw_size = static_cast<std::uint32_t>(raw.size());
    result.raw_crc = crc32_ieee(raw.data(), result.raw_size);
    result.packed.resize(raw.size() + raw.size() / 16 + 67);
    const auto packed_size = rtc_compress(result.packed.data(), static_cast<u32>(result.packed.size()),
        raw.data(), result.raw_size);
    if (packed_size == 0 || packed_size > result.packed.size())
        return std::unexpected("Cannot compress the xrRazom world snapshot");
    result.packed.resize(packed_size);
    result.packed_crc = crc32_ieee(result.packed.data(), packed_size);
    return result;
}

std::expected<WorldRowsSnapshot, const char*> unpack_world_rows(const PackedWorldRows& cut)
{
    if (cut.packed.empty() || cut.packed.size() > max_packed_world_rows_size ||
        cut.raw_size < 12 || cut.raw_size > max_world_rows_size)
        return std::unexpected("Invalid xrRazom world snapshot size");
    const auto packed_size = static_cast<std::uint32_t>(cut.packed.size());
    if (crc32_ieee(cut.packed.data(), packed_size) != cut.packed_crc)
        return std::unexpected("Compressed xrRazom world snapshot checksum mismatch");

    WireBytes raw(cut.raw_size);
    if (rtc_decompress_safe(raw.data(), cut.raw_size, cut.packed.data(), packed_size) != cut.raw_size)
        return std::unexpected("Cannot decompress the xrRazom world snapshot");
    if (crc32_ieee(raw.data(), cut.raw_size) != cut.raw_crc)
        return std::unexpected("xrRazom world snapshot checksum mismatch");
    const auto rows = verify_raw_rows(raw);
    if (!rows)
        return std::unexpected(rows.error());
    return WorldRowsSnapshot{std::move(raw), *rows, cut.raw_crc};
}
}
