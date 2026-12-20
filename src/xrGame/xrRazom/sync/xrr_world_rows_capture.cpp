#include "../../StdAfx.h"
#include "../../Actor.h"
#include "../../Level.h"
#include "../../ai_object_location.h"
#include "../../ai_space.h"
#include "../../alife_graph_registry.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../../alife_spawn_registry.h"
#include "../../alife_story_registry.h"
#include "../../alife_time_manager.h"
#include "../../game_graph.h"
#include "../../xrServer.h"
#include "../../xrServer_spawn_order.h"
#include "xrServerEntities/xrMessages.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "xrr_world_engine.h"

#include <algorithm>
#include <bitset>
#include <limits>
#include <set>

namespace xrr
{
namespace
{
constexpr u16 no_entity = 0xffff;

class ServerIdAllocator final : public IdAllocator
{
public:
    explicit ServerIdAllocator(xrServer& server) : server_(server) {}

    std::uint32_t free_count() const override { return server_.free_id_count(); }
    bool is_free(std::uint16_t id) const override { return server_.xrr_id_is_free(id); }
    std::uint16_t allocate() override { return server_.PerformIDgen(no_entity); }
    bool reserve(std::uint16_t id) override
    {
        if (!server_.xrr_id_is_free(id))
            return false;
        server_.PerformIDgen(id);
        return true;
    }
    void release(std::uint16_t id) override { server_.FreeID(id, 0); }

private:
    xrServer& server_;
};

xrServer* active_server()
{
    return g_pGameLevel ? Level().Server : nullptr;
}
}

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

std::expected<CapturedWorldJoin, const char*> capture_world_join(
    HostIdLeaseBook& leases, std::uint64_t peer_id, std::string_view faction)
{
    auto* actor = Actor();
    auto* server = active_server();
    const auto* alife = ai().get_alife();
    if (!actor || !server || !alife)
        return std::unexpected("Host level is unavailable for xrRazom world join");

    auto rows = capture_world_rows();
    if (!rows)
        return std::unexpected(rows.error());

    const auto& pos = actor->Position();
    LoadLevelTarget target{
        .level_name = Level().name().c_str(),
        .lvid = actor->ai_location().level_vertex_id(),
        .gvid = static_cast<std::uint32_t>(actor->ai_location().game_vertex_id()),
        .x = pos.x,
        .y = pos.y,
        .z = pos.z,
        .yaw = actor->Orientation().yaw,
        .kind = load_level_transition,
    };

    ServerIdAllocator allocator(*server);
    auto lease_ids = leases.grant_lease(allocator, peer_id, id_lease_initial, true);
    WorldCreateBundle create{
        .lease_ids = std::move(lease_ids),
        .host_game_time_ms = alife->time_manager().game_time(),
        .host_time_factor = alife->time_manager().time_factor(),
        .faction = std::string(faction),
        .join_health = 1.f,
        .world_modes = 0,
    };
    return CapturedWorldJoin{std::move(target), std::move(*rows), std::move(create)};
}

std::vector<std::uint16_t> grant_host_lease_refill(
    HostIdLeaseBook& leases, std::uint64_t peer_id, std::uint16_t wanted)
{
    auto* server = active_server();
    if (!server)
        return {};
    ServerIdAllocator allocator(*server);
    return leases.grant_lease(allocator, peer_id, wanted, false);
}

void release_host_leases(HostIdLeaseBook& leases)
{
    if (auto* server = active_server())
    {
        ServerIdAllocator allocator(*server);
        const auto released = leases.free_all(allocator);
        if (released > 0)
            Msg("[xrRazom] Released %zu leased host IDs", released);
        return;
    }
    leases = {};
}

void filter_peer_build_spawns(xr_vector<u16>& spawns)
{
    const auto* alife = ai().get_alife();
    if (!alife)
        return;
    const auto& graph = alife->spawns().spawns();
    const auto kept_before = spawns.size();
    std::erase_if(spawns, [&graph](u16 spawn_id)
    {
        const auto* vertex = graph.vertex(spawn_id);
        return !vertex || !smart_cast<CSE_ALifeCreatureActor*>(&vertex->data()->object());
    });
    Msg("[xrRazom] Peer new_game spawn filter: kept %zu of %zu root spawns", spawns.size(), kept_before);
}

std::uint32_t apply_peer_world_rows(const WorldRowsSnapshot& snapshot)
{
    const auto* alife_c = ai().get_alife();
    auto* server = active_server();
    if (!alife_c || !server || snapshot.raw.empty())
        return 0;

    auto* alife = const_cast<CALifeSimulator*>(alife_c);
    auto& objects = const_cast<CALifeObjectRegistry&>(alife_c->objects());
    IReader file(const_cast<std::uint8_t*>(snapshot.raw.data()), static_cast<int>(snapshot.raw.size()));
    const u32 row_count = file.r_u32();

    std::bitset<no_entity> kept_ids;
    std::set<ALife::_STORY_ID> stories;
    std::vector<CSE_ALifeDynamicObject*> kept;
    kept.reserve(row_count);
    u32 unknown = 0, orphaned = 0, taken = 0, story_dupes = 0;

    for (u32 i = 0; i < row_count; ++i)
    {
        CSE_ALifeDynamicObject* obj = CALifeObjectRegistry::get_object(file);
        if (!obj)
        {
            ++unknown;
            continue;
        }
        const u16 id = obj->ID;
        const char* drop = nullptr;
        if (obj->ID_Parent != no_entity && !kept_ids[obj->ID_Parent])
        {
            drop = "parent dropped";
            ++orphaned;
        }
        else if (!server->xrr_id_is_free(id) || objects.object(id, true))
        {
            drop = "id taken";
            ++taken;
        }
        else if (obj->m_story_id != INVALID_STORY_ID &&
            (stories.contains(obj->m_story_id) || alife_c->story_objects().object(obj->m_story_id, true)))
        {
            drop = "story id taken";
            ++story_dupes;
        }
        if (drop)
        {
            if (orphaned + taken + story_dupes <= 32)
                Msg("![xrRazom] WORLD_ROWS row id=%u (%s) dropped: %s", u32(id), obj->s_name.c_str(), drop);
            CSE_Abstract* doomed = obj;
            F_entity_Destroy(doomed);
            continue;
        }

        server->PerformIDgen(id);
        objects.add(obj);
        kept_ids.set(id);
        if (obj->m_story_id != INVALID_STORY_ID)
            stories.insert(obj->m_story_id);
        kept.push_back(obj);
    }

    std::ranges::sort(kept, [](const CSE_ALifeDynamicObject* a, const CSE_ALifeDynamicObject* b)
    {
        return a->ID < b->ID;
    });
    for (CSE_ALifeDynamicObject* obj : kept)
        alife->register_object(obj, false);

    Msg("[xrRazom] WORLD_ROWS applied: %zu of %u rows registered (unknown=%u, orphaned=%u, taken=%u, story_dupes=%u)",
        kept.size(), row_count, unknown, orphaned, taken, story_dupes);
    return static_cast<std::uint32_t>(kept.size());
}

bool apply_peer_actor_relocation(CSE_ALifeCreatureActor* actor, const LoadLevelTarget& target)
{
    if (!actor || target.gvid >= ai().game_graph().header().vertex_count())
        return false;

    actor->m_tGraphID = static_cast<GameGraph::_GRAPH_ID>(target.gvid);
    actor->m_tNodeID = target.lvid;
    actor->o_Position.set(target.x, target.y, target.z);
    actor->o_Angle.set(0.f, target.yaw, 0.f);
    actor->o_torso.yaw = target.yaw;
    actor->o_torso.pitch = 0.f;
    actor->o_torso.roll = 0.f;
    Msg("[xrRazom] Guest actor relocated to %s (gvid=%u, lvid=%u, pos=%.1f,%.1f,%.1f)",
        target.level_name.c_str(), target.gvid, target.lvid, target.x, target.y, target.z);
    return true;
}

void prepare_peer_lease_pool(PeerIdLeasePool& pool, std::span<const std::uint16_t> lease_ids)
{
    if (auto* server = active_server())
    {
        ServerIdAllocator allocator(*server);
        pool.stash_lease(lease_ids);
        if (pool.prepare_world_ids(allocator))
            Msg("[xrRazom] Guest ID lease pool prepared: %zu/%zu IDs (gen %u)",
                pool.size(), lease_ids.size(), pool.world_generation());
    }
}

void apply_peer_world_create_state(PeerIdLeasePool& pool, const WorldCreateBundle& bundle)
{
    prepare_peer_lease_pool(pool, bundle.lease_ids);

    if (const auto* alife_c = ai().get_alife())
    {
        auto* alife = const_cast<CALifeSimulator*>(alife_c);
        if (bundle.host_game_time_ms > 0)
        {
            auto& time_mgr = const_cast<CALifeTimeManager&>(alife->time_manager());
            time_mgr.set_time_factor(bundle.host_time_factor);
            const auto local_time = time_mgr.game_time();
            if (bundle.host_game_time_ms > local_time)
            {
                std::uint64_t delta = bundle.host_game_time_ms - local_time;
                constexpr std::uint64_t max_step = std::numeric_limits<u32>::max();
                while (delta > 0)
                {
                    const auto step = static_cast<u32>(std::min(delta, max_step));
                    time_mgr.change_game_time(step);
                    delta -= step;
                }
            }
        }
        if (auto* actor = smart_cast<CSE_ALifeCreatureActor*>(alife_c->objects().object(0, true)))
            actor->set_health(std::max(bundle.join_health, 0.01f));
    }
}

void apply_peer_lease_grant_or_stash(PeerIdLeasePool& pool, std::span<const std::uint16_t> ids)
{
    if (auto* server = active_server())
    {
        ServerIdAllocator allocator(*server);
        pool.apply_grant(allocator, ids);
        return;
    }
    pool.stash_lease(ids);
}

void clear_peer_lease_pool(PeerIdLeasePool& pool)
{
    if (auto* server = active_server())
    {
        ServerIdAllocator allocator(*server);
        pool.clear(allocator);
    }
    else
    {
        pool = {};
    }
    pool.reset_world_latch();
}

std::uint32_t current_device_frame()
{
    return Device.dwFrame;
}
}
