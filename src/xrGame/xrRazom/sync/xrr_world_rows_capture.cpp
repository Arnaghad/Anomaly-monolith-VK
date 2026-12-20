#include "../../StdAfx.h"
#include "../../Actor.h"
#include "../../Level.h"
#include "../../alife_simulator.h"
#include "../../alife_object_registry.h"
#include "../../xrServer_spawn_order.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "xrServerEntities/xrMessages.h"
#include "xrr_world_rows_codec.h"

#include <bitset>

namespace xrr
{
bool world_rows_capture_ready()
{
    if (!g_loading_events.empty() || !g_pGameLevel || !IsGameTypeSingle() || !Level().bReady ||
        !Level().game_configured || Device.dwPrecacheFrame)
        return false;
    const auto* actor = Actor();
    return actor && !actor->getDestroy();
}

std::expected<PackedWorldRows, const char*> capture_world_rows()
{
    static_assert(SPAWN_VERSION == world_rows_spawn_version);
    constexpr u16 no_entity = 0xffff;
    const auto* alife = ai().get_alife();
    if (!alife)
        return std::unexpected("ALife is unavailable for the xrRazom world snapshot");

    const auto& registry = alife->objects();
    std::vector<u16> ids;
    ids.reserve(registry.objects().size());
    for (const auto& entry : registry.objects())
        ids.push_back(entry.first);
    auto ordered = xr_order_entity_spawns(std::move(ids), [&registry](u16 id) -> std::optional<u16>
    {
        if (const auto* entity = registry.object(id, true))
            return entity->ID_Parent;
        return std::nullopt;
    });

    std::bitset<no_entity> included;
    std::erase_if(ordered, [&](u16 id)
    {
        auto* entity = registry.object(id, true);
        if (!entity || id == 0 || !entity->can_save() || entity->cast_creature_abstract() ||
            entity->cast_online_offline_group() || entity->s_flags.test(M_SPAWN_OBJECT_ASPLAYER | M_SPAWN_OBJECT_PHANTOM))
            return true;
        if (entity->ID_Parent == no_entity ? entity->redundant() : !included[entity->ID_Parent])
            return true;
        included.set(id);
        return false;
    });

    WireWriter rows(max_world_rows_size);
    rows.u32(static_cast<u32>(ordered.size()));
    NET_Packet packet;
    for (u16 id : ordered)
    {
        auto* entity = registry.object(id, true);
        if (!entity)
            return std::unexpected("ALife changed during xrRazom world snapshot capture");

        const Flags16 flags = entity->s_flags;
        entity->Spawn_Write(packet, TRUE);
        entity->s_flags = flags;
        rows.u16(static_cast<u16>(packet.B.count));
        rows.bytes({packet.B.data, packet.B.count});

        packet.w_begin(M_UPDATE);
        entity->UPDATE_Write(packet);
        rows.u16(static_cast<u16>(packet.B.count));
        rows.bytes({packet.B.data, packet.B.count});
        if (!rows.good())
            return std::unexpected("The xrRazom world snapshot exceeds the size limit");
    }
    rows.u32(0); // Server-object data extensions.
    rows.u32(0); // Client flags and scope extensions.
    if (!rows.good())
        return std::unexpected("The xrRazom world snapshot exceeds the size limit");
    const auto raw = std::move(rows).take();
    return pack_world_rows(raw);
}
}
