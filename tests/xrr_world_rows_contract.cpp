#include "sync/xrr_world_rows_codec.h"
#include "xrCore/xrCore.h"
#include "xrCore/rt_compressor.h"
#include "xrServerEntities/xrMessages.h"

#include <array>
#include <iostream>

namespace
{
using namespace xrr;

void row(WireWriter& rows, u16 id, u16 parent)
{
    constexpr std::array<u8, 8> names{'o', 'b', 'j', 'e', 'c', 't', 0, 0};
    constexpr std::array<u8, 28> placement{};
    WireWriter spawn;
    spawn.u16(M_SPAWN);
    spawn.bytes(names);
    spawn.bytes(placement);
    spawn.u16(id);
    spawn.u16(parent);
    spawn.u16(0xffff);
    spawn.u16(M_SPAWN_VERSION);
    spawn.u16(world_rows_spawn_version);
    spawn.u32(0); // Game type and script version.
    spawn.u16(0); // Client data size.
    spawn.u16(0xffff);
    spawn.u16(3); // State size including the size field.
    spawn.u8(1);
    const auto bytes = std::move(spawn).take();
    rows.u16(static_cast<u16>(bytes.size()));
    rows.bytes(bytes);
    rows.u16(2);
    rows.u16(M_UPDATE);
}

WireBytes fixture(u16 second_id, u16 second_parent)
{
    WireWriter rows;
    rows.u32(2);
    row(rows, 52, 0xffff);
    row(rows, second_id, second_parent);
    rows.u32(0);
    rows.u32(0);
    return std::move(rows).take();
}

bool transfer_contract(const PackedWorldRows& cut)
{
    const auto header = world_rows_begin();
    const auto chunk = world_rows_chunk(0, cut.packed);
    const auto end = world_rows_end(cut, 1);
    WorldRowsReceiver receiver;
    if (receiver.receive(chunk) || !receiver.receive(header) || !receiver.receiving() ||
        receiver.receive(world_rows_chunk(1, cut.packed)) ||
        !receiver.receive(chunk) || receiver.receive(chunk))
        return false;
    auto result = receiver.receive(end);
    if (!result || !*result || (*result)->packed != cut.packed || receiver.receiving())
        return false;

    WorldRowsReceiver incomplete;
    return incomplete.receive(header) && !incomplete.receive(end);
}

bool snapshot_contract()
{
    auto raw = fixture(7, 52);
    const auto cut = pack_world_rows(raw);
    if (!cut || !transfer_contract(*cut))
        return false;
    const auto result = unpack_world_rows(*cut);
    if (!result || result->row_count != 2 || result->raw != raw || result->crc != cut->raw_crc)
        return false;

    auto damaged = *cut;
    ++damaged.packed_crc;
    if (unpack_world_rows(damaged))
        return false;
    damaged = *cut;
    ++damaged.raw_crc;
    if (unpack_world_rows(damaged))
        return false;
    damaged = *cut;
    damaged.packed.pop_back();
    damaged.packed_crc = crc32_ieee(damaged.packed.data(), static_cast<u32>(damaged.packed.size()));
    if (unpack_world_rows(damaged))
        return false;
    damaged = *cut;
    damaged.raw_size = max_world_rows_size + 1;
    raw.push_back(0);
    return !unpack_world_rows(damaged) && !pack_world_rows(raw) &&
        !pack_world_rows(fixture(52, 0xffff)) && !pack_world_rows(fixture(7, 53));
}
}

int main()
{
    rtc_initialize();
    if (!snapshot_contract())
    {
        std::cerr << "xrRazom WORLD_ROWS contract failed\n";
        return 1;
    }
}
