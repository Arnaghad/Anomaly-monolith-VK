#include "../../StdAfx.h"
#include "../../Level.h"
#include "../../ai_space.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../../alife_story_registry.h"
#include "../../game_graph.h"
#include "../../xrServer.h"
#include "../bridge/xrr_bridge_fixtures.h"
#include "../core/xrr_id_space.h"
#include "xrr_creation_rows_engine.h"
#include "xrr_mirror_map.h"
#include "xrr_world_rows_codec.h"
#include "xrServerEntities/xrMessages.h"
#include "xrServerEntities/xrServer_Objects_ALife.h"
#include "xrServerEntities/xrServer_Objects_ALife_Items.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

#include <bitset>
#include <deque>

namespace xrr
{
namespace
{
// The main simulation and the parallel ALife update run on opposite sides of the frame barrier.
bool capture_started = false;
std::bitset<no_entity_id> published;
std::bitset<no_entity_id> queued;
std::deque<u16> pending;
constexpr std::size_t fixtures_per_frame = 8;
static_assert(max_fixture_row_size == 2 * (NET_PacketSizeLimit + sizeof(u16)));

void queue_fixture(u16 id)
{
    if (!queued[id])
    {
        pending.push_back(id);
        queued.set(id);
    }
}

bool remove_peer_fixture(CALifeSimulator& alife, u16 id)
{
    auto* object = find_fixture_mirror(id);
    if (!object)
        return true;
    if (std::as_const(alife).objects().object(id, true) != object || !object->children.empty())
        return false;

    if (object->m_bOnline)
    {
        if (alife.server().ID_to_entity(id) != object)
            return false;
        NET_Packet packet;
        packet.w_begin(M_EVENT);
        packet.w_u32(Level().timeServer());
        packet.w_u16(GE_DESTROY);
        packet.w_u16(id);
        Level().Send(packet, net_flags(TRUE, TRUE));
    }
    else
        alife.release(object, true);

    Msg("[xrRazom] Released world fixture id=%u", u32(id));
    return true;
}
}

void write_world_save_row(WireWriter& out, CSE_ALifeDynamicObject& object)
{
    NET_Packet packet;
    const Flags16 flags = object.s_flags;
    object.Spawn_Write(packet, TRUE);
    object.s_flags = flags;
    out.u16(static_cast<u16>(packet.B.count));
    out.bytes({packet.B.data, packet.B.count});

    packet.w_begin(M_UPDATE);
    object.UPDATE_Write(packet);
    out.u16(static_cast<u16>(packet.B.count));
    out.bytes({packet.B.data, packet.B.count});
}

bool is_supported_fixture_class(const CSE_Abstract& object)
{
    if (smart_cast<const CSE_ALifeItem*>(&object) ||
        smart_cast<const CSE_ALifeCreatureAbstract*>(&object) ||
        smart_cast<const CSE_ALifeHelicopter*>(&object))
        return false;
    return smart_cast<const CSE_ALifeObjectPhysic*>(&object) ||
        smart_cast<const CSE_ALifePHSkeletonObject*>(&object) ||
        smart_cast<const CSE_ALifeObjectHangingLamp*>(&object) ||
        smart_cast<const CSE_ALifeObjectBreakable*>(&object) ||
        smart_cast<const CSE_ALifeInventoryBox*>(&object);
}

bool is_world_fixture(CSE_ALifeDynamicObject& object)
{
    return is_leasable_id(object.ID) && object.ID_Parent == no_entity_id && object.ID_Phantom == no_entity_id &&
        object.RespawnTime == 0 && object.children.empty() && is_supported_fixture_class(object) &&
        object.can_save() && !object.redundant() &&
        !object.s_flags.test(M_SPAWN_OBJECT_ASPLAYER | M_SPAWN_OBJECT_PHANTOM);
}

void begin_fixture_cut()
{
    reset_fixture_sync();
    capture_started = true;
}

void include_fixture_in_cut(const CSE_ALifeDynamicObject& object)
{
    published.set(object.ID);
}

void reset_fixture_sync()
{
    capture_started = false;
    published.reset();
    queued.reset();
    pending.clear();
    reset_fixture_mirrors();
}

void on_fixture_registered(CSE_ALifeDynamicObject& object)
{
    if (capture_started && is_leasable_id(object.ID) && is_supported_fixture_class(object))
        queue_fixture(object.ID);
}

void on_fixture_unregistered(CSE_ALifeDynamicObject& object)
{
    forget_fixture_mirror(object);
    if (capture_started && is_leasable_id(object.ID) && published[object.ID])
        queue_fixture(object.ID);
}

std::expected<std::vector<WorldFixtureDelta>, const char*> take_host_fixture_deltas()
{
    std::vector<WorldFixtureDelta> deltas;
    if (pending.empty())
        return deltas;
    const auto* alife = ai().get_alife();
    if (!alife)
        return std::unexpected("ALife is unavailable for xrRazom fixture changes");

    for (std::size_t i = 0; i < fixtures_per_frame && !pending.empty(); ++i)
    {
        const u16 id = pending.front();
        pending.pop_front();
        queued.reset(id);

        if (published[id])
        {
            deltas.push_back({id, {}});
            published.reset(id);
        }

        auto* object = alife->objects().object(id, true);
        if (!object || !is_world_fixture(*object))
            continue;

        WireWriter row(max_fixture_row_size);
        write_world_save_row(row, *object);
        if (!row.good())
            return std::unexpected("xrRazom fixture save row exceeds the size limit");
        deltas.push_back({id, std::move(row).take()});
        published.set(id);
    }
    return deltas;
}

std::expected<bool, const char*> apply_peer_fixture_delta(const WorldFixtureDelta& delta, PeerIdLeasePool& leases)
{
    const auto* alife = ai().get_alife();
    if (!alife || !g_pGameLevel)
        return std::unexpected("ALife is unavailable for an xrRazom fixture change");
    if (delta.row.empty())
    {
        if (!remove_peer_fixture(*const_cast<CALifeSimulator*>(alife), delta.id))
            return std::unexpected("Cannot release an xrRazom fixture with conflicting ownership");
        return true;
    }

    const auto row = verify_root_save_row(delta.row, delta.id);
    if (!row)
        return std::unexpected(row.error());

    NET_Packet packet;
    packet.construct(row->spawn.data(), static_cast<unsigned>(row->spawn.size()));
    u16 type;
    packet.r_begin(type);
    string64 section;
    packet.r_stringZ(section);
    if (!pSettings->section_exist(section))
        return std::unexpected("Unknown xrRazom fixture section");

    auto* entity = F_entity_Create(section);
    auto* fixture = smart_cast<CSE_ALifeDynamicObject*>(entity);
    if (!fixture || !is_supported_fixture_class(*fixture))
    {
        if (entity)
            F_entity_Destroy(entity);
        return std::unexpected("Unsupported xrRazom fixture section");
    }

    fixture->Spawn_Read(packet);
    packet.construct(row->update.data(), static_cast<unsigned>(row->update.size()));
    packet.r_begin(type);
    fixture->UPDATE_Read(packet);
    if (!is_world_fixture(*fixture) || !ai().game_graph().valid_vertex_id(fixture->m_tGraphID))
    {
        F_entity_Destroy(entity);
        return std::unexpected("Invalid xrRazom fixture record");
    }
    if (fixture->m_story_id != INVALID_STORY_ID && alife->story_objects().object(fixture->m_story_id, true))
    {
        F_entity_Destroy(entity);
        Msg("![xrRazom] Skipped world fixture id=%u: story ID is already in use", u32(delta.id));
        return true;
    }

    const auto claim = claim_mirror_id(*alife, leases, delta.id);
    if (claim != MirrorClaim::claimed)
    {
        F_entity_Destroy(entity);
        if (claim == MirrorClaim::pending_destroy)
            return false;
        Msg("![xrRazom] Skipped world fixture id=%u: ID is already in use", u32(delta.id));
        return true;
    }

    remember_fixture_mirror(*fixture);
    const_cast<CALifeSimulator*>(alife)->register_object(fixture, true);
    Msg("[xrRazom] Created world fixture id=%u section=%s", u32(delta.id), section);
    return true;
}
}
