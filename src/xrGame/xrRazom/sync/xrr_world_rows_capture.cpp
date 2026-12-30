#include "../../StdAfx.h"
#include "../../../xrCore/pal/cp1251.h"
#include "../../Actor.h"
#include "../../Level.h"
#include "../bridge/xrr_bridge_world.h"
#include "../../UIGameCustom.h"
#include "../../string_table.h"
#include "../../ui/UIStatic.h"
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
#include "xrServerEntities/character_info.h"
#include "xrServerEntities/script_engine.h"
#include "xrServerEntities/xrMessages.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "../bridge/xrr_bridge_items.h"
#include "../mirror/xrr_npc_behavior.h"
#include "../player/xrr_peer_db_engine.h"
#include "xrr_creation_rows_engine.h"
#include "xrr_item_sync.h"
#include "xrr_mirror_map.h"
#include "xrr_server_ids.h"
#include "xrr_world_engine.h"

#include <algorithm>
#include <bitset>
#include <limits>
#include <set>

extern "C"
{
#include "lua.h"
}

namespace xrr
{
namespace
{
constexpr u16 no_entity = 0xffff;

xrServer* active_server()
{
    return g_pGameLevel ? Level().Server : nullptr;
}
}

bool world_rows_capture_ready()
{
    const bool precache_ok = (Device.dwPrecacheFrame == 0) ||
        (Device.dwPrecacheFrame <= 3 && is_host_transition_barrier_active());
    if (!g_loading_events.empty() || !g_pGameLevel || !IsGameTypeSingle() || !Level().bReady ||
        !Level().game_configured || !precache_ok)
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
    for (u16 id : ordered)
    {
        auto* entity = registry.object(id, true);
        if (!entity)
            return std::unexpected("ALife changed during xrRazom world snapshot capture");

        write_world_save_row(rows, *entity);
        if (!rows.good())
            return std::unexpected("The xrRazom world snapshot exceeds the size limit");
        if (is_world_fixture(*entity))
            include_fixture_in_cut(*entity);
        include_shared_item_in_cut(*entity);
    }
    rows.u32(0); // Server-object data extensions.
    rows.u32(0); // Client flags and scope extensions.
    if (!rows.good())
        return std::unexpected("The xrRazom world snapshot exceeds the size limit");
    const auto raw = std::move(rows).take();
    return pack_world_rows(raw);
}

std::expected<CapturedWorldJoin, const char*> capture_world_join(
    HostIdLeaseBook& leases, std::uint64_t peer_id, std::string_view faction,
    const PeerRecord* returning_record, bool reset_tracking)
{
    auto* actor = Actor();
    auto* server = active_server();
    const auto* alife = ai().get_alife();
    if (!actor || !server || !alife)
        return std::unexpected("Host level is unavailable for xrRazom world join");

    if (reset_tracking)
    {
        begin_fixture_cut();
        begin_item_cut();
    }
    auto rows = capture_world_rows();
    if (!rows)
        return std::unexpected(rows.error());

    LoadLevelTarget target;
    float join_health = 1.f;
    if (returning_record)
    {
        if (auto saved_target = make_returning_peer_spawn_target(*returning_record))
            target = std::move(*saved_target);
        if (std::isfinite(returning_record->health) && returning_record->health > 0.f)
            join_health = std::clamp(returning_record->health, 0.01f, 1.f);
    }
    if (target.level_name.empty())
    {
        const auto& pos = actor->Position();
        target = LoadLevelTarget{
            .level_name = Level().name().c_str(),
            .lvid = actor->ai_location().level_vertex_id(),
            .gvid = static_cast<std::uint32_t>(actor->ai_location().game_vertex_id()),
            .x = pos.x,
            .y = pos.y,
            .z = pos.z,
            .yaw = actor->Orientation().yaw,
            .kind = load_level_transition,
        };
    }

    ServerIdAllocator allocator(*server);
    auto lease_ids = leases.grant_lease(allocator, peer_id, id_lease_initial, true);
    if (returning_record && !returning_record->items.empty())
    {
        std::vector<std::uint16_t> item_ids;
        item_ids.reserve(returning_record->items.size());
        for (const auto& item : returning_record->items)
            if (is_leasable_id(item.id))
                item_ids.push_back(item.id);
        release_sleeping_peer_ids_for(*server, item_ids);
        for (const std::uint16_t id : item_ids)
        {
            if (leases.adopt(allocator, peer_id, id))
                lease_ids.push_back(id);
        }
    }
    auto m_data = capture_host_world_create_mdata();
    if (m_data.size() > max_world_create_mdata_size)
        return std::unexpected("Host world m_data exceeds WORLD_CREATE size limit");
    const std::uint64_t game_time_ms = alife->time_manager().game_time();
    const std::uint64_t mdata_at = m_data.empty() ? 0 : game_time_ms;
    Msg("[xrRazom] WORLD_CREATE m_data captured: %zu bytes", m_data.size());
    WorldCreateBundle create{
        .lease_ids = std::move(lease_ids),
        .host_game_time_ms = game_time_ms,
        .host_time_factor = alife->time_manager().time_factor(),
        .faction = std::string(faction),
        .join_health = join_health,
        .world_modes = 0,
        .m_data = std::move(m_data),
        .mdata_at = mdata_at,
        .restore_expected = returning_record != nullptr,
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

bool adopt_host_lease_id(HostIdLeaseBook& leases, std::uint64_t peer_id, std::uint16_t id)
{
    auto* server = active_server();
    if (!server)
        return false;
    ServerIdAllocator allocator(*server);
    return leases.adopt(allocator, peer_id, id);
}

bool consume_host_lease_id(HostIdLeaseBook& leases, std::uint64_t peer_id, std::uint16_t id)
{
    return leases.consume(peer_id, id);
}

void release_host_leases_for_peer(HostIdLeaseBook& leases, std::uint64_t peer_id)
{
    if (peer_id == 0)
        return;
    if (auto* server = active_server())
    {
        ServerIdAllocator allocator(*server);
        const auto released = leases.free_lease(allocator, peer_id);
        if (released > 0)
            Msg("[xrRazom] Released %zu leased host IDs for peer %llu",
                released, static_cast<unsigned long long>(peer_id));
    }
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
        if (is_world_fixture(*obj))
            remember_fixture_mirror(*obj);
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
    {
        alife->register_object(obj, false);
        remember_guest_shared_item(*obj);
    }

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
        {
            actor->set_health(std::max(bundle.join_health, 0.01f));
            if (!bundle.faction.empty())
            {
                const std::string preferred = preferred_actor_community_id(bundle.faction);
                CHARACTER_COMMUNITY_INDEX comm_idx =
                    CHARACTER_COMMUNITY::IdToIndex(shared_str(preferred.c_str()), NO_COMMUNITY_INDEX, true);
                if (comm_idx == NO_COMMUNITY_INDEX && preferred != bundle.faction)
                {
                    const std::string raw(bundle.faction);
                    comm_idx = CHARACTER_COMMUNITY::IdToIndex(shared_str(raw.c_str()), NO_COMMUNITY_INDEX, true);
                }
                if (comm_idx != NO_COMMUNITY_INDEX)
                {
                    CHARACTER_COMMUNITY comm;
                    comm.set(comm_idx);
                    actor->m_community_index = comm_idx;
                    actor->s_team = comm.team();
                }
            }
        }
    }

    if (!bundle.m_data.empty())
        apply_peer_world_create_mdata(bundle.m_data);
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

namespace
{
lua_State* push_world_mdata_fn(const char* name, int& saved_top)
{
    lua_State* L = ai().script_engine().lua();
    if (!L)
        return nullptr;
    saved_top = lua_gettop(L);
    lua_getglobal(L, "xrr_world_mdata");
    if (!lua_istable(L, -1))
    {
        lua_settop(L, saved_top);
        return nullptr;
    }
    lua_getfield(L, -1, name);
    lua_remove(L, -2);
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, saved_top);
        return nullptr;
    }
    return L;
}

WireBytes read_lua_lstring(lua_State* L, int index)
{
    if (!lua_isstring(L, index))
        return {};
    std::size_t len = 0;
    const char* data = lua_tolstring(L, index, &len);
    if (!data || len == 0)
        return {};
    const auto* begin = reinterpret_cast<const std::uint8_t*>(data);
    return WireBytes(begin, begin + len);
}
}

WireBytes capture_host_world_create_mdata()
{
    int top = 0;
    lua_State* L = push_world_mdata_fn("capture_world_create_mdata", top);
    if (!L)
        return {};
    WireBytes result;
    if (lua_pcall(L, 0, 1, 0) != 0)
        Msg("![xrRazom] xrr_world_mdata.capture_world_create_mdata error: %s", lua_tostring(L, -1));
    else
        result = read_lua_lstring(L, -1);
    lua_settop(L, top);
    return result;
}

void apply_peer_world_create_mdata(std::span<const std::uint8_t> blob)
{
    if (blob.empty())
        return;
    int top = 0;
    lua_State* L = push_world_mdata_fn("apply_world_create_mdata", top);
    if (!L)
    {
        Msg("![xrRazom] xrr_world_mdata.apply_world_create_mdata is unavailable");
        return;
    }
    lua_pushlstring(L, reinterpret_cast<const char*>(blob.data()), blob.size());
    if (lua_pcall(L, 1, 1, 0) != 0)
        Msg("![xrRazom] xrr_world_mdata.apply_world_create_mdata error: %s", lua_tostring(L, -1));
    lua_settop(L, top);
}

std::vector<std::string> query_world_mdata_manifest()
{
    std::vector<std::string> keys;
    int top = 0;
    lua_State* L = push_world_mdata_fn("manifest_keys", top);
    if (!L)
        return keys;
    if (lua_pcall(L, 0, 1, 0) != 0)
    {
        Msg("![xrRazom] xrr_world_mdata.manifest_keys error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
        return keys;
    }
    if (lua_istable(L, -1))
    {
        const int count = static_cast<int>(lua_objlen(L, -1));
        keys.reserve(count > 0 ? static_cast<std::size_t>(count) : 0);
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            if (lua_isstring(L, -1))
            {
                std::size_t len = 0;
                if (const char* s = lua_tolstring(L, -1, &len); s && len > 0)
                    keys.emplace_back(s, len);
            }
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top);
    return keys;
}

std::optional<WireBytes> encode_host_world_mdata_key(std::string_view key)
{
    int top = 0;
    lua_State* L = push_world_mdata_fn("encode_world_key", top);
    if (!L)
        return std::nullopt;
    lua_pushlstring(L, key.data(), key.size());
    std::optional<WireBytes> result;
    if (lua_pcall(L, 1, 1, 0) != 0)
        Msg("![xrRazom] xrr_world_mdata.encode_world_key error: %s", lua_tostring(L, -1));
    else if (lua_isstring(L, -1))
        result = read_lua_lstring(L, -1);
    lua_settop(L, top);
    return result;
}

bool apply_peer_world_mdata_key(std::string_view key, std::span<const std::uint8_t> blob)
{
    int top = 0;
    lua_State* L = push_world_mdata_fn("apply_world_key", top);
    if (!L)
        return false;
    lua_pushlstring(L, key.data(), key.size());
    lua_pushlstring(L, reinterpret_cast<const char*>(blob.data()), blob.size());
    bool ok = false;
    if (lua_pcall(L, 2, 1, 0) != 0)
        Msg("![xrRazom] xrr_world_mdata.apply_world_key error: %s", lua_tostring(L, -1));
    else
        ok = lua_toboolean(L, -1) != 0;
    lua_settop(L, top);
    return ok;
}

std::uint32_t current_device_frame()
{
    return Device.dwFrame;
}

std::string lookup_level_name_for_gvid(std::uint16_t gvid)
{
    if (!ai().get_game_graph() || !ai().game_graph().valid_vertex_id(static_cast<GameGraph::_GRAPH_ID>(gvid)))
        return {};
    const auto level_id = ai().game_graph().vertex(static_cast<GameGraph::_GRAPH_ID>(gvid))->level_id();
    return *ai().game_graph().header().level(level_id).name();
}

bool send_host_change_level_packet(const PeerLevelRequest& req)
{
    if (!g_pGameLevel || !ai().get_game_graph() ||
        !ai().game_graph().valid_vertex_id(static_cast<GameGraph::_GRAPH_ID>(req.gvid)))
        return false;
    NET_Packet p;
    p.w_begin(M_CHANGE_LEVEL);
    auto dest_gvid = static_cast<GameGraph::_GRAPH_ID>(req.gvid);
    u32 dest_lvid = req.lvid;
    Fvector dest_pos{req.x, req.y, req.z};
    Fvector dest_ang{0.f, req.yaw, 0.f};
    p.w(&dest_gvid, sizeof(dest_gvid));
    p.w(&dest_lvid, sizeof(dest_lvid));
    p.w_vec3(dest_pos);
    p.w_vec3(dest_ang);
    Level().Send(p, net_flags(TRUE));
    return true;
}

bool show_guest_rule_denied(const char* message_key)
{
    Msg("[xrRazom] Guest request denied by host rule (%s)", message_key);
    if (CurrentGameUI())
        if (auto* st = CurrentGameUI()->AddCustomStatic("game_saved", true))
            st->wnd()->TextItemControl()->SetText(CStringTable().translate(message_key).c_str());
    return false;
}

void show_guest_game_saved_notification(std::string_view save_name)
{
    if (!CurrentGameUI())
        return;
    if (StaticDrawableWrapper* st = CurrentGameUI()->AddCustomStatic("game_saved", true))
    {
        std::string text(CStringTable().translate("st_game_saved").c_str());
        text.append(": ");
        std::string cp1251_name;
        if (xray::pal::try_convert_utf8_to_cp1251_lossless(save_name, cp1251_name))
            text.append(cp1251_name);
        else
            text.append(save_name);
        st->wnd()->TextItemControl()->SetText(text.c_str());
    }
}
}
