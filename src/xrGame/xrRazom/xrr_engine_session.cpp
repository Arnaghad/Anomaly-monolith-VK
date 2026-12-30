#include "../StdAfx.h"
#include "xrServerEntities/alife_space.h"
#include "../Hit.h"
#include "../Actor.h"
#include "../ActorCondition.h"
#include "../Artefact.h"
#include "../CustomZone.h"
#include "../ZoneCampfire.h"
#include "../level_changer.h"
#include "../level_graph.h"
#include "../game_graph.h"
#include "../ai_object_location.h"
#include "../xr_level_controller.h"
#include "../UIGameCustom.h"
#include "../GameTask.h"
#include "../GameTaskDefs.h"
#include "../GametaskManager.h"
#include "../Inventory.h"
#include "../InventoryBox.h"
#include "../BreakableObject.h"
#include "../CharacterPhysicsSupport.h"
#include "../ExplosiveItem.h"
#include "../HangingLamp.h"
#include "../Missile.h"
#include "../PHMovementControl.h"
#include "../PHSkeleton.h"
#include "../PhysicObject.h"
#include "../PhysicsShellHolder.h"
#include "../entity_alive.h"
#include "../../xrPhysics/PhysicsShell.h"
#include "xrServerEntities/PHSynchronize.h"
#include "xrServerEntities/xrServer_Objects_ALife.h"
#include "xrServerEntities/xrServer_Objects_ALife_Items.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"
#include "sync/xrr_mirror_map.h"
#include "../TorridZone.h"
#include "../Weapon.h"
#include "../ai_space.h"
#include "../alife_object_registry.h"
#include "../alife_simulator.h"
#include "../alife_time_manager.h"
#include "../alife_update_manager.h"
#include "../eatable_item.h"
#include "../inventory_item.h"
#include "../Level.h"
#include "../UIGameSP.h"
#include "../map_location.h"
#include "../map_manager.h"
#include "../map_marks.h"
#include "../map_sticky_pointers.h"
#include "xrServerEntities/script_engine.h"
#include "bridge/xrr_bridge_npc.h"
#include "bridge/xrr_bridge_pda.h"
#include "voice/xrr_voice_engine.h"
#include "player/xrr_peer_avatar.h"
#include "bridge/xrr_bridge_physics.h"
#include "xrr_engine_session.h"
#include "ai/xrr_sched_views.h"
#include "bridge/xrr_bridge_creatures.h"
#include "bridge/xrr_bridge_player.h"
#include "bridge/xrr_bridge_world.h"
#include "core/xrr_settings.h"
#include "mirror/xrr_creature_mirrors.h"
#include "net/xrr_content.h"
#include "net/xrr_lan_session.h"
#include "net/xrr_transport.h"
#include "player/xrr_new_character_save.h"
#include "player/xrr_peer_db.h"
#include "player/xrr_peer_db_engine.h"
#include "player/xrr_emote.h"
#include "player/xrr_player_engine.h"
#include "sync/xrr_creation_rows_engine.h"
#include "sync/xrr_env_sync.h"
#include "sync/xrr_item_sync.h"
#include "sync/xrr_trade_ledger.h"
#include "sync/xrr_world_engine.h"
#include "sync/xrr_world_mdata.h"
#include "sync/xrr_world_sync.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "xrEngine/xr_input.h"
#include "xrEngine/x_ray.h"
#include "xrCore/pal/cp1251.h"

#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <thread>
#include <unordered_map>
#include <unordered_set>

extern "C"
{
#include "lua.h"
#include "lauxlib.h"
}

namespace xrr
{
std::uint16_t find_avatar_id_for_player(std::uint64_t player_id);
void stage8_try_spawn_world_object(const WorldObjectSpawn& sp);

namespace
{
constexpr const char* lan_id_file = "xrrazom_lan_id.bin";
constexpr const char* nickname_file = "xrrazom_name.txt";
constexpr std::uint64_t lan_id_mask = (std::uint64_t{1} << 48) - 1;
constexpr int default_port = 27015;
LanSession session;
NpcLockBook npc_claims;
TradeRequestLedger host_trade_ledger;
MoneyRequestLedger host_money_ledger;
MoneyRequestLedger guest_debit_ledger;
MoneyRequestLedger guest_credit_ledger;
QuestRewardLedger guest_reward_ledger;
std::unordered_map<std::string, std::uint32_t> host_task_run_seq;
std::uint32_t guest_quest_req_seq = 0;
SquadLifeArbiter host_life_arbiter;
EventDedupeWindow<> combat_hit_dedupe;
EventDedupeWindow<> combat_grenade_dedupe;
std::uint16_t local_shot_seq = 0;
std::uint32_t local_combat_event_seq = 0;
std::uint32_t host_grenade_seq = 0;
PlayerLifeState local_life_state = PlayerLifeState::alive;
std::uint32_t local_bleedout_ms = 0;
std::uint32_t local_respawn_ms = 0;
RespawnDestKind local_respawn_dest = RespawnDestKind::fallback;
u32 local_respawn_grace_until = 0;
std::uint32_t post_respawn_sync_at_ms = 0;
bool local_squad_wipe_fatal = false;
bool local_finish_off_sent = false;
std::uint64_t local_rescue_target_id = 0;
std::unordered_set<std::uint64_t> wounded_player_ids;
std::unordered_map<std::uint64_t, std::uint32_t> respawning_player_ms;

struct SquadCampState
{
    bool active = false;
    std::string level_name;
    std::uint16_t campfire_id = no_entity_id;
    std::uint32_t lvid = 0;
    std::uint32_t gvid = 0;
    Vec3 pos{};
    float yaw = 0.f;
    std::uint64_t set_by = 0;
};

struct LevelEntryPoint
{
    bool valid = false;
    std::string level_name;
    std::uint32_t lvid = 0;
    std::uint32_t gvid = 0;
    Vec3 pos{};
    float yaw = 0.f;
};

struct ResolvedRespawnTarget
{
    RespawnDestKind kind = RespawnDestKind::fallback;
    Vec3 pos{};
    std::uint32_t lvid = 0;
    std::uint32_t gvid = 0;
    float yaw = 0.f;
};

SquadCampState squad_camp;
LevelEntryPoint host_last_level_entry;
bool host_camp_entry_loaded = false;
TelekinesisBook host_tele_book;
DisguiseBook disguise_book;
std::string host_local_faction;
CommunityRelationBook community_relations_book;
std::unordered_map<std::uint16_t, NpcFlags> npc_flags_state;
std::unordered_map<std::uint16_t, std::string> npc_community_state;
std::unordered_map<std::uint16_t, std::uint16_t> mirror_tele_owners;
EmissionSyncBook stage6_emissions;
SleepVoteBook stage6_sleep_votes;
AnomalyZoneBook stage6_anomaly_zones;
ArtifactSyncBook stage6_artifacts;
RouteBook stage6_routes;
std::uint32_t stage6_time_req_seq = 0;
std::uint32_t stage6_sleep_req_seq = 0;
std::uint32_t stage6_teleport_req_seq = 0;
std::uint16_t stage6_art_pos_seq = 0;

MapSpotBook stage7_map_spots;
MapMarkBook stage7_map_marks;
PingTagBook stage7_pings;
SquadRegistryBook stage7_squads;
SharedProgressBook stage7_progress;
bool applying_remote_map_spot = false;
bool stage7_ping_arrows_dirty = false;
bool stage7_focus_dirty = false;
std::optional<PartyFocusWire> stage7_last_sent_focus;
std::unordered_map<std::uint64_t, std::size_t> stage7_palette_slots;
std::vector<std::uint64_t> stage7_shown_focus_owners;
std::unordered_map<std::uint64_t, std::pair<std::uint16_t, std::string>> stage7_entity_ping_spots;

struct RemoteTaskTarget
{
    std::uint16_t gvid = 0xffff;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};
std::unordered_map<std::uint16_t, RemoteTaskTarget> remote_task_targets;

struct RemoteMapSpotGuard
{
    bool prev = false;
    RemoteMapSpotGuard() : prev(applying_remote_map_spot) { applying_remote_map_spot = true; }
    ~RemoteMapSpotGuard() { applying_remote_map_spot = prev; }
};

std::size_t stage7_palette_index(std::uint64_t player_id)
{
    if (player_id == 0)
        return 0;
    if (session.is_host() && player_id == session.local_player_id())
        return 0;
    if (!session.is_host() && player_id == session.peer_id())
        return 0;
    if (auto it = stage7_palette_slots.find(player_id); it != stage7_palette_slots.end())
        return it->second;
    std::array<bool, stage7_default_palette.size()> used{};
    used[0] = true;
    for (const auto& [_, idx] : stage7_palette_slots)
        used[idx % used.size()] = true;
    std::size_t slot = 1;
    for (std::size_t i = 1; i < used.size(); ++i)
    {
        if (!used[i])
        {
            slot = i;
            break;
        }
    }
    stage7_palette_slots[player_id] = slot;
    return slot;
}

std::uint32_t stage7_player_color(std::uint64_t player_id)
{
    return stage7_palette_color(stage7_palette_index(player_id));
}

MapSpotFamily classify_map_spot_family(std::string_view spot_type)
{
    if (spot_type.starts_with("treasure") || spot_type.starts_with("xrr_stash"))
        return MapSpotFamily::stash;
    if (spot_type.starts_with("circle_") || spot_type == "primary_object" || spot_type == "fast_travel")
        return MapSpotFamily::sterrain;
    if (spot_type.find("_mechanic_") != std::string_view::npos ||
        spot_type.find("_trader_") != std::string_view::npos ||
        spot_type.find("_medic_") != std::string_view::npos ||
        spot_type.find("_barman_") != std::string_view::npos ||
        spot_type.find("_guide_") != std::string_view::npos)
        return MapSpotFamily::role;
    return MapSpotFamily::custom;
}

void clear_stage7_focus_spots()
{
    if (g_pGameLevel)
    {
        for (const auto owner : stage7_shown_focus_owners)
            Level().MapManager().RemovePointLocation(CPointMapLocation::eFocus, owner);
    }
    stage7_shown_focus_owners.clear();
    sticky_pointers::publish(sticky_pointers::eSourceParty, {}, false);
}

void remove_stage7_ping_spot(std::uint64_t owner)
{
    if (!g_pGameLevel)
    {
        stage7_entity_ping_spots.erase(owner);
        return;
    }
    Level().MapManager().RemovePointLocation(CPointMapLocation::ePing, owner);
    if (auto it = stage7_entity_ping_spots.find(owner); it != stage7_entity_ping_spots.end())
    {
        Level().MapManager().RemoveMapLocation(it->second.second.c_str(), it->second.first);
        stage7_entity_ping_spots.erase(it);
    }
}

void clear_stage7_ping_spots()
{
    if (g_pGameLevel)
    {
        for (const auto& e : stage7_pings.all())
            remove_stage7_ping_spot(e.tag.owner);
        for (const auto& [owner, pair] : stage7_entity_ping_spots)
            Level().MapManager().RemoveMapLocation(pair.second.c_str(), pair.first);
    }
    stage7_entity_ping_spots.clear();
    sticky_pointers::publish(sticky_pointers::eSourcePings, {}, false);
}

void apply_stage7_ping_spot(const PlayerTagEvent& tag)
{
    if (!g_pGameLevel)
        return;
    remove_stage7_ping_spot(tag.owner);
    const char* spot_type = tag.hostile ? "xrr_ping_hostile_location" : "xrr_ping_location";
    if (!pSettings || !GetSpotXml() || !GetSpotXml()->NavigateToNode(spot_type, 0))
        return;
    auto& mm = Level().MapManager();
    if (tag.kind == PlayerTagKind::entity)
    {
        if (ai().get_alife() && ai().alife().objects().object(tag.entity_id, true))
        {
            if (auto* ml = mm.AddObjectLocation(spot_type, tag.entity_id))
            {
                if (!tag.nick.empty())
                    ml->SetHint(tag.nick.c_str());
                stage7_entity_ping_spots[tag.owner] = {tag.entity_id, spot_type};
            }
        }
    }
    else if (!tag.level.empty())
    {
        if (auto* pt = mm.AddPointLocation(spot_type, CPointMapLocation::ePing, tag.owner,
                                           tag.level.c_str(), Fvector().set(tag.pos.x, tag.pos.y, tag.pos.z)))
        {
            if (!tag.nick.empty())
                pt->SetText(tag.nick.c_str());
        }
    }
}

void publish_stage7_ping_arrows()
{
    stage7_ping_arrows_dirty = false;
    xr_vector<SStickyPointer> entries;
    for (const auto& e : stage7_pings.all())
    {
        SStickyPointer sp;
        if (e.tag.kind == PlayerTagKind::entity)
        {
            sp.kind = SStickyPointer::eObject;
            sp.spot_type = e.tag.hostile ? "xrr_ping_hostile_location" : "xrr_ping_location";
            sp.object_id = e.tag.entity_id;
        }
        else
        {
            sp.kind = SStickyPointer::ePoint;
            sp.point_kind = CPointMapLocation::ePing;
            sp.point_id = e.tag.owner;
        }
        sp.rgb = e.tag.color ? e.tag.color : stage7_player_color(e.tag.owner);
        entries.push_back(sp);
    }
    sticky_pointers::publish(sticky_pointers::eSourcePings, std::move(entries), false);
}

void reset_stage7_state()
{
    clear_stage7_ping_spots();
    clear_stage7_focus_spots();
    stage7_map_spots.clear();
    stage7_map_marks.clear();
    stage7_pings.clear();
    stage7_squads.clear();
    stage7_progress.clear();
    stage7_palette_slots.clear();
    stage7_last_sent_focus.reset();
    stage7_ping_arrows_dirty = false;
    stage7_focus_dirty = false;
    applying_remote_map_spot = false;
    remote_task_targets.clear();
}

// =========================================================================
// Stage 8 state: physics, destruction, corpses, world objects, despawn & mines
// =========================================================================

DestroyedObjectBook stage8_destroyed;
PhysKinRingBook stage8_phys_kin;
CorpseDragBook stage8_corpse_drags;
CorpsePoseRingBook stage8_corpse_poses;
WorldObjectTracker stage8_world_objects;

struct Stage8PhysTrackEntry
{
    u32 last_sent_frame = 0;
    u32 last_sent_ms = 0;
    u32 last_settled_emit_ms = 0;
    u8 settled_emit_count = 0;
    u32 last_moved_ms = 0;
    Fvector hk_pos{};
    Fquaternion hk_q{};
    bool has_hk = false;
    Fvector last_sent_pos{};
    Fquaternion last_sent_q{};
    bool loose_item = false;
};

struct Stage8CorpseTrackEntry
{
    bool awake_prev = false;
    bool settled_sent = false;
    std::vector<CorpseElemPoseWire> last_sent;
};

struct Stage8PendingExplosion
{
    u16 object_id = no_entity_id;
    std::string section;
    u16 initiator_id = no_entity_id;
    Fvector pos{};
    Fvector normal{0.f, 1.f, 0.f};
    u32 deadline_frame = 0;
};

struct Stage8PendingFixup
{
    u16 id = no_entity_id;
    Fvector pos{};
    Fquaternion quat{};
    u32 spawn_frame = 0;
};

std::unordered_map<u16, Stage8PhysTrackEntry> stage8_phys_tracked;
std::unordered_map<u16, Fvector> stage8_phys_settled;
std::unordered_map<u16, Stage8CorpseTrackEntry> stage8_corpse_tracked;
std::unordered_set<u16> stage8_corpse_ids_known;
std::vector<Stage8PendingExplosion> stage8_pending_explosions;
std::vector<Stage8PendingFixup> stage8_pending_fixups;
u32 stage8_phys_emit_accum = 0;
u32 stage8_phys_tick_count = 0;
u32 stage8_phys_cursor = 0;
u32 stage8_corpse_emit_accum = 0;
bool stage8_peer_explosion_active = false;
bool stage8_host_clock_valid = false;
std::int32_t stage8_host_clock_offset_ms = 0;
u16 stage8_peer_drag_corpse_id = no_entity_id;

struct Stage8PeerExplosionGuard
{
    bool prev = false;
    Stage8PeerExplosionGuard() : prev(stage8_peer_explosion_active) { stage8_peer_explosion_active = true; }
    ~Stage8PeerExplosionGuard() { stage8_peer_explosion_active = prev; }
};

void observe_stage8_host_clock(u32 server_ms)
{
    const std::int32_t sample = static_cast<std::int32_t>(server_ms - Device.dwTimeGlobal);
    if (!stage8_host_clock_valid)
    {
        stage8_host_clock_offset_ms = sample;
        stage8_host_clock_valid = true;
    }
    else
    {
        const std::int32_t diff = sample - stage8_host_clock_offset_ms;
        stage8_host_clock_offset_ms += diff / 8;
    }
}

u32 stage8_estimated_host_ms()
{
    return Device.dwTimeGlobal + static_cast<u32>(stage8_host_clock_offset_ms);
}

bool stage8_is_world_object_se(const CSE_Abstract* se)
{
    if (!se || se->ID_Parent != no_entity_id)
        return false;
    if (!smart_cast<const CSE_PHSkeleton*>(se))
        return false;
    if (smart_cast<const CSE_ALifeItem*>(se))
        return false;
    if (smart_cast<const CSE_ALifeCreatureAbstract*>(se))
        return false;
    if (smart_cast<const CSE_ALifeHelicopter*>(se))
        return false;
    return true;
}

bool stage8_is_physics_prop(CObject* obj, bool on_host)
{
    CGameObject* go = smart_cast<CGameObject*>(obj);
    if (!go || smart_cast<CEntity*>(obj))
        return false;
    if (CArtefact* af = smart_cast<CArtefact*>(obj))
    {
        if (af->H_Parent() || af->GetState() == CArtefact::eActivating)
            return false;
    }
    CPhysicsShellHolder* psh = go->cast_physics_shell_holder();
    if (!psh || !psh->PPhysicsShell() || !psh->PPhysicsShell()->isActive())
        return false;
    if (psh->PHGetSyncItemsNumber() == 0)
        return false;
    if (CPhysicObject* po = smart_cast<CPhysicObject*>(obj))
    {
        Fvector c, o;
        if (po->Visual() && po->get_door_vectors(c, o))
            return false;
    }
    return true;
}

void stage8_mark_phys_interesting(u16 id, bool loose_item = false)
{
    if (!valid_stage8_entity_id(id))
        return;
    stage8_phys_settled.erase(id);
    auto& e = stage8_phys_tracked[id];
    if (loose_item)
        e.loose_item = true;
    e.last_moved_ms = Device.dwTimeGlobal;
}

void stage8_mark_phys_explosion_area(const Fvector& center, float radius)
{
    if (!g_pGameLevel)
        return;
    const float r_sq = radius * radius;
    const u32 count = Level().Objects.o_count();
    for (u32 i = 0; i < count; ++i)
    {
        CObject* obj = Level().Objects.o_get_by_iterator(i);
        if (!obj || center.distance_to_sqr(obj->Position()) > r_sq)
            continue;
        if (stage8_is_physics_prop(obj, true))
            stage8_mark_phys_interesting(static_cast<u16>(obj->ID()));
    }
}

void reset_stage8_level_state()
{
    stage8_destroyed.clear();
    stage8_phys_kin.clear();
    stage8_corpse_drags.clear();
    stage8_corpse_poses.clear();
    stage8_world_objects.clear();
    stage8_phys_tracked.clear();
    stage8_phys_settled.clear();
    stage8_corpse_tracked.clear();
    stage8_corpse_ids_known.clear();
    stage8_pending_explosions.clear();
    stage8_pending_fixups.clear();
    stage8_phys_emit_accum = 0;
    stage8_phys_tick_count = 0;
    stage8_phys_cursor = 0;
    stage8_corpse_emit_accum = 0;
    stage8_peer_explosion_active = false;
    stage8_host_clock_valid = false;
    stage8_host_clock_offset_ms = 0;
    stage8_peer_drag_corpse_id = no_entity_id;
}

void reset_stage8_state()
{
    reset_stage8_level_state();
}

void stage8_replay_explosion_obj(CObject* obj, u16 initiator_id, const Fvector& pos, const Fvector& normal)
{
    if (!obj)
        return;
    Stage8PeerExplosionGuard guard;
    if (!force_explode_object(obj, initiator_id, pos, normal))
        Msg("![xrRazom] EXPLOSIVE_EXPLODE: id %u is not CExplosive", u32(obj->ID()));
}

void stage8_apply_destroyed_to_obj(CObject* obj, const Fvector& dir)
{
    if (!obj)
        return;
    if (force_destroy_object(obj, dir))
        return;
    if (force_break_object(obj))
        return;
    if (hide_explosive_object(obj))
        return;
    force_kill_lamp(obj);
}

lua_State* push_stage6_world_sync_fn(const char* name, int& saved_top);

void stage8_call_peer_mine_plant(const PeerMinePlant& p)
{
    int top = 0;
    lua_State* L = push_stage6_world_sync_fn("on_peer_mine_plant", top);
    if (!L)
        return;
    lua_pushstring(L, p.section.c_str());
    lua_pushinteger(L, p.mode);
    lua_pushinteger(L, p.delay);
    lua_pushnumber(L, p.pos.x);
    lua_pushnumber(L, p.pos.y);
    lua_pushnumber(L, p.pos.z);
    lua_pushinteger(L, static_cast<lua_Integer>(p.lvid));
    lua_pushinteger(L, p.gvid);
    if (lua_pcall(L, 8, 0, 0) != 0)
    {
        Msg("![xrRazom] Stage8 on_peer_mine_plant failed: %s", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

void stage8_release_avatar_drag(u64 owner_id)
{
    const u16 avatar_id = xrr::find_avatar_id_for_player(owner_id);
    if (avatar_id == no_entity_id || !g_pGameLevel)
        return;
    CEntityAlive* proxy = smart_cast<CEntityAlive*>(Level().Objects.net_Find(avatar_id));
    if (!proxy)
        return;
    if (auto* cps = proxy->character_physics_support(); cps && cps->movement() && cps->movement()->PHCapture())
        cps->movement()->PHReleaseObject();
}

void stage8_broadcast_world_object_spawn(CSE_Abstract* se)
{
    if (!se || !session.is_host() || session.state() != LanSession::State::connected)
        return;
    WorldObjectSpawn sp;
    sp.id = static_cast<u16>(se->ID);
    sp.section = se->s_name.c_str() ? se->s_name.c_str() : "";
    if (auto* vis = smart_cast<CSE_Visual*>(se); vis && vis->get_visual())
        sp.visual = vis->get_visual();
    Fvector pos = se->o_Position;
    Fquaternion quat;
    quat.set(0.f, 0.f, 0.f, 1.f);
    if (g_pGameLevel)
    {
        if (CObject* obj = Level().Objects.net_Find(sp.id))
        {
            pos = obj->Position();
            if (auto* go = smart_cast<CGameObject*>(obj))
                if (auto* psh = go->cast_physics_shell_holder(); psh && psh->PHGetSyncItemsNumber() > 0)
                    if (auto* sync = psh->PHGetSyncItem(0))
                    {
                        SPHNetState st;
                        sync->get_State(st);
                        quat = st.quaternion;
                    }
        }
    }
    sp.pos = {pos.x, pos.y, pos.z};
    sp.quat = {quat.x, quat.y, quat.z, quat.w};
    if (auto* dyn = smart_cast<CSE_ALifeDynamicObjectVisual*>(se))
    {
        sp.lvid = dyn->m_tNodeID;
        sp.gvid = dyn->m_tGraphID;
    }
    if (auto* phs = smart_cast<CSE_PHSkeleton*>(se);
        phs && phs->_flags.test(CSE_PHSkeleton::flSpawnCopy) && phs->source_id != no_entity_id)
    {
        sp.source_id = phs->source_id;
        if (g_pGameLevel)
            if (auto* src = smart_cast<CPHSkeleton*>(Level().Objects.net_Find(sp.source_id)))
                sp.split_bone = src->xrr_pending_split_bone();
    }
    stage8_mark_phys_interesting(sp.id);
    session.send_world_object_spawn(sp);
}

void stage8_tick_host_physics(u32 dt_ms)
{
    if (!g_pGameLevel)
        return;
    stage8_phys_emit_accum += dt_ms;
    if (stage8_phys_emit_accum < 16u)
        return;
    stage8_phys_emit_accum = 0;
    ++stage8_phys_tick_count;

    CObject* actor = Level().CurrentEntity();
    if (!actor)
        return;
    std::vector<Fvector> players;
    players.push_back(actor->Position());
    for (const auto& snap : session.connected_peers())
    {
        const u16 av_id = find_avatar_id_for_player(snap.peer_id);
        if (av_id != no_entity_id)
            if (CObject* av = Level().Objects.net_Find(av_id))
                players.push_back(av->Position());
    }
    auto nearest_sq = [&](const Fvector& p) -> float
    {
        float best = 1.0e20f;
        for (const auto& pp : players)
            best = std::min(best, pp.distance_to_sqr(p));
        return best;
    };

    const u32 now = Device.dwTimeGlobal;
    PhysStateBulk bulk;
    bulk.server_ms = now;
    std::vector<u16> to_erase;
    std::vector<u16> candidates;
    candidates.reserve(stage8_phys_tracked.size());
    for (const auto& [id, _] : stage8_phys_tracked)
        candidates.push_back(id);
    if (candidates.empty())
        return;

    const u32 total = static_cast<u32>(candidates.size());
    if (stage8_phys_cursor >= total)
        stage8_phys_cursor = 0;
    u32 emitted = 0;
    for (u32 step = 0; step < total && emitted < 16u; ++step)
    {
        const u16 id = candidates[(stage8_phys_cursor + step) % total];
        auto& e = stage8_phys_tracked[id];
        CObject* obj = Level().Objects.net_Find(id);
        if (!obj || !stage8_is_physics_prop(obj, true))
        {
            to_erase.push_back(id);
            continue;
        }
        auto* psh = smart_cast<CGameObject*>(obj)->cast_physics_shell_holder();
        auto* sync = psh ? psh->PHGetSyncItem(0) : nullptr;
        if (!sync)
        {
            to_erase.push_back(id);
            continue;
        }
        SPHNetState st;
        sync->get_State(st);
        const float d_sq = nearest_sq(st.position);
        if (d_sq > 100.f * 100.f)
        {
            to_erase.push_back(id);
            continue;
        }
        const u32 skip = (d_sq <= 100.f) ? 1u : (d_sq <= 625.f) ? 3u : (d_sq <= 2500.f) ? 8u : 20u;
        if (skip > 1u && e.last_sent_frame != 0 && stage8_phys_tick_count - e.last_sent_frame < skip)
            continue;

        if (!e.has_hk || e.hk_pos.distance_to_sqr(st.position) > 0.000004f ||
            std::fabs(e.hk_q.x * st.quaternion.x + e.hk_q.y * st.quaternion.y +
                      e.hk_q.z * st.quaternion.z + e.hk_q.w * st.quaternion.w) < 0.99998f)
        {
            e.last_moved_ms = now;
            e.hk_pos = st.position;
            e.hk_q = st.quaternion;
            e.has_hk = true;
        }
        const bool settled = (now - e.last_moved_ms) > 3000u;
        if (settled)
        {
            stage8_phys_settled[id] = obj->Position();
            if (e.loose_item && e.settled_emit_count >= 3u)
            {
                to_erase.push_back(id);
                continue;
            }
            const u32 interval = e.loose_item ? 500u : 2000u;
            if (e.last_settled_emit_ms != 0 && now - e.last_settled_emit_ms < interval)
                continue;
            e.last_settled_emit_ms = now;
            if (e.settled_emit_count < 255u)
                ++e.settled_emit_count;
        }
        else
        {
            e.last_settled_emit_ms = 0;
            e.settled_emit_count = 0;
        }

        PhysStateEntry out;
        out.object_id = id;
        out.flags = static_cast<u8>((st.enabled ? phys_flag_enabled : 0) | (settled ? phys_flag_settled : 0));
        out.pos = {st.position.x, st.position.y, st.position.z};
        out.quat = {st.quaternion.x, st.quaternion.y, st.quaternion.z, st.quaternion.w};
        out.linear_vel = {st.linear_vel.x, st.linear_vel.y, st.linear_vel.z};
        out.angular_vel = {st.angular_vel.x, st.angular_vel.y, st.angular_vel.z};
        bulk.entries.push_back(out);
        e.last_sent_frame = stage8_phys_tick_count;
        e.last_sent_ms = now;
        e.last_sent_pos = st.position;
        e.last_sent_q = st.quaternion;
        ++emitted;
    }
    stage8_phys_cursor = (stage8_phys_cursor + emitted) % total;
    for (u16 id : to_erase)
        stage8_phys_tracked.erase(id);
    if (!bulk.entries.empty())
        session.send_phys_state_bulk(bulk, false);
}

void stage8_tick_host_corpses(u32 dt_ms)
{
    if (!g_pGameLevel || stage8_corpse_ids_known.empty())
        return;
    stage8_corpse_emit_accum += dt_ms;
    if (stage8_corpse_emit_accum < 33u)
        return;
    stage8_corpse_emit_accum = 0;

    CorpsePoseBulk awake_bulk;
    CorpsePoseBulk settled_bulk;
    awake_bulk.server_ms = Device.dwTimeGlobal;
    settled_bulk.server_ms = Device.dwTimeGlobal;
    std::vector<u16> to_erase;

    for (u16 id : stage8_corpse_ids_known)
    {
        CEntityAlive* ea = smart_cast<CEntityAlive*>(Level().Objects.net_Find(id));
        if (!ea || ea->g_Alive())
        {
            to_erase.push_back(id);
            continue;
        }
        auto* psh = ea->cast_physics_shell_holder();
        auto* shell = psh ? psh->PPhysicsShell() : nullptr;
        if (!shell || !shell->isActive())
            continue;
        const u16 ne = psh->PHGetSyncItemsNumber();
        if (ne == 0 || ne > max_stage8_corpse_elems)
            continue;

        auto& entry = stage8_corpse_tracked[id];
        if (entry.settled_sent && !entry.awake_prev && !shell->isEnabled())
            continue;

        CorpsePoseEntry out;
        out.corpse_id = id;
        out.elems.reserve(ne);
        bool awake = false;
        for (u16 i = 0; i < ne; ++i)
        {
            SPHNetState st;
            if (auto* si = psh->PHGetSyncItem(i))
            {
                si->get_State(st);
                if (st.enabled)
                    awake = true;
            }
            out.elems.push_back({{st.position.x, st.position.y, st.position.z},
                                 {st.quaternion.x, st.quaternion.y, st.quaternion.z, st.quaternion.w}});
        }

        if (awake)
        {
            entry.awake_prev = true;
            entry.settled_sent = false;
            entry.last_sent = out.elems;
            if (awake_bulk.corpses.size() < max_stage8_corpses_per_packet)
                awake_bulk.corpses.push_back(std::move(out));
        }
        else if (entry.awake_prev && !entry.settled_sent)
        {
            entry.awake_prev = false;
            entry.settled_sent = true;
            out.flags = corpse_flag_settled;
            if (settled_bulk.corpses.size() < max_stage8_corpses_per_packet)
                settled_bulk.corpses.push_back(std::move(out));
        }
    }
    for (u16 id : to_erase)
    {
        stage8_corpse_ids_known.erase(id);
        stage8_corpse_tracked.erase(id);
    }
    if (!awake_bulk.corpses.empty())
        session.send_corpse_pose(awake_bulk, false);
    if (!settled_bulk.corpses.empty())
        session.send_corpse_pose(settled_bulk, true);
}

void stage8_tick_peer_playback(u32 dt_ms)
{
    if (!g_pGameLevel)
        return;

    // 0. Retry parked spawns whose IDs were pending destroy.
    for (const auto& sp : stage8_world_objects.take_parked())
        xrr::stage8_try_spawn_world_object(sp);

    // 1. Pending world-object transform fixups.
    for (auto it = stage8_pending_fixups.begin(); it != stage8_pending_fixups.end();)
    {
        if (Device.dwFrame <= it->spawn_frame)
        {
            ++it;
            continue;
        }
        CObject* obj = Level().Objects.net_Find(it->id);
        auto* go = smart_cast<CGameObject*>(obj);
        auto* psh = go ? go->cast_physics_shell_holder() : nullptr;
        if (psh && psh->PPhysicsShell() && psh->PHGetSyncItemsNumber() > 0)
        {
            Fmatrix xf;
            xf.mk_xform(it->quat, it->pos);
            psh->XFORM().set(xf);
            psh->PPhysicsShell()->SetGlTransformDynamic(xf);
            it = stage8_pending_fixups.erase(it);
            continue;
        }
        if (Device.dwFrame - it->spawn_frame > 60u)
            it = stage8_pending_fixups.erase(it);
        else
            ++it;
    }

    // 2. Pending explosions waiting for online CObject.
    for (auto it = stage8_pending_explosions.begin(); it != stage8_pending_explosions.end();)
    {
        CObject* obj = Level().Objects.net_Find(it->object_id);
        if (obj)
        {
            if (WorldObjectTracker::section_matches(obj->cNameSect().c_str() ? obj->cNameSect().c_str() : "", it->section))
                stage8_replay_explosion_obj(obj, it->initiator_id, it->pos, it->normal);
            it = stage8_pending_explosions.erase(it);
            continue;
        }
        if (Device.dwFrame >= it->deadline_frame)
            it = stage8_pending_explosions.erase(it);
        else
            ++it;
    }

    // 3. Kinematic prop playback.
    if (stage8_host_clock_valid)
    {
        const u32 host_now = stage8_estimated_host_ms();
        for (u16 id : stage8_phys_kin.all_ids())
        {
            CObject* obj = Level().Objects.net_Find(id);
            if (!obj || !stage8_is_physics_prop(obj, false))
            {
                stage8_phys_kin.erase(id);
                continue;
            }
            Stage8Vec3 pos{}, lv{};
            Stage8Quat quat{};
            if (!stage8_phys_kin.sample(id, host_now, dt_ms, pos, quat, lv))
                continue;
            auto* st_obj = stage8_phys_kin.get(id);
            if (st_obj && st_obj->has_applied)
            {
                const float dx = st_obj->applied_pos.x - pos.x;
                const float dy = st_obj->applied_pos.y - pos.y;
                const float dz = st_obj->applied_pos.z - pos.z;
                const float dot = std::fabs(st_obj->applied_quat.x * quat.x + st_obj->applied_quat.y * quat.y +
                                            st_obj->applied_quat.z * quat.z + st_obj->applied_quat.w * quat.w);
                if (dx * dx + dy * dy + dz * dz < 0.000004f && dot > 0.99998f)
                    continue;
            }
            auto* psh = smart_cast<CGameObject*>(obj)->cast_physics_shell_holder();
            auto* shell = psh ? psh->PPhysicsShell() : nullptr;
            auto* sync = psh ? psh->PHGetSyncItem(0) : nullptr;
            if (!shell || !sync)
                continue;
            SPHNetState ns;
            ns.position.set(pos.x, pos.y, pos.z);
            ns.previous_position = ns.position;
            ns.quaternion.set(quat.x, quat.y, quat.z, quat.w);
            ns.previous_quaternion = ns.quaternion;
            ns.linear_vel.set(lv.x, lv.y, lv.z);
            ns.angular_vel.set(0.f, 0.f, 0.f);
            ns.force.set(0.f, 0.f, 0.f);
            ns.torque.set(0.f, 0.f, 0.f);
            ns.enabled = false;
            sync->set_State(ns);
            Fmatrix xf;
            shell->InterpolateGlobalTransform(&xf);
            psh->XFORM().set(xf);
            if (st_obj)
            {
                st_obj->applied_pos = pos;
                st_obj->applied_quat = quat;
                st_obj->has_applied = true;
            }
        }

        // 4. Corpse ragdoll pose playback.
        stage8_corpse_poses.prune_stale(Device.dwTimeGlobal, 1000u);
        const u32 render_ms = host_now - 70u;
        std::vector<CorpseElemPoseWire> elems;
        for (u16 id : stage8_corpse_poses.all_ids())
        {
            CEntityAlive* ea = smart_cast<CEntityAlive*>(Level().Objects.net_Find(id));
            auto* psh = ea ? ea->cast_physics_shell_holder() : nullptr;
            auto* shell = psh ? psh->PPhysicsShell() : nullptr;
            if (!shell || !shell->isActive())
                continue;
            bool settled_done = false;
            if (stage8_corpse_poses.sample(id, render_ms, elems, settled_done))
            {
                const u16 ne = psh->PHGetSyncItemsNumber();
                if (ne == elems.size())
                {
                    for (u16 i = 0; i < ne; ++i)
                    {
                        if (auto* si = psh->PHGetSyncItem(i))
                        {
                            SPHNetState ns;
                            ns.position.set(elems[i].pos.x, elems[i].pos.y, elems[i].pos.z);
                            ns.previous_position = ns.position;
                            ns.quaternion.set(elems[i].quat.x, elems[i].quat.y, elems[i].quat.z, elems[i].quat.w);
                            ns.previous_quaternion = ns.quaternion;
                            ns.linear_vel.set(0.f, 0.f, 0.f);
                            ns.angular_vel.set(0.f, 0.f, 0.f);
                            ns.force.set(0.f, 0.f, 0.f);
                            ns.torque.set(0.f, 0.f, 0.f);
                            ns.enabled = false;
                            si->set_State(ns);
                        }
                    }
                    if (shell->isFullActive())
                        shell->GetGlobalTransformDynamic(&psh->XFORM());
                }
            }
            if (settled_done)
                stage8_corpse_poses.erase(id);
        }
    }
}

void reset_stage6_state()
{
    stage6_emissions.clear();
    stage6_sleep_votes.clear();
    stage6_anomaly_zones.clear();
    stage6_artifacts.clear();
    stage6_routes.clear();
    stage6_time_req_seq = 0;
    stage6_sleep_req_seq = 0;
    stage6_teleport_req_seq = 0;
    stage6_art_pos_seq = 0;
}

lua_State* push_stage6_world_sync_fn(const char* name, int& saved_top)
{
    lua_State* L = ai().script_engine().lua();
    if (!L)
        return nullptr;
    saved_top = lua_gettop(L);
    lua_getglobal(L, "xrr_world_sync");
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

void call_stage5_disguise_exposed(std::uint16_t spotter_npc_id)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_disguise_exposed", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(spotter_npc_id));
        lua_pcall(L, 1, 0, 0);
        lua_settop(L, top);
    }
}

void call_world_sync_peer_gift_received(std::string_view sender_nick, std::string_view section)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_peer_gift_received", top))
    {
        lua_pushlstring(L, sender_nick.data(), sender_nick.size());
        lua_pushlstring(L, section.data(), section.size());
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_world_sync_player_wounded_changed(std::uint64_t pid, bool wounded, int reason)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_player_wounded_changed", top))
    {
        const std::string id_str = std::to_string(pid);
        lua_pushlstring(L, id_str.data(), id_str.size());
        lua_pushboolean(L, wounded ? 1 : 0);
        lua_pushinteger(L, reason);
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_world_sync_actor_revived(int reason, std::string_view medkit_section, std::string_view rescuer_name)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_actor_revived", top))
    {
        lua_pushinteger(L, reason);
        lua_pushlstring(L, medkit_section.data(), medkit_section.size());
        lua_pushlstring(L, rescuer_name.data(), rescuer_name.size());
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

bool parse_strict_u64(const char* text, std::uint64_t& out)
{
    if (!text || *text < '0' || *text > '9')
        return false;
    char* end = nullptr;
    errno = 0;
    const unsigned long long val = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE)
        return false;
    out = static_cast<std::uint64_t>(val);
    return true;
}

std::string local_actor_base_faction()
{
    if (auto* actor = Actor(); actor && !actor->getDestroy())
    {
        if (const char* raw = *actor->CharacterInfo().Community().id(); raw && raw[0])
        {
            std::string_view comm(raw);
            if (comm.starts_with("actor_"))
                comm.remove_prefix(6);
            if (valid_npc_text(comm, max_npc_text_len, false))
                return std::string(comm);
        }
    }
    return "stalker";
}

lua_State* push_xrr_world_mdata_fn(const char* name, int& saved_top)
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

ShowStartInfo capture_host_show_start_info()
{
    ShowStartInfo info;
    info.level_name = current_level_name_str();
    info.faction = local_actor_base_faction();

    int top = 0;
    if (lua_State* L = push_xrr_world_mdata_fn("capture_show_start_info", top))
    {
        if (lua_pcall(L, 0, 1, 0) != 0)
        {
            Msg("![xrRazom] xrr_world_mdata.capture_show_start_info error: %s", lua_tostring(L, -1));
        }
        else if (lua_istable(L, -1))
        {
            auto read_str = [&](const char* key) -> std::string
            {
                lua_getfield(L, -1, key);
                std::string out;
                if (lua_isstring(L, -1))
                {
                    std::size_t len = 0;
                    if (const char* s = lua_tolstring(L, -1, &len))
                        out.assign(s, len);
                }
                lua_pop(L, 1);
                return out;
            };
            auto read_int = [&](const char* key, int fallback) -> int
            {
                lua_getfield(L, -1, key);
                const int out = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : fallback;
                lua_pop(L, 1);
                return out;
            };
            auto read_bool = [&](const char* key, bool fallback) -> bool
            {
                lua_getfield(L, -1, key);
                const bool out = lua_isboolean(L, -1) ? (lua_toboolean(L, -1) != 0) : fallback;
                lua_pop(L, 1);
                return out;
            };

            const std::string fac = read_str("faction");
            if (!fac.empty())
                info.faction = fac;
            info.difficulty = static_cast<std::uint8_t>(std::clamp(read_int("difficulty", 1), 1, 3));
            info.economy = static_cast<std::uint8_t>(std::clamp(read_int("economy", 1), 1, 3));
            std::uint16_t flags = 0;
            if (read_bool("story", true)) flags |= show_start_mode_story;
            if (read_bool("hardcore", false)) flags |= show_start_mode_hardcore;
            if (read_bool("azazel", false)) flags |= show_start_mode_azazel;
            if (read_bool("survival", false)) flags |= show_start_mode_survival;
            if (read_bool("warfare", false)) flags |= show_start_mode_warfare;
            if (read_bool("campfire", false)) flags |= show_start_mode_campfire;
            if (read_bool("routes", true)) flags |= show_start_mode_routes;
            if (read_bool("conditions", false)) flags |= show_start_mode_conditions;
            info.mode_flags = flags;
            info.hardcore_lives = static_cast<std::uint8_t>(std::clamp(read_int("hardcore_lives", 1), 1, 255));
            info.hardcore_regen_hrs = static_cast<std::uint16_t>(std::clamp(read_int("hardcore_regen", 0), 0, 65535));
            info.timer_minutes = static_cast<std::uint16_t>(std::clamp(read_int("timer", 0), 0, 65535));
        }
        lua_settop(L, top);
    }

    if (std::ranges::find(lobby_factions, info.faction) == std::end(lobby_factions))
        info.faction = "stalker";
    return info;
}

void call_stage6_sleep_waiting(std::uint32_t hours, std::size_t ready_count, std::size_t total_count)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_sleep_waiting", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(hours));
        lua_pushinteger(L, static_cast<lua_Integer>(ready_count));
        lua_pushinteger(L, static_cast<lua_Integer>(total_count));
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_sleep_begin(const SleepBegin& begin)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_sleep_begin", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(begin.hours));
        lua_pushnumber(L, static_cast<lua_Number>(begin.target_game_time_ms));
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_emission_state(const EmissionState& state)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_emission_state", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(state.kind));
        lua_pushinteger(L, static_cast<lua_Integer>(state.phase));
        lua_pushinteger(L, static_cast<lua_Integer>(state.elapsed_ms));
        lua_pushinteger(L, static_cast<lua_Integer>(state.duration_ms));
        lua_pushinteger(L, static_cast<lua_Integer>(state.seed));
        lua_pcall(L, 5, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_anomaly_zones_sync(const AnomalyZonesSync& sync)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_anomaly_zones_sync", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(sync.generation));
        lua_pushboolean(L, sync.is_snapshot ? 1 : 0);
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_pulse_anomaly(const PulseAnomalyEvent& ev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_pulse_anomaly", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(ev.zone_id));
        lua_pushnumber(L, ev.pos.x);
        lua_pushnumber(L, ev.pos.y);
        lua_pushnumber(L, ev.pos.z);
        lua_pushnumber(L, ev.intensity);
        lua_pcall(L, 5, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_world_effector(const WorldEffectorEvent& ev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_world_effector", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(ev.kind));
        lua_pushlstring(L, ev.name.data(), ev.name.size());
        lua_pushnumber(L, ev.intensity);
        lua_pushinteger(L, static_cast<lua_Integer>(ev.duration_ms));
        lua_pushboolean(L, ev.loop ? 1 : 0);
        lua_pushboolean(L, ev.stop ? 1 : 0);
        lua_pcall(L, 6, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_level_music(const LevelMusicEvent& ev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_level_music", top))
    {
        lua_pushlstring(L, ev.track.data(), ev.track.size());
        lua_pushinteger(L, static_cast<lua_Integer>(ev.offset_ms));
        lua_pushboolean(L, ev.stop ? 1 : 0);
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_detector_beep(const DetectorBeepEvent& ev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_detector_beep", top))
    {
        lua_pushnumber(L, static_cast<lua_Number>(ev.player_id));
        lua_pushinteger(L, static_cast<lua_Integer>(ev.artifact_id));
        lua_pushnumber(L, ev.frequency);
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_teleport_all(const TeleportAllEvent& ev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_teleport_all", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(ev.request_id));
        lua_pushinteger(L, static_cast<lua_Integer>(ev.gvid));
        lua_pushinteger(L, static_cast<lua_Integer>(ev.lvid));
        lua_pushnumber(L, ev.pos.x);
        lua_pushnumber(L, ev.pos.y);
        lua_pushnumber(L, ev.pos.z);
        lua_pushnumber(L, ev.yaw);
        lua_pushnumber(L, ev.radius);
        lua_pcall(L, 8, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_restrictor_effect(const RestrictorEffectEvent& ev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_restrictor_effect", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(ev.restrictor_id));
        lua_pushinteger(L, static_cast<lua_Integer>(ev.action));
        lua_pushlstring(L, ev.condlist.data(), ev.condlist.size());
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage6_route_opened(const RoutePair& rp)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_route_opened", top))
    {
        lua_pushlstring(L, rp.from_level.data(), rp.from_level.size());
        lua_pushlstring(L, rp.to_level.data(), rp.to_level.size());
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_map_spot_delta(const MapSpotDelta& d)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_map_spot_delta", top))
    {
        RemoteMapSpotGuard guard;
        lua_pushinteger(L, static_cast<lua_Integer>(d.op));
        lua_pushinteger(L, static_cast<lua_Integer>(d.family));
        lua_pushinteger(L, static_cast<lua_Integer>(d.entity_id));
        lua_pushlstring(L, d.spot_type.data(), d.spot_type.size());
        lua_pushlstring(L, d.hint.data(), d.hint.size());
        lua_pushlstring(L, d.section.data(), d.section.size());
        lua_pcall(L, 6, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_join_map_spots(const std::vector<MapSpotEntry>& spots)
{
    if (spots.empty())
        return;
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_join_map_spots", top))
    {
        RemoteMapSpotGuard guard;
        lua_createtable(L, static_cast<int>(spots.size()), 0);
        int idx = 1;
        for (const auto& s : spots)
        {
            lua_createtable(L, 0, 5);
            lua_pushinteger(L, static_cast<lua_Integer>(s.family));
            lua_setfield(L, -2, "family");
            lua_pushinteger(L, static_cast<lua_Integer>(s.entity_id));
            lua_setfield(L, -2, "entity_id");
            lua_pushlstring(L, s.spot_type.data(), s.spot_type.size());
            lua_setfield(L, -2, "spot_type");
            lua_pushlstring(L, s.hint.data(), s.hint.size());
            lua_setfield(L, -2, "hint");
            lua_pushlstring(L, s.section.data(), s.section.size());
            lua_setfield(L, -2, "section");
            lua_rawseti(L, -2, idx++);
        }
        lua_pcall(L, 1, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_join_stash_spots(const std::vector<StashSpotEntry>& stashes)
{
    if (stashes.empty())
        return;
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_join_stash_spots", top))
    {
        RemoteMapSpotGuard guard;
        lua_createtable(L, static_cast<int>(stashes.size()), 0);
        int idx = 1;
        for (const auto& s : stashes)
        {
            lua_createtable(L, 0, 4);
            lua_pushinteger(L, static_cast<lua_Integer>(s.box_id));
            lua_setfield(L, -2, "box_id");
            lua_pushlstring(L, s.spot_type.data(), s.spot_type.size());
            lua_setfield(L, -2, "spot_type");
            lua_pushlstring(L, s.section.data(), s.section.size());
            lua_setfield(L, -2, "section");
            lua_pushlstring(L, s.hint.data(), s.hint.size());
            lua_setfield(L, -2, "hint");
            lua_rawseti(L, -2, idx++);
        }
        lua_pcall(L, 1, 0, 0);
        lua_settop(L, top);
    }
}

void push_squad_entry_lua(lua_State* L, const SquadEntry& s)
{
    lua_createtable(L, 0, 9);
    lua_pushinteger(L, static_cast<lua_Integer>(s.squad_id));
    lua_setfield(L, -2, "squad_id");
    lua_pushinteger(L, static_cast<lua_Integer>(s.commander_id));
    lua_setfield(L, -2, "commander_id");
    lua_pushlstring(L, s.faction.data(), s.faction.size());
    lua_setfield(L, -2, "faction");
    lua_pushinteger(L, static_cast<lua_Integer>(s.gvid));
    lua_setfield(L, -2, "gvid");
    lua_pushinteger(L, static_cast<lua_Integer>(s.lvid));
    lua_setfield(L, -2, "lvid");
    lua_pushnumber(L, s.pos.x);
    lua_setfield(L, -2, "x");
    lua_pushnumber(L, s.pos.y);
    lua_setfield(L, -2, "y");
    lua_pushnumber(L, s.pos.z);
    lua_setfield(L, -2, "z");
    lua_createtable(L, static_cast<int>(s.members.size()), 0);
    for (std::size_t i = 0; i < s.members.size(); ++i)
    {
        lua_pushinteger(L, static_cast<lua_Integer>(s.members[i]));
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    lua_setfield(L, -2, "members");
}

void call_stage7_join_squads(const JoinSquadRegistry& jr)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_join_squad_registry", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(jr.revision));
        lua_pushboolean(L, jr.is_first_chunk ? 1 : 0);
        lua_createtable(L, static_cast<int>(jr.squads.size()), 0);
        for (std::size_t i = 0; i < jr.squads.size(); ++i)
        {
            push_squad_entry_lua(L, jr.squads[i]);
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_squad_delta(const SquadDelta& d)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_squad_registry", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(d.revision));
        lua_pushinteger(L, static_cast<lua_Integer>(d.op));
        push_squad_entry_lua(L, d.entry);
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_game_news(const GameNewsEvent& n)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_game_news", top))
    {
        lua_pushlstring(L, n.caption.data(), n.caption.size());
        lua_pushlstring(L, n.text.data(), n.text.size());
        lua_pushlstring(L, n.texture.data(), n.texture.size());
        lua_pushinteger(L, static_cast<lua_Integer>(n.delay_ms));
        lua_pushinteger(L, static_cast<lua_Integer>(n.show_time_ms));
        lua_pushinteger(L, static_cast<lua_Integer>(n.news_type));
        lua_pushlstring(L, n.sound.data(), n.sound.size());
        lua_pushboolean(L, n.caption_is_key ? 1 : 0);
        lua_pushboolean(L, n.text_is_key ? 1 : 0);
        lua_pcall(L, 9, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_peer_screen_msg(const PeerScreenMsgEvent& m)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_peer_screen_msg", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(m.kind));
        lua_pushlstring(L, m.arg.data(), m.arg.size());
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_stat_increment(const StatIncrementEvent& s)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_stat_increment", top))
    {
        lua_pushlstring(L, s.key.data(), s.key.size());
        lua_pushinteger(L, static_cast<lua_Integer>(s.count));
        lua_pushinteger(L, static_cast<lua_Integer>(s.rank_delta));
        lua_pushinteger(L, static_cast<lua_Integer>(s.rep_delta));
        lua_pcall(L, 4, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_ranking_request(std::uint64_t peer_id, std::uint32_t actor_rank)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_ranking_request", top))
    {
        lua_pushnumber(L, static_cast<lua_Number>(peer_id));
        lua_pushinteger(L, static_cast<lua_Integer>(actor_rank));
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_ranking_response(const RankingResponse& rsp)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_ranking_response", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(rsp.actor_place));
        lua_createtable(L, static_cast<int>(rsp.entries.size()), 0);
        for (std::size_t i = 0; i < rsp.entries.size(); ++i)
        {
            const auto& e = rsp.entries[i];
            lua_createtable(L, 0, 7);
            lua_pushlstring(L, e.name.data(), e.name.size());
            lua_setfield(L, -2, "name");
            lua_pushinteger(L, static_cast<lua_Integer>(e.rank));
            lua_setfield(L, -2, "rank");
            lua_pushlstring(L, e.comm.data(), e.comm.size());
            lua_setfield(L, -2, "comm");
            lua_pushinteger(L, static_cast<lua_Integer>(e.rep));
            lua_setfield(L, -2, "rep");
            lua_pushlstring(L, e.icon.data(), e.icon.size());
            lua_setfield(L, -2, "icon");
            lua_pushlstring(L, e.rank_name.data(), e.rank_name.size());
            lua_setfield(L, -2, "rank_name");
            lua_pushlstring(L, e.rep_name.data(), e.rep_name.size());
            lua_setfield(L, -2, "rep_name");
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_pda_stash_reveal(const PdaStashReveal& rev)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_pda_stash_reveal", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(rev.box_id));
        lua_pushlstring(L, rev.hint.data(), rev.hint.size());
        lua_pcall(L, 2, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_rf_bind(const RfBindEvent& rf)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_rf_bind", top))
    {
        lua_pushboolean(L, rf.is_bulk ? 1 : 0);
        lua_createtable(L, static_cast<int>(rf.stashes.size()), 0);
        for (std::size_t i = 0; i < rf.stashes.size(); ++i)
        {
            lua_createtable(L, 0, 3);
            lua_pushlstring(L, rf.stashes[i].level.data(), rf.stashes[i].level.size());
            lua_setfield(L, -2, "level");
            lua_pushinteger(L, static_cast<lua_Integer>(rf.stashes[i].object_id));
            lua_setfield(L, -2, "id");
            lua_pushinteger(L, static_cast<lua_Integer>(rf.stashes[i].freq));
            lua_setfield(L, -2, "freq");
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        lua_createtable(L, static_cast<int>(rf.targets.size()), 0);
        for (std::size_t i = 0; i < rf.targets.size(); ++i)
        {
            lua_createtable(L, 0, 3);
            lua_pushinteger(L, static_cast<lua_Integer>(rf.targets[i].object_id));
            lua_setfield(L, -2, "id");
            lua_pushinteger(L, static_cast<lua_Integer>(rf.targets[i].freq));
            lua_setfield(L, -2, "freq");
            lua_pushinteger(L, static_cast<lua_Integer>(rf.targets[i].dist));
            lua_setfield(L, -2, "dist");
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        lua_createtable(L, static_cast<int>(rf.removed_targets.size()), 0);
        for (std::size_t i = 0; i < rf.removed_targets.size(); ++i)
        {
            lua_pushinteger(L, static_cast<lua_Integer>(rf.removed_targets[i]));
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        lua_pcall(L, 4, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_radio_channel_state(const RadioChannelState& ch)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_radio_channel_state", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(ch.channel));
        lua_pushinteger(L, static_cast<lua_Integer>(ch.kind));
        lua_pushlstring(L, ch.track_name.data(), ch.track_name.size());
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_string_bulk(const char* fn, const StringListBulk& bulk)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn(fn, top))
    {
        lua_createtable(L, static_cast<int>(bulk.items.size()), 0);
        for (std::size_t i = 0; i < bulk.items.size(); ++i)
        {
            lua_pushlstring(L, bulk.items[i].data(), bulk.items[i].size());
            lua_rawseti(L, -2, static_cast<int>(i + 1));
        }
        lua_pcall(L, 1, 0, 0);
        lua_settop(L, top);
    }
}

void call_stage7_named_unlock(const char* fn, std::string_view name)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn(fn, top))
    {
        lua_pushlstring(L, name.data(), name.size());
        lua_pcall(L, 1, 0, 0);
        lua_settop(L, top);
    }
}

std::vector<std::string> collect_stage7_lua_strings(const char* fn)
{
    std::vector<std::string> out;
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn(fn, top))
    {
        if (lua_pcall(L, 0, 1, 0) == 0 && lua_istable(L, -1))
        {
            const int n = static_cast<int>(lua_objlen(L, -1));
            for (int i = 1; i <= n && out.size() < max_stage7_strings_per_packet; ++i)
            {
                lua_rawgeti(L, -1, i);
                if (lua_isstring(L, -1))
                {
                    std::size_t len = 0;
                    const char* s = lua_tolstring(L, -1, &len);
                    if (s && len > 0 && len <= max_stage7_text_len)
                        out.emplace_back(s, len);
                }
                lua_pop(L, 1);
            }
        }
        lua_settop(L, top);
    }
    return out;
}

PartyFocusWire current_local_focus()
{
    PartyFocusWire f;
    f.owner = session.local_player_id();
    if (const u32 mark_id = MapMarks().selected(); mark_id != 0)
    {
        f.kind = PartyFocusKind::mark;
        f.target_id = std::to_string(mark_id);
    }
    else if (const u16 obj_id = MapMarks().selected_object(); obj_id != 0)
    {
        f.kind = PartyFocusKind::object;
        f.target_id = std::to_string(obj_id);
    }
    else if (g_active_task_id.size())
    {
        f.kind = PartyFocusKind::task;
        f.target_id = g_active_task_id.c_str();
    }
    return f;
}

bool resolve_party_focus_point(const PartyFocusWire& f, shared_str& out_level, Fvector& out_pos)
{
    if (!g_pGameLevel)
        return false;
    if (f.kind == PartyFocusKind::mark)
    {
        const auto id = static_cast<u32>(std::strtoul(f.target_id.c_str(), nullptr, 10));
        if (const SMapMark* m = MapMarks().get(id))
        {
            out_level = m->level;
            out_pos = m->pos;
            return out_level.size() > 0;
        }
        return false;
    }
    if (f.kind == PartyFocusKind::object)
    {
        const auto id = static_cast<u16>(std::strtoul(f.target_id.c_str(), nullptr, 10));
        return CMapMarkManager::object_point(id, out_level, out_pos);
    }
    if (f.kind == PartyFocusKind::task)
    {
        if (CGameTask* task = Level().GameTaskManager().HasGameTask(f.target_id.c_str(), true))
        {
            if (CMapLocation* ml = task->LinkedMapLocation())
            {
                out_level = ml->GetLevelName();
                out_pos = ml->GetLastPosition();
                return out_level.size() > 0;
            }
        }
    }
    return false;
}

void update_stage7_focus_markers()
{
    if (!g_pGameLevel)
        return;
    const bool has_spot = GetSpotXml() && GetSpotXml()->NavigateToNode("xrr_focus_location", 0);
    auto& mm = Level().MapManager();
    const auto my_id = session.local_player_id();
    const auto my_focus = current_local_focus();

    std::vector<std::uint64_t> next_shown;
    xr_vector<SStickyPointer> arrows;
    for (const auto& f : stage7_map_marks.all_focuses())
    {
        if (f.owner == my_id || f.kind == PartyFocusKind::none)
            continue;
        if (f.kind == my_focus.kind && f.target_id == my_focus.target_id)
            continue;
        shared_str lvl;
        Fvector pos;
        if (!resolve_party_focus_point(f, lvl, pos))
            continue;
        const auto color = stage7_player_color(f.owner);
        if (has_spot)
        {
            CPointMapLocation* loc = mm.GetPointLocation(CPointMapLocation::eFocus, f.owner);
            if (!loc)
                loc = mm.AddPointLocation("xrr_focus_location", CPointMapLocation::eFocus, f.owner, lvl, pos);
            loc->SetPoint(lvl, pos);
            loc->SetSpotColor(color);
            next_shown.push_back(f.owner);
            SStickyPointer sp;
            sp.kind = SStickyPointer::ePoint;
            sp.point_kind = CPointMapLocation::eFocus;
            sp.point_id = f.owner;
            sp.rgb = color;
            arrows.push_back(sp);
        }
    }
    for (const auto old_owner : stage7_shown_focus_owners)
    {
        if (std::find(next_shown.begin(), next_shown.end(), old_owner) == next_shown.end())
            mm.RemovePointLocation(CPointMapLocation::eFocus, old_owner);
    }
    stage7_shown_focus_owners = std::move(next_shown);
    sticky_pointers::publish(sticky_pointers::eSourceParty, std::move(arrows), false);
}

bool player_sync_active();

void tick_stage7_focus_and_pings()
{
    if (session.state() != LanSession::State::connected || !g_pGameLevel)
        return;
    for (const auto expired_owner : stage7_pings.tick(Device.dwTimeGlobal))
    {
        remove_stage7_ping_spot(expired_owner);
        stage7_ping_arrows_dirty = true;
    }
    if (stage7_ping_arrows_dirty)
        publish_stage7_ping_arrows();

    if (player_sync_active())
    {
        const auto focus = current_local_focus();
        if (!stage7_last_sent_focus || *stage7_last_sent_focus != focus)
        {
            MapMarkEvent ev;
            ev.op = MapMarkOp::focus;
            ev.focus = focus;
            if (session.send_map_mark(ev))
            {
                stage7_last_sent_focus = focus;
                stage7_map_marks.set_focus(focus);
                stage7_focus_dirty = true;
            }
        }
    }
    if (stage7_focus_dirty || (Device.dwFrame % 15 == 0 && !stage7_shown_focus_owners.empty()))
    {
        stage7_focus_dirty = false;
        update_stage7_focus_markers();
    }
}

void sync_stage7_map_marks_from_engine()
{
    stage7_map_marks.clear();
    std::vector<MapMarkWire> items;
    for (const auto& [id, m] : MapMarks().marks())
        items.push_back({m.id, m.level.c_str(), {m.pos.x, m.pos.y, m.pos.z}, m.icon, m.text.c_str(), m.owner, m.argb});
    stage7_map_marks.apply_snapshot(MapMarks().next_id(), items);
}

void apply_stage6_zone_state_local(std::uint16_t zone_id, std::uint8_t state)
{
    if (!g_pGameLevel || !valid_stage6_entity_id(zone_id) || state > max_zone_state_value)
        return;
    if (auto* zone = smart_cast<CCustomZone*>(Level().Objects.net_Find(zone_id)); zone && !zone->getDestroy())
    {
        NET_Packet packet;
        packet.write_start();
        packet.w_u8(state);
        packet.r_pos = 0;
        zone->OnEvent(packet, GE_ZONE_STATE_CHANGE);
    }
}

JoinTorridZones capture_stage6_torrid_zones()
{
    JoinTorridZones out;
    if (!g_pGameLevel)
        return out;
    const u32 count = Level().Objects.o_count();
    for (u32 i = 0; i < count && out.zones.size() < max_stage6_torrid_per_packet; ++i)
    {
        CObject* obj = Level().Objects.o_get_by_iterator(i);
        auto* tz = smart_cast<CTorridZone*>(obj);
        if (!tz || tz->getDestroy() || !valid_stage6_entity_id(tz->ID()))
            continue;
        const float t = std::max(0.f, tz->xrr_anim_time());
        if (std::isfinite(t))
            out.zones.push_back({tz->ID(), t});
    }
    return out;
}

void apply_stage6_torrid_zones(const JoinTorridZones& tz)
{
    if (!g_pGameLevel)
        return;
    for (const auto& entry : tz.zones)
    {
        if (auto* zone = smart_cast<CTorridZone*>(Level().Objects.net_Find(entry.zone_id)); zone && !zone->getDestroy())
            zone->xrr_seek_anim_time(entry.anim_time);
    }
}

void apply_stage6_artifact_pos_local(const ArtifactPosEvent& ev)
{
    if (!g_pGameLevel)
        return;
    if (auto* af = smart_cast<CArtefact*>(Level().Objects.net_Find(ev.artifact_id)); af && !af->getDestroy())
        af->MoveTo(Fvector().set(ev.pos.x, ev.pos.y, ev.pos.z));
}

void apply_stage6_artifact_reveal_local(const ArtifactRevealEvent& ev)
{
    if (!g_pGameLevel)
        return;
    if (auto* af = smart_cast<CArtefact*>(Level().Objects.net_Find(ev.artifact_id)); af && !af->getDestroy())
        af->SwitchVisibility(ev.visible);
}

void apply_stage6_artifact_path_local(const ArtifactPathEntry& entry)
{
    if (!g_pGameLevel)
        return;
    if (auto* af = smart_cast<CArtefact*>(Level().Objects.net_Find(entry.artifact_id)); af && !af->getDestroy())
        af->FollowByPath(entry.path_name.c_str(), entry.start_idx,
                         Fvector().set(entry.force.x, entry.force.y, entry.force.z));
}

void apply_stage6_teleport_all_local(const TeleportAllEvent& ev)
{
    auto* actor = Actor();
    if (!actor || !actor->g_Alive())
        return;
    const Fvector target = Fvector().set(ev.pos.x, ev.pos.y, ev.pos.z);
    if (ev.radius <= 0.f || actor->Position().distance_to(target) <= ev.radius)
        actor->MoveActor(target, Fvector().set(0.f, ev.yaw, 0.f));
    call_stage6_teleport_all(ev);
}

void apply_stage6_alife_teleport_local(const AlifeTeleportEvent& ev)
{
    const auto* alife_c = ai().get_alife();
    if (!alife_c || !valid_stage6_entity_id(ev.entity_id))
        return;
    auto* alife = const_cast<CALifeSimulator*>(alife_c);
    alife->teleport_object(ev.entity_id, ev.gvid, ev.lvid, Fvector().set(ev.pos.x, ev.pos.y, ev.pos.z));
}

void advance_host_game_time_seconds(std::uint32_t delta_seconds)
{
    const auto* alife_c = ai().get_alife();
    if (!alife_c || !g_pGameLevel || delta_seconds == 0 || delta_seconds > max_time_advance_seconds)
        return;
    auto* alife = const_cast<CALifeSimulator*>(alife_c);
    alife->time_manager().change_game_time(delta_seconds * 1000u);
    if (auto sync = sample_host_time_sync(true, Device.dwTimeGlobal))
        session.send_time_sync(*sync);
}

void reset_npc_behavior_state()
{
    host_tele_book.clear();
    disguise_book.clear();
    host_local_faction.clear();
    community_relations_book.clear();
    npc_flags_state.clear();
    npc_community_state.clear();
    mirror_tele_owners.clear();
}

void release_host_tele_for_caster(std::uint16_t caster_id)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    for (const auto object_id : host_tele_book.release_for_caster(caster_id))
        session.send_tele_event({true, caster_id, object_id, {}, {}});
}

const char* find_local_rescue_medkit()
{
    static constexpr const char* kMedkits[] = {"medkit", "medkit_army", "medkit_scientic"};
    auto* actor = Actor();
    if (!actor || actor->getDestroy())
        return nullptr;
    for (const char* sec : kMedkits)
    {
        for (CInventoryItem* item : actor->inventory().m_all)
        {
            if (item && !item->object().getDestroy() && xr_strcmp(item->object().cNameSect().c_str(), sec) == 0)
                return sec;
        }
    }
    return nullptr;
}

bool consume_local_rescue_medkit(std::string_view wanted_section)
{
    auto* actor = Actor();
    if (!actor || actor->getDestroy() || !g_pGameLevel)
        return false;
    auto matches = [&](CInventoryItem* item)
    {
        if (!item || item->object().getDestroy())
            return false;
        const char* sec = item->object().cNameSect().c_str();
        if (!wanted_section.empty())
            return wanted_section == sec;
        return xr_strcmp(sec, "medkit") == 0 || xr_strcmp(sec, "medkit_army") == 0 ||
            xr_strcmp(sec, "medkit_scientic") == 0;
    };
    for (CInventoryItem* item : actor->inventory().m_all)
    {
        if (!matches(item))
            continue;
        if (auto* eatable = item->cast_eatable_item(); eatable && eatable->GetMaxUses() > 1 && eatable->GetRemainingUses() > 1)
        {
            eatable->SetRemainingUses(static_cast<u8>(eatable->GetRemainingUses() - 1));
            return true;
        }
        NET_Packet pkt;
        pkt.w_begin(M_EVENT);
        pkt.w_u32(Level().timeServer());
        pkt.w_u16(GE_DESTROY);
        pkt.w_u16(static_cast<u16>(item->object().ID()));
        Level().Send(pkt, net_flags(TRUE, TRUE));
        return true;
    }
    return false;
}

void stage8_release_alife_entity(CALifeSimulator* alife, CSE_ALifeDynamicObject* se)
{
    if (!alife || !se)
        return;
    if (g_pGameLevel && (se->m_bOnline || Level().Objects.net_Find(se->ID) != nullptr))
    {
        NET_Packet pkt;
        pkt.w_begin(M_EVENT);
        pkt.w_u32(Level().timeServer());
        pkt.w_u16(GE_DESTROY);
        pkt.w_u16(se->ID);
        Level().Send(pkt, net_flags(TRUE, TRUE));
        return;
    }
    alife->release(se, true);
}

void merge_claimed_rewards(std::vector<std::string>& dst, const std::vector<std::string>& src)
{
    if (src.empty())
        return;
    std::unordered_set<std::string> seen(dst.begin(), dst.end());
    for (const auto& key : src)
    {
        if (key.empty() || key.size() > max_peer_reward_key_len || key.find('\0') != std::string::npos)
            continue;
        if (!seen.insert(key).second)
            continue;
        while (dst.size() >= max_peer_claimed_rewards)
        {
            seen.erase(dst.front());
            dst.erase(dst.begin());
        }
        dst.push_back(key);
    }
}

void seed_host_task_runs_from_db(const PeerDb& db)
{
    for (const auto& rec : db.records())
    {
        for (const auto& key : rec.progress.claimed_rewards)
        {
            std::string task_id;
            std::uint32_t run_id = 0;
            if (QuestRewardLedger::parse_key_run(key, task_id, run_id))
            {
                auto& seq = host_task_run_seq[task_id];
                if (run_id > seq)
                    seq = run_id;
            }
        }
    }
}

std::optional<PeerProgress> capture_guest_progress_with_rewards()
{
    auto prog = capture_local_peer_progress();
    if (prog)
        prog->claimed_rewards = guest_reward_ledger.export_keys();
    return prog;
}
struct PendingGuestSell
{
    std::uint16_t item_id = no_entity_id;
    std::uint16_t npc_id = no_entity_id;
};
std::unordered_map<std::uint32_t, PendingGuestSell> guest_pending_sells;
std::uint32_t guest_trade_req_seq = 0;
std::optional<NpcLock> pending_npc, active_npc;
std::uint32_t npc_token = 0;
std::chrono::steady_clock::time_point npc_deadline;
std::unique_ptr<ITransport> steam_transport;
std::string steam_init_error;
bool steam_attempted = false;
std::optional<std::uint64_t> pending_steam_join;
std::optional<std::uint64_t> pending_cli_lobby_join;
std::uint64_t active_steam_host_id = 0;
bool last_steam_overlay_active = false;
bool last_steam_overlay_enabled = false;
std::size_t last_presence_party_size = 0;
bool cli_connect_checked = false;
HostIdLeaseBook host_leases;
PeerIdLeasePool peer_leases;
PeerDb host_peer_db;
NewCharacterSave new_character_save;
std::string cached_nickname;
std::optional<PeerProgress> last_sent_progress;
std::optional<PeerInventorySnapshot> last_sent_inventory;
std::uint32_t peer_persist_accum_ms = 0;
std::uint32_t returning_restore_wait_ms = 0;
bool peer_restore_done = true;
bool peer_inventory_restore_started = false;
bool peer_progress_restored = false;
constexpr std::uint32_t peer_persist_period_ms = 1000;
constexpr std::uint32_t returning_restore_gate_timeout_ms = 15000;
WorldMDataRotator world_mdata_rotator;
std::optional<WorldRowsSnapshot> received_world;
std::optional<LoadLevelTarget> pending_load_level;
std::optional<WorldCreateBundle> pending_world_create;
std::optional<std::chrono::steady_clock::time_point> await_cut_deadline;
std::optional<std::chrono::steady_clock::time_point> await_create_deadline;
std::optional<std::chrono::steady_clock::time_point> fixture_destroy_deadline;
std::optional<std::chrono::steady_clock::time_point> creature_destroy_deadline;
std::optional<std::chrono::steady_clock::time_point> item_destroy_deadline;
std::optional<std::chrono::steady_clock::time_point> item_intent_retry_deadline;
std::string last_target_level;
bool peer_boot_active = false;
bool peer_world_built = false;
bool host_preserving_session = false;
bool host_world_load_pending = false;
bool peer_preserving_session = false;
bool peer_awaiting_transition_boot = false;
bool peer_start_dispatched = false;
bool host_transition_barrier_active = false;
std::optional<std::chrono::steady_clock::time_point> host_transition_barrier_deadline;
bool peer_transition_barrier_active = false;
std::optional<std::chrono::steady_clock::time_point> peer_transition_barrier_deadline;
bool suppress_keypress_for_transition = false;
constexpr auto transition_barrier_timeout = std::chrono::seconds(45);
std::uint32_t join_generation = 0;
std::string last_host_saved_name;
bool lease_exhausted_warned = false;
std::uint32_t built_row_count = 0;
struct HostPeerRuntime
{
    std::uint64_t peer_id = 0;
    std::string nickname;
    std::string faction;
    std::uint16_t avatar_id = no_entity_id;
    bool avatar_identity_dirty = false;
    bool join_sent = false;
    bool saw_client_ready = false;
    bool join_bulk_sent = false;
    bool saw_peer_live = false;
    std::deque<std::uint16_t> creature_seed_queue;
    std::optional<PlayerState> deferred_avatar_state;
    std::optional<PlayerState> last_state;
    std::optional<PlayerEquipped> last_equipped;
    bool dead = false;
    std::vector<CreatureHit> pending_avatar_hits;
};

struct GuestRemotePlayer
{
    std::uint64_t player_id = 0;
    std::string nickname;
    std::string faction;
    bool is_host = false;
    std::uint16_t avatar_id = no_entity_id;
    bool avatar_identity_dirty = false;
    std::optional<PlayerState> deferred_state;
    std::vector<PlayerAction> deferred_actions;
};

std::string_view desired_avatar_community(std::uint64_t player_id, std::string_view fallback_faction)
{
    if (const std::string_view eff = disguise_book.effective_community(player_id); !eff.empty())
        return eff;
    return fallback_faction;
}

std::unordered_map<std::uint64_t, HostPeerRuntime> host_peers;

std::vector<std::uint64_t> active_sleep_voters()
{
    std::vector<std::uint64_t> ids;
    ids.push_back(session.local_player_id());
    for (const auto& [pid, peer] : host_peers)
        if (peer.saw_peer_live)
            ids.push_back(pid);
    return ids;
}

void complete_host_sleep_if_ready(std::optional<std::uint32_t> hours_opt)
{
    if (!hours_opt)
        return;
    const auto* alife_c = ai().get_alife();
    if (!alife_c || !g_pGameLevel)
        return;
    const std::uint32_t hours = *hours_opt;
    const std::uint32_t delta_s = hours * 3600u;
    const std::uint64_t target_ms = alife_c->time_manager().game_time() +
        static_cast<std::uint64_t>(delta_s) * 1000ULL;
    const SleepBegin begin{hours, target_ms};
    session.send_sleep_begin(begin);
    call_stage6_sleep_begin(begin);
    advance_host_game_time_seconds(delta_s);
}
std::unordered_map<std::uint64_t, GuestRemotePlayer> remote_players;
std::vector<RosterEntry> current_roster;
std::deque<PlayerChat> local_chat_inbox;
constexpr std::size_t max_local_chat_inbox = 64;
bool host_world_tracking_active = false;
bool host_env_sync_active = false;
bool host_world_sync_active = false;
bool client_ready_sent = false;
bool join_bulk_received = false;
bool peer_live_sent = false;
std::uint16_t local_state_seq = 0;
std::uint32_t send_accum_ms = 0;
std::optional<PlayerEquipped> last_sent_equipped;
constexpr std::size_t max_buffered_host_avatar_hits = 256;
bool local_death_sent = false;
std::uint32_t equipped_accum_ms = 0;
std::uint32_t creature_state_accum_ms = 0;
std::uint32_t creature_weapon_accum_ms = 0;
std::uint32_t weather_poll_accum_ms = 0;
std::uint16_t creature_state_seq = 0;
constexpr std::uint32_t player_state_period_ms = 25;
constexpr std::uint32_t creature_state_period_ms = 50;
constexpr std::uint32_t creature_weapon_period_ms = 250;
constexpr std::uint32_t weather_poll_period_ms = 250;
constexpr std::uint32_t equipped_poll_period_ms = 250;
constexpr auto cut_wait_timeout = std::chrono::seconds(30);
constexpr auto create_wait_timeout = std::chrono::seconds(15);
LanSession::State logged_state = LanSession::State::idle;
LanSession::CharacterState logged_character = LanSession::CharacterState::unavailable;
LanSession::WorldRowsState logged_world = LanSession::WorldRowsState::waiting;
std::string logged_error;
std::string pending_ui_error_key;
std::string pending_ui_error_text;

std::string to_utf8_input(std::string_view raw)
{
    if (xray::pal::is_valid_utf8(raw))
        return std::string(raw);
    return xray::pal::cp1251_to_utf8(raw);
}

std::string sanitize_chat_text(std::string_view raw)
{
    std::string utf8 = to_utf8_input(raw);
    for (char& ch : utf8)
    {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '\r' || c == '\n' || c == '\t')
            ch = ' ';
    }
    const auto first = utf8.find_first_not_of(' ');
    if (first == std::string::npos)
        return {};
    const auto last = utf8.find_last_not_of(' ');
    return utf8.substr(first, last - first + 1);
}

std::string load_local_nickname(bool host);

bool any_host_peer_ready()
{
    for (const auto& [id, p] : host_peers)
        if (p.saw_client_ready)
            return true;
    return false;
}

bool any_host_peer_live()
{
    for (const auto& [id, p] : host_peers)
        if (p.saw_peer_live)
            return true;
    return false;
}

bool any_host_join_bulk_sent()
{
    for (const auto& [id, p] : host_peers)
        if (p.join_bulk_sent)
            return true;
    return false;
}

std::uint64_t action_player_id(const PlayerAction& action)
{
    if (const auto* eq = std::get_if<PlayerEquipped>(&action))
        return eq->player_id;
    if (const auto* edge = std::get_if<WeaponStateEdge>(&action))
        return edge->player_id;
    if (const auto* died = std::get_if<PlayerDied>(&action))
        return died->player_id;
    return 0;
}

void apply_remote_action(std::uint16_t avatar_id, const PlayerAction& action)
{
    if (const auto* equipped = std::get_if<PlayerEquipped>(&action))
        apply_peer_avatar_equipped(avatar_id, *equipped);
    else if (const auto* edge = std::get_if<WeaponStateEdge>(&action))
        apply_peer_avatar_weapon_state(avatar_id, *edge);
    else
        apply_peer_avatar_death(avatar_id);
}

std::uint16_t primary_remote_avatar_id()
{
    if (session.is_host())
    {
        std::uint64_t best_id = 0;
        std::uint16_t best_avatar = no_entity_id;
        for (const auto& [id, p] : host_peers)
        {
            if (best_id == 0 || id < best_id)
            {
                best_id = id;
                best_avatar = p.avatar_id;
            }
        }
        return best_avatar;
    }
    if (const auto it = remote_players.find(session.peer_id()); it != remote_players.end())
        return it->second.avatar_id;
    if (!remote_players.empty())
        return remote_players.begin()->second.avatar_id;
    return no_entity_id;
}

PlayerRoster build_host_roster()
{
    PlayerRoster roster;
    roster.entries.push_back({
        .player_id = session.local_player_id(),
        .nickname = load_local_nickname(true),
        .faction = !host_local_faction.empty() ? host_local_faction : local_actor_base_faction(),
        .is_host = true,
    });
    auto snaps = session.connected_peers();
    std::sort(snaps.begin(), snaps.end(),
        [](const auto& a, const auto& b) { return a.peer_id < b.peer_id; });
    for (const auto& snap : snaps)
    {
        if (roster.entries.size() >= max_roster_entries)
            break;
        std::string fac = snap.faction;
        if (const auto it = host_peers.find(snap.peer_id); it != host_peers.end() && !it->second.faction.empty())
            fac = it->second.faction;
        roster.entries.push_back({
            .player_id = snap.peer_id,
            .nickname = snap.nickname,
            .faction = std::move(fac),
            .is_host = false,
        });
    }
    return roster;
}

void broadcast_player_roster()
{
    if (!session.is_host() || session.connected_peer_count() == 0)
        return;
    const auto roster = build_host_roster();
    current_roster = roster.entries;
    session.send_player_roster(roster);
}

void pump_incoming_chats()
{
    auto chats = session.take_player_chats();
    for (auto& chat : chats)
    {
        if (session.is_host() && chat.player_id != session.local_player_id())
            session.send_player_chat(chat, chat.player_id);
        if (local_chat_inbox.size() >= max_local_chat_inbox)
            local_chat_inbox.pop_front();
        local_chat_inbox.push_back(std::move(chat));
    }
}

bool player_sync_active()
{
    return session.state() == LanSession::State::connected &&
        (session.is_host() ? any_host_peer_ready() : peer_live_sent);
}

bool send_equipped_if_changed(PlayerEquipped equipped)
{
    if (last_sent_equipped == equipped)
        return true;
    if (!session.send_player_equipped(equipped))
        return false;
    last_sent_equipped = std::move(equipped);
    return true;
}

void send_local_player_seed_to(std::uint64_t target_peer_id)
{
    const auto pid = session.local_player_id();
    const auto state = sample_local_player_state(pid, ++local_state_seq, true);
    if (state)
        session.send_player_state_to(target_peer_id, *state, true);

    if (auto equipped = sample_local_player_equipped(pid))
    {
        session.send_player_equipped_to(target_peer_id, *equipped);
        last_sent_equipped = *equipped;
        if (state && state->weapon_state == static_cast<std::uint8_t>(WeaponEdgeState::reload))
            session.send_weapon_state_edge_to(target_peer_id, {pid, WeaponEdgeState::reload, state->weapon_substate});
    }
}

void send_existing_peers_seed_to(std::uint64_t target_peer_id)
{
    for (const auto& [id, other] : host_peers)
    {
        if (id == target_peer_id || !other.saw_client_ready)
            continue;
        if (other.last_state)
            session.send_player_state_to(target_peer_id, *other.last_state, true);
        if (other.last_equipped)
            session.send_player_equipped_to(target_peer_id, *other.last_equipped);
        if (other.dead)
            session.send_player_died_to(target_peer_id, id);
    }
}

void send_local_player_seed()
{
    const auto pid = session.local_player_id();
    const auto state = sample_local_player_state(pid, ++local_state_seq, true);
    if (state)
        session.send_player_state(*state, true);

    if (auto equipped = sample_local_player_equipped(pid);
        equipped && send_equipped_if_changed(std::move(*equipped)) && state &&
        state->weapon_state == static_cast<std::uint8_t>(WeaponEdgeState::reload))
    {
        session.send_weapon_state_edge({pid, WeaponEdgeState::reload, state->weapon_substate});
    }
}

const char* life_state_name(PlayerLifeState st)
{
    switch (st)
    {
    case PlayerLifeState::alive: return "alive";
    case PlayerLifeState::downed: return "downed";
    case PlayerLifeState::respawning: return "respawning";
    case PlayerLifeState::wiped: return "wiped";
    }
    return "alive";
}

const char* respawn_dest_name(RespawnDestKind kind)
{
    switch (kind)
    {
    case RespawnDestKind::camp: return "camp";
    case RespawnDestKind::level_entry: return "level_entry";
    case RespawnDestKind::fallback: return "fallback";
    }
    return "fallback";
}

std::string camp_key_name_str()
{
    for (int i = 0; i < 2; ++i)
    {
        const int dik = get_action_dik(kXRR_SET_CAMP, i);
        if (dik > 0)
        {
            if (LPCSTR name = dik_to_keyname(dik, false); name && name[0])
                return name;
        }
    }
    return "H";
}

bool coop_respawn_active()
{
    return session.state() == LanSession::State::connected && local_actor_ready() &&
        (session.is_host() ? any_host_peer_live() : peer_live_sent);
}

std::vector<std::uint64_t> active_squad_player_ids()
{
    std::vector<std::uint64_t> ids;
    if (session.local_player_id() != 0)
        ids.push_back(session.local_player_id());
    for (const auto& [pid, peer] : host_peers)
        if (peer.saw_peer_live)
            ids.push_back(pid);
    return ids;
}

std::string find_player_display_nick(std::uint64_t player_id)
{
    if (player_id == session.local_player_id())
        return load_local_nickname(session.is_host());
    if (session.is_host())
    {
        if (const auto it = host_peers.find(player_id); it != host_peers.end() && !it->second.nickname.empty())
            return it->second.nickname;
    }
    else if (const auto it = remote_players.find(player_id); it != remote_players.end() && !it->second.nickname.empty())
    {
        return it->second.nickname;
    }
    return session.is_host() ? "Guest" : "Host";
}

void call_life_world_sync_respawn_wait(std::uint32_t ms, RespawnDestKind dest)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_local_respawn_wait", top))
    {
        lua_pushinteger(L, static_cast<lua_Integer>(ms));
        lua_pushstring(L, respawn_dest_name(dest));
        if (lua_pcall(L, 2, 0, 0) != 0)
            Msg("![xrRazom] on_local_respawn_wait error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void call_life_world_sync_respawn(RespawnDestKind dest)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_local_respawn", top))
    {
        lua_pushstring(L, respawn_dest_name(dest));
        if (lua_pcall(L, 1, 0, 0) != 0)
            Msg("![xrRazom] on_local_respawn error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void call_life_world_sync_squad_wipe()
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_squad_wipe", top))
    {
        if (lua_pcall(L, 0, 0, 0) != 0)
            Msg("![xrRazom] on_squad_wipe error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void call_life_world_sync_camp_updated(std::string_view nick, std::string_view level_name)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("on_squad_camp_updated", top))
    {
        lua_pushlstring(L, nick.data(), nick.size());
        lua_pushlstring(L, level_name.data(), level_name.size());
        if (lua_pcall(L, 2, 0, 0) != 0)
            Msg("![xrRazom] on_squad_camp_updated error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void call_life_world_sync_clear_effects()
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("clear_respawn_effects", top))
    {
        if (lua_pcall(L, 0, 0, 0) != 0)
            Msg("![xrRazom] clear_respawn_effects error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void save_squad_camp_to_mdata()
{
    if (!session.is_host() || !squad_camp.active)
        return;
    int top = 0;
    if (lua_State* L = push_xrr_world_mdata_fn("set_squad_camp", top))
    {
        lua_pushlstring(L, squad_camp.level_name.data(), squad_camp.level_name.size());
        lua_pushinteger(L, squad_camp.campfire_id);
        lua_pushinteger(L, squad_camp.gvid);
        lua_pushinteger(L, squad_camp.lvid);
        lua_pushnumber(L, squad_camp.pos.x);
        lua_pushnumber(L, squad_camp.pos.y);
        lua_pushnumber(L, squad_camp.pos.z);
        lua_pushnumber(L, squad_camp.yaw);
        lua_pushnumber(L, static_cast<lua_Number>(squad_camp.set_by));
        if (lua_pcall(L, 9, 0, 0) != 0)
            Msg("![xrRazom] set_squad_camp error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void save_last_level_entry_to_mdata()
{
    if (!session.is_host() || !host_last_level_entry.valid)
        return;
    int top = 0;
    if (lua_State* L = push_xrr_world_mdata_fn("set_last_level_entry", top))
    {
        lua_pushlstring(L, host_last_level_entry.level_name.data(), host_last_level_entry.level_name.size());
        lua_pushinteger(L, host_last_level_entry.gvid);
        lua_pushinteger(L, host_last_level_entry.lvid);
        lua_pushnumber(L, host_last_level_entry.pos.x);
        lua_pushnumber(L, host_last_level_entry.pos.y);
        lua_pushnumber(L, host_last_level_entry.pos.z);
        lua_pushnumber(L, host_last_level_entry.yaw);
        if (lua_pcall(L, 7, 0, 0) != 0)
            Msg("![xrRazom] set_last_level_entry error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void load_host_camp_and_entry_from_mdata()
{
    if (!session.is_host())
        return;
    {
        int top = 0;
        if (lua_State* L = push_xrr_world_mdata_fn("get_squad_camp", top))
        {
            if (lua_pcall(L, 0, 1, 0) == 0 && lua_istable(L, -1))
            {
                const int tbl = lua_gettop(L);
                SquadCampState loaded;
                lua_getfield(L, tbl, "level_name");
                if (lua_isstring(L, -1)) loaded.level_name = lua_tostring(L, -1);
                lua_pop(L, 1);
                lua_getfield(L, tbl, "campfire_id");
                loaded.campfire_id = static_cast<u16>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "gvid");
                loaded.gvid = static_cast<u32>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "lvid");
                loaded.lvid = static_cast<u32>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "x");
                loaded.pos.x = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "y");
                loaded.pos.y = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "z");
                loaded.pos.z = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "yaw");
                loaded.yaw = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "set_by");
                loaded.set_by = static_cast<std::uint64_t>(std::max<double>(0.0, lua_tonumber(L, -1)));
                lua_pop(L, 1);
                if (!loaded.level_name.empty() && is_leasable_id(loaded.campfire_id) &&
                    valid_combat_vec3(loaded.pos) && std::isfinite(loaded.yaw))
                {
                    loaded.active = true;
                    squad_camp = std::move(loaded);
                }
            }
            lua_settop(L, top);
        }
    }
    const std::string cur_lvl = current_level_name_str();
    const bool have_current_entry = host_last_level_entry.valid && !cur_lvl.empty() &&
        host_last_level_entry.level_name == cur_lvl;
    if (!have_current_entry)
    {
        int top = 0;
        if (lua_State* L = push_xrr_world_mdata_fn("get_last_level_entry", top))
        {
            if (lua_pcall(L, 0, 1, 0) == 0 && lua_istable(L, -1))
            {
                const int tbl = lua_gettop(L);
                LevelEntryPoint loaded;
                lua_getfield(L, tbl, "level_name");
                if (lua_isstring(L, -1)) loaded.level_name = lua_tostring(L, -1);
                lua_pop(L, 1);
                lua_getfield(L, tbl, "gvid");
                loaded.gvid = static_cast<u32>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "lvid");
                loaded.lvid = static_cast<u32>(lua_tointeger(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "x");
                loaded.pos.x = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "y");
                loaded.pos.y = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "z");
                loaded.pos.z = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                lua_getfield(L, tbl, "yaw");
                loaded.yaw = static_cast<float>(lua_tonumber(L, -1));
                lua_pop(L, 1);
                if (!loaded.level_name.empty() && valid_combat_vec3(loaded.pos) && std::isfinite(loaded.yaw))
                {
                    loaded.valid = true;
                    host_last_level_entry = std::move(loaded);
                }
            }
            lua_settop(L, top);
        }
    }
    if (!cur_lvl.empty() && (!host_last_level_entry.valid || host_last_level_entry.level_name != cur_lvl))
    {
        if (auto* actor = Actor())
        {
            const Fvector& pos = actor->Position();
            host_last_level_entry = LevelEntryPoint{
                .valid = true,
                .level_name = cur_lvl,
                .lvid = actor->ai_location().level_vertex_id(),
                .gvid = static_cast<u32>(actor->ai_location().game_vertex_id()),
                .pos = {pos.x, pos.y, pos.z},
                .yaw = actor->Orientation().yaw,
            };
            save_last_level_entry_to_mdata();
        }
    }
    else if (have_current_entry)
    {
        save_last_level_entry_to_mdata();
    }
    host_camp_entry_loaded = true;
}

void reset_level_life_state()
{
    emote_reset();
    if (local_life_state == PlayerLifeState::respawning && g_pGameLevel)
        call_life_world_sync_clear_effects();
    host_life_arbiter.clear();
    local_life_state = PlayerLifeState::alive;
    local_bleedout_ms = 0;
    local_respawn_ms = 0;
    local_respawn_dest = RespawnDestKind::fallback;
    local_respawn_grace_until = 0;
    post_respawn_sync_at_ms = 0;
    local_squad_wipe_fatal = false;
    local_finish_off_sent = false;
    local_rescue_target_id = 0;
    wounded_player_ids.clear();
    respawning_player_ms.clear();
    host_camp_entry_loaded = false;
}

void clear_local_wounds_and_dot()
{
    if (auto* actor = Actor(); actor && actor->g_Alive())
    {
        actor->conditions().ClearWounds();
        actor->conditions().SetRadiation(0.f);
    }
}

void prepare_local_actor_incapacitated()
{
    emote_reset();
    if (CurrentGameUI())
        CurrentGameUI()->HideShownDialogs();
    if (auto* actor = Actor())
    {
        actor->inventory().Activate(NO_ACTIVE_SLOT);
        actor->use_HolderEx(nullptr, true);
    }
}

CZoneCampfire* find_nearest_campfire(float max_dist = 3.0f)
{
    if (!g_pGameLevel || !Actor())
        return nullptr;
    const Fvector& my_pos = Actor()->Position();
    const float max_dist_sq = max_dist * max_dist;
    CZoneCampfire* best = nullptr;
    float best_d_sq = max_dist_sq;
    const u32 count = Level().Objects.o_count();
    for (u32 i = 0; i < count; ++i)
    {
        CObject* obj = Level().Objects.o_get_by_iterator(i);
        if (!obj || obj->getDestroy() || !is_leasable_id(obj->ID()))
            continue;
        auto* fire = smart_cast<CZoneCampfire*>(obj);
        if (!fire)
            continue;
        const float d_sq = my_pos.distance_to_sqr(fire->Position());
        if (d_sq <= best_d_sq)
        {
            best_d_sq = d_sq;
            best = fire;
        }
    }
    return best;
}

bool point_hits_level_changer(const Fvector& pos)
{
    if (!g_pGameLevel)
        return false;
    const u32 count = Level().Objects.o_count();
    for (u32 i = 0; i < count; ++i)
    {
        CObject* obj = Level().Objects.o_get_by_iterator(i);
        if (!obj || obj->getDestroy())
            continue;
        auto* lc = smart_cast<CLevelChanger*>(obj);
        if (!lc || !lc->IsLevelChangerEnabled())
            continue;
        Fvector center;
        lc->Center(center);
        const float safe_r = lc->Radius() + 1.25f;
        if (pos.distance_to_sqr(center) <= safe_r * safe_r)
            return true;
    }
    return false;
}

bool find_safe_campfire_respawn_pos(
    const CZoneCampfire& fire, Vec3& out_pos, u32& out_lvid, u32& out_gvid, float& out_yaw)
{
    if (!g_pGameLevel || !ai().get_level_graph())
        return false;
    const CLevelGraph& lg = ai().level_graph();
    const Fvector center = fire.Position();
    const u32 start_lvid = fire.ai_location().level_vertex_id();
    const u32 valid_start = lg.valid_vertex_id(start_lvid)
        ? start_lvid
        : lg.vertex_id(Fvector().set(center.x, center.y + 1.0f, center.z));
    const float radius = std::max(2.2f, fire.Radius() + 0.9f);
    out_gvid = static_cast<u32>(fire.ai_location().game_vertex_id());

    Fvector best = center;
    u32 best_lvid = valid_start;
    bool found = false;
    float best_player_dist_sq = -1.f;
    for (int i = 0; i < 12; ++i)
    {
        const float angle = static_cast<float>(i) * (PI_MUL_2 / 12.f);
        Fvector cand{center.x + radius * std::cos(angle), center.y, center.z + radius * std::sin(angle)};
        const u32 vtx = lg.vertex_id(Fvector().set(cand.x, cand.y + 1.0f, cand.z));
        if (!lg.valid_vertex_id(vtx))
            continue;
        if (lg.valid_vertex_id(valid_start) && !lg.check_vertex_in_direction(valid_start, center, vtx))
            continue;
        cand.y = lg.vertex_plane_y(vtx, cand.x, cand.z) + EPS_L;
        if (point_hits_level_changer(cand))
            continue;
        float min_p_sq = 1e9f;
        if (auto* actor = Actor())
            min_p_sq = std::min(min_p_sq, cand.distance_to_sqr(actor->Position()));
        for (const auto& [_, p] : host_peers)
        {
            if (p.avatar_id != no_entity_id)
                if (auto* av = Level().Objects.net_Find(p.avatar_id))
                    min_p_sq = std::min(min_p_sq, cand.distance_to_sqr(av->Position()));
        }
        if (!found || min_p_sq > best_player_dist_sq)
        {
            best = cand;
            best_lvid = vtx;
            best_player_dist_sq = min_p_sq;
            found = true;
        }
    }
    if (!found)
    {
        best.set(center.x + radius, center.y + 0.1f, center.z);
        if (lg.valid_vertex_id(best_lvid))
            best.y = lg.vertex_plane_y(best_lvid, best.x, best.z) + EPS_L;
    }
    out_pos = {best.x, best.y, best.z};
    out_lvid = best_lvid;
    out_yaw = std::atan2(center.x - best.x, center.z - best.z);
    return true;
}

bool find_safe_entry_respawn_pos(
    const LevelEntryPoint& entry, Vec3& out_pos, u32& out_lvid, u32& out_gvid, float& out_yaw)
{
    Fvector base;
    base.set(entry.pos.x, entry.pos.y, entry.pos.z);
    out_gvid = entry.gvid;
    out_lvid = entry.lvid;
    out_yaw = entry.yaw;

    if (!g_pGameLevel || !ai().get_level_graph())
    {
        out_pos = entry.pos;
        return true;
    }
    const CLevelGraph& lg = ai().level_graph();
    const u32 valid_start = lg.valid_vertex_id(entry.lvid)
        ? entry.lvid
        : lg.vertex_id(Fvector().set(base.x, base.y + 1.0f, base.z));
    if (!point_hits_level_changer(base))
    {
        out_pos = entry.pos;
        out_lvid = valid_start;
        return true;
    }
    for (float rad : {2.5f, 4.0f, 6.0f})
    {
        for (int i = 0; i < 12; ++i)
        {
            const float angle = static_cast<float>(i) * (PI_MUL_2 / 12.f);
            Fvector cand{base.x + rad * std::cos(angle), base.y, base.z + rad * std::sin(angle)};
            const u32 vtx = lg.vertex_id(Fvector().set(cand.x, cand.y + 1.0f, cand.z));
            if (!lg.valid_vertex_id(vtx))
                continue;
            cand.y = lg.vertex_plane_y(vtx, cand.x, cand.z) + EPS_L;
            if (point_hits_level_changer(cand))
                continue;
            out_pos = {cand.x, cand.y, cand.z};
            out_lvid = vtx;
            return true;
        }
    }
    out_pos = entry.pos;
    out_lvid = valid_start;
    return true;
}

ResolvedRespawnTarget resolve_host_respawn_target()
{
    ResolvedRespawnTarget out;
    const std::string cur_lvl = current_level_name_str();
    if (squad_camp.active && !cur_lvl.empty() && squad_camp.level_name == cur_lvl)
    {
        out.kind = RespawnDestKind::camp;
        if (g_pGameLevel)
        {
            if (auto* fire = smart_cast<CZoneCampfire*>(Level().Objects.net_Find(squad_camp.campfire_id));
                fire && !fire->getDestroy() &&
                find_safe_campfire_respawn_pos(*fire, out.pos, out.lvid, out.gvid, out.yaw))
                return out;
        }
        out.pos = squad_camp.pos;
        out.lvid = squad_camp.lvid;
        out.gvid = squad_camp.gvid;
        out.yaw = squad_camp.yaw;
        return out;
    }
    if (host_last_level_entry.valid && !cur_lvl.empty() && host_last_level_entry.level_name == cur_lvl)
    {
        out.kind = RespawnDestKind::level_entry;
        find_safe_entry_respawn_pos(host_last_level_entry, out.pos, out.lvid, out.gvid, out.yaw);
        return out;
    }
    out.kind = RespawnDestKind::fallback;
    if (auto* actor = Actor())
    {
        const Fvector& p = actor->Position();
        out.pos = {p.x, p.y, p.z};
        out.lvid = actor->ai_location().level_vertex_id();
        out.gvid = static_cast<u32>(actor->ai_location().game_vertex_id());
        out.yaw = actor->Orientation().yaw;
    }
    return out;
}

void respawn_peer_avatar_at(std::uint64_t player_id, const Vec3& pos, u32 lvid, u32 gvid)
{
    if (player_id == session.local_player_id())
        return;
    std::string nick;
    std::string fac;
    std::uint16_t old_av = no_entity_id;

    if (session.is_host())
    {
        auto it = host_peers.find(player_id);
        if (it == host_peers.end())
            return;
        old_av = it->second.avatar_id;
        nick = it->second.nickname;
        fac = it->second.faction;
        if (old_av != no_entity_id)
            despawn_peer_avatar(old_av);
        it->second.dead = false;
        it->second.deferred_avatar_state.reset();
        it->second.last_state.reset();
        it->second.last_equipped.reset();
        const std::string_view eff = desired_avatar_community(player_id, fac);
        const u16 new_av = spawn_peer_avatar(pos, lvid, gvid, "", nick, eff);
        it->second.avatar_id = new_av;
        it->second.avatar_identity_dirty =
            (new_av != no_entity_id) && !sync_peer_avatar_identity(new_av, player_id, nick, eff);
    }
    else
    {
        auto it = remote_players.find(player_id);
        if (it == remote_players.end())
            return;
        old_av = it->second.avatar_id;
        nick = it->second.nickname;
        fac = it->second.faction;
        if (old_av != no_entity_id)
            despawn_peer_avatar(old_av);
        const std::string_view eff = desired_avatar_community(player_id, fac);
        const u16 new_av = spawn_peer_avatar(pos, lvid, gvid, "", nick, eff);
        it->second.avatar_id = new_av;
        it->second.deferred_state.reset();
        it->second.deferred_actions.clear();
        it->second.avatar_identity_dirty =
            (new_av != no_entity_id) && !sync_peer_avatar_identity(new_av, player_id, nick, eff);
    }
}

void apply_local_respawn_now(const Vec3& pos, float yaw, RespawnDestKind dest, PeerIdLeasePool* guest_leases)
{
    local_life_state = PlayerLifeState::alive;
    local_bleedout_ms = 0;
    local_respawn_ms = 0;
    local_finish_off_sent = false;
    local_respawn_dest = dest;
    local_respawn_grace_until = Device.dwTimeGlobal + respawn_grace_ms;

    if (auto* actor = Actor())
    {
        strip_local_inventory_to_pistol(guest_leases);
        auto& cond = actor->conditions();
        actor->SetfHealth(1.0f);
        cond.ClearWounds();
        cond.SetRadiation(0.f);
        cond.SetPsyHealth(1.0f);
        cond.SetMaxPower(1.0f);
        cond.SetPower(1.0f);
        cond.SetSatiety(std::max(cond.GetSatiety(), 0.7f));
        cond.RestorePeerBoosters({});
        actor->MoveActor(Fvector().set(pos.x, pos.y, pos.z), Fvector().set(0.f, yaw, 0.f));
    }

    send_local_player_seed();
    post_respawn_sync_at_ms = Device.dwTimeGlobal + 350u;
    call_life_world_sync_respawn(dest);
}

void apply_local_revive(std::string_view medkit_section, std::string_view rescuer_name)
{
    const std::uint64_t self_id = session.local_player_id();
    local_life_state = PlayerLifeState::alive;
    local_bleedout_ms = 0;
    local_finish_off_sent = false;
    wounded_player_ids.erase(self_id);
    clear_local_wounds_and_dot();
    if (auto* actor = Actor(); actor && actor->g_Alive())
    {
        actor->SetfHealth(std::max(actor->GetfHealth(), 0.30f));
        if (actor->conditions().GetRadiation() > 0.30f)
            actor->conditions().ChangeRadiation(0.30f - actor->conditions().GetRadiation());
    }
    call_world_sync_player_wounded_changed(self_id, false, static_cast<int>(WoundedExitReason::rescued));
    call_world_sync_actor_revived(static_cast<int>(WoundedExitReason::rescued), medkit_section, rescuer_name);
}

bool is_player_wounded_and_alive(std::uint64_t pid)
{
    if (!wounded_player_ids.contains(pid))
        return false;
    if (pid == session.local_player_id())
        return local_life_state == PlayerLifeState::downed && Actor() && Actor()->g_Alive();
    std::uint16_t av_id = no_entity_id;
    if (session.is_host())
    {
        const auto it = host_peers.find(pid);
        if (it == host_peers.end())
            return true;
        if (it->second.dead)
            return false;
        av_id = it->second.avatar_id;
    }
    else
    {
        const auto it = remote_players.find(pid);
        if (it != remote_players.end())
            av_id = it->second.avatar_id;
    }
    if (av_id != no_entity_id && g_pGameLevel)
    {
        if (auto* avatar = smart_cast<CEntityAlive*>(Level().Objects.net_Find(av_id)))
            return avatar->g_Alive() != FALSE;
    }
    return true;
}

void trigger_local_squad_wipe_fatal()
{
    if (local_squad_wipe_fatal)
        return;
    const bool was_downed = (local_life_state == PlayerLifeState::downed);
    local_squad_wipe_fatal = true;
    local_life_state = PlayerLifeState::wiped;
    local_bleedout_ms = 0;
    local_respawn_ms = 0;
    local_finish_off_sent = false;
    wounded_player_ids.clear();
    respawning_player_ms.clear();
    if (was_downed)
        call_world_sync_player_wounded_changed(
            session.local_player_id(), false, static_cast<int>(WoundedExitReason::bleedout));
    call_life_world_sync_squad_wipe();
    if (auto* actor = Actor(); actor && !actor->AlreadyDie())
    {
        actor->SetfHealth(0.f);
        actor->KillEntity(actor->ID(), TRUE);
    }
}

void trigger_host_squad_wipe()
{
    if (!session.is_host())
        return;
    WoundedStateEvent ev;
    ev.sub = WoundedSub::squad_wipe;
    ev.target_id = session.local_player_id();
    session.send_wounded_state(ev);
    trigger_local_squad_wipe_fatal();
}

void host_emit_respawn_wait(std::uint64_t player_id)
{
    const auto target = resolve_host_respawn_target();
    const bool was_wounded = wounded_player_ids.erase(player_id) > 0;
    respawning_player_ms[player_id] = default_respawn_wait_ms;
    if (was_wounded)
        call_world_sync_player_wounded_changed(player_id, false, static_cast<int>(WoundedExitReason::bleedout));

    WoundedStateEvent ev;
    ev.sub = WoundedSub::respawn_wait;
    ev.target_id = player_id;
    ev.dest_kind = target.kind;
    ev.respawn_ms = default_respawn_wait_ms;
    session.send_wounded_state(ev);

    if (player_id == session.local_player_id())
    {
        local_life_state = PlayerLifeState::respawning;
        local_bleedout_ms = 0;
        local_respawn_ms = default_respawn_wait_ms;
        local_respawn_dest = target.kind;
        prepare_local_actor_incapacitated();
        call_life_world_sync_respawn_wait(default_respawn_wait_ms, target.kind);
    }
    else if (auto it = host_peers.find(player_id); it != host_peers.end())
    {
        it->second.dead = true;
        if (peer_avatar_online(it->second.avatar_id))
            apply_peer_avatar_death(it->second.avatar_id);
    }
}

void host_execute_player_respawn(std::uint64_t player_id)
{
    const auto target = resolve_host_respawn_target();
    wounded_player_ids.erase(player_id);
    respawning_player_ms.erase(player_id);

    WoundedStateEvent ev;
    ev.sub = WoundedSub::respawn_execute;
    ev.target_id = player_id;
    ev.dest_kind = target.kind;
    ev.gvid = target.gvid;
    ev.lvid = target.lvid;
    ev.pos = target.pos;
    ev.yaw = target.yaw;
    session.send_wounded_state(ev);

    if (player_id == session.local_player_id())
        apply_local_respawn_now(target.pos, target.yaw, target.kind, nullptr);
    else
    {
        respawn_peer_avatar_at(player_id, target.pos, target.lvid, target.gvid);
        if (const auto it = host_peers.find(player_id); it != host_peers.end())
        {
            if (auto* rec = host_peer_db.find_for_peer(player_id, it->second.nickname))
            {
                strip_peer_record_to_pistol(*rec);
                rec->level_name = current_level_name_str();
                rec->gvid = target.gvid;
                rec->lvid = target.lvid;
                rec->pos = target.pos;
                rec->yaw = target.yaw;
            }
        }
    }
}

void broadcast_squad_camp_sync(std::uint64_t target_peer_id = 0)
{
    if (!session.is_host() || !squad_camp.active || session.state() != LanSession::State::connected)
        return;
    WoundedStateEvent ev;
    ev.sub = WoundedSub::camp_sync;
    ev.actor_id = squad_camp.set_by;
    ev.campfire_id = squad_camp.campfire_id;
    ev.level_name = squad_camp.level_name;
    ev.gvid = squad_camp.gvid;
    ev.lvid = squad_camp.lvid;
    ev.pos = squad_camp.pos;
    ev.yaw = squad_camp.yaw;
    if (target_peer_id != 0)
        session.send_wounded_state_to(target_peer_id, ev);
    else
        session.send_wounded_state(ev);
}

bool apply_host_set_squad_camp(std::uint16_t campfire_id, std::uint64_t actor_id, float max_dist = 5.0f)
{
    if (!session.is_host() || !g_pGameLevel || !is_leasable_id(campfire_id))
        return false;
    auto* fire = smart_cast<CZoneCampfire*>(Level().Objects.net_Find(campfire_id));
    if (!fire || fire->getDestroy())
        return false;
    if (actor_id == session.local_player_id())
    {
        if (!Actor() || Actor()->Position().distance_to_sqr(fire->Position()) > max_dist * max_dist)
            return false;
    }
    else if (const auto it = host_peers.find(actor_id); it != host_peers.end())
    {
        auto* av = (it->second.avatar_id != no_entity_id) ? Level().Objects.net_Find(it->second.avatar_id) : nullptr;
        if (!av || av->Position().distance_to_sqr(fire->Position()) > max_dist * max_dist)
            return false;
    }
    else
    {
        return false;
    }

    Vec3 safe_pos{};
    u32 safe_lvid = 0;
    u32 safe_gvid = 0;
    float safe_yaw = 0.f;
    if (!find_safe_campfire_respawn_pos(*fire, safe_pos, safe_lvid, safe_gvid, safe_yaw))
        return false;

    squad_camp = SquadCampState{
        .active = true,
        .level_name = current_level_name_str(),
        .campfire_id = campfire_id,
        .lvid = safe_lvid,
        .gvid = safe_gvid,
        .pos = safe_pos,
        .yaw = safe_yaw,
        .set_by = actor_id,
    };
    save_squad_camp_to_mdata();
    broadcast_squad_camp_sync();
    call_life_world_sync_camp_updated(find_player_display_nick(actor_id), squad_camp.level_name);
    return true;
}

bool enter_local_downed()
{
    if (local_life_state != PlayerLifeState::alive || local_squad_wipe_fatal)
        return false;
    local_life_state = PlayerLifeState::downed;
    local_bleedout_ms = default_bleedout_ms;
    local_finish_off_sent = false;
    const std::uint64_t self_id = session.local_player_id();
    wounded_player_ids.insert(self_id);
    prepare_local_actor_incapacitated();
    call_world_sync_player_wounded_changed(self_id, true, 0);

    if (session.is_host())
    {
        const auto res = host_life_arbiter.enter_downed(self_id, default_bleedout_ms, active_squad_player_ids());
        if (res.squad_wiped)
        {
            trigger_host_squad_wipe();
            return true;
        }
        WoundedStateEvent ev;
        ev.sub = WoundedSub::enter;
        ev.target_id = self_id;
        ev.cause = WoundedCause::lethal_clamp;
        ev.bleedout_ms = default_bleedout_ms;
        session.send_wounded_state(ev);
    }
    else
    {
        WoundedStateEvent ev;
        ev.sub = WoundedSub::enter;
        ev.target_id = self_id;
        ev.cause = WoundedCause::lethal_clamp;
        ev.bleedout_ms = default_bleedout_ms;
        session.send_wounded_state(ev);
    }
    return true;
}

void request_local_finish_off()
{
    if (local_life_state != PlayerLifeState::downed || local_squad_wipe_fatal || local_finish_off_sent)
        return;
    local_finish_off_sent = true;
    const std::uint64_t self_id = session.local_player_id();
    if (session.is_host())
    {
        const auto res = host_life_arbiter.force_respawn_wait(
            self_id, default_respawn_wait_ms, active_squad_player_ids());
        if (res.squad_wiped)
            trigger_host_squad_wipe();
        else if (res.changed)
            host_emit_respawn_wait(self_id);
    }
    else
    {
        WoundedStateEvent ev;
        ev.sub = WoundedSub::finish_off;
        ev.target_id = self_id;
        session.send_wounded_state(ev);
    }
}

void tick_respawn_ui_timers(std::uint32_t dt_ms)
{
    if (local_life_state == PlayerLifeState::downed)
        local_bleedout_ms = dt_ms >= local_bleedout_ms ? 0u : (local_bleedout_ms - dt_ms);
    if (local_life_state == PlayerLifeState::respawning)
        local_respawn_ms = dt_ms >= local_respawn_ms ? 0u : (local_respawn_ms - dt_ms);
    for (auto& [pid, ms] : respawning_player_ms)
        ms = dt_ms >= ms ? 0u : (ms - dt_ms);
}

void tick_post_respawn_sync()
{
    if (post_respawn_sync_at_ms == 0 || Device.dwTimeGlobal < post_respawn_sync_at_ms)
        return;
    post_respawn_sync_at_ms = 0;
    if (session.state() != LanSession::State::connected ||
        local_life_state != PlayerLifeState::alive || !local_actor_ready())
        return;
    equip_local_pistol_if_holstered();
    send_local_player_seed();
    if (!session.is_host() && peer_live_sent)
    {
        if (auto prog = capture_guest_progress_with_rewards())
            if (session.send_peer_progress(*prog))
                last_sent_progress = *prog;
        if (auto inv = capture_local_peer_inventory())
            if (session.send_player_inventory(*inv))
                last_sent_inventory = std::move(*inv);
    }
}

const char* state_name(LanSession::State state)
{
    switch (state)
    {
    case LanSession::State::idle: return "idle";
    case LanSession::State::listening: return "listening";
    case LanSession::State::connecting: return "connecting";
    case LanSession::State::checking: return "checking";
    case LanSession::State::connected: return "connected";
    }
    return "idle";
}

const char* character_state_name(LanSession::CharacterState state)
{
    switch (state)
    {
    case LanSession::CharacterState::unavailable: return "unavailable";
    case LanSession::CharacterState::choosing: return "choosing";
    case LanSession::CharacterState::submitting: return "submitting";
    case LanSession::CharacterState::selected: return "selected";
    }
    return "unavailable";
}

std::optional<std::uint64_t> player_id()
{
    if (IReader* reader = FS.r_open("$app_data_root$", lan_id_file))
    {
        std::uint64_t id = 0;
        if (reader->length() == sizeof(id))
        {
            const auto* data = static_cast<const std::uint8_t*>(reader->pointer());
            WireReader wire({data, sizeof(id)});
            id = wire.u64();
        }
        FS.r_close(reader);
        if (id && id <= lan_id_mask)
            return id;
    }

    std::random_device random;
    std::uint64_t id = ((static_cast<std::uint64_t>(random()) << 32) | random()) & lan_id_mask;
    if (!id)
        id = 1;

    IWriter* writer = FS.w_open("$app_data_root$", lan_id_file);
    if (!writer)
        return std::nullopt;
    WireWriter wire;
    wire.u64(id);
    const auto bytes = std::move(wire).take();
    writer->w(bytes.data(), static_cast<u32>(bytes.size()));
    FS.w_close(writer);
    return id;
}

std::optional<std::uint64_t> active_player_id(bool use_steam)
{
    if ((use_steam || xrr_steam_enabled()) && steam_transport && steam_transport->steam_id() != 0)
        return steam_transport->steam_id();
    return player_id();
}

std::string load_local_nickname(bool host)
{
    if (!cached_nickname.empty() && valid_peer_nickname(cached_nickname))
        return cached_nickname;
    if (const char* env = std::getenv("XRAY_XRR_NICKNAME"); env && valid_peer_nickname(env))
    {
        cached_nickname = env;
        return cached_nickname;
    }
    if (IReader* reader = FS.r_open("$app_data_root$", nickname_file))
    {
        std::string loaded;
        if (reader->length() > 0 && reader->length() <= 63)
            loaded.assign(static_cast<const char*>(reader->pointer()), static_cast<std::size_t>(reader->length()));
        FS.r_close(reader);
        while (!loaded.empty() && (loaded.back() == '\n' || loaded.back() == '\r'))
            loaded.pop_back();
        if (valid_peer_nickname(loaded))
        {
            cached_nickname = loaded;
            return cached_nickname;
        }
    }
    if (steam_transport && valid_peer_nickname(steam_transport->persona_name()))
        return steam_transport->persona_name();
    return host ? "Host" : "Guest";
}

bool persist_local_nickname(std::string_view name)
{
    if (!valid_peer_nickname(name))
        return false;
    cached_nickname.assign(name);
    if (FS.path_exist("$app_data_root$"))
    {
        if (IWriter* writer = FS.w_open("$app_data_root$", nickname_file))
        {
            writer->w(name.data(), static_cast<u32>(name.size()));
            FS.w_close(writer);
        }
    }
    return true;
}

void log_status()
{
    const auto state = session.state();
    const auto error = session.error();
    if (state == logged_state && error == logged_error)
        return;
    logged_state = state;
    logged_error = error;
    if (!error.empty())
    {
        pending_ui_error_key = std::string(session.error_key());
        pending_ui_error_text = logged_error;
    }
    Msg("[xrRazom] LAN %s%s%s", state_name(state), error.empty() ? "" : ": ", logged_error.c_str());
    if (const auto& diff = session.mods_diff(); diff)
    {
        if (diff->kind == DiffKind::world_rejected)
            Msg("[xrRazom] Host world CRC: %08x", diff->world_crc);
        else
            Msg("[xrRazom] Received the host config manifest (%zu files)", diff->config_files.size());
    }
}

void log_character_status()
{
    const auto state = session.character_state();
    if (state == logged_character)
        return;
    logged_character = state;
    if (state == LanSession::CharacterState::selected)
    {
        if (!session.is_host())
        {
            if (const auto& confirmed = session.confirmed_character_choice(); confirmed && !confirmed->name.empty())
                persist_local_nickname(confirmed->name);
        }
        const auto faction = session.faction();
        Msg("[xrRazom] LAN character selected: %.*s", static_cast<int>(faction.size()), faction.data());
    }
}

const char* world_rows_status_name()
{
    switch (session.world_rows_state())
    {
    case LanSession::WorldRowsState::waiting: return "waiting";
    case LanSession::WorldRowsState::sending: return "sending";
    case LanSession::WorldRowsState::sent: return "sent";
    case LanSession::WorldRowsState::receiving: return "receiving";
    case LanSession::WorldRowsState::received: return received_world ? "verified" : "receiving";
    }
    return "waiting";
}

void reset_avatar_state()
{
    pending_npc.reset();
    active_npc.reset();
    npc_claims = {};
    refresh_guest_switch_view(std::span<const std::uint16_t>{});
    for (auto& [id, p] : host_peers)
        if (p.avatar_id != no_entity_id)
            despawn_peer_avatar(p.avatar_id);
    host_peers.clear();
    for (auto& [id, p] : remote_players)
        if (p.avatar_id != no_entity_id)
            despawn_peer_avatar(p.avatar_id);
    remote_players.clear();
    client_ready_sent = false;
    join_bulk_received = false;
    peer_live_sent = false;
    local_state_seq = 0;
    send_accum_ms = 0;
    last_sent_equipped.reset();
    local_death_sent = false;
    equipped_accum_ms = 0;
    last_sent_progress.reset();
    last_sent_inventory.reset();
    peer_persist_accum_ms = 0;
    returning_restore_wait_ms = 0;
    peer_restore_done = true;
    peer_inventory_restore_started = false;
    peer_progress_restored = false;
    reset_local_peer_inventory_restore();
}

void reset_join_state()
{
    new_character_save.reset();
    reset_avatar_state();
    current_roster.clear();
    local_chat_inbox.clear();
    host_world_tracking_active = false;
    host_env_sync_active = false;
    host_world_sync_active = false;
    reset_creature_sync();
    creature_destroy_deadline.reset();
    reset_fixture_sync();
    fixture_destroy_deadline.reset();
    reset_item_sync();
    host_trade_ledger.clear();
    host_money_ledger.clear();
    guest_debit_ledger.clear();
    guest_credit_ledger.clear();
    guest_reward_ledger.clear();
    host_task_run_seq.clear();
    reset_level_life_state();
    squad_camp = {};
    host_last_level_entry = {};
    combat_hit_dedupe.clear();
    combat_grenade_dedupe.clear();
    reset_npc_behavior_state();
    reset_stage6_state();
    reset_stage7_state();
    reset_stage8_state();
    guest_pending_sells.clear();
    item_destroy_deadline.reset();
    item_intent_retry_deadline.reset();
    reset_env_sync();
    weather_poll_accum_ms = 0;
    reset_world_sync();
    received_world.reset();
    pending_load_level.reset();
    pending_world_create.reset();
    await_cut_deadline.reset();
    await_create_deadline.reset();
    last_target_level.clear();
    peer_boot_active = false;
    peer_world_built = false;
    host_preserving_session = false;
    host_world_load_pending = false;
    peer_preserving_session = false;
    peer_awaiting_transition_boot = false;
    peer_start_dispatched = false;
    host_transition_barrier_active = false;
    host_transition_barrier_deadline.reset();
    peer_transition_barrier_active = false;
    peer_transition_barrier_deadline.reset();
    suppress_keypress_for_transition = false;
    if (pApp)
        pApp->ReleaseTransitionLoadScreen();
    last_host_saved_name.clear();
    lease_exhausted_warned = false;
    built_row_count = 0;
    logged_world = LanSession::WorldRowsState::waiting;
    release_host_leases(host_leases);
    if (!host_peer_db.empty())
        reserve_sleeping_peer_ids_active_server(host_peer_db);
    clear_peer_lease_pool(peer_leases);
    world_mdata_rotator.reset();
    creature_state_accum_ms = 0;
    creature_weapon_accum_ms = 0;
    creature_state_seq = 0;
}

void sync_world_join()
{
    if (session.is_host())
    {
        for (const auto dropped_id : session.take_disconnected_peers())
        {
            npc_claims.disconnect(dropped_id);
            host_trade_ledger.clear_peer(dropped_id);
            host_money_ledger.clear_peer(dropped_id);
            const bool was_respawning = host_life_arbiter.state_of(dropped_id) == PlayerLifeState::respawning;
            if (was_respawning)
            {
                if (const auto it = host_peers.find(dropped_id); it != host_peers.end())
                {
                    if (auto* rec = host_peer_db.find_for_peer(dropped_id, it->second.nickname))
                    {
                        const auto target = resolve_host_respawn_target();
                        strip_peer_record_to_pistol(*rec);
                        rec->level_name = current_level_name_str();
                        rec->gvid = target.gvid;
                        rec->lvid = target.lvid;
                        rec->pos = target.pos;
                        rec->yaw = target.yaw;
                    }
                }
            }
            stage6_sleep_votes.clear_peer(dropped_id);
            stage7_squads.on_peer_disconnected(dropped_id);
            if (stage8_corpse_drags.on_peer_disconnected(dropped_id))
                stage8_release_avatar_drag(dropped_id);
            stage7_map_marks.clear_focus(dropped_id);
            {
                MapMarkEvent focus_none;
                focus_none.op = MapMarkOp::focus;
                focus_none.focus = {dropped_id, PartyFocusKind::none, {}};
                session.send_map_mark(focus_none, dropped_id);
            }
            if (stage7_pings.remove(dropped_id))
            {
                remove_stage7_ping_spot(dropped_id);
                stage7_ping_arrows_dirty = true;
                PlayerTagEvent rm;
                rm.op = PlayerTagOp::remove;
                rm.owner = dropped_id;
                session.send_player_tag(rm, dropped_id);
            }
            stage7_focus_dirty = true;
            if (wounded_player_ids.erase(dropped_id) > 0)
                call_world_sync_player_wounded_changed(
                    dropped_id, false, static_cast<int>(WoundedExitReason::disconnected));
            respawning_player_ms.erase(dropped_id);
            combat_hit_dedupe.clear_sender(dropped_id);
            combat_grenade_dedupe.clear_sender(dropped_id);
            if (disguise_book.clear_peer(dropped_id))
                session.send_disguise_mirror({dropped_id, {}, false}, dropped_id);
            if (const auto it = host_peers.find(dropped_id); it != host_peers.end())
            {
                if (it->second.avatar_id != no_entity_id)
                    despawn_peer_avatar(it->second.avatar_id);
                host_peers.erase(it);
            }
            release_host_leases_for_peer(host_leases, dropped_id);
            clear_host_item_holds_for_peer(dropped_id);
            if (!host_peer_db.empty())
                reserve_sleeping_peer_ids_active_server(host_peer_db);
            voice_on_peer_left(dropped_id);
            Msg("[xrRazom] HOST: Peer id=%llu disconnected (remaining=%zu)",
                static_cast<unsigned long long>(dropped_id), session.connected_peer_count());
            if (session.connected_peer_count() > 0)
                broadcast_player_roster();
            if (session.connected_peer_count() > 0 && stage6_sleep_votes.ready_count() > 0)
                complete_host_sleep_if_ready(stage6_sleep_votes.check_consensus(active_sleep_voters()));
            const auto remaining_squad = active_squad_player_ids();
            const bool wiped = host_life_arbiter.on_peer_disconnected(dropped_id, remaining_squad) ||
                (remaining_squad.size() == 1 && local_life_state != PlayerLifeState::alive && !host_life_arbiter.is_wiped());
            if (wiped)
                trigger_host_squad_wipe();
        }
    }

    if (session.state() != LanSession::State::connected)
    {
        if (received_world || pending_load_level || pending_world_create || peer_boot_active || peer_world_built ||
            !host_peers.empty() || !remote_players.empty() || client_ready_sent || peer_live_sent ||
            host_world_tracking_active || logged_world != LanSession::WorldRowsState::waiting)
            reset_join_state();
        return;
    }

    pump_incoming_chats();

    if (auto reset_kind = session.take_session_reset())
    {
        Msg("[xrRazom] GUEST: SESSION_RESET received (kind=%u)", u32(*reset_kind));
        received_world.reset();
        pending_load_level.reset();
        pending_world_create.reset();
        await_cut_deadline.reset();
        await_create_deadline.reset();
        peer_boot_active = false;
        peer_world_built = false;
        peer_start_dispatched = false;
        built_row_count = 0;
        reset_avatar_state();
        reset_level_life_state();
        peer_preserving_session = true;
        peer_awaiting_transition_boot = true;
        peer_transition_barrier_active = true;
        peer_transition_barrier_deadline = std::chrono::steady_clock::now() + transition_barrier_timeout;
        suppress_keypress_for_transition = true;
        if (g_pGameLevel && !Engine.Event.Peek("KERNEL:disconnect"))
            Engine.Event.Defer("KERNEL:disconnect");
    }

    if (auto load_level = session.take_load_level())
    {
        Msg("[xrRazom] LOAD_LEVEL received: %s (gvid=%u, lvid=%u)",
            load_level->level_name.c_str(), load_level->gvid, load_level->lvid);
        last_target_level = load_level->level_name;
        if (pApp && !load_level->level_name.empty())
            pApp->SetTransitionLevelLogo(load_level->level_name.c_str());
        pending_load_level = std::move(*load_level);
        peer_boot_active = true;
        peer_world_built = false;
        peer_start_dispatched = false;
        built_row_count = 0;
        ++join_generation;
        if (!session.is_host() && g_pGameLevel && !Engine.Event.Peek("KERNEL:disconnect"))
        {
            peer_preserving_session = true;
            peer_awaiting_transition_boot = true;
            Engine.Event.Defer("KERNEL:disconnect");
        }
    }
    if (auto packed = session.take_world_rows())
    {
        auto snapshot = unpack_world_rows(*packed);
        if (!snapshot)
        {
            session.fail_world_rows(snapshot.error());
            return;
        }
        Msg("[xrRazom] WORLD_ROWS verified: %u rows, %zu bytes, CRC %08x",
            snapshot->row_count, snapshot->raw.size(), snapshot->crc);
        received_world = std::move(*snapshot);
    }
    if (auto create = session.take_world_create())
    {
        Msg("[xrRazom] WORLD_CREATE received: %zu leased IDs, faction=%s",
            create->lease_ids.size(), create->faction.c_str());
        pending_world_create = std::move(*create);
    }
    if (auto grant = session.take_lease_grant())
        apply_peer_lease_grant_or_stash(peer_leases, *grant);
    for (const auto& refill : session.take_lease_refills())
    {
        const auto ids = grant_host_lease_refill(host_leases, refill.claimed_player_id, refill.wanted);
        if (!ids.empty())
            session.send_lease_grant_to(refill.claimed_player_id, ids);
    }

    if (!session.is_host() && peer_awaiting_transition_boot && peer_boot_active &&
        pending_load_level && received_world && pending_world_create &&
        !g_pGameLevel && !Engine.Event.Peek("KERNEL:disconnect") &&
        !Engine.Event.Peek("KERNEL:start") && !peer_start_dispatched)
    {
        peer_start_dispatched = true;
        if (Device.Paused())
            Device.Pause(FALSE, TRUE, TRUE, "xrr_transition_boot");
        Msg("[xrRazom] GUEST: Auto-booting transition level %s", pending_load_level->level_name.c_str());
        Console->Execute("start server(all/single/alife/new) client(localhost)");
    }

    const auto world_state = session.world_rows_state();
    if (world_state == LanSession::WorldRowsState::sent && logged_world != world_state)
        Msg("[xrRazom] WORLD_ROWS sent");
    logged_world = world_state;

    if (!session.is_host() || host_world_load_pending || !world_rows_capture_ready())
        return;

    for (const auto& snap : session.connected_peers())
    {
        auto& peer = host_peers[snap.peer_id];
        peer.peer_id = snap.peer_id;
        if (!snap.nickname.empty())
            peer.nickname = snap.nickname;
        if (!snap.faction.empty() && !peer.saw_client_ready)
            peer.faction = snap.faction;

        if (snap.character_state != LanSession::CharacterState::selected ||
            snap.world_rows_state != LanSession::WorldRowsState::waiting)
            continue;

        const PeerRecord* returning_rec = snap.returning_peer
            ? host_peer_db.find_for_peer(snap.peer_id, snap.nickname)
            : nullptr;
        const bool reset_tracking = !host_world_tracking_active;
        auto captured = capture_world_join(host_leases, snap.peer_id, snap.faction, returning_rec, reset_tracking);
        if (!captured)
        {
            if (reset_tracking)
            {
                reset_fixture_sync();
                reset_item_sync();
            }
            Msg("![xrRazom] HOST: Failed world join capture for peer %llu: %s",
                static_cast<unsigned long long>(snap.peer_id), captured.error());
            continue;
        }
        Msg("[xrRazom] WORLD_ROWS captured for peer=%llu (%s): %u bytes, %zu compressed, CRC %08x (reset=%d)",
            static_cast<unsigned long long>(snap.peer_id), snap.nickname.c_str(),
            captured->rows.raw_size, captured->rows.packed.size(), captured->rows.raw_crc, int(reset_tracking));
        if (!session.send_world_join_to(snap.peer_id, captured->target, std::move(captured->rows), captured->create))
        {
            if (reset_tracking)
            {
                reset_fixture_sync();
                reset_item_sync();
            }
            release_host_leases_for_peer(host_leases, snap.peer_id);
            Msg("![xrRazom] HOST: Cannot start sending world join bundle to peer %llu",
                static_cast<unsigned long long>(snap.peer_id));
            continue;
        }
        host_world_tracking_active = true;
        peer.join_sent = true;
        host_preserving_session = false;
    }
}

bool tick_world_fixtures()
{
    if (session.is_host())
    {
        if (!host_world_tracking_active)
            return true;
        const auto deltas = take_host_fixture_deltas();
        if (!deltas)
        {
            session.fail_world_fixtures(deltas.error());
            return false;
        }
        for (const auto& delta : *deltas)
            session.send_fixture_delta(delta);
        return true;
    }

    if (!peer_world_built)
        return true;
    constexpr auto destroy_timeout = std::chrono::seconds(5);
    for (int i = 0; i < 16; ++i)
    {
        const auto* queued_delta = session.next_fixture_delta();
        if (!queued_delta)
            break;
        // ALife registration callbacks can close the session from Lua.
        const auto delta = *queued_delta;
        const auto applied = apply_peer_fixture_delta(delta, peer_leases);
        if (session.state() != LanSession::State::connected)
            return false;
        if (!applied)
        {
            Msg("![xrRazom] Fixture id=%u: %s", u32(delta.id), applied.error());
            session.fail_world_fixtures(applied.error());
            return false;
        }
        if (!*applied)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!fixture_destroy_deadline)
                fixture_destroy_deadline = now + destroy_timeout;
            if (now < *fixture_destroy_deadline)
                return true;
            Msg("![xrRazom] Skipped world fixture id=%u: previous object is still registered on the client", u32(delta.id));
        }
        fixture_destroy_deadline.reset();
        session.pop_fixture_delta();
    }
    return true;
}

bool send_host_item_event(const HostItemEvent& ev)
{
    if (const auto* spawn = std::get_if<ItemSpawn>(&ev))
        return session.send_item_spawn(*spawn);
    if (const auto* move = std::get_if<ItemMove>(&ev))
        return session.send_item_move(*move);
    if (const auto* remove = std::get_if<ItemRemove>(&ev))
        return session.send_item_remove(*remove);
    if (const auto* state = std::get_if<ItemState>(&ev))
        return session.send_item_state(*state);
    return false;
}

bool send_info_portion_event(const InfoPortionEvent& ev)
{
    if (const auto* batch = std::get_if<InfoPortionBatch>(&ev))
        return session.send_info_portions(*batch);
    if (const auto* disable = std::get_if<InfoPortionDisable>(&ev))
        return session.send_info_portion_disable(*disable);
    return false;
}

bool send_task_sync_event(const TaskSyncEvent& ev)
{
    if (const auto* bulk = std::get_if<JoinTaskBulk>(&ev))
        return session.send_join_task_bulk(*bulk);
    if (const auto* update = std::get_if<TaskUpdate>(&ev))
        return session.send_task_update(*update);
    if (const auto* forced = std::get_if<ForcedTaskEvent>(&ev))
        return session.send_forced_task(*forced);
    return false;
}

bool tick_item_sync()
{
    constexpr auto retry_timeout = std::chrono::seconds(5);
    if (session.is_host())
    {
        if (!host_world_tracking_active)
            return true;
        tick_pending_item_states();
        tick_host_item_holds(host_leases);
        for (int i = 0; i < 16; ++i)
        {
            const auto* queued_intent = session.next_peer_item_intent();
            if (!queued_intent)
                break;
            const std::uint64_t sender_id = queued_intent->peer_id;
            const auto intent = queued_intent->value;
            if (intent.op == ItemIntentOp::peer_give && intent.gift)
            {
                const auto sender_it = host_peers.find(sender_id);
                const std::string sender_nick = sender_it != host_peers.end() ? sender_it->second.nickname : std::string{};
                PeerGiftData gift = *intent.gift;
                gift.sender_nick = sender_nick;
                if (gift.target_player_id == session.local_player_id())
                {
                    if (spawn_peer_gift_into_actor(gift, nullptr))
                        call_world_sync_peer_gift_received(gift.sender_nick, gift.section);
                }
                else if (const auto target_it = host_peers.find(gift.target_player_id);
                         target_it != host_peers.end() && target_it->second.saw_peer_live)
                {
                    const std::uint64_t target_id = gift.target_player_id;
                    session.send_item_intent_to(target_id, {
                        ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0, 0, std::move(gift)});
                }
                else
                {
                    gift.sender_nick.clear();
                    session.send_item_intent_to(sender_id, {
                        ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0, 0, std::move(gift)});
                }
                session.pop_item_intent();
                continue;
            }
            std::vector<HostItemEvent> replies;
            const bool is_trade = intent.op == ItemIntentOp::buy ||
                intent.op == ItemIntentOp::sell || intent.op == ItemIntentOp::gift;
            bool done = true;
            if (is_trade)
            {
                if (const auto cached = host_trade_ledger.find(sender_id, intent.request_id))
                {
                    if (!cached->accepted)
                        replies.emplace_back(ItemRemove{intent.item_id, cached->reject_cause});
                    session.send_money_transfer_to(sender_id, {
                        intent.request_id, sender_id, cached->price,
                        MoneyTransferKind::transfer_result, cached->accepted});
                }
                else if (!npc_claims.holds_npc(sender_id, intent.container_id))
                {
                    const TradeOutcome denied{false, 0, ItemRemoveCause::denied};
                    host_trade_ledger.record(sender_id, intent.request_id, denied);
                    replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
                    session.send_money_transfer_to(sender_id, {
                        intent.request_id, sender_id, 0, MoneyTransferKind::transfer_result, false});
                }
                else
                {
                    const auto peer_it = host_peers.find(sender_id);
                    const std::string nick = peer_it != host_peers.end() ? peer_it->second.nickname : std::string{};
                    PeerRecord* rec = host_peer_db.find_for_peer(sender_id, nick);
                    const std::uint32_t peer_money = (rec && rec->progress.money > 0)
                        ? static_cast<std::uint32_t>(rec->progress.money) : 0u;
                    TradeOutcome outcome;
                    done = apply_host_trade_intent(intent, host_leases, sender_id, peer_money, outcome, replies);
                    if (done)
                    {
                        host_trade_ledger.record(sender_id, intent.request_id, outcome);
                        if (outcome.accepted && outcome.price > 0)
                        {
                            const bool is_buy = intent.op == ItemIntentOp::buy;
                            if (rec)
                            {
                                const std::uint32_t updated = is_buy
                                    ? clamp_money_sub(peer_money, outcome.price)
                                    : clamp_money_add(peer_money, outcome.price);
                                rec->progress.money = static_cast<std::int32_t>(updated);
                            }
                            session.send_money_transfer_to(sender_id, {
                                intent.request_id, sender_id, outcome.price,
                                is_buy ? MoneyTransferKind::trade_debit : MoneyTransferKind::trade_credit,
                                false});
                        }
                        session.send_money_transfer_to(sender_id, {
                            intent.request_id, sender_id, outcome.price,
                            MoneyTransferKind::transfer_result, outcome.accepted});
                    }
                }
            }
            else
            {
                done = apply_host_item_intent(intent, host_leases, sender_id, replies);
            }
            if (!done)
            {
                const auto now = std::chrono::steady_clock::now();
                if (!item_intent_retry_deadline)
                    item_intent_retry_deadline = now + retry_timeout;
                if (now < *item_intent_retry_deadline)
                    break;
                Msg("![xrRazom] Skipped item intent op=%u id=%u: previous object is still registered on the host",
                    u32(intent.op), u32(intent.item_id));
                replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
            }
            item_intent_retry_deadline.reset();
            for (const auto& reply : replies)
            {
                if (const auto* move = std::get_if<ItemMove>(&reply);
                    move && move->target == ItemMoveTarget::to_peer_actor)
                {
                    session.send_item_move_to(sender_id, *move);
                    session.send_item_remove({move->item_id, ItemRemoveCause::taken}, sender_id);
                }
                else if (const auto* remove = std::get_if<ItemRemove>(&reply);
                         remove && remove->cause == ItemRemoveCause::denied)
                {
                    session.send_item_remove_to(sender_id, *remove);
                }
                else if (const auto* spawn = std::get_if<ItemSpawn>(&reply); is_trade && spawn)
                {
                    session.send_item_spawn(*spawn, sender_id);
                }
                else
                {
                    send_host_item_event(reply);
                }
            }
            session.pop_item_intent();
        }
        for (const auto& ev : take_host_item_events())
            send_host_item_event(ev);
        for (const auto& [sender_id, req] : session.take_container_opens())
        {
            std::uint32_t money = 0;
            std::uint8_t flags = 0;
            if (req.kind == ContainerKind::npc && !npc_claims.holds_npc(sender_id, req.id))
                flags = container_ready_denied;
            else
                inspect_host_container(req.kind, req.id, money, flags);
            session.send_container_ready_to(sender_id, {req.kind, flags, req.id, money, {}});
        }
        for (const auto& [sender_id, xfer] : session.take_money_transfers())
        {
            if (const auto cached = host_money_ledger.find(sender_id, xfer.request_id))
            {
                session.send_money_transfer_to(sender_id, {
                    xfer.request_id, xfer.target_player_id, cached->amount,
                    MoneyTransferKind::transfer_result, cached->accepted});
                continue;
            }
            const auto sender_it = host_peers.find(sender_id);
            const std::string sender_nick = sender_it != host_peers.end() ? sender_it->second.nickname : std::string{};
            PeerRecord* sender_rec = host_peer_db.find_for_peer(sender_id, sender_nick);
            const std::uint32_t sender_money = (sender_rec && sender_rec->progress.money > 0)
                ? static_cast<std::uint32_t>(sender_rec->progress.money) : 0u;
            const bool to_host = xfer.target_player_id == session.local_player_id();
            const bool to_peer = xfer.target_player_id != sender_id && host_peers.contains(xfer.target_player_id);
            bool accepted = false;
            if (sender_rec && (to_host || to_peer) && xfer.amount > 0 && sender_money >= xfer.amount)
            {
                sender_rec->progress.money = static_cast<std::int32_t>(clamp_money_sub(sender_money, xfer.amount));
                if (to_host)
                {
                    if (auto* actor = Actor())
                        actor->set_money(clamp_money_add(actor->get_money(), xfer.amount), true);
                }
                else
                {
                    const auto target_it = host_peers.find(xfer.target_player_id);
                    const std::string target_nick = target_it != host_peers.end() ? target_it->second.nickname : std::string{};
                    // A credit parked before CLIENT_READY must not also be in the restore snapshot.
                    if (auto* target_rec = host_peer_db.find_for_peer(xfer.target_player_id, target_nick);
                        target_rec && target_it != host_peers.end() && target_it->second.saw_client_ready)
                    {
                        const std::uint32_t t_money = target_rec->progress.money > 0
                            ? static_cast<std::uint32_t>(target_rec->progress.money) : 0u;
                        target_rec->progress.money = static_cast<std::int32_t>(clamp_money_add(t_money, xfer.amount));
                    }
                    session.send_money_transfer_to(xfer.target_player_id, {
                        xfer.request_id, xfer.target_player_id, xfer.amount,
                        MoneyTransferKind::trade_credit, false});
                }
                session.send_money_transfer_to(sender_id, {
                    xfer.request_id, xfer.target_player_id, xfer.amount,
                    MoneyTransferKind::trade_debit, false});
                accepted = true;
            }
            host_money_ledger.record(sender_id, xfer.request_id, {accepted, xfer.amount});
            session.send_money_transfer_to(sender_id, {
                xfer.request_id, xfer.target_player_id, xfer.amount,
                MoneyTransferKind::transfer_result, accepted});
        }
        for (const auto& [sender_id, req] : session.take_quest_list_requests())
        {
            if (!npc_claims.holds_npc(sender_id, req.npc_id))
                continue;
            session.send_quest_list_response_to(sender_id, capture_host_quest_list(req.npc_id));
        }
        for (const auto& [sender_id, req] : session.take_quest_accepts())
        {
            if (!npc_claims.holds_npc(sender_id, req.npc_id))
                continue;
            apply_host_quest_accept(req.npc_id, req.task_id);
        }
        for (const auto& [sender_id, req] : session.take_quest_skips())
        {
            if (!npc_claims.holds_npc(sender_id, req.npc_id))
                continue;
            apply_host_quest_skip(req.npc_id, req.task_id);
        }
        return true;
    }

    if (!peer_world_built)
        return true;
    tick_pending_item_states();
    for (int i = 0; i < 16; ++i)
    {
        const auto* queued_event = session.next_item_event();
        if (!queued_event)
            break;
        const auto ev = *queued_event;
        const bool applied = apply_peer_item_event(ev, peer_leases);
        if (session.state() != LanSession::State::connected)
            return false;
        if (!applied)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!item_destroy_deadline)
                item_destroy_deadline = now + retry_timeout;
            if (now < *item_destroy_deadline)
                break;
            Msg("![xrRazom] Skipped item event: previous object is still registered on the client");
        }
        item_destroy_deadline.reset();
        session.pop_item_event();
    }
    if (peer_live_sent)
    {
        for (const auto& gift_intent : session.take_peer_gifts())
        {
            if (gift_intent.gift && spawn_peer_gift_into_actor(*gift_intent.gift, &peer_leases))
                call_world_sync_peer_gift_received(gift_intent.gift->sender_nick, gift_intent.gift->section);
        }
        for (const auto& intent : take_guest_item_intents())
        {
            if (!session.send_item_intent(intent))
            {
                session.fail_item_sync("Cannot send xrRazom ITEM_INTENT");
                return false;
            }
        }
        for (const auto& ready : session.take_container_readies())
        {
            if (ready.flags & container_ready_denied)
                Msg("![xrRazom] GUEST: CONTAINER_READY denied id=%u kind=%u", u32(ready.id), u32(ready.kind));
            else if (ready.kind == ContainerKind::npc)
            {
                if (auto* npc = smart_cast<CInventoryOwner*>(Level().Objects.net_Find(ready.id)))
                    npc->set_money(ready.money, false);
            }
        }
        for (const auto& [from, xfer] : session.take_money_transfers())
        {
            if (xfer.kind == MoneyTransferKind::transfer_result)
            {
                if (const auto it = guest_pending_sells.find(xfer.request_id); it != guest_pending_sells.end())
                {
                    const auto pending = it->second;
                    guest_pending_sells.erase(it);
                    if (xfer.accepted)
                        move_guest_sold_item_to_npc(pending.item_id, pending.npc_id);
                    else
                        show_guest_rule_denied("ui_xrr_npc_busy");
                }
                continue;
            }
            if (xfer.kind != MoneyTransferKind::trade_debit && xfer.kind != MoneyTransferKind::trade_credit)
                continue;
            auto& ledger = xfer.kind == MoneyTransferKind::trade_debit
                ? guest_debit_ledger : guest_credit_ledger;
            if (ledger.find(from, xfer.request_id))
                continue;
            ledger.record(from, xfer.request_id, {true, xfer.amount});
            if (auto* actor = Actor())
            {
                const std::uint32_t updated = xfer.kind == MoneyTransferKind::trade_debit
                    ? clamp_money_sub(actor->get_money(), xfer.amount)
                    : clamp_money_add(actor->get_money(), xfer.amount);
                actor->set_money(updated, true);
            }
        }
        for (const auto& rsp : session.take_quest_list_responses())
            apply_guest_quest_list(rsp);
        for (const auto& reward : session.take_quest_rewards())
        {
            if (!guest_reward_ledger.claim(reward.task_id, reward.run_id, reward.part_index))
                continue;
            Msg("[xrRazom] GUEST: Applied QUEST_REWARD '%s' run=%u part=%u money=%d items=%zu",
                reward.task_id.c_str(), reward.run_id, u32(reward.part_index),
                reward.money, reward.items.size());
            apply_guest_quest_reward(reward);
        }
    }
    return true;
}

bool tick_creature_sync()
{
    if (session.is_host())
    {
        if (!any_host_peer_ready())
            return true;
        constexpr std::size_t seed_edges_per_frame = 4;
        for (auto& [pid, peer] : host_peers)
        {
            if (!peer.saw_client_ready || peer.join_bulk_sent)
                continue;
            for (std::size_t i = 0; i < seed_edges_per_frame && !peer.creature_seed_queue.empty(); ++i)
            {
                const std::uint16_t cid = peer.creature_seed_queue.front();
                peer.creature_seed_queue.pop_front();
                const auto edge = capture_host_creature_seed_edge(cid);
                if (!edge)
                {
                    Msg("![xrRazom] HOST: Failed creature seed id=%u for peer %llu: %s",
                        u32(cid), static_cast<unsigned long long>(pid), edge.error());
                    continue;
                }
                if (*edge)
                    session.send_creature_edge_to(pid, **edge);
            }
            if (peer.creature_seed_queue.empty())
            {
                if (session.send_join_bulk_complete_to(pid))
                    peer.join_bulk_sent = true;
            }
        }
        const auto edges = take_host_creature_edges();
        if (!edges)
        {
            session.fail_creature_sync(edges.error());
            return false;
        }
        for (const auto& edge : *edges)
        {
            if (edge.kind == CreatureEdgeKind::died || edge.kind == CreatureEdgeKind::offline ||
                edge.kind == CreatureEdgeKind::release)
                release_host_tele_for_caster(edge.id);
            for (const auto& [pid, peer] : host_peers)
                if (peer.join_bulk_sent)
                    session.send_creature_edge_to(pid, edge);
        }
        return true;
    }

    if (!client_ready_sent)
        return true;
    constexpr auto destroy_timeout = std::chrono::seconds(5);
    for (int i = 0; i < 4; ++i)
    {
        const auto* queued_edge = session.next_creature_edge();
        if (!queued_edge)
            break;
        const auto edge = *queued_edge;
        const auto applied = apply_peer_creature_edge(edge, peer_leases);
        if (session.state() != LanSession::State::connected)
            return false;
        if (!applied)
        {
            Msg("![xrRazom] Creature id=%u: %s", u32(edge.id), applied.error());
            session.fail_creature_sync(applied.error());
            return false;
        }
        if (!*applied)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!creature_destroy_deadline)
                creature_destroy_deadline = now + destroy_timeout;
            if (now < *creature_destroy_deadline)
                return true;
            Msg("![xrRazom] Skipped passive creature id=%u: previous object is still registered on the client", u32(edge.id));
        }
        creature_destroy_deadline.reset();
        session.pop_creature_edge();
    }
    return true;
}

void clear_steam_overlay_input_state()
{
    last_steam_overlay_active = false;
    last_steam_overlay_enabled = false;
    if (pInput)
        pInput->set_steam_overlay_active(false);
}

std::string active_steam_connect_string()
{
    if (!steam_transport || session.state() == LanSession::State::idle || !session.is_p2p_session())
        return {};
    if (session.is_host())
        return "+connect " + std::to_string(steam_transport->steam_id());
    if (active_steam_host_id != 0)
        return "+connect " + std::to_string(active_steam_host_id);
    return {};
}

void update_steam_presence()
{
    if (!steam_transport || session.state() == LanSession::State::idle || !session.is_p2p_session())
        return;
    const std::size_t party_size = session.is_host()
        ? (1u + session.connected_peer_count())
        : std::max<std::size_t>(2u, current_roster.size());
    last_presence_party_size = party_size;
    const std::string connect_str = active_steam_connect_string();
    const std::uint64_t group_id = session.is_host() ? steam_transport->steam_id() : active_steam_host_id;
    steam_transport->set_rich_presence(
        "status",
        session.is_host() ? "Hosting xrRazom co-op" : "Playing xrRazom co-op");
    if (!connect_str.empty())
        steam_transport->set_rich_presence("connect", connect_str);
    if (group_id != 0)
        steam_transport->set_rich_presence("steam_player_group", std::to_string(group_id));
    steam_transport->set_rich_presence("steam_player_group_size", std::to_string(party_size));
}

void sync_runtime_settings()
{
    session.set_max_peers(static_cast<std::size_t>(std::clamp(xrr_max_players() - 1, 1, static_cast<int>(max_lan_peers))));
    session.set_local_rules({
        xrr_allow_save_load(),
        xrr_allow_level_change(),
        xrr_friendly_fire_enabled(),
        xrr_voice_radio_enabled(),
        xrr_voice_interference_enabled(),
        static_cast<std::uint8_t>(std::clamp(xrr_voice_range(), int(voice_min_range), int(voice_max_range))),
    });

    if (!xrr_online_enabled())
    {
        if (session.state() != LanSession::State::idle)
            close_lan();
        if (steam_transport)
        {
            clear_steam_overlay_input_state();
            session.attach_external_transport(nullptr);
            steam_transport.reset();
            Msg("[xrRazom] Online disabled: Steam runtime shut down");
        }
        steam_attempted = false;
        steam_init_error.clear();
        pending_steam_join.reset();
        pending_cli_lobby_join.reset();
        active_steam_host_id = 0;
        last_presence_party_size = 0;
        return;
    }

    if (xrr_steam_enabled())
    {
        if (!steam_transport && !steam_attempted)
        {
            steam_attempted = true;
            steam_init_error.clear();
            steam_transport = create_steam_transport(steam_cop_app_id, steam_init_error);
            if (steam_transport)
            {
                session.attach_external_transport(steam_transport.get());
                Msg("[xrRazom] Steam runtime ready (AppID %u, steam64=%llu, persona='%s', overlay_enabled=%d)",
                    steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()),
                    steam_transport->persona_name().c_str(), int(steam_transport->is_overlay_enabled()));
            }
            else
            {
                session.attach_external_transport(nullptr);
                Msg("![xrRazom] Steam runtime unavailable (falling back to LAN): %s",
                    steam_init_error.c_str());
            }
        }
    }
    else
    {
        if (steam_transport)
        {
            if (session.state() != LanSession::State::idle &&
                session.active_transport_mode() == TransportMode::steam)
                close_lan();
            clear_steam_overlay_input_state();
            session.attach_external_transport(nullptr);
            steam_transport.reset();
            Msg("[xrRazom] Steam runtime shut down (LAN mode)");
        }
        steam_attempted = false;
        steam_init_error.clear();
        pending_cli_lobby_join.reset();
        active_steam_host_id = 0;
        last_presence_party_size = 0;
    }
}

void on_settings_changed()
{
    sync_runtime_settings();
}

std::string validate_host_peer_character(
    std::uint64_t player_id, std::string_view /*current_nick*/,
    const ShowStartInfo& start, const PeerCharacterChoice& choice)
{
    if (!choice.name.empty())
    {
        if (const auto* rec = host_peer_db.find(choice.name); rec && rec->last_player_id != player_id)
            return "ui_xrr_err_duplicate_nickname";
    }

    int top = 0;
    if (lua_State* L = push_xrr_world_mdata_fn("validate_peer_character_choice", top))
    {
        lua_pushlstring(L, start.faction.data(), start.faction.size());
        lua_pushinteger(L, static_cast<lua_Integer>(start.economy));
        lua_pushinteger(L, static_cast<lua_Integer>(choice.money));
        lua_createtable(L, static_cast<int>(choice.loadout.size()), 0);
        int idx = 1;
        for (const auto& sec : choice.loadout)
        {
            lua_pushlstring(L, sec.data(), sec.size());
            lua_rawseti(L, -2, idx++);
        }
        std::string err_key;
        if (lua_pcall(L, 4, 2, 0) != 0)
        {
            Msg("![xrRazom] xrr_world_mdata.validate_peer_character_choice error: %s", lua_tostring(L, -1));
        }
        else if (!lua_toboolean(L, -2))
        {
            if (lua_isstring(L, -1))
            {
                std::size_t len = 0;
                if (const char* s = lua_tolstring(L, -1, &len); s && len > 0)
                    err_key.assign(s, len);
            }
            if (err_key.empty())
                err_key = "ui_xrr_lan_character_invalid_loadout";
        }
        lua_settop(L, top);
        if (!err_key.empty())
            return err_key;
    }
    return {};
}

void install_returning_peer_lookup(bool host)
{
    if (host)
    {
        session.set_returning_peer_lookup([](std::uint64_t peer_id, std::string_view peer_nick) -> std::optional<std::string>
        {
            if (const auto* rec = host_peer_db.find_for_peer(peer_id, peer_nick); rec && !rec->faction.empty())
                return rec->faction;
            return std::nullopt;
        });
        session.set_show_start_provider([]() -> ShowStartInfo
        {
            return capture_host_show_start_info();
        });
        session.set_character_validator([](std::uint64_t peer_id, std::string_view current_nick,
                                             const ShowStartInfo& start, const PeerCharacterChoice& choice) -> std::string
        {
            return validate_host_peer_character(peer_id, current_nick, start, choice);
        });
    }
    else
    {
        session.set_returning_peer_lookup(nullptr);
        session.set_show_start_provider(nullptr);
        session.set_character_validator(nullptr);
    }
}

std::string set_ui_error(std::string_view key, std::string text)
{
    pending_ui_error_key.assign(key);
    pending_ui_error_text = std::move(text);
    return pending_ui_error_text;
}

LanSession::JoinMode join_mode()
{
    return g_pGameLevel ? LanSession::JoinMode::join_trial : LanSession::JoinMode::from_menu;
}

std::string start_lan(bool host, std::string_view address)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    if (session.state() != LanSession::State::idle)
        return "Close the current xrRazom session first";
    if (!pSettings || !pGameIni || !FS.path_exist("$app_data_root$"))
        return "xrRazom needs a mounted Anomaly profile and game data";
    const auto id = active_player_id(false);
    if (!id)
        return "Cannot save the xrRazom LAN ID in appdata";
    const auto nick = load_local_nickname(host);
    const auto hello = make_content_hello(*pSettings, *pGameIni, *id, nick);
    if (!hello)
        return hello.error();

    install_returning_peer_lookup(host);

    if (host ? !session.host(address, *hello) : !session.join(address, *hello, join_mode()))
        return set_ui_error(session.error_key(), std::string(session.error()));
    pending_ui_error_key.clear();
    pending_ui_error_text.clear();
    log_status();
    return {};
}

std::string start_steam(bool host, std::uint64_t host_steam64)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    if (session.state() != LanSession::State::idle)
        return "Close the current xrRazom session first";
    if (!pSettings || !pGameIni || !FS.path_exist("$app_data_root$"))
        return "xrRazom needs a mounted Anomaly profile and game data";
    if (!steam_transport && xrr_steam_enabled())
    {
        steam_attempted = false;
        sync_runtime_settings();
    }
    if (!steam_transport || !steam_transport->has_p2p())
        return set_ui_error("ui_xrr_err_steam_unavailable",
            steam_init_error.empty() ? "Steam P2P transport is unavailable" : steam_init_error);

    const auto id = active_player_id(true);
    if (!id)
        return "Cannot obtain player ID for Steam session";
    const auto nick = load_local_nickname(host);
    const auto hello = make_content_hello(*pSettings, *pGameIni, *id, nick);
    if (!hello)
        return hello.error();

    install_returning_peer_lookup(host);

    if (host ? !session.host_steam(*hello, 0) : !session.join_steam(host_steam64, *hello, 0, join_mode()))
        return set_ui_error(session.error_key(), std::string(session.error()));
    if (host)
    {
        active_steam_host_id = steam_transport->steam_id();
        const bool lobby_ok = steam_transport->create_lobby(xrr_max_players());
        update_steam_presence();
        Msg("[xrRazom] Steam P2P host started (AppID %u, steam64=%llu, lobby_req=%d)",
            steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()), int(lobby_ok));
    }
    else
    {
        active_steam_host_id = host_steam64;
        update_steam_presence();
        Msg("[xrRazom] Steam P2P join started -> host=%llu",
            static_cast<unsigned long long>(host_steam64));
    }
    pending_ui_error_key.clear();
    pending_ui_error_text.clear();
    log_status();
    return {};
}

std::string start_host_auto(int port, const char*& out_mode)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
    {
        out_mode = "offline";
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    }
    if (xrr_steam_enabled() && xrr_host_steam_enabled() && steam_transport && steam_transport->has_p2p())
    {
        const auto err = start_steam(true, 0);
        out_mode = err.empty() ? "steam" : "none";
        return err;
    }
    if (xrr_steam_enabled() && xrr_host_steam_enabled() && !steam_transport)
        Msg("![xrRazom] Steam host requested but unavailable; falling back to LAN port %d", port);
    const auto err = start_lan(true, "0.0.0.0:" + std::to_string(port));
    out_mode = err.empty() ? "lan" : "none";
    return err;
}

std::string start_join_auto(std::string_view target)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    if (const auto steam64 = parse_steam_connect_arg(target))
        return start_steam(false, *steam64);
    return start_lan(false, target);
}

void report_start(const std::string& error)
{
    if (error.empty())
        return;
    if (error != session.error())
        Msg("![xrRazom] %s", error.c_str());
    else
        log_status();
}

class LanCommand final : public IConsole_Command
{
public:
    using Action = void (*)(LPCSTR);

    LanCommand(LPCSTR name, LPCSTR help, Action action)
        : IConsole_Command(name), help_(help), action_(action)
    {
        bEmptyArgsHandled = true;
    }

    void Execute(LPCSTR args) override { action_(args); }
    void Info(TInfo& text) override { xr_strcpy(text, help_); }

private:
    LPCSTR help_;
    Action action_;
};

int lua_start(lua_State* lua, bool hosting, std::string_view address)
{
    const auto error = start_lan(hosting, address);
    lua_pushboolean(lua, error.empty());
    if (error.empty())
        return 1;
    lua_pushlstring(lua, error.data(), error.size());
    return 2;
}

int lua_host(lua_State* lua)
{
    const auto port = luaL_optinteger(lua, 1, default_port);
    luaL_argcheck(lua, port >= 1 && port <= 65535, 1, "expected a valid UDP port");
    const bool loopback_only = lua_toboolean(lua, 2) != 0;
    return lua_start(lua, true, (loopback_only ? "127.0.0.1:" : "0.0.0.0:") + std::to_string(port));
}

int lua_join(lua_State* lua)
{
    size_t size = 0;
    const char* address = luaL_checklstring(lua, 1, &size);
    return lua_start(lua, false, std::string_view(address, size));
}

void clear_steam_session()
{
    if (steam_transport)
    {
        steam_transport->leave_lobby();
        steam_transport->clear_rich_presence();
    }
    active_steam_host_id = 0;
    last_presence_party_size = 0;
}

int lua_is_connecting(lua_State* lua)
{
    lua_pushboolean(lua, session.is_connecting());
    return 1;
}

int lua_cancel_connect(lua_State* lua)
{
    const bool cancelled = session.cancel_connect();
    if (cancelled)
    {
        clear_steam_session();
        log_status();
    }
    lua_pushboolean(lua, cancelled);
    return 1;
}

int lua_leave(lua_State*)
{
    close_lan();
    return 0;
}

int lua_status(lua_State* lua)
{
    lua_pushstring(lua, state_name(session.state()));
    lua_pushboolean(lua, session.is_host());
    const auto error = session.error();
    lua_pushlstring(lua, error.data(), error.size());
    return 3;
}

int lua_character_status(lua_State* lua)
{
    lua_pushstring(lua, character_state_name(session.character_state()));
    const auto faction = session.faction();
    lua_pushlstring(lua, faction.data(), faction.size());
    lua_pushboolean(lua, session.is_host());
    const auto err_key = session.character_error_key();
    lua_pushlstring(lua, err_key.data(), err_key.size());
    return 4;
}

int lua_clear_character_error(lua_State*)
{
    session.clear_character_error_key();
    return 0;
}

int lua_show_start_info(lua_State* lua)
{
    const auto& info_opt = session.show_start_info();
    if (!info_opt)
    {
        lua_pushnil(lua);
        return 1;
    }
    const auto& info = *info_opt;
    lua_createtable(lua, 0, 15);
    lua_pushlstring(lua, info.level_name.data(), info.level_name.size());
    lua_setfield(lua, -2, "level_name");
    lua_pushlstring(lua, info.faction.data(), info.faction.size());
    lua_setfield(lua, -2, "faction");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.difficulty));
    lua_setfield(lua, -2, "difficulty");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.economy));
    lua_setfield(lua, -2, "economy");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_story) != 0);
    lua_setfield(lua, -2, "story");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_hardcore) != 0);
    lua_setfield(lua, -2, "hardcore");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_azazel) != 0);
    lua_setfield(lua, -2, "azazel");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_survival) != 0);
    lua_setfield(lua, -2, "survival");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_warfare) != 0);
    lua_setfield(lua, -2, "warfare");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_campfire) != 0);
    lua_setfield(lua, -2, "campfire");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_routes) != 0);
    lua_setfield(lua, -2, "routes");
    lua_pushboolean(lua, (info.mode_flags & show_start_mode_conditions) != 0);
    lua_setfield(lua, -2, "conditions");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.hardcore_lives));
    lua_setfield(lua, -2, "hardcore_lives");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.hardcore_regen_hrs));
    lua_setfield(lua, -2, "hardcore_regen");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.timer_minutes));
    lua_setfield(lua, -2, "timer");
    return 1;
}

int lua_select_character(lua_State* lua)
{
    if (lua_istable(lua, 1))
    {
        PeerCharacterChoice choice;
        auto read_str = [&](const char* key) -> std::string
        {
            lua_getfield(lua, 1, key);
            std::string out;
            if (lua_isstring(lua, -1))
            {
                std::size_t len = 0;
                if (const char* s = lua_tolstring(lua, -1, &len))
                    out.assign(s, len);
            }
            lua_pop(lua, 1);
            return out;
        };
        choice.faction = read_str("faction");
        std::string raw_name = read_str("name");
        if (!raw_name.empty())
        {
            std::string utf8_name = to_utf8_input(raw_name);
            const auto first = utf8_name.find_first_not_of(' ');
            if (first == std::string::npos)
                utf8_name.clear();
            else
                utf8_name = utf8_name.substr(first, utf8_name.find_last_not_of(' ') - first + 1);
            if (!utf8_name.empty() && !valid_peer_nickname(utf8_name))
            {
                lua_pushboolean(lua, 0);
                lua_pushstring(lua, "ui_xrr_lan_nick_invalid");
                return 2;
            }
            choice.name = std::move(utf8_name);
        }
        choice.icon = read_str("icon");
        lua_getfield(lua, 1, "money");
        if (lua_isnumber(lua, -1))
        {
            const lua_Integer m = lua_tointeger(lua, -1);
            if (m < 0 || m > static_cast<lua_Integer>(max_character_money))
            {
                lua_pop(lua, 1);
                lua_pushboolean(lua, 0);
                lua_pushstring(lua, "ui_xrr_lan_character_invalid_loadout");
                return 2;
            }
            choice.money = static_cast<std::uint32_t>(m);
        }
        lua_pop(lua, 1);
        lua_getfield(lua, 1, "loadout");
        if (lua_istable(lua, -1))
        {
            const int count = static_cast<int>(lua_objlen(lua, -1));
            for (int i = 1; i <= count; ++i)
            {
                lua_rawgeti(lua, -1, i);
                if (lua_isstring(lua, -1))
                {
                    std::size_t len = 0;
                    if (const char* s = lua_tolstring(lua, -1, &len); s && len > 0)
                        choice.loadout.emplace_back(s, len);
                }
                lua_pop(lua, 1);
            }
        }
        lua_pop(lua, 1);
        if (!session.select_character(choice))
        {
            lua_pushboolean(lua, 0);
            lua_pushstring(lua, "ui_xrr_lan_character_failed");
            return 2;
        }
        lua_pushboolean(lua, 1);
        return 1;
    }

    size_t size = 0;
    const char* faction = luaL_checklstring(lua, 1, &size);
    const bool ok = session.select_character({faction, size});
    lua_pushboolean(lua, ok ? 1 : 0);
    if (!ok)
    {
        lua_pushstring(lua, "ui_xrr_lan_character_failed");
        return 2;
    }
    return 1;
}

int lua_take_pending_character_choice(lua_State* lua)
{
    auto choice = session.take_confirmed_character_choice();
    if (!choice)
    {
        lua_pushnil(lua);
        return 1;
    }
    lua_createtable(lua, 0, 5);
    lua_pushlstring(lua, choice->faction.data(), choice->faction.size());
    lua_setfield(lua, -2, "faction");
    lua_pushlstring(lua, choice->name.data(), choice->name.size());
    lua_setfield(lua, -2, "name");
    lua_pushlstring(lua, choice->icon.data(), choice->icon.size());
    lua_setfield(lua, -2, "icon");
    lua_pushinteger(lua, static_cast<lua_Integer>(choice->money));
    lua_setfield(lua, -2, "money");
    lua_createtable(lua, static_cast<int>(choice->loadout.size()), 0);
    int idx = 1;
    for (const auto& sec : choice->loadout)
    {
        lua_pushlstring(lua, sec.data(), sec.size());
        lua_rawseti(lua, -2, idx++);
    }
    lua_setfield(lua, -2, "loadout");
    return 1;
}

int lua_factions(lua_State* lua)
{
    lua_createtable(lua, static_cast<int>(std::size(lobby_factions)), 0);
    int index = 1;
    for (const auto faction : lobby_factions)
    {
        lua_pushlstring(lua, faction.data(), faction.size());
        lua_rawseti(lua, -2, index++);
    }
    return 1;
}

int lua_world_rows_status(lua_State* lua)
{
    lua_pushstring(lua, world_rows_status_name());
    lua_pushinteger(lua, received_world ? received_world->row_count : built_row_count);
    return 2;
}

int lua_world_join_status(lua_State* lua)
{
    const char* status = peer_world_built
        ? "ready"
        : ((peer_start_dispatched || (peer_preserving_session && Engine.Event.Peek("KERNEL:disconnect")))
            ? "booting"
            : (peer_boot_active ? "loading" : "idle"));
    lua_pushstring(lua, status);
    lua_pushlstring(lua, last_target_level.data(), last_target_level.size());
    lua_pushinteger(lua, built_row_count);
    lua_pushinteger(lua, static_cast<lua_Integer>(join_generation));
    return 4;
}

int lua_last_host_saved(lua_State* lua)
{
    lua_pushlstring(lua, last_host_saved_name.data(), last_host_saved_name.size());
    return 1;
}

int lua_request_level_change(lua_State* lua)
{
    const auto gvid = static_cast<u16>(luaL_checkinteger(lua, 1));
    const auto lvid = static_cast<u32>(luaL_checkinteger(lua, 2));
    const Fvector pos{
        static_cast<float>(luaL_checknumber(lua, 3)),
        static_cast<float>(luaL_checknumber(lua, 4)),
        static_cast<float>(luaL_checknumber(lua, 5)),
    };
    const Fvector angles{0.f, static_cast<float>(luaL_optnumber(lua, 6, 0.0)), 0.f};
    const bool ok = request_guest_level_change(gvid, lvid, pos, angles);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_id_lease_status(lua_State* lua)
{
    const auto size = session.is_host() ? host_leases.lease_size(session.peer_id()) : peer_leases.size();
    lua_pushinteger(lua, static_cast<lua_Integer>(size));
    lua_pushinteger(lua, static_cast<lua_Integer>(peer_leases.world_generation()));
    return 2;
}

int lua_connected_count(lua_State* lua)
{
    lua_pushinteger(lua, static_cast<lua_Integer>(session.connected_peer_count()));
    return 1;
}

int lua_roster(lua_State* lua)
{
    const auto entries = session.is_host() ? build_host_roster().entries : current_roster;
    lua_createtable(lua, static_cast<int>(entries.size()), 0);
    int idx = 1;
    for (const auto& entry : entries)
    {
        lua_createtable(lua, 0, 4);
        lua_pushnumber(lua, static_cast<lua_Number>(entry.player_id));
        lua_setfield(lua, -2, "player_id");
        lua_pushlstring(lua, entry.nickname.data(), entry.nickname.size());
        lua_setfield(lua, -2, "nickname");
        lua_pushlstring(lua, entry.faction.data(), entry.faction.size());
        lua_setfield(lua, -2, "faction");
        lua_pushboolean(lua, entry.is_host ? 1 : 0);
        lua_setfield(lua, -2, "is_host");
        lua_rawseti(lua, -2, idx++);
    }
    return 1;
}

int lua_is_peering(lua_State* lua)
{
    lua_pushboolean(lua, is_lan_guest());
    return 1;
}

int lua_is_host(lua_State* lua)
{
    lua_pushboolean(lua, session.is_host());
    return 1;
}

int lua_is_guest(lua_State* lua)
{
    lua_pushboolean(lua, is_lan_guest());
    return 1;
}

int lua_touch_world_mdata(lua_State* lua)
{
    std::size_t len = 0;
    const char* key = luaL_checklstring(lua, 1, &len);
    if (session.is_host() && session.state() == LanSession::State::connected && len > 0)
        world_mdata_rotator.touch(std::string_view(key, len));
    return 0;
}

int lua_notify_logic_section(lua_State* lua)
{
    const auto id = luaL_checkinteger(lua, 1);
    std::size_t len = 0;
    const char* section = luaL_checklstring(lua, 2, &len);
    if (id > 0 && id < no_entity_id && len > 0)
        queue_local_logic_section(static_cast<std::uint16_t>(id), std::string_view(section, len));
    return 0;
}

int lua_notify_task_update(lua_State* lua)
{
    std::size_t id_len = 0, title_len = 0, descr_len = 0, icon_len = 0, spot_len = 0;
    const char* task_id = luaL_checklstring(lua, 1, &id_len);
    const auto stage = luaL_checkinteger(lua, 2);
    const auto target_id = luaL_checkinteger(lua, 3);
    const auto giver_id = luaL_checkinteger(lua, 4);
    const char* title = luaL_optlstring(lua, 5, "", &title_len);
    const char* descr = luaL_optlstring(lua, 6, "", &descr_len);
    const char* icon = luaL_optlstring(lua, 7, "", &icon_len);
    const char* spot = luaL_optlstring(lua, 8, "", &spot_len);
    const auto target_gvid = luaL_optinteger(lua, 9, no_entity_id);
    const double target_x = luaL_optnumber(lua, 10, 0.0);
    const double target_y = luaL_optnumber(lua, 11, 0.0);
    const double target_z = luaL_optnumber(lua, 12, 0.0);
    if (id_len > 0 && stage >= 0 && stage <= 0xffff && target_id >= 0 && target_id <= 0xffff &&
        giver_id >= 0 && giver_id <= 0xffff && target_gvid >= 0 && target_gvid <= 0xffff)
    {
        queue_local_task_update({
            std::string(task_id, id_len),
            static_cast<std::uint16_t>(stage),
            static_cast<std::uint16_t>(target_id),
            static_cast<std::uint16_t>(giver_id),
            std::string(title, title_len),
            std::string(descr, descr_len),
            std::string(icon, icon_len),
            std::string(spot, spot_len),
            static_cast<std::uint16_t>(target_gvid),
            std::isfinite(target_x) ? static_cast<float>(target_x) : 0.0f,
            std::isfinite(target_y) ? static_cast<float>(target_y) : 0.0f,
            std::isfinite(target_z) ? static_cast<float>(target_z) : 0.0f,
        });
    }
    return 0;
}

int lua_set_task_target_location(lua_State* lua)
{
    const auto id = luaL_checkinteger(lua, 1);
    const auto gvid = luaL_checkinteger(lua, 2);
    const double x = luaL_optnumber(lua, 3, 0.0);
    const double y = luaL_optnumber(lua, 4, 0.0);
    const double z = luaL_optnumber(lua, 5, 0.0);
    if (id >= 0 && id < no_entity_id && gvid >= 0 && gvid < no_entity_id &&
        std::isfinite(x) && std::isfinite(y) && std::isfinite(z))
    {
        register_remote_task_target(
            static_cast<std::uint16_t>(id),
            static_cast<std::uint16_t>(gvid),
            static_cast<float>(x),
            static_cast<float>(y),
            static_cast<float>(z));
    }
    return 0;
}

int lua_notify_forced_task(lua_State* lua)
{
    std::size_t id_len = 0, status_len = 0;
    const char* task_id = luaL_checklstring(lua, 1, &id_len);
    const char* status_s = luaL_checklstring(lua, 2, &status_len);
    const std::string_view status(status_s, status_len);
    if (id_len > 0)
    {
        if (status == "completed")
            queue_local_forced_task({std::string(task_id, id_len), ForcedTaskStatus::completed});
        else if (status == "failed")
            queue_local_forced_task({std::string(task_id, id_len), ForcedTaskStatus::failed});
        else if (status == "cancelled")
            queue_local_forced_task({std::string(task_id, id_len), ForcedTaskStatus::cancelled});
    }
    return 0;
}

void push_avatar_telemetry_table(
    lua_State* lua, const AvatarTelemetry& info, std::uint64_t pid, bool is_host_entry,
    std::string_view nick, std::string_view fac, bool peer_live_flag)
{
    lua_createtable(lua, 0, 24);
    lua_pushnumber(lua, static_cast<lua_Number>(pid));
    lua_setfield(lua, -2, "player_id");
    const std::string pid_str = std::to_string(pid);
    lua_pushlstring(lua, pid_str.data(), pid_str.size());
    lua_setfield(lua, -2, "player_id_str");
    lua_pushboolean(lua, is_host_entry ? 1 : 0);
    lua_setfield(lua, -2, "is_host");
    lua_pushboolean(lua, info.spawned ? 1 : 0);
    lua_setfield(lua, -2, "spawned");
    lua_pushboolean(lua, info.online ? 1 : 0);
    lua_setfield(lua, -2, "online");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.id));
    lua_setfield(lua, -2, "id");
    lua_pushboolean(lua, info.alive ? 1 : 0);
    lua_setfield(lua, -2, "alive");
    lua_pushboolean(lua, info.third_person ? 1 : 0);
    lua_setfield(lua, -2, "third_person");
    lua_pushnumber(lua, info.health);
    lua_setfield(lua, -2, "health");
    lua_pushnumber(lua, info.radiation);
    lua_setfield(lua, -2, "radiation");
    lua_pushlstring(lua, nick.data(), nick.size());
    lua_setfield(lua, -2, "nickname");
    lua_pushlstring(lua, fac.data(), fac.size());
    lua_setfield(lua, -2, "faction");
    lua_pushnumber(lua, info.pos.x);
    lua_setfield(lua, -2, "x");
    lua_pushnumber(lua, info.pos.y);
    lua_setfield(lua, -2, "y");
    lua_pushnumber(lua, info.pos.z);
    lua_setfield(lua, -2, "z");
    lua_pushnumber(lua, info.body_yaw);
    lua_setfield(lua, -2, "yaw");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.mstate));
    lua_setfield(lua, -2, "mstate");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.applied));
    lua_setfield(lua, -2, "applied");
    lua_pushboolean(lua, peer_live_flag ? 1 : 0);
    lua_setfield(lua, -2, "peer_live");
    lua_pushlstring(lua, info.visual.data(), info.visual.size());
    lua_setfield(lua, -2, "visual");
    lua_pushlstring(lua, info.weapon.data(), info.weapon.size());
    lua_setfield(lua, -2, "weapon");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.slot));
    lua_setfield(lua, -2, "slot");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.equipped_applied));
    lua_setfield(lua, -2, "equipped_applied");
    lua_pushinteger(lua, info.weapon_state);
    lua_setfield(lua, -2, "weapon_state");
    lua_pushinteger(lua, info.weapon_reload_substate);
    lua_setfield(lua, -2, "weapon_reload_substate");
    lua_pushboolean(lua, is_player_wounded_and_alive(pid) ? 1 : 0);
    lua_setfield(lua, -2, "wounded");
    const auto rsp_it = respawning_player_ms.find(pid);
    lua_pushboolean(lua, rsp_it != respawning_player_ms.end() ? 1 : 0);
    lua_setfield(lua, -2, "respawning");
    lua_pushinteger(lua, rsp_it != respawning_player_ms.end() ? static_cast<lua_Integer>(rsp_it->second) : 0);
    lua_setfield(lua, -2, "respawn_ms");
}

int lua_avatar_status(lua_State* lua)
{
    const std::uint16_t av_id = primary_remote_avatar_id();
    const auto info = query_peer_avatar_telemetry(av_id);
    std::uint64_t pid = session.peer_id();
    bool is_host_entry = !session.is_host();
    std::string_view nick = session.peer_nickname();
    std::string_view fac = session.faction();
    bool live_flag = peer_live_sent;
    if (session.is_host())
    {
        live_flag = any_host_peer_live();
        for (const auto& [id, p] : host_peers)
        {
            if (p.avatar_id == av_id)
            {
                pid = id;
                nick = p.nickname;
                fac = p.faction;
                live_flag = p.saw_peer_live;
                break;
            }
        }
    }
    else if (const auto it = remote_players.find(pid); it != remote_players.end())
    {
        nick = it->second.nickname;
        fac = it->second.faction;
        is_host_entry = it->second.is_host;
    }
    push_avatar_telemetry_table(lua, info, pid, is_host_entry, nick, fac, live_flag);
    return 1;
}

int lua_remote_players(lua_State* lua)
{
    lua_newtable(lua);
    int idx = 1;
    if (session.is_host())
    {
        std::vector<std::uint64_t> ids;
        ids.reserve(host_peers.size());
        for (const auto& [id, _] : host_peers)
            ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        for (const auto id : ids)
        {
            const auto& p = host_peers.at(id);
            const auto info = query_peer_avatar_telemetry(p.avatar_id);
            push_avatar_telemetry_table(lua, info, id, false, p.nickname, p.faction, p.saw_peer_live);
            lua_rawseti(lua, -2, idx++);
        }
    }
    else
    {
        std::vector<std::uint64_t> ids;
        ids.reserve(remote_players.size());
        for (const auto& [id, _] : remote_players)
            ids.push_back(id);
        std::sort(ids.begin(), ids.end(), [](std::uint64_t a, std::uint64_t b)
        {
            const bool ah = remote_players.at(a).is_host;
            const bool bh = remote_players.at(b).is_host;
            if (ah != bh)
                return ah;
            return a < b;
        });
        for (const auto id : ids)
        {
            const auto& rp = remote_players.at(id);
            const auto info = query_peer_avatar_telemetry(rp.avatar_id);
            push_avatar_telemetry_table(lua, info, id, rp.is_host, rp.nickname, rp.faction, peer_live_sent);
            lua_rawseti(lua, -2, idx++);
        }
    }
    return 1;
}

int lua_nickname(lua_State* lua)
{
    const auto name = load_local_nickname(session.is_host());
    lua_pushlstring(lua, name.data(), name.size());
    return 1;
}

int lua_set_nickname(lua_State* lua)
{
    std::size_t len = 0;
    const char* name = luaL_checklstring(lua, 1, &len);
    const std::string utf8_name = to_utf8_input(std::string_view(name, len));
    const std::string_view view(utf8_name);
    if (!valid_peer_nickname(view))
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Invalid nickname");
        return 2;
    }
    if (!session.is_host() && session.state() == LanSession::State::connected)
    {
        const bool ok = session.send_player_name_change({NameChangeKind::request, std::string(view)});
        lua_pushboolean(lua, ok ? 1 : 0);
        return 1;
    }
    const bool ok = persist_local_nickname(view);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_peer_nickname(lua_State* lua)
{
    const auto nick = session.peer_nickname();
    lua_pushlstring(lua, nick.data(), nick.size());
    return 1;
}

int lua_utf8_to_ui(lua_State* lua)
{
    std::size_t len = 0;
    const char* raw = luaL_checklstring(lua, 1, &len);
    const std::string_view view(raw, len);
    std::string cp1251;
    if (xray::pal::try_convert_utf8_to_cp1251_lossless(view, cp1251))
        lua_pushlstring(lua, cp1251.data(), cp1251.size());
    else
        lua_pushlstring(lua, view.data(), view.size());
    return 1;
}

int lua_error_key(lua_State* lua)
{
    const auto key = session.error_key();
    const std::string_view chosen = key.empty() ? std::string_view(pending_ui_error_key) : key;
    lua_pushlstring(lua, chosen.data(), chosen.size());
    return 1;
}

int lua_consume_error(lua_State* lua)
{
    lua_pushlstring(lua, pending_ui_error_key.data(), pending_ui_error_key.size());
    lua_pushlstring(lua, pending_ui_error_text.data(), pending_ui_error_text.size());
    pending_ui_error_key.clear();
    pending_ui_error_text.clear();
    return 2;
}

bool try_handle_voice_mute_command(std::string_view raw, std::string& feedback)
{
    std::string_view s = raw;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
        s.remove_suffix(1);

    auto starts_ci = [](std::string_view text, std::string_view cmd) -> bool
    {
        if (text.size() < cmd.size())
            return false;
        for (std::size_t i = 0; i < cmd.size(); ++i)
        {
            const unsigned char a = static_cast<unsigned char>(text[i]);
            const unsigned char b = static_cast<unsigned char>(cmd[i]);
            const unsigned char la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a + ('a' - 'A')) : a;
            if (la != b)
                return false;
        }
        return text.size() == cmd.size() || text[cmd.size()] == ' ' || text[cmd.size()] == '\t';
    };

    bool do_mute = false;
    std::string_view arg;
    if (starts_ci(s, "/mute"))
    {
        do_mute = true;
        arg = s.substr(5);
    }
    else if (starts_ci(s, "/unmute"))
    {
        do_mute = false;
        arg = s.substr(7);
    }
    else
    {
        return false;
    }

    while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t'))
        arg.remove_prefix(1);
    if (arg.empty())
    {
        feedback = do_mute ? "Usage: /mute <nick>" : "Usage: /unmute <nick>";
        return true;
    }

    const std::string arg_utf8 = to_utf8_input(arg);
    const std::string arg_key = normalize_peer_key(arg_utf8);
    std::uint64_t target_id = 0;
    std::string target_nick;
    const auto entries = session.is_host() ? build_host_roster().entries : current_roster;
    for (const auto& e : entries)
    {
        if (e.player_id == session.local_player_id())
            continue;
        if (normalize_peer_key(e.nickname) == arg_key)
        {
            target_id = e.player_id;
            target_nick = e.nickname;
            break;
        }
    }
    if (target_id == 0)
    {
        feedback = "Player not found: " + arg_utf8;
        return true;
    }
    voice_set_muted(target_id, do_mute);
    feedback = (do_mute ? "Muted: " : "Unmuted: ") + target_nick;
    return true;
}

int lua_send_chat(lua_State* lua)
{
    std::size_t len = 0;
    const char* raw = luaL_checklstring(lua, 1, &len);
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Not connected");
        return 2;
    }
    std::string mute_feedback;
    if (try_handle_voice_mute_command(std::string_view(raw, len), mute_feedback))
    {
        Msg("[xrRazom][voice] %s", mute_feedback.c_str());
        lua_pushboolean(lua, 1);
        lua_pushstring(lua, "");
        lua_pushlstring(lua, mute_feedback.data(), mute_feedback.size());
        return 3;
    }
    const std::string text = sanitize_chat_text(std::string_view(raw, len));
    if (text.empty() || text.size() > max_chat_text_bytes)
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Invalid chat message");
        return 2;
    }
    const std::string sender = load_local_nickname(session.is_host());
    const PlayerChat chat{session.local_player_id(), sender, text};
    if (!session.send_player_chat(chat))
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Failed to send chat message");
        return 2;
    }
    Msg("[xrRazom][Chat] %s: %s", sender.c_str(), text.c_str());
    lua_pushboolean(lua, 1);
    lua_pushlstring(lua, sender.data(), sender.size());
    lua_pushlstring(lua, text.data(), text.size());
    return 3;
}

int lua_take_chat(lua_State* lua)
{
    pump_incoming_chats();
    auto chats = std::exchange(local_chat_inbox, {});
    lua_createtable(lua, static_cast<int>(chats.size()), 0);
    int idx = 1;
    for (const auto& chat : chats)
    {
        Msg("[xrRazom][Chat] %s: %s", chat.sender.c_str(), chat.text.c_str());
        lua_createtable(lua, 0, 3);
        lua_pushnumber(lua, static_cast<lua_Number>(chat.player_id));
        lua_setfield(lua, -2, "player_id");
        lua_pushlstring(lua, chat.sender.data(), chat.sender.size());
        lua_setfield(lua, -2, "sender");
        lua_pushlstring(lua, chat.text.data(), chat.text.size());
        lua_setfield(lua, -2, "text");
        lua_rawseti(lua, -2, idx++);
    }
    return 1;
}

int lua_request_save(lua_State* lua)
{
    const char* name = luaL_optstring(lua, 1, "");
    lua_pushboolean(lua, request_guest_save(name) ? 1 : 0);
    return 1;
}

int lua_request_load_last_save(lua_State* lua)
{
    const char* name = luaL_optstring(lua, 1, "");
    lua_pushboolean(lua, request_guest_load_last_save(name) ? 1 : 0);
    return 1;
}

int lua_set_net_sim(lua_State* lua)
{
    NetSimConfig cfg{};
    if (!lua_isnoneornil(lua, 1))
        cfg.lag_ms = static_cast<int>(luaL_checkinteger(lua, 1));
    if (!lua_isnoneornil(lua, 2))
        cfg.loss_pct = static_cast<float>(luaL_checknumber(lua, 2));
    if (!lua_isnoneornil(lua, 3))
        cfg.reorder_pct = static_cast<float>(luaL_checknumber(lua, 3));
    if (!lua_isnoneornil(lua, 4))
        cfg.reorder_ms = static_cast<int>(luaL_checkinteger(lua, 4));
    const bool ok = session.set_net_sim(cfg);
    if (ok)
    {
        if (!cfg.active())
            Msg("[xrRazom] net_sim: off");
        else
            Msg("[xrRazom] net_sim: lag=%dms loss=%.1f%% reorder=%.1f%% (%dms)",
                cfg.lag_ms, cfg.loss_pct, cfg.reorder_pct, cfg.reorder_ms);
    }
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_net_sim_status(lua_State* lua)
{
    const auto& cfg = session.net_sim();
    lua_createtable(lua, 0, 5);
    lua_pushboolean(lua, cfg.active() ? 1 : 0);
    lua_setfield(lua, -2, "active");
    lua_pushinteger(lua, cfg.lag_ms);
    lua_setfield(lua, -2, "lag_ms");
    lua_pushnumber(lua, cfg.loss_pct);
    lua_setfield(lua, -2, "loss_pct");
    lua_pushnumber(lua, cfg.reorder_pct);
    lua_setfield(lua, -2, "reorder_pct");
    lua_pushinteger(lua, cfg.reorder_ms);
    lua_setfield(lua, -2, "reorder_ms");
    return 1;
}

int lua_peer_db_count(lua_State* lua)
{
    lua_pushinteger(lua, static_cast<lua_Integer>(host_peer_db.size()));
    return 1;
}

int lua_peer_restore_status(lua_State* lua)
{
    lua_pushstring(lua, peer_inventory_restore_status());
    return 1;
}

int lua_is_returning_peer(lua_State* lua)
{
    lua_pushboolean(lua, session.is_returning_peer() ? 1 : 0);
    return 1;
}

int lua_host_auto(lua_State* lua)
{
    const auto port = luaL_optinteger(lua, 1, xrr_lan_port());
    luaL_argcheck(lua, port >= 1 && port <= 65535, 1, "expected a valid UDP port");
    const char* mode = "none";
    const auto error = start_host_auto(static_cast<int>(port), mode);
    lua_pushboolean(lua, error.empty());
    if (error.empty())
    {
        lua_pushstring(lua, mode);
        return 2;
    }
    lua_pushlstring(lua, error.data(), error.size());
    return 2;
}

int lua_join_auto(lua_State* lua)
{
    size_t size = 0;
    const char* target = luaL_checklstring(lua, 1, &size);
    const auto error = start_join_auto(std::string_view(target, size));
    lua_pushboolean(lua, error.empty());
    if (error.empty())
        return 1;
    lua_pushlstring(lua, error.data(), error.size());
    return 2;
}

int lua_online_enabled(lua_State* lua)
{
    lua_pushboolean(lua, xrr_online_enabled() ? 1 : 0);
    return 1;
}

int lua_steam_enabled(lua_State* lua)
{
    lua_pushboolean(lua, xrr_steam_enabled() ? 1 : 0);
    return 1;
}

int lua_host_steam_enabled(lua_State* lua)
{
    lua_pushboolean(lua, xrr_host_steam_enabled() ? 1 : 0);
    return 1;
}

int lua_show_names(lua_State* lua)
{
    lua_pushboolean(lua, xrr_show_names_enabled() ? 1 : 0);
    return 1;
}

int lua_show_party_hud(lua_State* lua)
{
    lua_pushboolean(lua, xrr_show_party_hud_enabled() ? 1 : 0);
    return 1;
}

int lua_nameplate_distance(lua_State* lua)
{
    lua_pushinteger(lua, xrr_nameplate_distance());
    return 1;
}

int lua_ads_overlay_alpha(lua_State* lua)
{
    lua_pushinteger(lua, xrr_ads_overlay_alpha());
    return 1;
}

int lua_is_aiming(lua_State* lua)
{
    const bool aiming = g_pGameLevel && Actor() && !Actor()->getDestroy() && Actor()->IsZoomAimingMode();
    lua_pushboolean(lua, aiming ? 1 : 0);
    return 1;
}

int lua_retry_steam(lua_State* lua)
{
    steam_attempted = false;
    steam_init_error.clear();
    sync_runtime_settings();
    lua_pushboolean(lua, (steam_transport && steam_transport->has_p2p()) ? 1 : 0);
    return 1;
}

int lua_transport_info(lua_State* lua)
{
    sync_runtime_settings();
    const bool online = xrr_online_enabled();
    const bool steam_on = xrr_steam_enabled();
    const bool steam_ready = steam_transport && steam_transport->has_p2p();
    const char* mode = !online ? "offline" : (steam_ready ? "steam" : "lan");
    const char* session_mode = "none";
    if (session.state() != LanSession::State::idle)
        session_mode = session.is_p2p_session() ? "steam" : "lan";
    const std::string sid = steam_ready ? std::to_string(steam_transport->steam_id()) : std::string{};
    const std::string sname = steam_ready ? steam_transport->persona_name() : std::string{};

    const bool steam_overlay_on = steam_ready && steam_transport->is_overlay_enabled();
    const bool steam_overlay_act = steam_ready && steam_transport->is_overlay_active();
    const std::uint64_t lobby_id_val = steam_ready ? steam_transport->active_lobby_id() : 0;
    const std::string lobby_id_str = lobby_id_val != 0 ? std::to_string(lobby_id_val) : std::string{};
    const bool steam_can_invite = steam_ready && session.state() != LanSession::State::idle && session.is_p2p_session();

    lua_createtable(lua, 0, 19);
    lua_pushboolean(lua, online ? 1 : 0);
    lua_setfield(lua, -2, "online");
    lua_pushboolean(lua, steam_on ? 1 : 0);
    lua_setfield(lua, -2, "steam_enabled");
    lua_pushboolean(lua, steam_ready ? 1 : 0);
    lua_setfield(lua, -2, "steam_ready");
    lua_pushboolean(lua, steam_overlay_on ? 1 : 0);
    lua_setfield(lua, -2, "steam_overlay_enabled");
    lua_pushboolean(lua, steam_overlay_act ? 1 : 0);
    lua_setfield(lua, -2, "steam_overlay_active");
    lua_pushlstring(lua, lobby_id_str.data(), lobby_id_str.size());
    lua_setfield(lua, -2, "steam_lobby_id");
    lua_pushboolean(lua, steam_can_invite ? 1 : 0);
    lua_setfield(lua, -2, "steam_can_invite");
    lua_pushboolean(lua, steamworks_support_compiled() ? 1 : 0);
    lua_setfield(lua, -2, "steam_compiled");
    lua_pushboolean(lua, is_steam_runtime_library_present() ? 1 : 0);
    lua_setfield(lua, -2, "steam_lib_present");
    lua_pushlstring(lua, sid.data(), sid.size());
    lua_setfield(lua, -2, "steam_id");
    lua_pushlstring(lua, sname.data(), sname.size());
    lua_setfield(lua, -2, "steam_name");
    lua_pushlstring(lua, steam_init_error.data(), steam_init_error.size());
    lua_setfield(lua, -2, "steam_error");
    lua_pushstring(lua, mode);
    lua_setfield(lua, -2, "mode");
    lua_pushstring(lua, session_mode);
    lua_setfield(lua, -2, "session_transport");
    lua_pushboolean(lua, xrr_host_steam_enabled() ? 1 : 0);
    lua_setfield(lua, -2, "host_steam");
    lua_pushinteger(lua, xrr_lan_port());
    lua_setfield(lua, -2, "lan_port");
    lua_pushinteger(lua, xrr_max_players());
    lua_setfield(lua, -2, "max_players");
    lua_pushboolean(lua, session.rules().allow_save_load);
    lua_setfield(lua, -2, "allow_save_load");
    lua_pushboolean(lua, session.rules().allow_level_change);
    lua_setfield(lua, -2, "allow_level_change");
    return 1;
}

int lua_take_pending_steam_join(lua_State* lua)
{
    if (!pending_steam_join)
    {
        lua_pushnil(lua);
        return 1;
    }
    const std::string sid = std::to_string(*pending_steam_join);
    pending_steam_join.reset();
    lua_pushlstring(lua, sid.data(), sid.size());
    return 1;
}

int lua_invite_steam(lua_State* lua)
{
    if (!steam_transport || !steam_transport->has_p2p())
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_err_steam_unavailable");
        return 2;
    }
    if (session.state() == LanSession::State::idle || !session.is_p2p_session())
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_steam_invite_need_session");
        return 2;
    }
    const std::string connect_str = active_steam_connect_string();
    if (steam_transport->open_invite_overlay(connect_str))
    {
        lua_pushboolean(lua, 1);
        lua_pushstring(lua, "overlay");
        return 2;
    }
    lua_pushboolean(lua, 0);
    lua_pushstring(lua, "ui_xrr_overlay_unavailable");
    return 2;
}

int lua_invite_steam_friend(lua_State* lua)
{
    std::size_t len = 0;
    const char* raw = luaL_checklstring(lua, 1, &len);
    if (!steam_transport || !steam_transport->has_p2p())
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_err_steam_unavailable");
        return 2;
    }
    if (session.state() == LanSession::State::idle || !session.is_p2p_session())
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_steam_invite_need_session");
        return 2;
    }
    const auto friend_id = parse_steam_id64(std::string_view(raw, len));
    if (!friend_id)
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_err_bad_address");
        return 2;
    }
    const std::string connect_str = active_steam_connect_string();
    const bool ok = steam_transport->invite_user(*friend_id, connect_str);
    lua_pushboolean(lua, ok ? 1 : 0);
    if (ok)
        return 1;
    lua_pushstring(lua, "ui_xrr_steam_invite_failed");
    return 2;
}

int lua_steam_friends(lua_State* lua)
{
    lua_newtable(lua);
    if (!steam_transport || !steam_transport->has_p2p())
        return 1;
    const auto friends = steam_transport->list_friends();
    int idx = 1;
    for (const auto& f : friends)
    {
        const std::string sid = std::to_string(f.steam_id);
        lua_createtable(lua, 0, 5);
        lua_pushlstring(lua, sid.data(), sid.size());
        lua_setfield(lua, -2, "steam_id");
        lua_pushlstring(lua, f.name.data(), f.name.size());
        lua_setfield(lua, -2, "name");
        lua_pushinteger(lua, f.persona_state);
        lua_setfield(lua, -2, "state");
        lua_pushboolean(lua, f.persona_state != 0 ? 1 : 0);
        lua_setfield(lua, -2, "online");
        lua_pushboolean(lua, f.in_same_game ? 1 : 0);
        lua_setfield(lua, -2, "in_game");
        lua_rawseti(lua, -2, idx++);
    }
    return 1;
}

int lua_open_steam_overlay(lua_State* lua)
{
    std::size_t len = 0;
    const char* dialog = luaL_optlstring(lua, 1, "Friends", &len);
    if (!steam_transport || !steam_transport->has_p2p())
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_err_steam_unavailable");
        return 2;
    }
    if (steam_transport->open_overlay(std::string_view(dialog, len)))
    {
        lua_pushboolean(lua, 1);
        return 1;
    }
    lua_pushboolean(lua, 0);
    lua_pushstring(lua, "ui_xrr_overlay_unavailable");
    return 2;
}

int lua_steam_overlay_enabled(lua_State* lua)
{
    lua_pushboolean(lua, (steam_transport && steam_transport->is_overlay_enabled()) ? 1 : 0);
    return 1;
}

int lua_relaunch_for_steam_overlay(lua_State* lua)
{
    if (!xrr_online_enabled() || !xrr_steam_enabled())
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "ui_xrr_err_steam_unavailable");
        return 2;
    }
    if (Console)
        Console->Execute("cfg_save");
    xr_request_relaunch_self();
    lua_pushboolean(lua, 1);
    return 1;
}

int lua_flush_peer_state(lua_State* lua)
{
    bool sent = false;
    if (!session.is_host() && session.state() == LanSession::State::connected && peer_live_sent)
    {
        if (auto prog = capture_guest_progress_with_rewards())
        {
            sent = session.send_peer_progress(*prog) || sent;
            last_sent_progress = *prog;
        }
        if (auto inv = capture_local_peer_inventory())
        {
            sent = session.send_player_inventory(*inv) || sent;
            last_sent_inventory = std::move(*inv);
        }
    }
    lua_pushboolean(lua, sent ? 1 : 0);
    return 1;
}

int lua_open_container(lua_State* lua)
{
    const auto kind_n = luaL_checkinteger(lua, 1);
    const auto id_n = luaL_checkinteger(lua, 2);
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent ||
        kind_n < 0 || kind_n > 2 || id_n <= 0 || id_n >= 0xffff)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const bool ok = session.send_container_open({
        static_cast<ContainerKind>(kind_n), static_cast<std::uint16_t>(id_n)});
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_transfer_money(lua_State* lua)
{
    const auto target_str = luaL_checkstring(lua, 1);
    const auto amount_n = luaL_checkinteger(lua, 2);
    std::uint64_t target_id = 0;
    if (!target_str || !*target_str || std::sscanf(target_str, "%llu", &target_id) != 1 ||
        amount_n <= 0 || static_cast<std::uint64_t>(amount_n) > max_money_transfer_amount ||
        session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (++guest_trade_req_seq == 0)
        ++guest_trade_req_seq;
    const bool ok = session.send_money_transfer({
        guest_trade_req_seq, target_id, static_cast<std::uint32_t>(amount_n),
        MoneyTransferKind::transfer_request, false});
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_give_item_to_peer(lua_State* lua)
{
    const auto target_str = luaL_checkstring(lua, 1);
    const auto item_n = luaL_checkinteger(lua, 2);
    std::uint64_t target_id = 0;
    if (!target_str || !*target_str || std::sscanf(target_str, "%llu", &target_id) != 1 ||
        item_n <= 0 || item_n >= no_entity_id ||
        session.state() != LanSession::State::connected || !g_pGameLevel || !Actor() || Actor()->getDestroy())
    {
        lua_pushboolean(lua, 0);
        return 1;
    }

    const bool is_host_role = session.is_host();
    if (is_host_role)
    {
        const auto it = host_peers.find(target_id);
        if (it == host_peers.end() || !it->second.saw_peer_live)
        {
            lua_pushboolean(lua, 0);
            return 1;
        }
    }
    else
    {
        if (!peer_live_sent || !remote_players.contains(target_id))
        {
            lua_pushboolean(lua, 0);
            return 1;
        }
    }

    PeerGiftData gift;
    if (!capture_local_actor_gift(static_cast<std::uint16_t>(item_n), target_id, gift, !is_host_role))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }

    bool ok = false;
    if (is_host_role)
    {
        gift.sender_nick = load_local_nickname(true);
        ok = session.send_item_intent_to(target_id, {
            ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0, 0, std::move(gift)});
    }
    else
    {
        ok = session.send_item_intent({
            ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0, 0, std::move(gift)});
    }
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_request_quest_list(lua_State* lua)
{
    const auto npc_n = luaL_checkinteger(lua, 1);
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent ||
        npc_n <= 0 || npc_n >= 0xffff)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_quest_list_request({static_cast<std::uint16_t>(npc_n)}) ? 1 : 0);
    return 1;
}

int lua_active_npc_id(lua_State* lua)
{
    if (!session.is_host() && active_npc)
        lua_pushinteger(lua, active_npc->npc);
    else
        lua_pushnil(lua);
    return 1;
}

int lua_accept_quest(lua_State* lua)
{
    const auto npc_n = luaL_checkinteger(lua, 1);
    const char* task_id = luaL_checkstring(lua, 2);
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent ||
        npc_n <= 0 || npc_n >= 0xffff || !task_id || !*task_id)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (++guest_quest_req_seq == 0)
        ++guest_quest_req_seq;
    lua_pushboolean(lua, session.send_quest_accept({
        static_cast<std::uint16_t>(npc_n), std::string(task_id), guest_quest_req_seq}) ? 1 : 0);
    return 1;
}

int lua_skip_quest(lua_State* lua)
{
    const auto npc_n = luaL_checkinteger(lua, 1);
    const char* task_id = luaL_checkstring(lua, 2);
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent ||
        npc_n <= 0 || npc_n >= 0xffff || !task_id || !*task_id)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (++guest_quest_req_seq == 0)
        ++guest_quest_req_seq;
    lua_pushboolean(lua, session.send_quest_skip({
        static_cast<std::uint16_t>(npc_n), std::string(task_id), guest_quest_req_seq}) ? 1 : 0);
    return 1;
}

int lua_broadcast_quest_reward(lua_State* lua)
{
    const char* task_id = luaL_checkstring(lua, 1);
    const auto money_n = luaL_optinteger(lua, 2, 0);
    const char* items_csv = luaL_optstring(lua, 3, "");
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !task_id || !*task_id || std::strlen(task_id) > max_task_id_len ||
        money_n < -max_quest_reward_money || money_n > max_quest_reward_money)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    QuestReward reward;
    reward.run_id = ++host_task_run_seq[task_id];
    reward.part_index = 0;
    reward.task_id = task_id;
    reward.money = static_cast<std::int32_t>(money_n);
    if (items_csv && *items_csv)
    {
        std::string_view rest(items_csv);
        while (!rest.empty() && reward.items.size() < max_quest_reward_items)
        {
            const auto comma = rest.find(',');
            const auto part = comma == std::string_view::npos ? rest : rest.substr(0, comma);
            if (!part.empty() && part.size() <= max_quest_item_len)
                reward.items.emplace_back(part);
            if (comma == std::string_view::npos)
                break;
            rest.remove_prefix(comma + 1);
        }
    }
    if (reward.money == 0 && reward.items.empty())
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const bool sent = session.send_quest_reward(reward);
    if (sent)
    {
        const std::string key = QuestRewardLedger::make_key(reward.task_id, reward.run_id, reward.part_index);
        for (const auto& [pid, peer] : host_peers)
        {
            // A pending reward must not seed the restored claim ledger.
            if (auto* rec = host_peer_db.find_for_peer(pid, peer.nickname); rec && peer.saw_client_ready)
                merge_claimed_rewards(rec->progress.claimed_rewards, {key});
        }
    }
    lua_pushboolean(lua, sent ? 1 : 0);
    return 1;
}

int lua_report_shots(lua_State* lua)
{
    const auto count_n = luaL_checkinteger(lua, 1);
    const float ox = static_cast<float>(luaL_checknumber(lua, 2));
    const float oy = static_cast<float>(luaL_checknumber(lua, 3));
    const float oz = static_cast<float>(luaL_checknumber(lua, 4));
    const float dx = static_cast<float>(luaL_checknumber(lua, 5));
    const float dy = static_cast<float>(luaL_checknumber(lua, 6));
    const float dz = static_cast<float>(luaL_checknumber(lua, 7));
    const char* wpn = luaL_optstring(lua, 8, "");
    if (session.state() != LanSession::State::connected || count_n <= 0 || count_n > 64)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    ActorShots shots{
        session.local_player_id(), ++local_shot_seq, static_cast<std::uint8_t>(count_n),
        {ox, oy, oz}, {dx, dy, dz}, wpn ? wpn : ""};
    lua_pushboolean(lua, session.send_actor_shots(shots) ? 1 : 0);
    return 1;
}

int lua_report_grenade_throw(lua_State* lua)
{
    const char* sec = luaL_checkstring(lua, 1);
    const float ox = static_cast<float>(luaL_checknumber(lua, 2));
    const float oy = static_cast<float>(luaL_checknumber(lua, 3));
    const float oz = static_cast<float>(luaL_checknumber(lua, 4));
    const float dx = static_cast<float>(luaL_checknumber(lua, 5));
    const float dy = static_cast<float>(luaL_checknumber(lua, 6));
    const float dz = static_cast<float>(luaL_checknumber(lua, 7));
    const float force = static_cast<float>(luaL_optnumber(lua, 8, 10.0));
    if (session.state() != LanSession::State::connected || !sec || !*sec)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (++local_combat_event_seq == 0)
        ++local_combat_event_seq;
    PlayerGrenadeThrow g{
        session.local_player_id(), local_combat_event_seq, sec, {ox, oy, oz}, {dx, dy, dz}, force};
    lua_pushboolean(lua, session.send_player_grenade_throw(g) ? 1 : 0);
    return 1;
}

int lua_report_peer_hit(lua_State* lua)
{
    const char* victim_str = luaL_checkstring(lua, 1);
    const float damage = static_cast<float>(luaL_checknumber(lua, 2));
    const auto hit_type = static_cast<std::uint8_t>(luaL_optinteger(lua, 3, 0));
    const float impulse = static_cast<float>(luaL_optnumber(lua, 4, 0.0));
    const float dx = static_cast<float>(luaL_optnumber(lua, 5, 0.0));
    const float dy = static_cast<float>(luaL_optnumber(lua, 6, 0.0));
    const float dz = static_cast<float>(luaL_optnumber(lua, 7, 1.0));
    const auto bone = static_cast<std::uint16_t>(luaL_optinteger(lua, 8, 0xffff));
    std::uint64_t victim_id = 0;
    if (session.state() != LanSession::State::connected || !session.rules().friendly_fire ||
        !victim_str || std::sscanf(victim_str, "%llu", &victim_id) != 1 ||
        victim_id == 0 || victim_id == session.local_player_id())
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (++local_combat_event_seq == 0)
        ++local_combat_event_seq;
    PeerActorHit hit{
        session.local_player_id(), victim_id, local_combat_event_seq,
        damage, hit_type, impulse, {dx, dy, dz}, bone};
    const bool ok = session.is_host()
        ? session.send_peer_actor_hit_to(victim_id, hit)
        : session.send_peer_actor_hit(hit);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_report_gesture(lua_State* lua)
{
    const char* gesture = luaL_checkstring(lua, 1);
    const char* item = luaL_optstring(lua, 2, "");
    if (session.state() != LanSession::State::connected || !gesture || !*gesture)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_peer_anim({
        session.local_player_id(), gesture, item ? item : ""}) ? 1 : 0);
    return 1;
}

int lua_play_emote(lua_State* lua)
{
    const char* base = luaL_checkstring(lua, 1);
    const char* sound = luaL_optstring(lua, 2, "");
    const bool low = lua_toboolean(lua, 3) != 0;
    emote_start(base, sound, low);
    return 0;
}

int lua_stop_emote(lua_State* /*lua*/)
{
    emote_stop();
    return 0;
}

int lua_rescue_hold_ms(lua_State* lua)
{
    lua_pushinteger(lua, default_rescue_hold_ms);
    return 1;
}

int lua_request_scripted_rescue(lua_State* lua)
{
    const char* player_str = luaL_checkstring(lua, 1);
    const char* rescuer_name = luaL_checkstring(lua, 2);
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        host_peers.empty() || !player_str || !*player_str ||
        !rescuer_name || !*rescuer_name || std::strlen(rescuer_name) > max_rescuer_name_len)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    std::uint64_t target_id = 0;
    if (xr_strcmp(player_str, "local") == 0)
        target_id = session.local_player_id();
    else if (!parse_strict_u64(player_str, target_id) || target_id == 0)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }

    if (target_id == session.local_player_id())
    {
        if (local_life_state != PlayerLifeState::downed || !Actor() || !Actor()->g_Alive() ||
            !host_life_arbiter.request_scripted_rescue(target_id))
        {
            lua_pushboolean(lua, 0);
            return 1;
        }
        apply_local_revive("", rescuer_name);
        WoundedStateEvent exit_ev;
        exit_ev.sub = WoundedSub::exit;
        exit_ev.target_id = target_id;
        exit_ev.actor_id = 0;
        exit_ev.exit_reason = WoundedExitReason::rescued;
        exit_ev.rescuer_name = rescuer_name;
        session.send_wounded_state(exit_ev);
        lua_pushboolean(lua, 1);
        return 1;
    }

    if (!host_peers.contains(target_id) || !is_player_wounded_and_alive(target_id))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    WoundedStateEvent ev;
    ev.sub = WoundedSub::script_rescue;
    ev.target_id = target_id;
    ev.actor_id = 0;
    ev.rescuer_name = rescuer_name;
    lua_pushboolean(lua, session.send_wounded_state_to(target_id, ev) ? 1 : 0);
    return 1;
}

int lua_push_peer(lua_State* lua)
{
    const char* target_str = luaL_checkstring(lua, 1);
    const float dx = static_cast<float>(luaL_checknumber(lua, 2));
    const float dy = static_cast<float>(luaL_checknumber(lua, 3));
    const float dz = static_cast<float>(luaL_checknumber(lua, 4));
    const float impulse = static_cast<float>(luaL_optnumber(lua, 5, 10.0));
    std::uint64_t target_id = 0;
    if (session.state() != LanSession::State::connected ||
        !target_str || std::sscanf(target_str, "%llu", &target_id) != 1 ||
        target_id == 0 || target_id == session.local_player_id())
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    PeerPush push{session.local_player_id(), target_id, {dx, dy, dz}, impulse};
    const bool ok = session.is_host()
        ? session.send_peer_push_to(target_id, push)
        : session.send_peer_push(push);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_wounded_status(lua_State* lua)
{
    const char* medkit = find_local_rescue_medkit();
    const auto key_name = camp_key_name_str();
    lua_createtable(lua, 0, 11);
    lua_pushboolean(lua, local_life_state == PlayerLifeState::downed ? 1 : 0);
    lua_setfield(lua, -2, "downed");
    lua_pushinteger(lua, local_bleedout_ms);
    lua_setfield(lua, -2, "bleedout_ms");
    lua_pushinteger(lua, default_rescue_hold_ms);
    lua_setfield(lua, -2, "rescue_hold_ms");
    lua_pushboolean(lua, session.rules().friendly_fire ? 1 : 0);
    lua_setfield(lua, -2, "friendly_fire");
    lua_pushboolean(lua, medkit != nullptr ? 1 : 0);
    lua_setfield(lua, -2, "has_medkit");
    lua_pushstring(lua, medkit ? medkit : "");
    lua_setfield(lua, -2, "rescue_medkit");
    lua_pushinteger(lua, static_cast<lua_Integer>(wounded_player_ids.size()));
    lua_setfield(lua, -2, "wounded_count");
    lua_pushstring(lua, life_state_name(local_life_state));
    lua_setfield(lua, -2, "life_state");
    lua_pushinteger(lua, local_respawn_ms);
    lua_setfield(lua, -2, "respawn_ms");
    lua_pushstring(lua, respawn_dest_name(local_respawn_dest));
    lua_setfield(lua, -2, "respawn_dest");
    lua_pushlstring(lua, key_name.data(), key_name.size());
    lua_setfield(lua, -2, "camp_key_name");
    return 1;
}

int lua_nearest_campfire(lua_State* lua)
{
    const float radius = static_cast<float>(luaL_optnumber(lua, 1, 3.0));
    auto* fire = find_nearest_campfire(radius);
    if (!fire)
    {
        lua_pushnil(lua);
        return 1;
    }
    lua_createtable(lua, 0, 5);
    lua_pushinteger(lua, fire->ID());
    lua_setfield(lua, -2, "id");
    lua_pushnumber(lua, fire->Position().x);
    lua_setfield(lua, -2, "x");
    lua_pushnumber(lua, fire->Position().y);
    lua_setfield(lua, -2, "y");
    lua_pushnumber(lua, fire->Position().z);
    lua_setfield(lua, -2, "z");
    lua_pushboolean(lua, (squad_camp.active && squad_camp.campfire_id == fire->ID() &&
        squad_camp.level_name == current_level_name_str()) ? 1 : 0);
    lua_setfield(lua, -2, "is_camp");
    return 1;
}

int lua_set_squad_camp(lua_State* lua)
{
    const int raw_id = static_cast<int>(luaL_checkinteger(lua, 1));
    const bool allowed_state = session.state() == LanSession::State::connected ||
        (session.is_host() && session.state() == LanSession::State::listening);
    if (!allowed_state || raw_id <= 0 || raw_id >= 0xffff)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto campfire_id = static_cast<u16>(raw_id);
    if (session.is_host())
    {
        lua_pushboolean(lua, apply_host_set_squad_camp(campfire_id, session.local_player_id()) ? 1 : 0);
        return 1;
    }
    WoundedStateEvent req;
    req.sub = WoundedSub::camp_set_request;
    req.actor_id = session.local_player_id();
    req.campfire_id = campfire_id;
    lua_pushboolean(lua, session.send_wounded_state(req) ? 1 : 0);
    return 1;
}

int lua_squad_camp(lua_State* lua)
{
    if (!squad_camp.active)
    {
        lua_pushnil(lua);
        return 1;
    }
    lua_createtable(lua, 0, 8);
    lua_pushlstring(lua, squad_camp.level_name.data(), squad_camp.level_name.size());
    lua_setfield(lua, -2, "level_name");
    lua_pushinteger(lua, squad_camp.campfire_id);
    lua_setfield(lua, -2, "campfire_id");
    lua_pushinteger(lua, squad_camp.gvid);
    lua_setfield(lua, -2, "gvid");
    lua_pushinteger(lua, squad_camp.lvid);
    lua_setfield(lua, -2, "lvid");
    lua_pushnumber(lua, squad_camp.pos.x);
    lua_setfield(lua, -2, "x");
    lua_pushnumber(lua, squad_camp.pos.y);
    lua_setfield(lua, -2, "y");
    lua_pushnumber(lua, squad_camp.pos.z);
    lua_setfield(lua, -2, "z");
    lua_pushboolean(lua, squad_camp.level_name == current_level_name_str() ? 1 : 0);
    lua_setfield(lua, -2, "on_current_level");
    return 1;
}

int lua_camp_key_name(lua_State* lua)
{
    const auto name = camp_key_name_str();
    lua_pushlstring(lua, name.data(), name.size());
    return 1;
}

int lua_request_rescue(lua_State* lua)
{
    const char* target_str = luaL_checkstring(lua, 1);
    const char* medkit = luaL_optstring(lua, 2, "medkit");
    std::uint64_t target_id = 0;
    if (session.state() != LanSession::State::connected ||
        local_life_state != PlayerLifeState::alive ||
        !target_str || std::sscanf(target_str, "%llu", &target_id) != 1 ||
        target_id == 0 || target_id == session.local_player_id() ||
        !find_local_rescue_medkit())
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    WoundedStateEvent req;
    req.sub = WoundedSub::rescue_request;
    req.target_id = target_id;
    req.actor_id = session.local_player_id();
    req.medkit_section = medkit ? medkit : "";
    bool ok = false;
    if (session.is_host())
    {
        const bool granted = host_life_arbiter.request_rescue(target_id, req.actor_id, req.medkit_section);
        WoundedStateEvent res = req;
        res.sub = WoundedSub::rescue_result;
        res.granted = granted;
        ok = session.send_wounded_state(res);
        if (granted)
        {
            consume_local_rescue_medkit(req.medkit_section);
            host_life_arbiter.complete_rescue(target_id);
            wounded_player_ids.erase(target_id);
            WoundedStateEvent exit_ev;
            exit_ev.sub = WoundedSub::exit;
            exit_ev.target_id = target_id;
            exit_ev.actor_id = req.actor_id;
            exit_ev.exit_reason = WoundedExitReason::rescued;
            exit_ev.medkit_section = req.medkit_section;
            session.send_wounded_state(exit_ev);
        }
    }
    else
    {
        ok = session.send_wounded_state(req);
    }
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}
}

namespace
{
CInventoryOwner* live_npc(std::uint16_t id)
{
    auto* object = Level().Objects.net_Find(id);
    if (!object || object->getDestroy() || smart_cast<CActor*>(object))
        return nullptr;
    auto* npc = smart_cast<CInventoryOwner*>(object);
    return npc && npc->is_alive() ? npc : nullptr;
}

bool valid_npc_request(std::uint64_t player, const NpcLock& lock)
{
    auto* npc = live_npc(lock.npc);
    const auto it = host_peers.find(player);
    if (!npc || it == host_peers.end() || !it->second.saw_peer_live || it->second.dead ||
        it->second.avatar_id == no_entity_id)
        return false;
    auto* avatar = Level().Objects.net_Find(it->second.avatar_id);
    if (!avatar || avatar->getDestroy() ||
        avatar->Position().distance_to_sqr(Level().Objects.net_Find(lock.npc)->Position()) > 36.f)
        return false;
    return lock.purpose == NpcPurpose::talk ? npc->IsTalkEnabled() : npc->IsTradeEnabled();
}

void release_guest_lock(NpcLock lock)
{
    if (!session.send_npc_lock_event({MessageType::NPC_UNLOCK, lock}))
        session.fail_env_sync("Cannot release NPC lock");
}

void tick_npc_locks()
{
    if (session.is_host())
    {
        std::vector<NpcLockBook::Claim> expired;
        for (const auto& claim : npc_claims.entries())
            if (!valid_npc_request(claim.owner, claim.lock))
                expired.push_back(claim);
        for (const auto& claim : expired)
        {
            npc_claims.release(claim.owner, claim.lock);
            session.send_npc_lock_event({MessageType::NPC_UNLOCK, claim.lock}, claim.owner);
        }
        for (const auto& [player, event] : session.take_npc_lock_events())
        {
            if (event.type == MessageType::NPC_UNLOCK)
            {
                npc_claims.release(player, event.lock);
                continue;
            }
            auto* npc = live_npc(event.lock.npc);
            const bool granted = npc && !npc->IsTalking() && !npc->IsTrading() &&
                valid_npc_request(player, event.lock) && npc_claims.acquire(player, event.lock);
            if (!session.send_npc_lock_event({MessageType::NPC_LOCK_RESULT, event.lock, granted}, player) && granted)
                npc_claims.release(player, event.lock);
        }
        return;
    }

    auto* actor = Actor();
    if (pending_npc && (std::chrono::steady_clock::now() >= npc_deadline || !actor->g_Alive()))
    {
        const auto lock = *pending_npc;
        pending_npc.reset();
        release_guest_lock(lock);
    }
    for (const auto& response : session.take_npc_lock_events())
    {
        const auto& event = response.value;
        if (event.type == MessageType::NPC_UNLOCK)
        {
            if (active_npc == event.lock)
            {
                active_npc.reset();
                if (auto* npc = live_npc(event.lock.npc); npc && npc->IsTrading())
                    npc->StopTrading();
                if (actor->IsTalking() && actor->GetTalkPartner() &&
                    actor->GetTalkPartner()->object_id() == event.lock.npc)
                    actor->StopTalk();
            }
            continue;
        }
        if (pending_npc != event.lock)
        {
            if (event.granted && active_npc != event.lock)
                release_guest_lock(event.lock);
            continue;
        }
        pending_npc.reset();
        if (!event.granted)
        {
            show_guest_rule_denied("ui_xrr_npc_busy");
            continue;
        }
        auto* npc = live_npc(event.lock.npc);
        auto* ui = smart_cast<CUIGameSP*>(CurrentGameUI());
        if (!npc || !ui || !actor->g_Alive() || actor->IsTalking() || ui->TopInputReceiver() ||
            actor->Position().distance_to_sqr(Level().Objects.net_Find(event.lock.npc)->Position()) > 36.f)
        {
            release_guest_lock(event.lock);
            continue;
        }
        active_npc = event.lock;
        if (event.lock.purpose == NpcPurpose::talk)
            actor->RunTalkDialog(npc, false);
        else
            ui->StartTrade(actor, npc);
    }
    if (active_npc)
    {
        auto* npc = live_npc(active_npc->npc);
        if (!npc || !actor->g_Alive() || (!npc->IsTrading() &&
            (!actor->IsTalking() || actor->GetTalkPartner() != npc)))
        {
            const auto lock = *active_npc;
            active_npc.reset();
            release_guest_lock(lock);
        }
    }
}
}

bool allow_npc_interaction(CInventoryOwner* partner, bool trade)
{
    if (partner && smart_cast<const CXrrPeerAvatar*>(partner))
        return false;
    if (session.state() != LanSession::State::connected || !partner)
        return true;
    const auto id = partner->object_id();
    if (session.is_host())
    {
        for (const auto& claim : npc_claims.entries())
            if (claim.lock.npc == id)
                return show_guest_rule_denied("ui_xrr_npc_busy");
        return true;
    }
    if (!is_creature_mirror(id))
        return true;
    if (active_npc)
        return active_npc->npc == id && (trade || active_npc->purpose == NpcPurpose::talk);
    if (!peer_live_sent || pending_npc)
        return false;
    if (++npc_token == 0)
        ++npc_token;
    const NpcLock request{id, trade ? NpcPurpose::trade : NpcPurpose::talk, npc_token};
    if (session.send_npc_lock_event({MessageType::NPC_LOCK, request}))
    {
        pending_npc = request;
        npc_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    }
    return false;
}

void on_guest_trade_open(CInventoryOwner* partner)
{
    if (session.state() != LanSession::State::connected || session.is_host() || !partner || !peer_live_sent)
        return;
    const auto id = partner->object_id();
    if (!is_creature_mirror(id) || !active_npc || active_npc->npc != id)
        return;
    session.send_container_open({ContainerKind::npc, id});
}

void on_guest_container_open(CInventoryOwner* partner, CInventoryBox* box)
{
    if (session.state() != LanSession::State::connected || session.is_host() || !peer_live_sent)
        return;
    if (partner)
    {
        const auto id = partner->object_id();
        if (is_leasable_id(id) && !partner->is_alive())
            session.send_container_open({ContainerKind::corpse, id});
    }
    else if (box)
    {
        const auto id = box->ID();
        if (is_leasable_id(id))
            session.send_container_open({ContainerKind::box, id});
    }
}

bool intercept_guest_trade_item(
    CInventoryOwner* partner, CInventoryItem* item, bool is_buy, bool is_gift, std::uint32_t price)
{
    if (session.state() != LanSession::State::connected || session.is_host() || !partner || !item)
        return false;
    const auto npc_id = partner->object_id();
    if (!is_creature_mirror(npc_id))
        return false;
    if (!peer_live_sent || !active_npc || active_npc->npc != npc_id)
        return true;
    const auto item_id = item->object_id();
    if (!is_leasable_id(item_id))
        return true;
    if (++guest_trade_req_seq == 0)
        ++guest_trade_req_seq;
    const std::uint32_t req_id = guest_trade_req_seq;
    if (is_buy)
    {
        session.send_item_intent({ItemIntentOp::buy, item_id, npc_id, {}, req_id, price});
        return true;
    }
    WireBytes row;
    if (!capture_guest_item_row_for_parent(item_id, npc_id, row))
        return true;
    const ItemIntentOp op = is_gift ? ItemIntentOp::gift : ItemIntentOp::sell;
    if (session.send_item_intent({op, item_id, npc_id, std::move(row), req_id, is_gift ? 0u : price}))
        guest_pending_sells[req_id] = {item_id, npc_id};
    return true;
}

void register_lan_commands()
{
    register_settings_commands(on_settings_changed, []() { return session.state() == LanSession::State::connected; });
    set_emote_hooks(
        [](const char* base, GestureEdge edge, const char* sound) -> bool
        {
            if (session.state() != LanSession::State::connected || !base || !base[0])
                return false;
            return session.send_peer_anim({
                session.local_player_id(),
                encode_phased_gesture_tag(base, edge),
                sound ? sound : "",
            });
        },
        []() -> bool
        {
            return session.state() == LanSession::State::connected;
        });
    static LanCommand host("xrr_host", "[steam | UDP port]", [](LPCSTR args)
    {
        std::string_view raw(args ? args : "");
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
            raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
            raw.remove_suffix(1);
        if (raw.empty())
        {
            const char* mode = "none";
            report_start(start_host_auto(xrr_lan_port(), mode));
            return;
        }
        if (raw == "steam" || raw == "STEAM")
        {
            report_start(start_steam(true, 0));
            return;
        }
        report_start(start_lan(true, "0.0.0.0:" + std::string(raw)));
    });
    static LanCommand join("xrr_join", "IPv4:port | SteamID64", [](LPCSTR args)
    {
        report_start(start_join_auto(args ? args : ""));
    });
    static LanCommand steam_retry("xrr_steam_retry", "(no arguments)", [](LPCSTR)
    {
        steam_attempted = false;
        steam_init_error.clear();
        sync_runtime_settings();
        if (steam_transport && steam_transport->has_p2p())
            Msg("[xrRazom] Steam ready (AppID %u, steam64=%llu, overlay_enabled=%d)",
                steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()),
                int(steam_transport->is_overlay_enabled()));
        else
            Msg("![xrRazom] Steam unavailable: %s",
                steam_init_error.empty() ? "Steam mode disabled or client not running" : steam_init_error.c_str());
    });
    static LanCommand steam_invite("xrr_steam_invite", "[SteamID64]", [](LPCSTR args)
    {
        if (!steam_transport || !steam_transport->has_p2p())
        {
            Msg("![xrRazom] Steam is unavailable");
            return;
        }
        if (session.state() == LanSession::State::idle || !session.is_p2p_session())
        {
            Msg("![xrRazom] Host or join a Steam session first");
            return;
        }
        const std::string connect_str = active_steam_connect_string();
        std::string_view raw(args ? args : "");
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
            raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
            raw.remove_suffix(1);
        if (!raw.empty())
        {
            const auto target = parse_steam_id64(raw);
            if (!target)
            {
                Msg("![xrRazom] Invalid SteamID64");
                return;
            }
            const bool ok = steam_transport->invite_user(*target, connect_str);
            Msg(ok ? "[xrRazom] Steam invite sent to %llu" : "![xrRazom] Failed to send Steam invite to %llu",
                static_cast<unsigned long long>(*target));
            return;
        }
        if (!steam_transport->open_invite_overlay(connect_str))
            Msg("![xrRazom] Steam overlay is unavailable (use xrr_steam_invite <SteamID64> or Co-op menu)");
    });
    static LanCommand steam_overlay("xrr_steam_overlay", "[Friends|Community|Players|Settings]", [](LPCSTR args)
    {
        if (!steam_transport || !steam_transport->has_p2p())
        {
            Msg("![xrRazom] Steam is unavailable");
            return;
        }
        std::string_view dlg(args ? args : "");
        while (!dlg.empty() && (dlg.front() == ' ' || dlg.front() == '\t'))
            dlg.remove_prefix(1);
        while (!dlg.empty() && (dlg.back() == ' ' || dlg.back() == '\t'))
            dlg.remove_suffix(1);
        if (!steam_transport->open_overlay(dlg.empty() ? std::string_view("Friends") : dlg))
            Msg("![xrRazom] Steam overlay is unavailable (restart via Steam or xrr_steam_relaunch)");
    });
    static LanCommand steam_relaunch("xrr_steam_relaunch", "(no arguments)", [](LPCSTR)
    {
        if (!xrr_online_enabled() || !xrr_steam_enabled())
        {
            Msg("![xrRazom] Enable xrr_online and xrr_steam first");
            return;
        }
        if (Console)
            Console->Execute("cfg_save");
        xr_request_relaunch_self();
    });
    static LanCommand leave("xrr_leave", "(no arguments)", [](LPCSTR) { close_lan(); });
    static LanCommand status("xrr_status", "(no arguments)", [](LPCSTR)
    {
        const auto error = session.error();
        const char* transport_label = !xrr_online_enabled() ? "Offline"
            : (session.is_p2p_session() ? "Steam" : (session.is_host() ? "Host" : "LAN"));
        Msg("[xrRazom] %s %s%s%.*s (online=%d steam=%d ready=%d max_players=%d)",
            transport_label, state_name(session.state()),
            error.empty() ? "" : ": ", static_cast<int>(error.size()), error.data(),
            int(xrr_online_enabled()), int(xrr_steam_enabled()),
            int(steam_transport != nullptr), xrr_max_players());
        if (session.character_state() == LanSession::CharacterState::selected)
            Msg("[xrRazom] WORLD_ROWS %s", world_rows_status_name());
    });
    static LanCommand name("xrr_name", "[nickname]", [](LPCSTR args)
    {
        if (!args || !*args)
        {
            const auto current = load_local_nickname(session.is_host());
            Msg("[xrRazom] Nickname: %s", current.c_str());
            return;
        }
        const std::string utf8_name = to_utf8_input(args);
        if (!valid_peer_nickname(utf8_name))
        {
            Msg("![xrRazom] Invalid nickname");
            return;
        }
        if (!session.is_host() && session.state() == LanSession::State::connected)
            session.send_player_name_change({NameChangeKind::request, utf8_name});
        else
            persist_local_nickname(utf8_name);
    });
    static LanCommand say("xrr_say", "<message>", [](LPCSTR args)
    {
        if (!args || !*args)
            return;
        if (session.state() != LanSession::State::connected)
        {
            Msg("![xrRazom] Not connected");
            return;
        }
        std::string mute_feedback;
        if (try_handle_voice_mute_command(args, mute_feedback))
        {
            local_chat_inbox.push_back({0, "", mute_feedback});
            Msg("[xrRazom][voice] %s", mute_feedback.c_str());
            return;
        }
        const std::string text = sanitize_chat_text(args);
        if (text.empty() || text.size() > max_chat_text_bytes)
        {
            Msg("![xrRazom] Invalid chat message");
            return;
        }
        const std::string sender = load_local_nickname(session.is_host());
        if (session.send_player_chat({session.local_player_id(), sender, text}))
            Msg("[xrRazom][Chat] %s: %s", sender.c_str(), text.c_str());
    });
    static LanCommand net_sim("xrr_net_sim", "off | <lag_ms> [loss_pct] [reorder_pct] [reorder_ms]", [](LPCSTR args)
    {
        std::string_view raw(args ? args : "");
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
            raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
            raw.remove_suffix(1);
        if (raw.empty())
        {
            const auto& cfg = session.net_sim();
            if (!cfg.active())
                Msg("[xrRazom] net_sim: off");
            else
                Msg("[xrRazom] net_sim: lag=%dms loss=%.1f%% reorder=%.1f%% (%dms)",
                    cfg.lag_ms, cfg.loss_pct, cfg.reorder_pct, cfg.reorder_ms);
            return;
        }
        if (raw == "off" || raw == "OFF" || raw == "Off" || raw == "0")
        {
            session.set_net_sim({});
            Msg("[xrRazom] net_sim: off");
            return;
        }
        NetSimConfig cfg{};
        char extra = 0;
        const std::string buf(raw);
        const int parsed = std::sscanf(buf.c_str(), "%d %f %f %d %c",
            &cfg.lag_ms, &cfg.loss_pct, &cfg.reorder_pct, &cfg.reorder_ms, &extra);
        if (parsed < 1 || parsed > 4 || !session.set_net_sim(cfg))
        {
            Msg("![xrRazom] Usage: xrr_net_sim off | <lag_ms> [loss_pct] [reorder_pct] [reorder_ms]");
            return;
        }
        if (!cfg.active())
            Msg("[xrRazom] net_sim: off");
        else
            Msg("[xrRazom] net_sim: lag=%dms loss=%.1f%% reorder=%.1f%% (%dms)",
                cfg.lag_ms, cfg.loss_pct, cfg.reorder_pct, cfg.reorder_ms);
    });
    Console->AddCommand(&host);
    Console->AddCommand(&join);
    Console->AddCommand(&steam_retry);
    Console->AddCommand(&leave);
    Console->AddCommand(&status);
    Console->AddCommand(&name);
    Console->AddCommand(&say);
    Console->AddCommand(&net_sim);
}

int lua_set_disguise(lua_State* lua)
{
    const bool active = lua_toboolean(lua, 1) != 0;
    const char* community = luaL_optstring(lua, 2, "");
    if (session.state() != LanSession::State::connected ||
        !valid_npc_text(community ? community : "", max_npc_text_len, !active))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const PeerDisguise disg{session.local_player_id(), community ? community : "", active};
    bool ok = false;
    if (session.is_host())
    {
        ok = disguise_book.set_disguise(disg.player_id, disg.active, disg.community) &&
            session.send_disguise_mirror(disg);
    }
    else
    {
        ok = session.send_peer_disguise(disg);
        if (ok)
            disguise_book.set_disguise(disg.player_id, disg.active, disg.community);
    }
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

std::uint16_t find_avatar_id_for_player(std::uint64_t player_id);

int lua_expose_disguise(lua_State* lua)
{
    const char* target_str = luaL_checkstring(lua, 1);
    const auto spotter_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 2));
    std::uint64_t target_id = 0;
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !target_str || std::sscanf(target_str, "%llu", &target_id) != 1 ||
        target_id == 0 || !is_leasable_id(spotter_id))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const bool changed = disguise_book.expose(target_id);
    if (changed)
    {
        std::string_view eff = disguise_book.effective_community(target_id);
        if (eff.empty())
        {
            if (target_id == session.local_player_id())
                eff = host_local_faction.empty() ? std::string_view("stalker") : std::string_view(host_local_faction);
            else if (const auto it = host_peers.find(target_id); it != host_peers.end() && !it->second.faction.empty())
                eff = it->second.faction;
            else
                eff = "stalker";
        }
        if (target_id == session.local_player_id())
        {
            call_stage5_disguise_exposed(spotter_id);
        }
        else
        {
            if (auto it = host_peers.find(target_id); it != host_peers.end() && it->second.avatar_id != no_entity_id)
            {
                if (!apply_peer_avatar_community(it->second.avatar_id, eff))
                    it->second.avatar_identity_dirty = true;
            }
            session.send_disguise_expose_to(target_id, {target_id, spotter_id});
        }
        session.send_disguise_mirror({target_id, {}, false}, target_id);
    }
    lua_pushboolean(lua, changed ? 1 : 0);
    return 1;
}

int lua_disguise_status(lua_State* lua)
{
    std::uint64_t player_id = session.local_player_id();
    if (lua_gettop(lua) >= 1 && lua_isstring(lua, 1))
    {
        const char* s = lua_tostring(lua, 1);
        std::uint64_t parsed = 0;
        if (s && std::sscanf(s, "%llu", &parsed) == 1)
            player_id = parsed;
    }
    const auto entry = disguise_book.get(player_id);
    lua_pushboolean(lua, entry && entry->active ? 1 : 0);
    lua_pushstring(lua, entry ? entry->disguise_community.c_str() : "");
    lua_pushboolean(lua, entry && entry->exposed ? 1 : 0);
    return 3;
}

int lua_set_faction(lua_State* lua)
{
    const char* faction = luaL_checkstring(lua, 1);
    if (session.state() != LanSession::State::connected ||
        !valid_npc_text(faction ? faction : "", max_npc_text_len, false))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const std::string fac(faction);
    disguise_book.set_faction(session.local_player_id(), fac);
    bool ok = false;
    if (session.is_host())
    {
        host_local_faction = fac;
        broadcast_player_roster();
        ok = true;
    }
    else
    {
        ok = session.send_peer_faction_change({session.local_player_id(), fac});
        if (ok)
            session.set_peer_faction(session.local_player_id(), fac);
    }
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_set_community_relation(lua_State* lua)
{
    const char* from = luaL_checkstring(lua, 1);
    const char* to = luaL_checkstring(lua, 2);
    const auto value = static_cast<std::int32_t>(luaL_checkinteger(lua, 3));
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !valid_npc_text(from ? from : "", max_npc_text_len, false) ||
        !valid_npc_text(to ? to : "", max_npc_text_len, false))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    community_relations_book.set(from, to, value);
    CommunityRelations delta{false, {{from, to, value}}};
    lua_pushboolean(lua, session.send_community_relations(delta) ? 1 : 0);
    return 1;
}

int lua_set_npc_community(lua_State* lua)
{
    const auto npc_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const char* community = luaL_checkstring(lua, 2);
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(npc_id) || !valid_npc_text(community ? community : "", max_npc_text_len, false))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    npc_community_state[npc_id] = community;
    lua_pushboolean(lua, session.send_npc_community_change({npc_id, community}) ? 1 : 0);
    return 1;
}

int lua_npc_flags(lua_State* lua)
{
    const auto npc_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const auto it = npc_flags_state.find(npc_id);
    lua_pushboolean(lua, it == npc_flags_state.end() || it->second.talkable ? 1 : 0);
    lua_pushboolean(lua, it == npc_flags_state.end() || it->second.tradeable ? 1 : 0);
    return 2;
}

int lua_set_npc_flags(lua_State* lua)
{
    const auto npc_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const bool talkable = lua_toboolean(lua, 2) != 0;
    const bool tradeable = lua_toboolean(lua, 3) != 0;
    if (!session.is_host() || session.state() != LanSession::State::connected || !is_leasable_id(npc_id))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const NpcFlags flags{npc_id, talkable, tradeable};
    npc_flags_state[npc_id] = flags;
    lua_pushboolean(lua, session.send_npc_flags(flags) ? 1 : 0);
    return 1;
}

int lua_broadcast_npc_script_anim(lua_State* lua)
{
    const auto npc_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const auto flags = static_cast<std::uint8_t>(luaL_checkinteger(lua, 2));
    const char* anim = luaL_optstring(lua, 3, "");
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_npc_script_anim({npc_id, flags, anim ? anim : ""}) ? 1 : 0);
    return 1;
}

int lua_broadcast_npc_sound(lua_State* lua)
{
    const auto entity_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const char* path = luaL_checkstring(lua, 2);
    const float vol = static_cast<float>(luaL_optnumber(lua, 3, 1.0));
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    CreatureVec3 pos{};
    if (const auto* obj = g_pGameLevel ? Level().Objects.net_Find(entity_id) : nullptr; obj && !obj->getDestroy())
        pos = {obj->Position().x, obj->Position().y, obj->Position().z};
    lua_pushboolean(lua, session.send_npc_sound({entity_id, path ? path : "", pos, vol}) ? 1 : 0);
    return 1;
}

int lua_tele_owner(lua_State* lua)
{
    const auto object_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const auto owner = session.is_host() ? host_tele_book.owner(object_id)
        : (mirror_tele_owners.contains(object_id)
               ? std::optional<std::uint16_t>{mirror_tele_owners.at(object_id)}
               : std::nullopt);
    if (!owner)
        lua_pushnil(lua);
    else
        lua_pushinteger(lua, *owner);
    return 1;
}

int lua_request_time_advance(lua_State* lua)
{
    const auto delta_seconds = static_cast<std::uint32_t>(luaL_checkinteger(lua, 1));
    if (session.state() != LanSession::State::connected || delta_seconds == 0 ||
        delta_seconds > max_time_advance_seconds)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (session.is_host())
    {
        advance_host_game_time_seconds(delta_seconds);
        lua_pushboolean(lua, 1);
        return 1;
    }
    const std::uint32_t req_id = ++stage6_time_req_seq ? stage6_time_req_seq : ++stage6_time_req_seq;
    lua_pushboolean(lua, session.send_time_advance_request({req_id, delta_seconds}) ? 1 : 0);
    return 1;
}

int lua_request_sleep(lua_State* lua)
{
    const auto hours = static_cast<std::uint32_t>(luaL_checkinteger(lua, 1));
    const bool ready = lua_gettop(lua) < 2 || lua_toboolean(lua, 2) != 0;
    if (session.state() != LanSession::State::connected || hours == 0 || hours > max_sleep_hours)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (session.is_host())
    {
        const auto voters = active_sleep_voters();
        const auto res = stage6_sleep_votes.set_vote(session.local_player_id(), hours, ready, voters);
        if (res)
            complete_host_sleep_if_ready(res);
        else if (ready)
            call_stage6_sleep_waiting(hours, stage6_sleep_votes.ready_count(), voters.size());
        lua_pushboolean(lua, 1);
        return 1;
    }
    const std::uint32_t req_id = ++stage6_sleep_req_seq ? stage6_sleep_req_seq : ++stage6_sleep_req_seq;
    lua_pushboolean(lua, session.send_sleep_request({req_id, hours, ready}) ? 1 : 0);
    return 1;
}

int lua_emission_state(lua_State* lua)
{
    const auto kind = static_cast<EmissionKind>(luaL_checkinteger(lua, 1));
    const auto st = stage6_emissions.get(kind);
    if (!st)
    {
        lua_pushnil(lua);
        return 1;
    }
    lua_pushinteger(lua, static_cast<lua_Integer>(st->phase));
    lua_pushinteger(lua, static_cast<lua_Integer>(st->elapsed_ms));
    lua_pushinteger(lua, static_cast<lua_Integer>(st->duration_ms));
    lua_pushinteger(lua, static_cast<lua_Integer>(st->seed));
    return 4;
}

int lua_set_emission_state(lua_State* lua)
{
    const auto kind = static_cast<EmissionKind>(luaL_checkinteger(lua, 1));
    const auto phase = static_cast<EmissionPhase>(luaL_checkinteger(lua, 2));
    const auto elapsed_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 3, 0));
    const auto duration_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 4, 0));
    const auto seed = static_cast<std::uint32_t>(luaL_optinteger(lua, 5, 0));
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        (kind != EmissionKind::surge && kind != EmissionKind::psi_storm) ||
        static_cast<std::uint8_t>(phase) > static_cast<std::uint8_t>(EmissionPhase::ending))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const EmissionState st{kind, phase, elapsed_ms, duration_ms, seed};
    stage6_emissions.set(st);
    voice_set_emission(kind == EmissionKind::psi_storm, phase != EmissionPhase::idle);
    lua_pushboolean(lua, session.send_emission(st) ? 1 : 0);
    return 1;
}

int lua_set_zone_state(lua_State* lua)
{
    const auto zone_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const auto state = static_cast<std::uint8_t>(luaL_checkinteger(lua, 2));
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !valid_stage6_entity_id(zone_id) || state > max_zone_state_value)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    stage6_anomaly_zones.set_state(zone_id, state);
    lua_pushboolean(lua, session.send_zone_state({zone_id, state}) ? 1 : 0);
    return 1;
}

int lua_broadcast_anomaly_zones(lua_State* lua)
{
    const auto generation = static_cast<std::uint32_t>(luaL_checkinteger(lua, 1));
    const bool is_snapshot = lua_toboolean(lua, 2) != 0;
    luaL_checktype(lua, 3, LUA_TTABLE);
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    AnomalyZonesSync sync{generation, is_snapshot, {}};
    const std::size_t n = lua_objlen(lua, 3);
    for (std::size_t i = 1; i <= n && sync.zones.size() < max_stage6_zones_per_packet; ++i)
    {
        lua_rawgeti(lua, 3, static_cast<int>(i));
        if (lua_istable(lua, -1))
        {
            lua_getfield(lua, -1, "id");
            const auto id = static_cast<std::uint16_t>(lua_tointeger(lua, -1));
            lua_pop(lua, 1);
            lua_getfield(lua, -1, "section");
            const char* sec = lua_tostring(lua, -1);
            const std::string section = sec ? sec : "";
            lua_pop(lua, 1);
            lua_getfield(lua, -1, "state");
            const auto state = static_cast<std::uint8_t>(lua_tointeger(lua, -1));
            lua_pop(lua, 1);
            lua_getfield(lua, -1, "enabled");
            const bool enabled = lua_isnil(lua, -1) ? (state != max_zone_state_value) : (lua_toboolean(lua, -1) != 0);
            lua_pop(lua, 1);
            if (valid_stage6_entity_id(id) && valid_stage6_text(section, max_stage6_text_len, true) &&
                state <= max_zone_state_value)
                sync.zones.push_back({id, section, state, enabled});
        }
        lua_pop(lua, 1);
    }
    stage6_anomaly_zones.apply(sync);
    lua_pushboolean(lua, session.send_anomaly_zones_sync(sync) ? 1 : 0);
    return 1;
}

int lua_broadcast_pulse_anomaly(lua_State* lua)
{
    const auto zone_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const float x = static_cast<float>(luaL_checknumber(lua, 2));
    const float y = static_cast<float>(luaL_checknumber(lua, 3));
    const float z = static_cast<float>(luaL_checknumber(lua, 4));
    const float intensity = static_cast<float>(luaL_optnumber(lua, 5, 1.0));
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_pulse_anomaly({zone_id, {x, y, z}, intensity}) ? 1 : 0);
    return 1;
}

int lua_broadcast_world_effector(lua_State* lua)
{
    const auto kind = static_cast<WorldEffectorKind>(luaL_checkinteger(lua, 1));
    const char* name = luaL_checkstring(lua, 2);
    const float intensity = static_cast<float>(luaL_optnumber(lua, 3, 1.0));
    const auto duration_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 4, 0));
    const bool loop = lua_toboolean(lua, 5) != 0;
    const bool stop = lua_toboolean(lua, 6) != 0;
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_world_effector({kind, name ? name : "", intensity, duration_ms, loop, stop}) ? 1 : 0);
    return 1;
}

int lua_broadcast_level_music(lua_State* lua)
{
    const char* track = luaL_optstring(lua, 1, "");
    const auto offset_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 2, 0));
    const bool stop = lua_toboolean(lua, 3) != 0;
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_level_music({track ? track : "", offset_ms, stop}) ? 1 : 0);
    return 1;
}

int lua_register_artifact_path(lua_State* lua)
{
    const auto af_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const char* path = luaL_checkstring(lua, 2);
    const auto start_idx = static_cast<std::uint16_t>(luaL_optinteger(lua, 3, 0));
    const float fx = static_cast<float>(luaL_optnumber(lua, 4, 0.0));
    const float fy = static_cast<float>(luaL_optnumber(lua, 5, 0.0));
    const float fz = static_cast<float>(luaL_optnumber(lua, 6, 0.0));
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !valid_stage6_entity_id(af_id) || !valid_stage6_text(path ? path : "", max_stage6_text_len, false))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    stage6_artifacts.set_path({af_id, path, start_idx, {fx, fy, fz}});
    lua_pushboolean(lua, 1);
    return 1;
}

int lua_report_artifact_pos(lua_State* lua)
{
    const auto af_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const float x = static_cast<float>(luaL_checknumber(lua, 2));
    const float y = static_cast<float>(luaL_checknumber(lua, 3));
    const float z = static_cast<float>(luaL_checknumber(lua, 4));
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const ArtifactPosEvent ev{af_id, ++stage6_art_pos_seq, {x, y, z}};
    stage6_artifacts.apply_pos(ev);
    lua_pushboolean(lua, session.send_artifact_pos(ev) ? 1 : 0);
    return 1;
}

int lua_report_artifact_reveal(lua_State* lua)
{
    const auto af_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const bool visible = lua_toboolean(lua, 2) != 0;
    if (session.state() != LanSession::State::connected || !valid_stage6_entity_id(af_id))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    stage6_artifacts.set_visible(af_id, visible);
    lua_pushboolean(lua, session.send_artifact_reveal({af_id, visible}) ? 1 : 0);
    return 1;
}

int lua_report_detector_beep(lua_State* lua)
{
    const auto af_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const float freq = static_cast<float>(luaL_optnumber(lua, 2, 1.0));
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_detector_beep({session.local_player_id(), af_id, freq}) ? 1 : 0);
    return 1;
}

int lua_request_teleport(lua_State* lua)
{
    const char* target_level = luaL_optstring(lua, 1, "");
    const auto gvid = static_cast<std::uint16_t>(luaL_checkinteger(lua, 2));
    const auto lvid = static_cast<std::uint32_t>(luaL_checkinteger(lua, 3));
    const float x = static_cast<float>(luaL_checknumber(lua, 4));
    const float y = static_cast<float>(luaL_checknumber(lua, 5));
    const float z = static_cast<float>(luaL_checknumber(lua, 6));
    const float yaw = static_cast<float>(luaL_optnumber(lua, 7, 0.0));
    if (session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const std::uint32_t req_id = ++stage6_teleport_req_seq ? stage6_teleport_req_seq : ++stage6_teleport_req_seq;
    lua_pushboolean(lua, session.send_peer_teleport_request({req_id, target_level ? target_level : "", gvid, lvid, {x, y, z}, yaw}) ? 1 : 0);
    return 1;
}

int lua_broadcast_teleport_all(lua_State* lua)
{
    const auto gvid = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const auto lvid = static_cast<std::uint32_t>(luaL_checkinteger(lua, 2));
    const float x = static_cast<float>(luaL_checknumber(lua, 3));
    const float y = static_cast<float>(luaL_checknumber(lua, 4));
    const float z = static_cast<float>(luaL_checknumber(lua, 5));
    const float yaw = static_cast<float>(luaL_optnumber(lua, 6, 0.0));
    const float radius = static_cast<float>(luaL_optnumber(lua, 7, 0.0));
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const std::uint32_t req_id = ++stage6_teleport_req_seq ? stage6_teleport_req_seq : ++stage6_teleport_req_seq;
    const TeleportAllEvent ev{req_id, gvid, lvid, {x, y, z}, yaw, radius};
    apply_stage6_teleport_all_local(ev);
    lua_pushboolean(lua, session.send_teleport_all(ev) ? 1 : 0);
    return 1;
}

int lua_alife_teleport(lua_State* lua)
{
    const auto entity_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const char* section = luaL_checkstring(lua, 2);
    const auto gvid = static_cast<std::uint16_t>(luaL_checkinteger(lua, 3));
    const auto lvid = static_cast<std::uint32_t>(luaL_checkinteger(lua, 4));
    const float x = static_cast<float>(luaL_checknumber(lua, 5));
    const float y = static_cast<float>(luaL_checknumber(lua, 6));
    const float z = static_cast<float>(luaL_checknumber(lua, 7));
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const AlifeTeleportEvent ev{entity_id, section ? section : "", gvid, lvid, {x, y, z}};
    if (session.is_host())
        apply_stage6_alife_teleport_local(ev);
    lua_pushboolean(lua, session.send_alife_teleport(ev) ? 1 : 0);
    return 1;
}

int lua_broadcast_restrictor_effect(lua_State* lua)
{
    const auto restrictor_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const auto action = static_cast<std::uint8_t>(luaL_checkinteger(lua, 2));
    const char* condlist = luaL_checkstring(lua, 3);
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_restrictor_effect({restrictor_id, action, condlist ? condlist : ""}) ? 1 : 0);
    return 1;
}

int lua_report_route_opened(lua_State* lua)
{
    const char* from = luaL_checkstring(lua, 1);
    const char* to = luaL_checkstring(lua, 2);
    if (session.state() != LanSession::State::connected ||
        !valid_stage6_text(from ? from : "", max_stage6_text_len, false) ||
        !valid_stage6_text(to ? to : "", max_stage6_text_len, false))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const RoutePair rp{from, to};
    stage6_routes.add(rp);
    lua_pushboolean(lua, session.send_route_opened(rp) ? 1 : 0);
    return 1;
}

int lua_has_route(lua_State* lua)
{
    const char* from = luaL_checkstring(lua, 1);
    const char* to = luaL_checkstring(lua, 2);
    lua_pushboolean(lua, stage6_routes.has(from ? from : "", to ? to : "") ? 1 : 0);
    return 1;
}

int lua_my_color(lua_State* lua)
{
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_player_color(session.local_player_id())));
    return 1;
}

int lua_player_color(lua_State* lua)
{
    const auto pid = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_player_color(pid)));
    return 1;
}

int lua_place_ping(lua_State* lua)
{
    const auto kind = static_cast<PlayerTagKind>(luaL_checkinteger(lua, 1));
    const bool hostile = lua_toboolean(lua, 2) != 0;
    const auto entity_id = static_cast<std::uint16_t>(luaL_optinteger(lua, 3, 0xffff));
    const char* level_name = luaL_optstring(lua, 4, "");
    const float x = static_cast<float>(luaL_optnumber(lua, 5, 0.0));
    const float y = static_cast<float>(luaL_optnumber(lua, 6, 0.0));
    const float z = static_cast<float>(luaL_optnumber(lua, 7, 0.0));
    const auto dur_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 8, 12000));
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto my_id = session.local_player_id();
    PlayerTagEvent ev;
    ev.op = PlayerTagOp::place;
    ev.owner = my_id;
    ev.nick = std::string(session.local_nickname());
    ev.kind = kind;
    ev.hostile = hostile;
    ev.entity_id = entity_id;
    ev.level = level_name ? level_name : "";
    ev.pos = {x, y, z};
    ev.duration_ms = dur_ms;
    ev.color = stage7_player_color(my_id);
    if (stage7_pings.place(ev, Device.dwTimeGlobal))
    {
        apply_stage7_ping_spot(ev);
        stage7_ping_arrows_dirty = true;
        lua_pushboolean(lua, session.send_player_tag(ev) ? 1 : 0);
    }
    else
    {
        remove_stage7_ping_spot(my_id);
        stage7_ping_arrows_dirty = true;
        PlayerTagEvent rm;
        rm.op = PlayerTagOp::remove;
        rm.owner = my_id;
        lua_pushboolean(lua, session.send_player_tag(rm) ? 1 : 0);
    }
    return 1;
}

int lua_remove_ping(lua_State* lua)
{
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto my_id = session.local_player_id();
    stage7_pings.remove(my_id);
    remove_stage7_ping_spot(my_id);
    stage7_ping_arrows_dirty = true;
    PlayerTagEvent rm;
    rm.op = PlayerTagOp::remove;
    rm.owner = my_id;
    lua_pushboolean(lua, session.send_player_tag(rm) ? 1 : 0);
    return 1;
}

int lua_active_pings(lua_State* lua)
{
    const auto all = stage7_pings.all();
    lua_createtable(lua, static_cast<int>(all.size()), 0);
    for (std::size_t i = 0; i < all.size(); ++i)
    {
        const auto& t = all[i].tag;
        lua_createtable(lua, 0, 10);
        lua_pushnumber(lua, static_cast<lua_Number>(t.owner));
        lua_setfield(lua, -2, "owner");
        lua_pushlstring(lua, t.nick.data(), t.nick.size());
        lua_setfield(lua, -2, "nick");
        lua_pushinteger(lua, static_cast<lua_Integer>(t.kind));
        lua_setfield(lua, -2, "kind");
        lua_pushboolean(lua, t.hostile ? 1 : 0);
        lua_setfield(lua, -2, "hostile");
        lua_pushinteger(lua, static_cast<lua_Integer>(t.entity_id));
        lua_setfield(lua, -2, "entity_id");
        lua_pushlstring(lua, t.level.data(), t.level.size());
        lua_setfield(lua, -2, "level");
        lua_pushnumber(lua, t.pos.x);
        lua_setfield(lua, -2, "x");
        lua_pushnumber(lua, t.pos.y);
        lua_setfield(lua, -2, "y");
        lua_pushnumber(lua, t.pos.z);
        lua_setfield(lua, -2, "z");
        lua_pushinteger(lua, static_cast<lua_Integer>(t.color ? t.color : stage7_player_color(t.owner)));
        lua_setfield(lua, -2, "color");
        lua_rawseti(lua, -2, static_cast<int>(i + 1));
    }
    return 1;
}

int lua_send_map_spot_delta(lua_State* lua)
{
    const auto op = static_cast<MapSpotDeltaOp>(luaL_checkinteger(lua, 1));
    const auto family = static_cast<MapSpotFamily>(luaL_checkinteger(lua, 2));
    const auto entity_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 3));
    const char* spot_type = luaL_checkstring(lua, 4);
    const char* hint = luaL_optstring(lua, 5, "");
    const char* section = luaL_optstring(lua, 6, "");
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    MapSpotDelta d{op, family, entity_id, spot_type ? spot_type : "", hint ? hint : "", section ? section : ""};
    stage7_map_spots.apply_delta(d);
    lua_pushboolean(lua, session.send_map_spot_delta(d) ? 1 : 0);
    return 1;
}

int lua_send_squad_delta(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto op = static_cast<SquadDeltaOp>(luaL_checkinteger(lua, 1));
    SquadEntry s;
    s.squad_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 2));
    s.commander_id = static_cast<std::uint16_t>(luaL_optinteger(lua, 3, 0xffff));
    s.faction = luaL_optstring(lua, 4, "");
    s.gvid = static_cast<std::uint16_t>(luaL_optinteger(lua, 5, 0xffff));
    s.lvid = static_cast<std::uint32_t>(luaL_optinteger(lua, 6, 0));
    s.pos = {
        static_cast<float>(luaL_optnumber(lua, 7, 0.0)),
        static_cast<float>(luaL_optnumber(lua, 8, 0.0)),
        static_cast<float>(luaL_optnumber(lua, 9, 0.0)),
    };
    const auto d = (op == SquadDeltaOp::remove) ? stage7_squads.remove(s.squad_id)
                 : (op == SquadDeltaOp::move)   ? stage7_squads.move(s)
                                                : stage7_squads.upsert(s);
    lua_pushboolean(lua, session.send_squad_registry(d) ? 1 : 0);
    return 1;
}

int lua_send_game_news(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    GameNewsEvent n;
    n.caption = luaL_optstring(lua, 1, "");
    n.text = luaL_checkstring(lua, 2);
    n.texture = luaL_optstring(lua, 3, "");
    n.delay_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 4, 0));
    n.show_time_ms = static_cast<std::uint32_t>(luaL_optinteger(lua, 5, 5000));
    n.news_type = static_cast<std::uint8_t>(luaL_optinteger(lua, 6, 0));
    n.sound = luaL_optstring(lua, 7, "");
    n.caption_is_key = lua_toboolean(lua, 8) != 0;
    n.text_is_key = lua_toboolean(lua, 9) != 0;
    lua_pushboolean(lua, session.send_game_news(n) ? 1 : 0);
    return 1;
}

int lua_send_peer_screen_msg(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto peer_id = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    const auto kind = static_cast<std::uint8_t>(luaL_checkinteger(lua, 2));
    const char* arg = luaL_optstring(lua, 3, "");
    lua_pushboolean(lua, session.send_peer_screen_msg_to(peer_id, {kind, arg ? arg : ""}) ? 1 : 0);
    return 1;
}

int lua_send_stat_increment(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto peer_id = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    const char* key = luaL_checkstring(lua, 2);
    const auto count = static_cast<std::uint8_t>(luaL_optinteger(lua, 3, 1));
    const auto rank_d = static_cast<std::int16_t>(luaL_optinteger(lua, 4, 0));
    const auto rep_d = static_cast<std::int16_t>(luaL_optinteger(lua, 5, 0));
    const StatIncrementEvent ev{key ? key : "", count, rank_d, rep_d};
    const bool ok = (peer_id == 0) ? session.send_stat_increment(ev) : session.send_stat_increment_to(peer_id, ev);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_request_ranking(lua_State* lua)
{
    if (session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto rank = static_cast<std::uint32_t>(luaL_checkinteger(lua, 1));
    lua_pushboolean(lua, session.send_ranking_request({rank}) ? 1 : 0);
    return 1;
}

int lua_send_ranking_response(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto peer_id = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    RankingResponse rsp;
    rsp.actor_place = static_cast<std::uint16_t>(luaL_checkinteger(lua, 2));
    if (lua_istable(lua, 3))
    {
        const int n = static_cast<int>(lua_objlen(lua, 3));
        for (int i = 1; i <= n && rsp.entries.size() < max_stage7_rankings; ++i)
        {
            lua_rawgeti(lua, 3, i);
            if (lua_istable(lua, -1))
            {
                RankingEntry e;
                auto get_str = [&](const char* k) -> std::string {
                    lua_getfield(lua, -1, k);
                    std::string out = lua_isstring(lua, -1) ? lua_tostring(lua, -1) : "";
                    lua_pop(lua, 1);
                    return out;
                };
                auto get_int = [&](const char* k) -> lua_Integer {
                    lua_getfield(lua, -1, k);
                    lua_Integer v = lua_isnumber(lua, -1) ? lua_tointeger(lua, -1) : 0;
                    lua_pop(lua, 1);
                    return v;
                };
                e.name = get_str("name");
                e.rank = static_cast<std::uint32_t>(get_int("rank"));
                e.comm = get_str("comm");
                e.rep = static_cast<std::int16_t>(get_int("rep"));
                e.icon = get_str("icon");
                e.rank_name = get_str("rank_name");
                e.rep_name = get_str("rep_name");
                rsp.entries.push_back(std::move(e));
            }
            lua_pop(lua, 1);
        }
    }
    lua_pushboolean(lua, session.send_ranking_response_to(peer_id, rsp) ? 1 : 0);
    return 1;
}

int lua_reveal_pda_stash(lua_State* lua)
{
    if (session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto box_id = static_cast<std::uint16_t>(luaL_checkinteger(lua, 1));
    const char* hint = luaL_optstring(lua, 2, "");
    lua_pushboolean(lua, session.send_pda_stash_reveal({box_id, hint ? hint : ""}) ? 1 : 0);
    return 1;
}

int lua_send_rf_bind(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    RfBindEvent rf;
    rf.is_bulk = lua_toboolean(lua, 1) != 0;
    if (lua_istable(lua, 2))
    {
        const int n = static_cast<int>(lua_objlen(lua, 2));
        for (int i = 1; i <= n && rf.stashes.size() < max_stage7_rf_entries; ++i)
        {
            lua_rawgeti(lua, 2, i);
            if (lua_istable(lua, -1))
            {
                lua_getfield(lua, -1, "level");
                const char* lvl = lua_isstring(lua, -1) ? lua_tostring(lua, -1) : "";
                lua_pop(lua, 1);
                lua_getfield(lua, -1, "id");
                const auto id = static_cast<std::uint16_t>(lua_tointeger(lua, -1));
                lua_pop(lua, 1);
                lua_getfield(lua, -1, "freq");
                const auto freq = static_cast<std::uint16_t>(lua_tointeger(lua, -1));
                lua_pop(lua, 1);
                rf.stashes.push_back({lvl ? lvl : "", id, freq});
            }
            lua_pop(lua, 1);
        }
    }
    if (lua_istable(lua, 3))
    {
        const int n = static_cast<int>(lua_objlen(lua, 3));
        for (int i = 1; i <= n && rf.targets.size() < max_stage7_rf_entries; ++i)
        {
            lua_rawgeti(lua, 3, i);
            if (lua_istable(lua, -1))
            {
                lua_getfield(lua, -1, "id");
                const auto id = static_cast<std::uint16_t>(lua_tointeger(lua, -1));
                lua_pop(lua, 1);
                lua_getfield(lua, -1, "freq");
                const auto freq = static_cast<std::uint16_t>(lua_tointeger(lua, -1));
                lua_pop(lua, 1);
                lua_getfield(lua, -1, "dist");
                const auto dist = static_cast<std::uint16_t>(lua_isnumber(lua, -1) ? lua_tointeger(lua, -1) : 200);
                lua_pop(lua, 1);
                rf.targets.push_back({id, freq, dist});
            }
            lua_pop(lua, 1);
        }
    }
    if (lua_istable(lua, 4))
    {
        const int n = static_cast<int>(lua_objlen(lua, 4));
        for (int i = 1; i <= n && rf.removed_targets.size() < max_stage7_rf_entries; ++i)
        {
            lua_rawgeti(lua, 4, i);
            rf.removed_targets.push_back(static_cast<std::uint16_t>(lua_tointeger(lua, -1)));
            lua_pop(lua, 1);
        }
    }
    stage7_progress.apply_rf_bind(rf);
    lua_pushboolean(lua, session.send_rf_bind(rf) ? 1 : 0);
    return 1;
}

int lua_send_radio_channel(lua_State* lua)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    const auto channel = static_cast<std::uint8_t>(luaL_checkinteger(lua, 1));
    const auto kind = static_cast<std::uint8_t>(luaL_checkinteger(lua, 2));
    const char* name = luaL_checkstring(lua, 3);
    const RadioChannelState ch{channel, kind, name ? name : ""};
    stage7_progress.set_radio_channel(ch);
    lua_pushboolean(lua, session.send_radio_channel_state(ch) ? 1 : 0);
    return 1;
}

int lua_report_achievement(lua_State* lua)
{
    const char* name = luaL_checkstring(lua, 1);
    if (session.state() != LanSession::State::connected || !name || !name[0])
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (!stage7_progress.earn_achievement(name))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_achievement_earned(name) ? 1 : 0);
    return 1;
}

int lua_report_encyclopedia(lua_State* lua)
{
    const char* section = luaL_checkstring(lua, 1);
    if (session.state() != LanSession::State::connected || !section || !section[0])
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    if (!stage7_progress.unlock_encyclopedia(section))
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    lua_pushboolean(lua, session.send_encyclopedia_unlocked(section) ? 1 : 0);
    return 1;
}

int lua_stage7_status(lua_State* lua)
{
    lua_createtable(lua, 0, 7);
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_map_spots.spot_count()));
    lua_setfield(lua, -2, "spots");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_map_spots.stash_count()));
    lua_setfield(lua, -2, "stashes");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_map_spots.tombstone_count()));
    lua_setfield(lua, -2, "tombstones");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_squads.size()));
    lua_setfield(lua, -2, "squads");
    lua_pushinteger(lua, static_cast<lua_Integer>(MapMarks().marks().size()));
    lua_setfield(lua, -2, "marks");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_pings.size()));
    lua_setfield(lua, -2, "pings");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage7_progress.rf_target_count()));
    lua_setfield(lua, -2, "rf_targets");
    return 1;
}

int lua_send_mine_plant(lua_State* lua)
{
    if (session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    PeerMinePlant p;
    p.section = luaL_checkstring(lua, 1);
    p.mode = static_cast<u8>(luaL_optinteger(lua, 2, 0));
    p.delay = static_cast<u8>(luaL_optinteger(lua, 3, 5));
    p.pos = {
        static_cast<float>(luaL_checknumber(lua, 4)),
        static_cast<float>(luaL_checknumber(lua, 5)),
        static_cast<float>(luaL_checknumber(lua, 6)),
    };
    p.lvid = static_cast<u32>(luaL_optinteger(lua, 7, 0));
    p.gvid = static_cast<u16>(luaL_optinteger(lua, 8, 0));
    lua_pushboolean(lua, session.send_peer_mine_plant(p) ? 1 : 0);
    return 1;
}

int lua_request_despawn(lua_State* lua)
{
    if (session.is_host() || session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        return 1;
    }
    DespawnRequest req;
    req.object_id = static_cast<u16>(luaL_checkinteger(lua, 1));
    req.section = luaL_checkstring(lua, 2);
    lua_pushboolean(lua, session.send_despawn_request(req) ? 1 : 0);
    return 1;
}

int lua_stage8_status(lua_State* lua)
{
    lua_createtable(lua, 0, 5);
    lua_pushinteger(lua, static_cast<lua_Integer>(stage8_destroyed.size()));
    lua_setfield(lua, -2, "destroyed");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage8_phys_kin.size()));
    lua_setfield(lua, -2, "kinematic");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage8_corpse_drags.size()));
    lua_setfield(lua, -2, "corpse_drags");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage8_corpse_poses.size()));
    lua_setfield(lua, -2, "corpse_streams");
    lua_pushinteger(lua, static_cast<lua_Integer>(stage8_world_objects.parked_count()));
    lua_setfield(lua, -2, "parked_spawns");
    return 1;
}

int lua_voice_talk_state(lua_State* lua)
{
    const auto pid = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    lua_pushinteger(lua, static_cast<lua_Integer>(voice_talk_state(pid)));
    return 1;
}

int lua_voice_mic_state(lua_State* lua)
{
    lua_pushinteger(lua, static_cast<lua_Integer>(voice_mic_state()));
    return 1;
}

int lua_voice_is_muted(lua_State* lua)
{
    const auto pid = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    lua_pushboolean(lua, voice_is_muted(pid) ? 1 : 0);
    return 1;
}

int lua_voice_set_muted(lua_State* lua)
{
    const auto pid = static_cast<std::uint64_t>(luaL_checknumber(lua, 1));
    const bool muted = lua_toboolean(lua, 2) != 0;
    lua_pushboolean(lua, voice_set_muted(pid, muted) ? 1 : 0);
    return 1;
}

int lua_voice_devices(lua_State* lua)
{
    const auto list = voice_list_capture_devices();
    lua_createtable(lua, static_cast<int>(list.size()), 0);
    for (std::size_t i = 0; i < list.size(); ++i)
    {
        lua_pushlstring(lua, list[i].data(), list[i].size());
        lua_rawseti(lua, -2, static_cast<int>(i + 1));
    }
    return 1;
}

int lua_voice_selftest(lua_State* lua)
{
    const bool on = lua_toboolean(lua, 1) != 0;
    const std::string err = voice_selftest_set(on, session.state() == LanSession::State::connected);
    lua_pushboolean(lua, err.empty() ? 1 : 0);
    lua_pushlstring(lua, err.data(), err.size());
    return 2;
}

int lua_voice_selftest_active(lua_State* lua)
{
    lua_pushboolean(lua, voice_selftest_active() ? 1 : 0);
    return 1;
}

int lua_voice_ptt(lua_State* lua)
{
    const bool down = lua_toboolean(lua, 1) != 0;
    on_voice_ptt_key(down);
    return 0;
}

int lua_voice_status(lua_State* lua)
{
    const auto snap = voice_status_snapshot();
    lua_createtable(lua, 0, 12);
    lua_pushboolean(lua, snap.enabled ? 1 : 0);
    lua_setfield(lua, -2, "enabled");
    lua_pushboolean(lua, snap.encoder_ok ? 1 : 0);
    lua_setfield(lua, -2, "encoder_ok");
    lua_pushboolean(lua, snap.denoiser_rnnoise ? 1 : 0);
    lua_setfield(lua, -2, "rnnoise");
    lua_pushboolean(lua, snap.capture_open ? 1 : 0);
    lua_setfield(lua, -2, "capture_open");
    lua_pushboolean(lua, snap.selftest_active ? 1 : 0);
    lua_setfield(lua, -2, "selftest");
    lua_pushboolean(lua, snap.mic_muted ? 1 : 0);
    lua_setfield(lua, -2, "mic_muted");
    lua_pushinteger(lua, static_cast<lua_Integer>(snap.device_gen));
    lua_setfield(lua, -2, "device_gen");
    lua_pushinteger(lua, static_cast<lua_Integer>(snap.mic_state));
    lua_setfield(lua, -2, "mic_state");
    lua_pushnumber(lua, snap.interference);
    lua_setfield(lua, -2, "interference");
    lua_pushinteger(lua, static_cast<lua_Integer>(snap.mute_count));
    lua_setfield(lua, -2, "mutes");
    lua_pushnumber(lua, static_cast<lua_Number>(session.voice_invalid_count()));
    lua_setfield(lua, -2, "invalid");
    lua_pushnumber(lua, static_cast<lua_Number>(session.voice_capped_count()));
    lua_setfield(lua, -2, "capped");
    return 1;
}

void register_lan_lua(lua_State* lua)
{
    const luaL_Reg methods[]{{"host", lua_host}, {"join", lua_join}, {"leave", lua_leave},
        {"host_auto", lua_host_auto}, {"join_auto", lua_join_auto},
        {"online_enabled", lua_online_enabled}, {"steam_enabled", lua_steam_enabled},
        {"host_steam_enabled", lua_host_steam_enabled}, {"show_names", lua_show_names},
        {"show_party_hud", lua_show_party_hud}, {"nameplate_distance", lua_nameplate_distance},
        {"ads_overlay_alpha", lua_ads_overlay_alpha}, {"is_aiming", lua_is_aiming},
        {"retry_steam", lua_retry_steam},
        {"transport_info", lua_transport_info}, {"take_pending_steam_join", lua_take_pending_steam_join},
        {"invite_steam", lua_invite_steam}, {"invite_steam_friend", lua_invite_steam_friend},
        {"steam_friends", lua_steam_friends}, {"open_steam_overlay", lua_open_steam_overlay},
        {"steam_overlay_enabled", lua_steam_overlay_enabled},
        {"relaunch_for_steam_overlay", lua_relaunch_for_steam_overlay},
        {"is_connecting", lua_is_connecting}, {"cancel_connect", lua_cancel_connect},
        {"status", lua_status}, {"character_status", lua_character_status},
        {"clear_character_error", lua_clear_character_error},
        {"show_start_info", lua_show_start_info},
        {"take_pending_character_choice", lua_take_pending_character_choice},
        {"select_character", lua_select_character}, {"factions", lua_factions},
        {"world_rows_status", lua_world_rows_status}, {"world_join_status", lua_world_join_status},
        {"id_lease_status", lua_id_lease_status}, {"is_peering", lua_is_peering},
        {"is_host", lua_is_host}, {"is_guest", lua_is_guest},
        {"touch_world_mdata", lua_touch_world_mdata},
        {"notify_logic_section", lua_notify_logic_section},
        {"notify_task_update", lua_notify_task_update},
        {"set_task_target_location", lua_set_task_target_location},
        {"notify_forced_task", lua_notify_forced_task},
        {"nickname", lua_nickname},
        {"set_nickname", lua_set_nickname},
        {"peer_nickname", lua_peer_nickname},
        {"utf8_to_ui", lua_utf8_to_ui},
        {"error_key", lua_error_key},
        {"consume_error", lua_consume_error},
        {"send_chat", lua_send_chat},
        {"take_chat", lua_take_chat},
        {"request_save", lua_request_save},
        {"request_load_last_save", lua_request_load_last_save},
        {"set_net_sim", lua_set_net_sim},
        {"net_sim_status", lua_net_sim_status},
        {"peer_db_count", lua_peer_db_count},
        {"peer_restore_status", lua_peer_restore_status},
        {"is_returning_peer", lua_is_returning_peer},
        {"flush_peer_state", lua_flush_peer_state},
        {"open_container", lua_open_container},
        {"transfer_money", lua_transfer_money},
        {"give_item_to_peer", lua_give_item_to_peer},
        {"request_quest_list", lua_request_quest_list},
        {"active_npc_id", lua_active_npc_id},
        {"accept_quest", lua_accept_quest},
        {"skip_quest", lua_skip_quest},
        {"broadcast_quest_reward", lua_broadcast_quest_reward},
        {"report_shots", lua_report_shots},
        {"report_grenade_throw", lua_report_grenade_throw},
        {"report_peer_hit", lua_report_peer_hit},
        {"report_gesture", lua_report_gesture},
        {"play_emote", lua_play_emote},
        {"stop_emote", lua_stop_emote},
        {"push_peer", lua_push_peer},
        {"wounded_status", lua_wounded_status},
        {"request_rescue", lua_request_rescue},
        {"request_scripted_rescue", lua_request_scripted_rescue},
        {"rescue_hold_ms", lua_rescue_hold_ms},
        {"nearest_campfire", lua_nearest_campfire},
        {"set_squad_camp", lua_set_squad_camp},
        {"squad_camp", lua_squad_camp},
        {"camp_key_name", lua_camp_key_name},
        {"set_disguise", lua_set_disguise},
        {"expose_disguise", lua_expose_disguise},
        {"disguise_status", lua_disguise_status},
        {"set_faction", lua_set_faction},
        {"set_community_relation", lua_set_community_relation},
        {"set_npc_community", lua_set_npc_community},
        {"npc_flags", lua_npc_flags},
        {"set_npc_flags", lua_set_npc_flags},
        {"broadcast_npc_script_anim", lua_broadcast_npc_script_anim},
        {"broadcast_npc_sound", lua_broadcast_npc_sound},
        {"tele_owner", lua_tele_owner},
        {"request_time_advance", lua_request_time_advance},
        {"request_sleep", lua_request_sleep},
        {"emission_state", lua_emission_state},
        {"set_emission_state", lua_set_emission_state},
        {"set_zone_state", lua_set_zone_state},
        {"broadcast_anomaly_zones", lua_broadcast_anomaly_zones},
        {"broadcast_pulse_anomaly", lua_broadcast_pulse_anomaly},
        {"broadcast_world_effector", lua_broadcast_world_effector},
        {"broadcast_level_music", lua_broadcast_level_music},
        {"register_artifact_path", lua_register_artifact_path},
        {"report_artifact_pos", lua_report_artifact_pos},
        {"report_artifact_reveal", lua_report_artifact_reveal},
        {"report_detector_beep", lua_report_detector_beep},
        {"request_teleport", lua_request_teleport},
        {"broadcast_teleport_all", lua_broadcast_teleport_all},
        {"alife_teleport", lua_alife_teleport},
        {"broadcast_restrictor_effect", lua_broadcast_restrictor_effect},
        {"report_route_opened", lua_report_route_opened},
        {"has_route", lua_has_route},
        {"my_color", lua_my_color},
        {"player_color", lua_player_color},
        {"place_ping", lua_place_ping},
        {"remove_ping", lua_remove_ping},
        {"active_pings", lua_active_pings},
        {"send_map_spot_delta", lua_send_map_spot_delta},
        {"send_squad_delta", lua_send_squad_delta},
        {"send_game_news", lua_send_game_news},
        {"send_peer_screen_msg", lua_send_peer_screen_msg},
        {"send_stat_increment", lua_send_stat_increment},
        {"request_ranking", lua_request_ranking},
        {"send_ranking_response", lua_send_ranking_response},
        {"reveal_pda_stash", lua_reveal_pda_stash},
        {"send_rf_bind", lua_send_rf_bind},
        {"send_radio_channel", lua_send_radio_channel},
        {"report_achievement", lua_report_achievement},
        {"report_encyclopedia", lua_report_encyclopedia},
        {"stage7_status", lua_stage7_status},
        {"send_mine_plant", lua_send_mine_plant},
        {"request_despawn", lua_request_despawn},
        {"stage8_status", lua_stage8_status},
        {"voice_talk_state", lua_voice_talk_state},
        {"voice_mic_state", lua_voice_mic_state},
        {"voice_is_muted", lua_voice_is_muted},
        {"voice_set_muted", lua_voice_set_muted},
        {"voice_devices", lua_voice_devices},
        {"voice_selftest", lua_voice_selftest},
        {"voice_selftest_active", lua_voice_selftest_active},
        {"voice_ptt", lua_voice_ptt},
        {"voice_status", lua_voice_status},
        {"last_host_saved", lua_last_host_saved},
        {"request_level_change", lua_request_level_change},
        {"connected_count", lua_connected_count},
        {"roster", lua_roster},
        {"remote_players", lua_remote_players},
        {"avatar_status", lua_avatar_status}, {nullptr, nullptr}};
    luaL_register(lua, "xrrazom_lan", methods);
    lua_pop(lua, 1);
}

void preinit_steam_for_overlay()
{
    prepare_steam_overlay_env(steam_cop_app_id);
#ifndef _WIN32
    const char* display = std::getenv("DISPLAY");
    const char* sdl_drv = std::getenv("SDL_VIDEODRIVER");
    const char* preload = std::getenv("LD_PRELOAD");
    if (display && *display && (!sdl_drv || !*sdl_drv) &&
        preload && std::strstr(preload, "gameoverlayrenderer") != nullptr)
    {
        setenv("SDL_VIDEODRIVER", "x11", 0);
    }
#endif
    if (!steam_transport && !steam_attempted)
    {
        steam_attempted = true;
        steam_init_error.clear();
        steam_transport = create_steam_transport(steam_cop_app_id, steam_init_error);
        if (steam_transport)
        {
            set_xrr_steam_initial_flag(true);
            session.attach_external_transport(steam_transport.get());
            std::string overlay_detail;
            const bool overlay_rt = try_load_steam_overlay_runtime(overlay_detail);
            last_steam_overlay_enabled = steam_transport->is_overlay_enabled();
            Msg("[xrRazom] Early Steam init ready (AppID %u, steam64=%llu, overlay_rt=%d '%s', overlay_enabled=%d)",
                steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()),
                int(overlay_rt), overlay_detail.c_str(), int(last_steam_overlay_enabled));
        }
        else
        {
            session.attach_external_transport(nullptr);
            Msg("![xrRazom] Early Steam init unavailable (falling back to LAN): %s",
                steam_init_error.c_str());
        }
    }
}

WireBytes capture_item_script_data(std::uint16_t id)
{
    WireBytes data;
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("capture_item_data", top))
    {
        lua_pushinteger(L, id);
        if (lua_pcall(L, 1, 1, 0) != 0)
            Msg("![xrRazom] capture_item_data(%u): %s", unsigned(id), lua_tostring(L, -1));
        else
        {
            std::size_t size = 0;
            const char* bytes = lua_tolstring(L, -1, &size);
            if (bytes && size <= max_item_se_data_bytes)
                data.assign(bytes, bytes + size);
        }
        lua_settop(L, top);
    }
    return data;
}

void apply_item_script_data(std::uint16_t id, const WireBytes& data)
{
    int top = 0;
    if (lua_State* L = push_stage6_world_sync_fn("apply_item_data", top))
    {
        lua_pushinteger(L, id);
        lua_pushlstring(L, reinterpret_cast<const char*>(data.data()), data.size());
        if (lua_pcall(L, 2, 0, 0) != 0)
            Msg("![xrRazom] apply_item_data(%u): %s", unsigned(id), lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

void sync_steam_startup()
{
    sync_runtime_settings();
}

void poll_lan()
{
    sync_runtime_settings();
    if (!cli_connect_checked && xrr_online_enabled() && Core.Params)
    {
        cli_connect_checked = true;
        if (auto lobby = parse_steam_lobby_arg(Core.Params))
        {
            pending_cli_lobby_join = *lobby;
            Msg("[xrRazom] Detected command-line Steam +connect_lobby %llu",
                static_cast<unsigned long long>(*lobby));
        }
        else if (auto target = parse_steam_connect_arg(Core.Params))
        {
            pending_steam_join = *target;
            Msg("[xrRazom] Detected command-line Steam +connect %llu",
                static_cast<unsigned long long>(*target));
        }
    }
    if (pending_cli_lobby_join && steam_transport && steam_transport->has_p2p())
    {
        const std::uint64_t lobby = *pending_cli_lobby_join;
        pending_cli_lobby_join.reset();
        steam_transport->join_lobby(lobby);
    }
    if (steam_transport && session.state() == LanSession::State::idle)
    {
        std::vector<TransportStatusEvent> ignored;
        steam_transport->poll(ignored);
    }
    const bool was_connecting = session.is_connecting();
    session.poll(host_world_load_pending);
    if (session.take_accepted_trial() && g_pGameLevel)
    {
        if (Engine.Event.Peek("KERNEL:disconnect") || Engine.Event.Peek("KERNEL:start") ||
            Engine.Event.Peek("KERNEL:quit"))
        {
            session.stop();
        }
        else
        {
            peer_preserving_session = true;
            peer_awaiting_transition_boot = true;
            Msg("[xrRazom] GUEST: join_trial accepted, leaving local world");
            Engine.Event.Defer("KERNEL:disconnect");
        }
    }
    if (was_connecting && session.state() == LanSession::State::idle && steam_transport)
        clear_steam_session();
    if (steam_transport)
    {
        if (auto join_id = steam_transport->take_pending_steam_join())
        {
            if (session.state() == LanSession::State::idle)
                pending_steam_join = *join_id;
            Msg("[xrRazom] Steam overlay join requested -> host=%llu",
                static_cast<unsigned long long>(*join_id));
        }
        const bool ov_enabled = steam_transport->is_overlay_enabled();
        if (ov_enabled && !last_steam_overlay_enabled)
            Msg("[xrRazom] Steam overlay attached (ISteamUtils::IsOverlayEnabled=1)");
        last_steam_overlay_enabled = ov_enabled;
        const bool ov_active = steam_transport->is_overlay_active();
        if (ov_active != last_steam_overlay_active)
        {
            last_steam_overlay_active = ov_active;
            if (pInput)
                pInput->set_steam_overlay_active(ov_active);
        }
        if (session.state() != LanSession::State::idle && session.is_p2p_session())
        {
            const std::size_t party_size = session.is_host()
                ? (1u + session.connected_peer_count())
                : std::max<std::size_t>(2u, current_roster.size());
            if (party_size != last_presence_party_size)
                update_steam_presence();
        }
    }
    sync_world_join();
    voice_selftest_tick(Device.dwTimeGlobal, Device.fTimeDelta * 1000.0f,
                        session.state() == LanSession::State::connected);
    log_status();
    log_character_status();
}

bool tick_menu(bool active)
{
    // Device::on_idle already pumps the transport, including while loading.
    // Open the menu for the existing Steam invite handler only once gameplay is ready.
    if (!active && pending_steam_join && session.state() == LanSession::State::idle &&
        !last_steam_overlay_active && !Device.dwPrecacheFrame && local_actor_ready() &&
        !Engine.Event.Peek("KERNEL:disconnect") && !Engine.Event.Peek("KERNEL:start"))
        Console->Execute("main_menu on");

    return session.needs_menu_level_frame() && (session.is_host() || peer_world_built) &&
        !host_world_load_pending && !peer_preserving_session && local_actor_ready();
}

void close_lan()
{
    const bool was_host_or_idle = session.is_host() || session.state() == LanSession::State::idle ||
        session.is_connecting();
    clear_steam_session();
    voice_end_session();
    session.stop();
    reset_join_state();
    if (!was_host_or_idle)
        host_peer_db.clear();
    log_status();
    log_character_status();
}

void shutdown_lan()
{
    close_lan();
    clear_steam_overlay_input_state();
    if (steam_transport)
    {
        session.attach_external_transport(nullptr);
        steam_transport.reset();
    }
}

BootHold await_world_cut()
{
    if (session.state() != LanSession::State::connected || session.is_host())
        return BootHold::proceed;
    if (!peer_boot_active)
    {
        close_lan();
        return BootHold::proceed;
    }
    if ((received_world && pending_world_create) || peer_world_built)
    {
        await_cut_deadline.reset();
        return BootHold::proceed;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!await_cut_deadline)
        await_cut_deadline = now + cut_wait_timeout;
    if (now >= *await_cut_deadline)
    {
        Msg("![xrRazom] Timed out waiting for WORLD_ROWS snapshot");
        close_lan();
        return BootHold::abort;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return BootHold::wait;
}

BootHold await_world_create()
{
    if (session.state() != LanSession::State::connected || session.is_host() || !peer_boot_active)
        return BootHold::proceed;
    if (pending_world_create)
    {
        await_create_deadline.reset();
        return BootHold::proceed;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!await_create_deadline)
        await_create_deadline = now + create_wait_timeout;
    if (now >= *await_create_deadline)
    {
        Msg("![xrRazom] Timed out waiting for WORLD_CREATE");
        close_lan();
        return BootHold::abort;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return BootHold::wait;
}

void apply_world_create()
{
    if (!peer_boot_active || !pending_world_create)
        return;
    apply_peer_world_create_state(peer_leases, *pending_world_create);
    pending_world_create.reset();
    peer_boot_active = false;
    peer_world_built = true;
    peer_preserving_session = false;
    peer_awaiting_transition_boot = false;
    peer_start_dispatched = false;
    host_transition_barrier_active = false;
    host_transition_barrier_deadline.reset();
    peer_transition_barrier_active = false;
    peer_transition_barrier_deadline.reset();
    suppress_keypress_for_transition = false;
    if (pApp)
        pApp->ReleaseTransitionLoadScreen();
}

void peer_build_begin(xr_vector<u16>& spawns)
{
    if (peer_boot_active && pending_world_create)
        prepare_peer_lease_pool(peer_leases, pending_world_create->lease_ids);
    if (peer_boot_active && received_world)
        filter_peer_build_spawns(spawns);
}

void peer_build_end()
{
    if (peer_boot_active && received_world)
    {
        built_row_count = apply_peer_world_rows(*received_world);
        received_world.reset();
    }
}

bool relocate_join_actor(CSE_ALifeCreatureActor* actor)
{
    if (!peer_boot_active || !pending_load_level)
        return false;
    const bool relocated = apply_peer_actor_relocation(actor, *pending_load_level);
    pending_load_level.reset();
    return relocated;
}

bool peer_world_build_active()
{
    return peer_boot_active;
}

bool is_lan_guest()
{
    return !session.is_host() &&
        (session.state() == LanSession::State::connected || peer_boot_active || peer_world_built);
}

bool is_coop_session_active()
{
    return session.state() == LanSession::State::listening ||
        session.state() == LanSession::State::connecting ||
        session.state() == LanSession::State::checking ||
        session.state() == LanSession::State::connected ||
        peer_boot_active || peer_world_built;
}

bool is_preserving_session_across_unload()
{
    return session.is_host() ? host_preserving_session :
        (session.state() == LanSession::State::connected && peer_preserving_session);
}

bool is_transition_load_screen_active()
{
    return !session.is_host() && session.state() == LanSession::State::connected &&
        (peer_preserving_session || peer_awaiting_transition_boot);
}

bool is_host_transition_barrier_active()
{
    return session.is_host() && host_transition_barrier_active &&
        session.state() == LanSession::State::connected;
}

bool is_awaiting_transition_barrier()
{
    const auto now = std::chrono::steady_clock::now();
    if (session.is_host())
    {
        if (!host_transition_barrier_active)
            return false;
        const auto snaps = session.connected_peers();
        if (session.state() != LanSession::State::connected || snaps.empty() ||
            (host_transition_barrier_deadline && now >= *host_transition_barrier_deadline))
        {
            host_transition_barrier_active = false;
            host_transition_barrier_deadline.reset();
            return false;
        }
        for (const auto& snap : snaps)
        {
            const auto it = host_peers.find(snap.peer_id);
            if (it == host_peers.end() || !it->second.saw_peer_live)
                return true;
        }
        host_transition_barrier_active = false;
        host_transition_barrier_deadline.reset();
        return false;
    }

    if (!peer_transition_barrier_active)
        return false;
    if (session.state() != LanSession::State::connected || peer_live_sent ||
        (peer_transition_barrier_deadline && now >= *peer_transition_barrier_deadline))
    {
        peer_transition_barrier_active = false;
        peer_transition_barrier_deadline.reset();
        return false;
    }
    return true;
}

bool suppress_transition_keypress_prompt()
{
    if (!suppress_keypress_for_transition)
        return false;
    if (Device.dwPrecacheFrame <= 2)
        suppress_keypress_for_transition = false;
    return true;
}

void on_local_weapon_reload(const CWeapon& weapon, WeaponStateEdge edge)
{
    if (!player_sync_active())
        return;

    edge.player_id = session.local_player_id();
    if (auto equipped = sample_local_player_equipped(edge.player_id, &weapon);
        equipped && send_equipped_if_changed(std::move(*equipped)))
        session.send_weapon_state_edge(edge);
}

void on_local_weapon_shot(const CWeapon& weapon, const Fvector& origin, const Fvector& dir)
{
    if (!player_sync_active())
        return;
    const char* sec = weapon.cNameSect().c_str();
    ActorShots shots{
        session.local_player_id(),
        ++local_shot_seq,
        1,
        {origin.x, origin.y, origin.z},
        {dir.x, dir.y, dir.z},
        sec ? sec : "",
    };
    session.send_actor_shots(shots);
}

void on_local_grenade_throw(const char* section, const Fvector& origin, const Fvector& dir, float force)
{
    if (!player_sync_active() || !section || !*section)
        return;
    if (++local_combat_event_seq == 0)
        ++local_combat_event_seq;
    const float clamped_force = std::isfinite(force) ? std::clamp(force, 0.f, max_grenade_force) : 0.f;
    PlayerGrenadeThrow g{
        session.local_player_id(),
        local_combat_event_seq,
        section,
        {origin.x, origin.y, origin.z},
        {dir.x, dir.y, dir.z},
        clamped_force,
    };
    session.send_player_grenade_throw(g);
}

void on_local_actor_condition_clamp(float curr_health, float& in_out_delta_health,
                                    float& in_out_delta_rad, float& in_out_delta_psy,
                                    bool is_direct_hit, bool invuln_active)
{
    if (local_squad_wipe_fatal)
        return;
    if (local_life_state == PlayerLifeState::respawning || Device.dwTimeGlobal < local_respawn_grace_until)
    {
        in_out_delta_health = std::max(0.f, in_out_delta_health);
        in_out_delta_rad = std::min(0.f, in_out_delta_rad);
        in_out_delta_psy = std::max(0.f, in_out_delta_psy);
        return;
    }
    if (invuln_active || !coop_respawn_active() || !std::isfinite(curr_health) || !std::isfinite(in_out_delta_health))
        return;

    constexpr float floor_hp = 0.15f;
    constexpr float downed_finish_hp = 0.055f;
    if (local_life_state == PlayerLifeState::alive)
    {
        if (curr_health + in_out_delta_health <= 0.f)
        {
            in_out_delta_health = floor_hp - curr_health;
            in_out_delta_psy = std::max(0.f, in_out_delta_psy);
            enter_local_downed();
        }
        return;
    }
    if (local_life_state == PlayerLifeState::downed)
    {
        if (!is_direct_hit)
        {
            in_out_delta_health = 0.f;
            in_out_delta_rad = std::min(0.f, in_out_delta_rad);
            in_out_delta_psy = std::max(0.f, in_out_delta_psy);
            return;
        }
        if (in_out_delta_health < 0.f)
        {
            in_out_delta_health *= 0.12f;
            if (curr_health + in_out_delta_health <= downed_finish_hp)
            {
                in_out_delta_health = floor_hp - curr_health;
                request_local_finish_off();
            }
        }
        else if (curr_health + in_out_delta_health > floor_hp)
        {
            in_out_delta_health = floor_hp - curr_health;
        }
    }
}

bool intercept_local_actor_kill(std::uint16_t /*who_id*/)
{
    if (!coop_respawn_active() || local_squad_wipe_fatal)
        return false;
    if (local_life_state == PlayerLifeState::alive)
    {
        if (auto* actor = Actor())
            actor->SetfHealth(0.15f);
        enter_local_downed();
        return true;
    }
    if (local_life_state == PlayerLifeState::downed)
    {
        if (auto* actor = Actor())
            actor->SetfHealth(0.15f);
        request_local_finish_off();
        return true;
    }
    if (local_life_state == PlayerLifeState::respawning)
    {
        if (auto* actor = Actor())
            actor->SetfHealth(1.0f);
        return true;
    }
    return false;
}

bool is_local_actor_downed()
{
    return local_life_state == PlayerLifeState::downed;
}

bool is_local_actor_respawning()
{
    return local_life_state == PlayerLifeState::respawning;
}

bool is_remote_authored(const CObject* object)
{
    if (!object)
        return false;
    if (smart_cast<const CXrrPeerAvatar*>(object))
        return true;
    return is_lan_guest() && is_creature_mirror(object->ID());
}

bool is_host_session()
{
    return session.is_host() &&
        (session.state() == LanSession::State::listening ||
         session.state() == LanSession::State::connected);
}

bool any_live_player_matches(bool (*predicate)(const CEntityAlive*, void*), void* context)
{
    if (!predicate || !g_pGameLevel)
        return false;
    if (Actor() && Actor()->g_Alive() && predicate(Actor(), context))
        return true;
    for (const auto& [peer_id, peer] : host_peers)
    {
        (void)peer_id;
        if (peer.avatar_id == no_entity_id)
            continue;
        auto* av = smart_cast<CXrrPeerAvatar*>(Level().Objects.net_Find(peer.avatar_id));
        if (av && av->g_Alive() && predicate(av, context))
            return true;
    }
    return false;
}

bool is_local_actor_incapacitated()
{
    return local_life_state == PlayerLifeState::downed || local_life_state == PlayerLifeState::respawning;
}

bool on_set_camp_key_pressed()
{
    const bool allowed_state = session.state() == LanSession::State::connected ||
        (session.is_host() && session.state() == LanSession::State::listening);
    if (!allowed_state || local_life_state != PlayerLifeState::alive)
        return false;
    auto* fire = find_nearest_campfire(3.0f);
    if (!fire)
        return false;
    if (session.is_host())
        return apply_host_set_squad_camp(fire->ID(), session.local_player_id());
    WoundedStateEvent req;
    req.sub = WoundedSub::camp_set_request;
    req.actor_id = session.local_player_id();
    req.campfire_id = fire->ID();
    return session.send_wounded_state(req);
}

void on_local_actor_death()
{
    if (local_life_state != PlayerLifeState::downed)
        return;
    local_life_state = PlayerLifeState::alive;
    local_bleedout_ms = 0;
    const std::uint64_t self_id = session.local_player_id();
    wounded_player_ids.erase(self_id);
    if (session.state() == LanSession::State::connected)
    {
        WoundedStateEvent ev;
        ev.sub = WoundedSub::exit;
        ev.target_id = self_id;
        ev.exit_reason = WoundedExitReason::killed;
        if (session.is_host())
            host_life_arbiter.complete_rescue(self_id);
        session.send_wounded_state(ev);
    }
}

void on_host_avatar_hit(std::uint16_t avatar_id, const SHit& hit)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        avatar_id == no_entity_id || hit.whoID == avatar_id)
        return;
    if (hit.whoID == 0 && !session.rules().friendly_fire)
        return;
    HostPeerRuntime* target_peer = nullptr;
    for (auto& [id, p] : host_peers)
    {
        if (p.saw_peer_live && p.avatar_id == avatar_id)
        {
            target_peer = &p;
            break;
        }
    }
    if (!target_peer || target_peer->pending_avatar_hits.size() >= max_buffered_host_avatar_hits)
        return;
    if (static_cast<std::uint32_t>(hit.hit_type) >= static_cast<std::uint32_t>(ALife::eHitTypeMax) ||
        !std::isfinite(hit.power) || hit.power <= 0.f)
        return;

    Fvector dir = hit.dir;
    if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) || dir.square_magnitude() <= 1e-8f)
        dir.set(0.f, 0.f, 1.f);
    else
        dir.normalize();

    const bool pos_ok = std::isfinite(hit.p_in_bone_space.x) &&
        std::isfinite(hit.p_in_bone_space.y) && std::isfinite(hit.p_in_bone_space.z);
    CreatureHit wire;
    wire.entity_id = hit.whoID;
    wire.bone_id = hit.boneID;
    wire.hit_type = static_cast<std::uint16_t>(hit.hit_type);
    wire.power = std::clamp(hit.power, 0.f, max_creature_hit_power);
    wire.impulse = std::isfinite(hit.impulse) ? std::clamp(hit.impulse, 0.f, max_creature_hit_impulse) : 0.f;
    wire.dir = {dir.x, dir.y, dir.z};
    wire.pos_in_bone = pos_ok
        ? CreatureVec3{hit.p_in_bone_space.x, hit.p_in_bone_space.y, hit.p_in_bone_space.z}
        : CreatureVec3{};
    wire.armor_piercing = std::isfinite(hit.armor_piercing)
        ? std::clamp(hit.armor_piercing, 0.f, max_creature_hit_ap) : 0.f;
    wire.aim_bullet = hit.aim_bullet;
    target_peer->pending_avatar_hits.push_back(wire);
}

bool on_host_tele_grab(std::uint16_t caster_id, std::uint16_t object_id, const Fvector& pos, const Fvector& vel)
{
    if (session.state() != LanSession::State::connected)
        return true;
    if (!session.is_host())
        return false;
    if (!host_tele_book.try_grab(caster_id, object_id))
        return false;
    session.send_tele_event({false, caster_id, object_id, {pos.x, pos.y, pos.z}, {vel.x, vel.y, vel.z}});
    return true;
}

void on_host_tele_release(std::uint16_t caster_id, std::uint16_t object_id, const Fvector& pos, const Fvector& vel)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    if (!host_tele_book.release(caster_id, object_id))
        return;
    session.send_tele_event({true, caster_id, object_id, {pos.x, pos.y, pos.z}, {vel.x, vel.y, vel.z}});
}

std::uint16_t find_avatar_id_for_player(std::uint64_t player_id)
{
    if (session.is_host())
    {
        if (const auto it = host_peers.find(player_id); it != host_peers.end())
            return it->second.avatar_id;
        return no_entity_id;
    }
    if (const auto it = remote_players.find(player_id); it != remote_players.end())
        return it->second.avatar_id;
    return no_entity_id;
}

void on_host_npc_script_anim(std::uint16_t npc_id, std::uint8_t flags, const char* anim_name)
{
    if (!session.is_host() || session.state() != LanSession::State::connected || !is_leasable_id(npc_id))
        return;
    const std::string_view anim(anim_name ? anim_name : "");
    if (!valid_npc_text(anim, max_npc_text_len, flags == npc_script_anim_clear_all))
        return;
    session.send_npc_script_anim({npc_id, flags, std::string(anim)});
}

void on_host_npc_shot(std::uint16_t npc_id, const Fvector& origin, const Fvector& dir)
{
    if (!session.is_host() || session.state() != LanSession::State::connected || !is_leasable_id(npc_id))
        return;
    session.send_npc_shots({npc_id, 1u, {origin.x, origin.y, origin.z}, {dir.x, dir.y, dir.z}});
}

void on_host_npc_grenade_throw(std::uint16_t thrower_id, const char* section,
                               const Fvector& origin, const Fvector& dir, float force)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(thrower_id) || !section || !*section)
        return;
    const float f = std::isfinite(force) ? std::clamp(force, 0.f, max_grenade_force) : 0.f;
    session.send_npc_grenade_throw({
        thrower_id, ++host_grenade_seq, section,
        {origin.x, origin.y, origin.z},
        {dir.x * f, dir.y * f, dir.z * f}});
}

void on_host_npc_state_edge(std::uint16_t npc_id, std::uint8_t action, std::uint8_t substate)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(npc_id) || action > static_cast<std::uint8_t>(NpcEdgeAction::invuln_off))
        return;
    session.send_npc_state_edge({npc_id, static_cast<NpcEdgeAction>(action), substate});
}

void on_host_npc_sound(std::uint16_t entity_id, const char* sound_path, const Fvector& pos, float volume)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(entity_id) || !sound_path || !*sound_path)
        return;
    const std::string_view path(sound_path);
    if (!valid_npc_text(path, max_npc_text_len, false))
        return;
    const float v = std::isfinite(volume) ? std::clamp(volume, 0.f, 4.f) : 1.f;
    session.send_npc_sound({entity_id, std::string(path), {pos.x, pos.y, pos.z}, v});
}

void on_host_npc_flags(std::uint16_t npc_id, bool talkable, bool tradeable)
{
    if (!session.is_host() || session.state() != LanSession::State::connected || !is_leasable_id(npc_id))
        return;
    const NpcFlags flags{npc_id, talkable, tradeable};
    if (const auto it = npc_flags_state.find(npc_id); it != npc_flags_state.end() && it->second == flags)
        return;
    npc_flags_state[npc_id] = flags;
    session.send_npc_flags(flags);
}

void on_host_npc_info_portion(std::uint16_t npc_id, const char* info_id, bool enabled)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(npc_id) || !info_id || !*info_id)
        return;
    const std::string_view id(info_id);
    if (!valid_npc_text(id, max_npc_text_len, false))
        return;
    session.send_npc_info_portion({npc_id, std::string(id), enabled});
}

void on_host_npc_community_change(std::uint16_t npc_id, const char* community)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(npc_id) || !community || !*community)
        return;
    for (const auto& [pid, p] : host_peers)
        if (p.avatar_id == npc_id)
            return;
    const std::string_view comm(community);
    if (!valid_npc_text(comm, max_npc_text_len, false))
        return;
    npc_community_state[npc_id] = std::string(comm);
    session.send_npc_community_change({npc_id, std::string(comm)});
}

void on_host_community_relation_change(const char* from, const char* to, std::int32_t value)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !from || !*from || !to || !*to)
        return;
    const std::string_view f(from), t(to);
    if (!valid_npc_text(f, max_npc_text_len, false) || !valid_npc_text(t, max_npc_text_len, false))
        return;
    community_relations_book.set(f, t, value);
    session.send_community_relations({false, {{std::string(f), std::string(t), value}}});
}

bool on_host_monster_ability(std::uint16_t monster_id, std::uint16_t target_entity_id,
                             std::uint8_t kind, float intensity, std::uint32_t duration_ms)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        !is_leasable_id(monster_id) || target_entity_id == no_entity_id ||
        kind < 1 || kind > 6)
        return false;
    for (const auto& [pid, p] : host_peers)
    {
        if (p.saw_peer_live && p.avatar_id == target_entity_id)
        {
            const float clamped = std::isfinite(intensity) ? std::clamp(intensity, 0.f, 10.f) : 1.f;
            session.send_monster_ability_to(
                pid, {monster_id, pid, static_cast<MonsterAbilityKind>(kind), clamped, duration_ms});
            return true;
        }
    }
    return false;
}

bool on_host_controller_psy_hit(std::uint16_t monster_id, std::uint16_t target_entity_id,
                                float intensity, std::uint32_t duration_ms)
{
    return on_host_monster_ability(
        monster_id, target_entity_id, static_cast<std::uint8_t>(MonsterAbilityKind::controller_psy),
        intensity, duration_ms);
}

void tick_level()
{
    if (peer_preserving_session)
        return;
    if (session.state() != LanSession::State::connected || !local_actor_ready())
    {
        refresh_guest_switch_view(std::span<const std::uint16_t>{});
        return;
    }
    if (!tick_world_fixtures())
        return;
    if (!tick_item_sync())
        return;
    if (!tick_creature_sync())
        return;
    tick_npc_locks();
    emote_frame();
    if (session.state() != LanSession::State::connected)
        return;

    pump_incoming_chats();
    if (session.is_host())
    {
        if (!host_camp_entry_loaded)
            load_host_camp_and_entry_from_mdata();
        for (const auto& [sender, shots] : session.take_actor_shots())
        {
            if (const auto it = host_peers.find(sender);
                it != host_peers.end() && it->second.avatar_id != no_entity_id)
            {
                apply_peer_avatar_shot(it->second.avatar_id, shots);
            }
            session.send_actor_shots(shots, sender);
        }
        for (const auto& [sender, grenade] : session.take_player_grenade_throws())
        {
            if (combat_grenade_dedupe.claim(sender, grenade.event_id))
                session.send_player_grenade_throw(grenade, sender);
        }
        for (const auto& [sender, hit] : session.take_peer_actor_hits())
        {
            if (!session.rules().friendly_fire || !combat_hit_dedupe.claim(sender, hit.event_id))
                continue;
            if (hit.victim_id == session.local_player_id())
            {
                if (auto* actor = Actor(); actor && actor->g_Alive())
                    actor->conditions().ChangeHealth(-hit.damage);
            }
            else
            {
                session.send_peer_actor_hit_to(hit.victim_id, hit);
            }
        }
        for (const auto& [sender, anim] : session.take_peer_anims())
        {
            if (const auto it = host_peers.find(sender);
                it != host_peers.end() && it->second.avatar_id != no_entity_id && g_pGameLevel)
            {
                if (auto* avatar = smart_cast<CXrrPeerAvatar*>(Level().Objects.net_Find(it->second.avatar_id)))
                    avatar->apply_peer_anim(anim);
            }
            session.send_peer_anim(anim, sender);
        }
        for (const auto& [sender, push] : session.take_peer_pushes())
        {
            (void)sender;
            if (push.target_id != session.local_player_id())
                session.send_peer_push_to(push.target_id, push);
        }
        for (const auto& [sender, ev] : session.take_wounded_state_events())
        {
            if (ev.sub == WoundedSub::enter && ev.target_id == sender)
            {
                const auto res = host_life_arbiter.enter_downed(
                    ev.target_id, ev.bleedout_ms, active_squad_player_ids());
                if (res.squad_wiped)
                {
                    wounded_player_ids.insert(ev.target_id);
                    session.send_wounded_state(ev, sender);
                    trigger_host_squad_wipe();
                }
                else if (res.changed)
                {
                    wounded_player_ids.insert(ev.target_id);
                    call_world_sync_player_wounded_changed(ev.target_id, true, 0);
                    session.send_wounded_state(ev, sender);
                }
            }
            else if (ev.sub == WoundedSub::exit && ev.target_id == sender)
            {
                const bool cleared = host_life_arbiter.complete_rescue(ev.target_id) ||
                    host_life_arbiter.request_scripted_rescue(ev.target_id);
                if (cleared)
                {
                    wounded_player_ids.erase(ev.target_id);
                    call_world_sync_player_wounded_changed(
                        ev.target_id, false, static_cast<int>(ev.exit_reason));
                    session.send_wounded_state(ev, sender);
                }
            }
            else if (ev.sub == WoundedSub::finish_off && ev.target_id == sender)
            {
                const auto res = host_life_arbiter.force_respawn_wait(
                    ev.target_id, default_respawn_wait_ms, active_squad_player_ids());
                if (res.squad_wiped)
                    trigger_host_squad_wipe();
                else if (res.changed)
                    host_emit_respawn_wait(ev.target_id);
            }
            else if (ev.sub == WoundedSub::camp_set_request && ev.actor_id == sender)
            {
                apply_host_set_squad_camp(ev.campfire_id, sender);
            }
            else if (ev.sub == WoundedSub::rescue_request && ev.actor_id == sender)
            {
                const bool granted = host_life_arbiter.request_rescue(
                    ev.target_id, sender, ev.medkit_section);
                WoundedStateEvent res = ev;
                res.sub = WoundedSub::rescue_result;
                res.granted = granted;
                session.send_wounded_state_to(sender, res);
                if (granted)
                {
                    host_life_arbiter.complete_rescue(ev.target_id);
                    wounded_player_ids.erase(ev.target_id);
                    call_world_sync_player_wounded_changed(
                        ev.target_id, false, static_cast<int>(WoundedExitReason::rescued));
                    if (ev.target_id == session.local_player_id())
                        apply_local_revive(ev.medkit_section, "");
                    WoundedStateEvent exit_ev;
                    exit_ev.sub = WoundedSub::exit;
                    exit_ev.target_id = ev.target_id;
                    exit_ev.actor_id = sender;
                    exit_ev.exit_reason = WoundedExitReason::rescued;
                    exit_ev.medkit_section = ev.medkit_section;
                    session.send_wounded_state(exit_ev);
                }
            }
        }
        {
            const std::uint32_t dt = current_time_delta_ms();
            const auto tick_res = host_life_arbiter.tick(dt, active_squad_player_ids());
            if (tick_res.squad_wiped)
            {
                trigger_host_squad_wipe();
            }
            else
            {
                for (const auto pid : tick_res.entered_respawn_wait)
                    host_emit_respawn_wait(pid);
                for (const auto pid : tick_res.ready_to_respawn)
                    host_execute_player_respawn(pid);
            }
            tick_respawn_ui_timers(dt);
            tick_post_respawn_sync();
        }
        for (const auto& [sender, disg] : session.take_peer_disguises())
        {
            if (disguise_book.set_disguise(sender, disg.active, disg.community))
            {
                if (auto it = host_peers.find(sender); it != host_peers.end() && it->second.avatar_id != no_entity_id)
                {
                    const std::string_view eff = desired_avatar_community(sender, it->second.faction);
                    if (!apply_peer_avatar_community(it->second.avatar_id, eff))
                        it->second.avatar_identity_dirty = true;
                }
                session.send_disguise_mirror(disg, sender);
            }
        }
        for (const auto& [sender, fac] : session.take_peer_faction_changes())
        {
            disguise_book.set_faction(sender, fac.faction);
            session.set_peer_faction(sender, fac.faction);
            if (auto it = host_peers.find(sender); it != host_peers.end())
            {
                it->second.faction = fac.faction;
                if (it->second.avatar_id != no_entity_id &&
                    !apply_peer_avatar_community(it->second.avatar_id, fac.faction))
                    it->second.avatar_identity_dirty = true;
            }
            if (auto* rec = host_peer_db.find_for_peer(sender, {}))
                rec->faction = fac.faction;
            broadcast_player_roster();
        }
        stage6_emissions.tick(current_time_delta_ms());
        for (const auto& [sender, req] : session.take_time_advance_requests())
        {
            (void)sender;
            advance_host_game_time_seconds(req.delta_seconds);
        }
        for (const auto& [sender, req] : session.take_sleep_requests())
        {
            const auto voters = active_sleep_voters();
            const auto res = stage6_sleep_votes.set_vote(sender, req.hours, req.ready, voters);
            if (res)
                complete_host_sleep_if_ready(res);
            else if (req.ready)
                call_stage6_sleep_waiting(req.hours, stage6_sleep_votes.ready_count(), voters.size());
        }
        for (const auto& [sender, ev] : session.take_pulse_anomalies())
        {
            call_stage6_pulse_anomaly(ev);
            session.send_pulse_anomaly(ev, sender);
        }
        for (const auto& [sender, ev] : session.take_artifact_reveals())
        {
            stage6_artifacts.set_visible(ev.artifact_id, ev.visible);
            apply_stage6_artifact_reveal_local(ev);
            session.send_artifact_reveal(ev, sender);
        }
        for (const auto& [sender, ev] : session.take_detector_beeps())
        {
            call_stage6_detector_beep(ev);
            session.send_detector_beep(ev, sender);
        }
        for (const auto& [sender, req] : session.take_peer_teleport_requests())
        {
            (void)sender;
            const std::string cur_lvl = current_level_name_str();
            if (!req.target_level.empty() && req.target_level != cur_lvl)
            {
                if (xrr_allow_level_change())
                    send_host_change_level_packet({req.gvid, req.lvid, req.pos.x, req.pos.y, req.pos.z, req.yaw});
            }
            else
            {
                const TeleportAllEvent ev{req.request_id, req.gvid, req.lvid, req.pos, req.yaw, 0.f};
                apply_stage6_teleport_all_local(ev);
                session.send_teleport_all(ev);
            }
        }
        for (const auto& [sender, ev] : session.take_alife_teleports())
        {
            apply_stage6_alife_teleport_local(ev);
            session.send_alife_teleport(ev, sender);
        }
        for (const auto& [sender, rp] : session.take_route_openeds())
        {
            if (stage6_routes.add(rp))
            {
                call_stage6_route_opened(rp);
                session.send_route_opened(rp, sender);
            }
        }
        for (const auto& [sender, d] : session.take_map_spot_deltas())
        {
            stage7_map_spots.apply_delta(d);
            call_stage7_map_spot_delta(d);
            session.send_map_spot_delta(d, sender);
        }
        for (const auto& [sender, ev] : session.take_map_marks())
        {
            if (ev.op == MapMarkOp::upsert)
            {
                if (ev.mark.id == 0)
                {
                    MapMarks().add(ev.mark.level.c_str(),
                                   Fvector().set(ev.mark.pos.x, ev.mark.pos.y, ev.mark.pos.z),
                                   ev.mark.icon, ev.mark.text.c_str(), ev.mark.argb, sender);
                }
                else
                {
                    MapMarks().change(ev.mark.id, ev.mark.icon, ev.mark.text.c_str(), ev.mark.argb);
                }
            }
            else if (ev.op == MapMarkOp::remove)
            {
                MapMarks().remove(ev.mark.id);
            }
            else if (ev.op == MapMarkOp::focus)
            {
                PartyFocusWire stamped = ev.focus;
                stamped.owner = sender;
                stage7_map_marks.set_focus(stamped);
                stage7_focus_dirty = true;
                MapMarkEvent relay;
                relay.op = MapMarkOp::focus;
                relay.focus = std::move(stamped);
                session.send_map_mark(relay, sender);
            }
        }
        for (const auto& [sender, tag] : session.take_player_tags())
        {
            PlayerTagEvent stamped = tag;
            stamped.owner = sender;
            if (!stamped.color)
                stamped.color = stage7_player_color(sender);
            if (stamped.op == PlayerTagOp::remove)
            {
                stage7_pings.remove(sender);
                remove_stage7_ping_spot(sender);
                stage7_ping_arrows_dirty = true;
                session.send_player_tag(stamped, sender);
            }
            else if (stage7_pings.place(stamped, Device.dwTimeGlobal))
            {
                apply_stage7_ping_spot(stamped);
                stage7_ping_arrows_dirty = true;
                session.send_player_tag(stamped, sender);
            }
            else
            {
                remove_stage7_ping_spot(sender);
                stage7_ping_arrows_dirty = true;
                PlayerTagEvent rm;
                rm.op = PlayerTagOp::remove;
                rm.owner = sender;
                session.send_player_tag(rm, sender);
            }
        }
        for (const auto& [sender, req] : session.take_ranking_requests())
            call_stage7_ranking_request(sender, req.actor_rank);
        for (const auto& [sender, rev] : session.take_pda_stash_reveals())
        {
            (void)sender;
            call_stage7_pda_stash_reveal(rev);
        }
        for (const auto& [sender, name] : session.take_achievement_earneds())
        {
            if (stage7_progress.earn_achievement(name))
            {
                call_stage7_named_unlock("on_achievement_earned", name);
                session.send_achievement_earned(name, sender);
            }
        }
        for (const auto& [sender, sec] : session.take_encyclopedia_unlockeds())
        {
            if (stage7_progress.unlock_encyclopedia(sec))
            {
                call_stage7_named_unlock("on_encyclopedia_unlocked", sec);
                session.send_encyclopedia_unlocked(sec, sender);
            }
        }
        tick_stage7_focus_and_pings();
        // Stage 8 host handlers & broadcasters.
        for (const auto& [sender, hit] : session.take_peer_destroyable_hits())
        {
            if (!g_pGameLevel)
                continue;
            const u16 avatar_id = find_avatar_id_for_player(sender);
            CObject* attacker = (avatar_id != no_entity_id) ? Level().Objects.net_Find(avatar_id) : nullptr;
            CGameObject* target = smart_cast<CGameObject*>(Level().Objects.net_Find(hit.target_id));
            if (!attacker || !target)
                continue;
            SHit sh;
            sh.power = hit.power;
            sh.impulse = hit.impulse;
            sh.dir.set(hit.dir.x, hit.dir.y, hit.dir.z);
            sh.p_in_bone_space.set(hit.pos_in_bone.x, hit.pos_in_bone.y, hit.pos_in_bone.z);
            sh.boneID = static_cast<s16>(hit.bone_id);
            sh.hit_type = static_cast<ALife::EHitType>(hit.hit_type);
            sh.armor_piercing = hit.armor_piercing;
            sh.aim_bullet = hit.aim_bullet;
            sh.who = attacker;
            sh.whoID = avatar_id;
            sh.weaponID = avatar_id;
            target->Hit(&sh);
        }
        for (const auto& [sender, imp] : session.take_phys_impulses())
        {
            if (!g_pGameLevel)
                continue;
            CObject* obj = Level().Objects.net_Find(imp.target_id);
            if (!obj || !stage8_is_physics_prop(obj, true))
                continue;
            auto* psh = smart_cast<CGameObject*>(obj)->cast_physics_shell_holder();
            auto* shell = psh ? psh->PPhysicsShell() : nullptr;
            if (!shell)
                continue;
            shell->applyHit(Fvector().set(imp.pos.x, imp.pos.y, imp.pos.z),
                            Fvector().set(imp.dir.x, imp.dir.y, imp.dir.z),
                            imp.impulse, imp.bone_id, ALife::eHitTypeStrike);
            stage8_mark_phys_interesting(imp.target_id);
            session.send_phys_impulse(imp, sender);
        }
        for (const auto& [sender, drag] : session.take_corpse_drags())
        {
            if (!g_pGameLevel)
                continue;
            const u16 avatar_id = find_avatar_id_for_player(sender);
            CEntityAlive* proxy = (avatar_id != no_entity_id)
                ? smart_cast<CEntityAlive*>(Level().Objects.net_Find(avatar_id)) : nullptr;
            auto* cps = proxy ? proxy->character_physics_support() : nullptr;
            auto* mc = cps ? cps->movement() : nullptr;
            if (!mc || !mc->CharacterExist())
                continue;
            if (!drag.grab)
            {
                stage8_corpse_drags.release(sender);
                if (mc->PHCapture())
                    mc->PHReleaseObject();
                continue;
            }
            CEntityAlive* corpse = smart_cast<CEntityAlive*>(Level().Objects.net_Find(drag.corpse_id));
            if (!corpse || corpse->g_Alive())
                continue;
            auto* cpsh = corpse->cast_physics_shell_holder();
            if (!cpsh || !cpsh->PPhysicsShell() || !cpsh->PPhysicsShell()->isActive())
                continue;
            const auto claim = stage8_corpse_drags.claim(sender, drag.corpse_id);
            if (claim.displaced_owner)
                stage8_release_avatar_drag(*claim.displaced_owner);
            if (mc->PHCapture())
                mc->PHReleaseObject();
            mc->PHCaptureObject(cpsh, drag.element);
            stage8_corpse_ids_known.insert(drag.corpse_id);
        }
        for (const auto& [sender, req] : session.take_despawn_requests())
        {
            (void)sender;
            if (!ai().get_alife())
                continue;
            auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
            auto* se = std::as_const(*alife).objects().object(req.object_id, true);
            if (!se)
                continue;
            const bool protected_type = se->cast_creature_abstract() != nullptr ||
                                        smart_cast<CSE_ALifeOnlineOfflineGroup*>(se) != nullptr;
            if (!WorldObjectTracker::can_despawn_entity(req.object_id,
                    se->s_name.c_str() ? se->s_name.c_str() : "", req.section, protected_type))
                continue;
            stage8_release_alife_entity(alife, se);
        }
        for (const auto& [sender, mine] : session.take_peer_mine_plants())
        {
            (void)sender;
            stage8_call_peer_mine_plant(mine);
        }
        stage8_tick_host_physics(current_time_delta_ms());
        stage8_tick_host_corpses(current_time_delta_ms());
        // Stage 10: host voice capture, check, per-listener relay & local playback.
        {
            const auto rules = session.rules();
            const float vrange = static_cast<float>(rules.clamped_voice_range());
            const float vrange_sq = vrange * vrange;
            auto resolve_host_obj = [](std::uint64_t pid) -> CObject*
            {
                if (!g_pGameLevel)
                    return nullptr;
                if (pid == 0 || pid == session.local_player_id())
                    return Actor();
                const u16 av_id = find_avatar_id_for_player(pid);
                return (av_id != no_entity_id) ? Level().Objects.net_Find(av_id) : nullptr;
            };
            auto relay_voice = [&](const VoicePacket& pkt)
            {
                CObject* speaker_obj = resolve_host_obj(pkt.speaker_id);
                if (!rules.voice_radio && !speaker_obj)
                    return;
                for (const auto& [lid, p] : host_peers)
                {
                    if (!p.saw_peer_live || lid == pkt.speaker_id)
                        continue;
                    if (!rules.voice_radio)
                    {
                        CObject* listener_obj = resolve_host_obj(lid);
                        if (!listener_obj || speaker_obj->Position().distance_to_sqr(listener_obj->Position()) > vrange_sq)
                            continue;
                    }
                    session.send_voice_to(lid, pkt);
                }
            };
            std::vector<TimedVoicePacket> local_in;
            for (auto& fp : session.take_host_voice_packets())
            {
                auto it = host_peers.find(fp.peer_id);
                if (it == host_peers.end() || !it->second.saw_peer_live)
                    continue;
                relay_voice(fp.value.packet);
                if (rules.voice_radio)
                {
                    local_in.push_back(std::move(fp.value));
                }
                else
                {
                    CObject* speaker_obj = resolve_host_obj(fp.value.packet.speaker_id);
                    if (speaker_obj && Actor() &&
                        Actor()->Position().distance_to_sqr(speaker_obj->Position()) <= vrange_sq)
                        local_in.push_back(std::move(fp.value));
                }
            }
            VoiceTickContext vctx;
            vctx.session_active = (session.state() == LanSession::State::connected);
            vctx.is_host = true;
            vctx.world_live = (g_pGameLevel != nullptr && Actor() != nullptr);
            vctx.has_live_peer = any_host_peer_live();
            vctx.radio_rule = rules.voice_radio;
            vctx.interference_rule = rules.voice_interference;
            vctx.voice_range = vrange;
            vctx.now_ms = Device.dwTimeGlobal;
            vctx.dt_ms = static_cast<float>(current_time_delta_ms());
            vctx.resolve_avatar = resolve_host_obj;
            vctx.on_host_local_packet = [&](const VoicePacket& pkt)
            {
                VoicePacket wire = pkt;
                wire.speaker_id = 0; // Wire 0 identifies host to peers.
                relay_voice(wire);
            };
            voice_tick(vctx, local_in);
        }
    }
    else
    {
        for (const auto& [from, shots] : session.take_actor_shots())
        {
            (void)from;
            if (const auto it = remote_players.find(shots.player_id);
                it != remote_players.end() && it->second.avatar_id != no_entity_id)
            {
                apply_peer_avatar_shot(it->second.avatar_id, shots);
            }
        }
        for (const auto& [from, grenade] : session.take_player_grenade_throws())
            combat_grenade_dedupe.claim(from, grenade.event_id);
        for (const auto& [from, hit] : session.take_peer_actor_hits())
        {
            if (!session.rules().friendly_fire || !combat_hit_dedupe.claim(from, hit.event_id))
                continue;
            if (hit.victim_id == session.local_player_id())
            {
                if (auto* actor = Actor(); actor && actor->g_Alive())
                    actor->conditions().ChangeHealth(-hit.damage);
            }
        }
        for (const auto& [from, anim] : session.take_peer_anims())
        {
            (void)from;
            if (const auto it = remote_players.find(anim.player_id);
                it != remote_players.end() && it->second.avatar_id != no_entity_id && g_pGameLevel)
            {
                if (auto* avatar = smart_cast<CXrrPeerAvatar*>(Level().Objects.net_Find(it->second.avatar_id)))
                    avatar->apply_peer_anim(anim);
            }
        }
        for (const auto& [from, push] : session.take_peer_pushes())
            (void)from, (void)push;
        for (const auto& [from, ev] : session.take_wounded_state_events())
        {
            (void)from;
            if (ev.sub == WoundedSub::enter)
            {
                if (wounded_player_ids.insert(ev.target_id).second)
                    call_world_sync_player_wounded_changed(ev.target_id, true, 0);
            }
            else if (ev.sub == WoundedSub::script_rescue && ev.target_id == session.local_player_id())
            {
                if (local_life_state == PlayerLifeState::downed && Actor() && Actor()->g_Alive())
                {
                    apply_local_revive("", ev.rescuer_name);
                    WoundedStateEvent exit_ev;
                    exit_ev.sub = WoundedSub::exit;
                    exit_ev.target_id = session.local_player_id();
                    exit_ev.actor_id = 0;
                    exit_ev.exit_reason = WoundedExitReason::rescued;
                    exit_ev.rescuer_name = ev.rescuer_name;
                    session.send_wounded_state(exit_ev);
                }
            }
            else if (ev.sub == WoundedSub::rescue_result && ev.granted &&
                     ev.actor_id == session.local_player_id())
            {
                consume_local_rescue_medkit(ev.medkit_section);
            }
            else if (ev.sub == WoundedSub::exit)
            {
                const bool was_wounded = wounded_player_ids.erase(ev.target_id) > 0;
                if (ev.target_id == session.local_player_id() && ev.exit_reason == WoundedExitReason::rescued)
                    apply_local_revive(ev.medkit_section, ev.rescuer_name);
                else if (was_wounded)
                    call_world_sync_player_wounded_changed(
                        ev.target_id, false, static_cast<int>(ev.exit_reason));
            }
            else if (ev.sub == WoundedSub::respawn_wait)
            {
                if (wounded_player_ids.erase(ev.target_id) > 0)
                    call_world_sync_player_wounded_changed(
                        ev.target_id, false, static_cast<int>(WoundedExitReason::bleedout));
                respawning_player_ms[ev.target_id] = ev.respawn_ms;
                if (ev.target_id == session.local_player_id())
                {
                    local_life_state = PlayerLifeState::respawning;
                    local_bleedout_ms = 0;
                    local_respawn_ms = ev.respawn_ms;
                    local_respawn_dest = ev.dest_kind;
                    local_finish_off_sent = false;
                    prepare_local_actor_incapacitated();
                    call_life_world_sync_respawn_wait(ev.respawn_ms, ev.dest_kind);
                }
                else
                {
                    auto& rp = remote_players[ev.target_id];
                    rp.player_id = ev.target_id;
                    if (peer_avatar_online(rp.avatar_id))
                        apply_peer_avatar_death(rp.avatar_id);
                    else if (rp.deferred_actions.size() < 64)
                        rp.deferred_actions.push_back(PlayerDied{ev.target_id});
                }
            }
            else if (ev.sub == WoundedSub::respawn_execute)
            {
                wounded_player_ids.erase(ev.target_id);
                respawning_player_ms.erase(ev.target_id);
                if (ev.target_id == session.local_player_id())
                    apply_local_respawn_now(ev.pos, ev.yaw, ev.dest_kind, &peer_leases);
                else
                    respawn_peer_avatar_at(ev.target_id, ev.pos, ev.lvid, ev.gvid);
            }
            else if (ev.sub == WoundedSub::squad_wipe)
            {
                trigger_local_squad_wipe_fatal();
            }
            else if (ev.sub == WoundedSub::camp_sync)
            {
                squad_camp = SquadCampState{
                    .active = true,
                    .level_name = ev.level_name,
                    .campfire_id = ev.campfire_id,
                    .lvid = ev.lvid,
                    .gvid = ev.gvid,
                    .pos = ev.pos,
                    .yaw = ev.yaw,
                    .set_by = ev.actor_id,
                };
                call_life_world_sync_camp_updated(find_player_display_nick(ev.actor_id), ev.level_name);
            }
        }
        tick_respawn_ui_timers(current_time_delta_ms());
        tick_post_respawn_sync();
        for (const auto& anim : session.take_npc_script_anims())
            apply_peer_npc_script_anim(anim);
        for (const auto& shots : session.take_npc_shots())
            apply_peer_npc_shots(shots);
        for (const auto& grenade : session.take_npc_grenade_throws())
            apply_peer_npc_grenade_throw(grenade);
        for (const auto& edge : session.take_npc_state_edges())
            apply_peer_npc_state_edge(edge);
        for (const auto& effect : session.take_monster_abilities())
        {
            if (effect.target_player_id != session.local_player_id())
                continue;
            apply_peer_monster_ability(effect);
        }
        for (const auto& snd : session.take_npc_sounds())
            apply_peer_npc_sound(snd);
        for (const auto& flags : session.take_npc_flags())
        {
            npc_flags_state[flags.npc_id] = flags;
            apply_peer_npc_flags(flags);
        }
        for (const auto& portion : session.take_npc_info_portions())
            apply_peer_npc_info_portion(portion);
        for (const auto& rels : session.take_community_relations())
        {
            community_relations_book.apply(rels);
            apply_peer_community_relations(rels);
        }
        for (const auto& cc : session.take_npc_community_changes())
        {
            npc_community_state[cc.npc_id] = cc.community;
            apply_peer_npc_community_change(cc);
        }
        for (const auto& mirror : session.take_disguise_mirrors())
        {
            disguise_book.set_disguise(mirror.player_id, mirror.active, mirror.community);
            if (auto it = remote_players.find(mirror.player_id);
                it != remote_players.end() && it->second.avatar_id != no_entity_id)
            {
                const std::string_view eff = desired_avatar_community(mirror.player_id, it->second.faction);
                if (!apply_peer_avatar_community(it->second.avatar_id, eff))
                    it->second.avatar_identity_dirty = true;
            }
        }
        for (const auto& expose : session.take_disguise_exposes())
        {
            disguise_book.expose(expose.target_player_id);
            if (auto it = remote_players.find(expose.target_player_id);
                it != remote_players.end() && it->second.avatar_id != no_entity_id)
            {
                const std::string_view eff = desired_avatar_community(expose.target_player_id, it->second.faction);
                if (!apply_peer_avatar_community(it->second.avatar_id, eff))
                    it->second.avatar_identity_dirty = true;
            }
            if (expose.target_player_id == session.local_player_id())
            {
                Msg("[xrRazom] GUEST: Disguise exposed by NPC id=%u", unsigned(expose.spotter_npc_id));
                call_stage5_disguise_exposed(expose.spotter_npc_id);
            }
        }
        for (const auto& te : session.take_tele_events())
        {
            if (te.released)
            {
                if (const auto it = mirror_tele_owners.find(te.object_id);
                    it != mirror_tele_owners.end() && it->second == te.caster_id)
                    mirror_tele_owners.erase(it);
            }
            else
            {
                mirror_tele_owners[te.object_id] = te.caster_id;
            }
            apply_peer_tele_event(te);
        }
        tick_peer_npc_behavior();
        stage6_emissions.tick(current_time_delta_ms());
        for (const auto& begin : session.take_sleep_begins())
            call_stage6_sleep_begin(begin);
        for (const auto& st : session.take_emission_syncs())
        {
            stage6_emissions.set(st);
            voice_set_emission(st.kind == EmissionKind::psi_storm, st.phase != EmissionPhase::idle);
            call_stage6_emission_state(st);
        }
        for (const auto& st : session.take_emissions())
        {
            stage6_emissions.set(st);
            voice_set_emission(st.kind == EmissionKind::psi_storm, st.phase != EmissionPhase::idle);
            call_stage6_emission_state(st);
        }
        for (const auto& sync : session.take_anomaly_zones_syncs())
        {
            stage6_anomaly_zones.apply(sync);
            for (const auto& z : sync.zones)
                apply_stage6_zone_state_local(z.zone_id, z.state);
            call_stage6_anomaly_zones_sync(sync);
        }
        for (const auto& z : session.take_zone_states())
        {
            stage6_anomaly_zones.set_state(z.zone_id, z.state);
            apply_stage6_zone_state_local(z.zone_id, z.state);
        }
        for (const auto& [from, ev] : session.take_pulse_anomalies())
        {
            (void)from;
            call_stage6_pulse_anomaly(ev);
        }
        for (const auto& ev : session.take_world_effectors())
            call_stage6_world_effector(ev);
        for (const auto& ev : session.take_level_musics())
            call_stage6_level_music(ev);
        for (const auto& tz : session.take_join_torrid_zones())
            apply_stage6_torrid_zones(tz);
        for (const auto& ap : session.take_join_artifact_paths())
        {
            stage6_artifacts.apply_paths(ap);
            for (const auto& entry : ap.paths)
                apply_stage6_artifact_path_local(entry);
        }
        for (const auto& pos : session.take_artifact_positions())
        {
            if (stage6_artifacts.apply_pos(pos))
                apply_stage6_artifact_pos_local(pos);
        }
        for (const auto& [from, ev] : session.take_artifact_reveals())
        {
            (void)from;
            stage6_artifacts.set_visible(ev.artifact_id, ev.visible);
            apply_stage6_artifact_reveal_local(ev);
        }
        for (const auto& [from, ev] : session.take_detector_beeps())
        {
            (void)from;
            call_stage6_detector_beep(ev);
        }
        for (const auto& ev : session.take_teleport_alls())
            apply_stage6_teleport_all_local(ev);
        for (const auto& [from, ev] : session.take_alife_teleports())
        {
            (void)from;
            apply_stage6_alife_teleport_local(ev);
        }
        for (const auto& ev : session.take_restrictor_effects())
            call_stage6_restrictor_effect(ev);
        for (const auto& jr : session.take_join_routes())
        {
            stage6_routes.apply_snapshot(jr);
            for (const auto& rp : jr.routes)
                call_stage6_route_opened(rp);
        }
        for (const auto& [from, rp] : session.take_route_openeds())
        {
            (void)from;
            if (stage6_routes.add(rp))
                call_stage6_route_opened(rp);
        }
        for (const auto& bulk : session.take_join_map_spots())
            call_stage7_join_map_spots(stage7_map_spots.apply_join_spots(bulk));
        for (const auto& bulk : session.take_join_stash_spots())
            call_stage7_join_stash_spots(stage7_map_spots.apply_join_stashes(bulk));
        for (const auto& jr : session.take_join_squad_registries())
        {
            stage7_squads.apply_join(jr);
            call_stage7_join_squads(jr);
        }
        for (const auto& [from, ev] : session.take_map_marks())
        {
            (void)from;
            if (ev.op == MapMarkOp::snapshot)
            {
                stage7_map_marks.apply_snapshot(ev.next_id, ev.snapshot);
                xr_vector<SMapMark> marks;
                marks.reserve(ev.snapshot.size());
                for (const auto& m : ev.snapshot)
                {
                    SMapMark sm;
                    sm.id = m.id;
                    sm.level = m.level.c_str();
                    sm.pos.set(m.pos.x, m.pos.y, m.pos.z);
                    sm.icon = m.icon;
                    sm.text = m.text.c_str();
                    sm.owner = m.owner;
                    sm.argb = m.argb;
                    marks.push_back(std::move(sm));
                }
                MapMarks().apply_snapshot(ev.next_id, marks);
            }
            else if (ev.op == MapMarkOp::upsert)
            {
                stage7_map_marks.put_authoritative(ev.mark);
                SMapMark sm;
                sm.id = ev.mark.id;
                sm.level = ev.mark.level.c_str();
                sm.pos.set(ev.mark.pos.x, ev.mark.pos.y, ev.mark.pos.z);
                sm.icon = ev.mark.icon;
                sm.text = ev.mark.text.c_str();
                sm.owner = ev.mark.owner;
                sm.argb = ev.mark.argb;
                MapMarks().apply_upsert(sm);
            }
            else if (ev.op == MapMarkOp::remove)
            {
                stage7_map_marks.remove(ev.mark.id);
                MapMarks().apply_remove(ev.mark.id);
            }
            else if (ev.op == MapMarkOp::focus)
            {
                stage7_map_marks.set_focus(ev.focus);
                stage7_focus_dirty = true;
            }
        }
        for (const auto& [from, tag] : session.take_player_tags())
        {
            (void)from;
            if (tag.op == PlayerTagOp::remove)
            {
                stage7_pings.remove(tag.owner);
                remove_stage7_ping_spot(tag.owner);
                stage7_ping_arrows_dirty = true;
            }
            else if (stage7_pings.place(tag, Device.dwTimeGlobal))
            {
                apply_stage7_ping_spot(tag);
                stage7_ping_arrows_dirty = true;
            }
            else
            {
                remove_stage7_ping_spot(tag.owner);
                stage7_ping_arrows_dirty = true;
            }
        }
        for (const auto& n : session.take_game_news())
            call_stage7_game_news(n);
        for (const auto& m : session.take_peer_screen_msgs())
            call_stage7_peer_screen_msg(m);
        for (const auto& rsp : session.take_ranking_responses())
            call_stage7_ranking_response(rsp);
        for (const auto& bulk : session.take_join_achievements())
        {
            for (const auto& name : bulk.items)
                stage7_progress.earn_achievement(name);
            call_stage7_string_bulk("on_achievement_bulk", bulk);
        }
        for (const auto& bulk : session.take_join_encyclopedias())
        {
            for (const auto& sec : bulk.items)
                stage7_progress.unlock_encyclopedia(sec);
            call_stage7_string_bulk("on_encyclopedia_bulk", bulk);
        }
        for (const auto& sec : session.take_encyclopedia_unlockeds())
        {
            if (stage7_progress.unlock_encyclopedia(sec.value))
                call_stage7_named_unlock("on_encyclopedia_unlocked", sec.value);
        }
        for (const auto& rf : session.take_rf_binds())
        {
            stage7_progress.apply_rf_bind(rf);
            call_stage7_rf_bind(rf);
        }
        for (const auto& ch : session.take_radio_channel_states())
        {
            stage7_progress.set_radio_channel(ch);
            call_stage7_radio_channel_state(ch);
        }
        // Scope::WORLD queues drain once the new world is live (do not gate on dwPrecacheFrame,
        // which stays non-zero indefinitely when a co-op window is unfocused during precache).
        if (peer_live_sent && g_pGameLevel)
        {
            for (const auto& [from, d] : session.take_map_spot_deltas())
            {
                (void)from;
                stage7_map_spots.apply_delta(d);
                call_stage7_map_spot_delta(d);
            }
            for (const auto& d : session.take_squad_deltas())
            {
                stage7_squads.apply_delta(d);
                call_stage7_squad_delta(d);
            }
            for (const auto& s : session.take_stat_increments())
                call_stage7_stat_increment(s);
            for (const auto& [from, name] : session.take_achievement_earneds())
            {
                (void)from;
                if (stage7_progress.earn_achievement(name))
                    call_stage7_named_unlock("on_achievement_earned", name);
            }
        }
        tick_stage7_focus_and_pings();
        // Stage 8 guest handlers & playback.
        for (const auto& bulk : session.take_join_destroyed_objects())
        {
            stage8_destroyed.apply_join(bulk);
            if (!g_pGameLevel)
                continue;
            for (const u16 id : bulk.object_ids)
                if (CObject* obj = Level().Objects.net_Find(id))
                    stage8_apply_destroyed_to_obj(obj, Fvector().set(0.f, 1.f, 0.f));
        }
        for (const auto& bulk : session.take_phys_state_bulks())
        {
            observe_stage8_host_clock(bulk.server_ms);
            for (const auto& e : bulk.entries)
            {
                stage8_phys_kin.push(e.object_id, bulk.server_ms,
                                     (e.flags & phys_flag_settled) != 0, e.pos, e.quat);
            }
        }
        for (const auto& [from, imp] : session.take_phys_impulses())
        {
            (void)from;
            if (!g_pGameLevel)
                continue;
            if (CObject* obj = Level().Objects.net_Find(imp.target_id); obj && stage8_is_physics_prop(obj, false))
                if (auto* psh = smart_cast<CGameObject*>(obj)->cast_physics_shell_holder(); psh && psh->PPhysicsShell())
                    psh->PPhysicsShell()->applyHit(Fvector().set(imp.pos.x, imp.pos.y, imp.pos.z),
                                                   Fvector().set(imp.dir.x, imp.dir.y, imp.dir.z),
                                                   imp.impulse, imp.bone_id, ALife::eHitTypeStrike);
        }
        for (const auto& bulk : session.take_corpse_poses())
        {
            observe_stage8_host_clock(bulk.server_ms);
            for (const auto& c : bulk.corpses)
                stage8_corpse_poses.push(c.corpse_id, bulk.server_ms,
                                         (c.flags & corpse_flag_settled) != 0, c.elems, Device.dwTimeGlobal);
        }
        if (peer_live_sent && g_pGameLevel)
        {
            for (const auto& d : session.take_destroyable_destroys())
            {
                stage8_destroyed.mark_destroyed(d.object_id);
                if (g_pGameLevel)
                    if (CObject* obj = Level().Objects.net_Find(d.object_id))
                        stage8_apply_destroyed_to_obj(obj, Fvector().set(d.hit_dir.x, d.hit_dir.y, d.hit_dir.z));
            }
            for (const auto& ex : session.take_explosive_explodes())
            {
                if (!stage8_destroyed.mark_exploded(ex.object_id))
                    continue;
                const Fvector pos = Fvector().set(ex.pos.x, ex.pos.y, ex.pos.z);
                const Fvector normal = Fvector().set(ex.normal.x, ex.normal.y, ex.normal.z);
                if (g_pGameLevel)
                {
                    if (CObject* obj = Level().Objects.net_Find(ex.object_id))
                    {
                        stage8_replay_explosion_obj(obj, ex.initiator_id, pos, normal);
                        continue;
                    }
                }
                if (ai().get_alife())
                    if (const auto* se = ai().alife().objects().object(ex.object_id, true))
                        stage8_pending_explosions.push_back(
                            {ex.object_id, se->s_name.c_str() ? se->s_name.c_str() : "",
                             ex.initiator_id, pos, normal, Device.dwFrame + 600u});
            }
            for (const auto& sp : session.take_world_object_spawns())
                stage8_try_spawn_world_object(sp);
            for (const auto& rm : session.take_world_object_removes())
            {
                stage8_world_objects.forget(rm.id);
                stage8_phys_kin.erase(rm.id);
                if (!ai().get_alife())
                    continue;
                auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
                auto* se = std::as_const(*alife).objects().object(rm.id, true);
                if (!se || !stage8_is_world_object_se(se))
                    continue;
                if (!WorldObjectTracker::section_matches(se->s_name.c_str() ? se->s_name.c_str() : "", rm.section))
                    continue;
                stage8_release_alife_entity(alife, se);
            }
            for (const auto& rel : session.take_static_releaseds())
            {
                if (!ai().get_alife())
                    continue;
                auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
                for (const auto& e : rel.entries)
                {
                    stage8_world_objects.forget(e.id);
                    stage8_phys_kin.erase(e.id);
                    auto* se = std::as_const(*alife).objects().object(e.id, true);
                    if (!se)
                        continue;
                    if (!WorldObjectTracker::section_matches(se->s_name.c_str() ? se->s_name.c_str() : "", e.section))
                        continue;
                    stage8_release_alife_entity(alife, se);
                }
            }
        }
        stage8_tick_peer_playback(current_time_delta_ms());
        // Stage 10: guest voice capture & playback.
        {
            const auto rules = session.rules();
            VoiceTickContext vctx;
            vctx.session_active = (session.state() == LanSession::State::connected);
            vctx.is_host = false;
            vctx.world_live = (peer_live_sent && g_pGameLevel != nullptr && Actor() != nullptr);
            vctx.has_live_peer = true;
            vctx.radio_rule = rules.voice_radio;
            vctx.interference_rule = rules.voice_interference;
            vctx.voice_range = static_cast<float>(rules.clamped_voice_range());
            vctx.host_wire_id = session.peer_id();
            vctx.now_ms = Device.dwTimeGlobal;
            vctx.dt_ms = static_cast<float>(current_time_delta_ms());
            vctx.resolve_avatar = [](std::uint64_t pid) -> CObject*
            {
                if (!g_pGameLevel)
                    return nullptr;
                const u16 av_id = find_avatar_id_for_player(pid);
                return (av_id != no_entity_id) ? Level().Objects.net_Find(av_id) : nullptr;
            };
            vctx.send_to_host = [](const VoicePacket& pkt) -> bool
            {
                VoicePacket wire = pkt;
                wire.speaker_id = session.local_player_id();
                return session.send_voice(wire);
            };
            voice_tick(vctx, session.take_peer_voice_packets());
        }
    }

    if (!session.is_host())
    {
        if (auto roster = session.take_player_roster())
        {
            current_roster = std::move(roster->entries);
            std::unordered_set<std::uint64_t> active_remote_ids;
            for (const auto& entry : current_roster)
            {
                if (!entry.faction.empty())
                    disguise_book.seed_base_faction(entry.player_id, entry.faction);
                if (entry.player_id == session.local_player_id())
                    continue;
                active_remote_ids.insert(entry.player_id);
                auto& rp = remote_players[entry.player_id];
                const bool nick_changed = rp.nickname != entry.nickname;
                const bool faction_changed = rp.faction != entry.faction;
                rp.player_id = entry.player_id;
                rp.nickname = entry.nickname;
                rp.faction = entry.faction;
                rp.is_host = entry.is_host;
                if (rp.avatar_id != no_entity_id && (nick_changed || faction_changed))
                {
                    const std::string_view comm = desired_avatar_community(entry.player_id, rp.faction);
                    if (!sync_peer_avatar_identity(rp.avatar_id, entry.player_id, rp.nickname, comm))
                    {
                        if (nick_changed)
                            apply_peer_avatar_name(rp.avatar_id, rp.nickname);
                        if (faction_changed)
                            apply_peer_avatar_community(rp.avatar_id, comm);
                        rp.avatar_identity_dirty = true;
                    }
                    else
                    {
                        rp.avatar_identity_dirty = false;
                    }
                }
            }
            for (auto it = remote_players.begin(); it != remote_players.end();)
            {
                if (!active_remote_ids.contains(it->first))
                {
                    if (it->second.avatar_id != no_entity_id)
                        despawn_peer_avatar(it->second.avatar_id);
                    voice_on_peer_left(it->first);
                    Msg("[xrRazom] GUEST: Remote peer '%s' left, despawned avatar=%u",
                        it->second.nickname.c_str(), u32(it->second.avatar_id));
                    it = remote_players.erase(it);
                }
                else
                    ++it;
            }
        }
        if (peer_world_built && !client_ready_sent)
        {
            if (auto ready = build_local_client_ready(session.local_player_id(), session.faction()))
            {
                if (session.send_client_ready(*ready))
                {
                    client_ready_sent = true;
                    Msg("[xrRazom] GUEST: CLIENT_READY sent (pos=%.2f,%.2f,%.2f lvid=%u gvid=%u)",
                        ready->pos.x, ready->pos.y, ready->pos.z, ready->lvid, ready->gvid);
                }
            }
        }
        if (session.take_join_bulk_complete())
            join_bulk_received = true;
        if (auto prog = session.take_peer_progress())
        {
            if (!apply_local_peer_progress(*prog))
            {
                session.fail_world_rows("Unable to restore peer progress");
                return;
            }
            guest_reward_ledger.seed(prog->claimed_rewards);
            if (!prog->claimed_rewards.empty())
            {
                Msg("[xrRazom] Restored %zu claimed QUEST_REWARD ledger entries",
                    prog->claimed_rewards.size());
            }
            peer_progress_restored = true;
        }
        if (auto inv = session.take_peer_inventory_restore())
        {
            if (peer_inventory_restore_started || !begin_local_peer_inventory_restore(*inv, peer_leases))
            {
                session.fail_world_rows("Unable to restore complete peer inventory");
                return;
            }
            peer_inventory_restore_started = true;
            peer_restore_done = false;
            returning_restore_wait_ms = 0;
        }
        if (!peer_restore_done)
            peer_restore_done = tick_local_peer_inventory_restore(current_time_delta_ms());
        if (join_bulk_received && !peer_live_sent && !session.next_creature_edge())
        {
            const bool restore_ready = peer_restore_done &&
                (!session.is_returning_peer() || (peer_inventory_restore_started && peer_progress_restored));
            if (!restore_ready)
            {
                returning_restore_wait_ms += current_time_delta_ms();
                if (returning_restore_wait_ms >= returning_restore_gate_timeout_ms)
                {
                    // A partial inventory must never be published back over the last good record.
                    session.fail_world_rows("Timed out waiting for complete peer restore");
                    return;
                }
            }
            if (restore_ready && session.send_peer_live())
            {
                peer_live_sent = true;
                set_env_sync_active(true);
                set_world_sync_active(true);
                Msg("[xrRazom] GUEST: JOIN_BULK_COMPLETE received, PEER_LIVE sent (returning=%d)",
                    int(session.is_returning_peer()));
                send_local_player_seed();
            }
        }
    }
    else
    {
        for (const auto& ready : session.take_client_readies())
        {
            auto& peer = host_peers[ready.player_id];
            peer.peer_id = ready.player_id;
            if (peer.saw_client_ready)
                continue;
            peer.saw_client_ready = true;
            if (peer.avatar_id != no_entity_id)
            {
                despawn_peer_avatar(peer.avatar_id);
                peer.avatar_id = no_entity_id;
            }
            const std::string peer_nick = peer.nickname.empty() ? std::string("Guest") : peer.nickname;
            const bool is_ret = [&]()
            {
                for (const auto& snap : session.connected_peers())
                    if (snap.peer_id == ready.player_id)
                        return snap.returning_peer;
                return false;
            }();
            PeerRecord* rec = host_peer_db.find_for_peer(ready.player_id, peer_nick);
            const std::string peer_fac = (is_ret && rec && !rec->faction.empty())
                ? rec->faction
                : (!ready.faction.empty()
                    ? ready.faction
                    : (!peer.faction.empty() ? peer.faction : std::string("stalker")));
            peer.faction = peer_fac;
            disguise_book.seed_base_faction(ready.player_id, peer_fac);
            if (host_local_faction.empty())
                host_local_faction = local_actor_base_faction();
            disguise_book.seed_base_faction(session.local_player_id(), host_local_faction);
            const std::string_view avatar_comm = desired_avatar_community(ready.player_id, peer_fac);
            peer.avatar_id = spawn_peer_avatar(ready.pos, ready.lvid, ready.gvid, ready.visual, peer_nick, avatar_comm);
            peer.avatar_identity_dirty =
                (peer.avatar_id != no_entity_id) &&
                !sync_peer_avatar_identity(peer.avatar_id, ready.player_id, peer_nick, avatar_comm);
            Msg("[xrRazom] HOST: CLIENT_READY received id=%llu nick=%s avatar_id=%u returning=%d",
                static_cast<unsigned long long>(ready.player_id), peer_nick.c_str(), u32(peer.avatar_id), int(is_ret));

            if (!rec)
            {
                PeerRecord created{
                    .nickname = peer_nick,
                    .last_player_id = ready.player_id,
                    .faction = peer_fac,
                    .visual = ready.visual,
                    .level_name = current_level_name_str(),
                    .lvid = ready.lvid,
                    .gvid = ready.gvid,
                    .pos = ready.pos,
                    .yaw = 0.f,
                    .health = 1.f,
                    .progress = {0, ready.rank, ready.reputation},
                };
                host_peer_db.upsert(std::move(created));
                new_character_save.schedule(std::chrono::steady_clock::now());
            }
            else
            {
                rec->last_player_id = ready.player_id;
                if (valid_peer_nickname(peer_nick) &&
                    normalize_peer_key(rec->nickname) != normalize_peer_key(peer_nick))
                {
                    Msg("[xrRazom] HOST: Synced peer nickname for id=%llu: '%s' -> '%s'",
                        static_cast<unsigned long long>(ready.player_id), rec->nickname.c_str(), peer_nick.c_str());
                    rec->nickname = peer_nick;
                }
                if (is_ret)
                {
                    session.send_peer_progress_to(ready.player_id, rec->progress);
                    session.send_peer_inventory_restore_to(ready.player_id, snapshot_from_record(*rec));
                    Msg("[xrRazom] HOST: Sent returning peer restore for '%s' (money=%d items=%zu)",
                        rec->nickname.c_str(), rec->progress.money, rec->items.size());
                }
            }

            send_local_player_seed_to(ready.player_id);
            send_existing_peers_seed_to(ready.player_id);

            start_host_creature_tracking();
            auto online_cids = snapshot_host_online_creature_ids();
            peer.creature_seed_queue.assign(online_cids.begin(), online_cids.end());
            Msg("[xrRazom] Queued %zu online creatures for joining peer '%s'",
                peer.creature_seed_queue.size(), peer_nick.c_str());

            if (!host_env_sync_active)
            {
                set_env_sync_active(true);
                host_env_sync_active = true;
            }
            for (const auto& batch : capture_host_info_portion_batches())
                session.send_info_portions_to(ready.player_id, batch);
            if (auto sync = sample_host_time_sync(true, Device.dwTimeGlobal))
                session.send_time_sync_to(ready.player_id, *sync);
            if (auto weather = sample_host_weather_sync(true))
                session.send_weather_sync_to(ready.player_id, *weather);

            if (!host_world_sync_active)
            {
                set_world_sync_active(true);
                host_world_sync_active = true;
                auto manifest = query_world_mdata_manifest();
                world_mdata_rotator.set_manifest(manifest);
                for (const auto& key : manifest)
                    if (auto blob = encode_host_world_mdata_key(key))
                        world_mdata_rotator.seed_cache(key, std::move(*blob));
            }
            for (const auto& bulk : capture_host_interactables())
                session.send_join_interactables_to(ready.player_id, bulk);
            for (const auto& logic : capture_host_logic_sections())
                session.send_logic_section_to(ready.player_id, logic);
            for (const auto& bulk : capture_host_task_bulks())
                session.send_join_task_bulk_to(ready.player_id, bulk);
            for (const auto& [npc_id, flags] : npc_flags_state)
                session.send_npc_flags_to(ready.player_id, flags);
            for (const auto& batch : community_relations_book.snapshot_batches())
                session.send_community_relations_to(ready.player_id, batch);
            for (const auto& [npc_id, comm] : npc_community_state)
                session.send_npc_community_change_to(ready.player_id, {npc_id, comm});
            for (const auto& em : stage6_emissions.active_states())
                session.send_emission_sync_to(ready.player_id, em);
            for (const auto& batch : stage6_anomaly_zones.snapshot_batches())
                if (!batch.zones.empty() || batch.generation > 0)
                    session.send_anomaly_zones_sync_to(ready.player_id, batch);
            if (auto torrid = capture_stage6_torrid_zones(); !torrid.zones.empty())
                session.send_join_torrid_zones_to(ready.player_id, torrid);
            if (auto paths = stage6_artifacts.snapshot_paths(); !paths.paths.empty())
                session.send_join_artifact_paths_to(ready.player_id, paths);
            for (const auto& rev : stage6_artifacts.revealed_events())
                session.send_artifact_reveal_to(ready.player_id, rev);
            if (auto routes = stage6_routes.snapshot(); routes.opened_routes || !routes.routes.empty())
                session.send_join_routes_to(ready.player_id, routes);
            for (const auto& bulk : stage7_map_spots.snapshot_spots())
                session.send_join_map_spots_to(ready.player_id, bulk);
            for (const auto& bulk : stage7_map_spots.snapshot_stashes())
                session.send_join_stash_spots_to(ready.player_id, bulk);
            sync_stage7_map_marks_from_engine();
            session.send_map_mark_to(ready.player_id, stage7_map_marks.snapshot_event());
            for (const auto& f : stage7_map_marks.all_focuses())
            {
                MapMarkEvent fev;
                fev.op = MapMarkOp::focus;
                fev.focus = f;
                session.send_map_mark_to(ready.player_id, fev);
            }
            if (auto catchup = stage7_squads.catchup_deltas_for_peer(ready.player_id))
            {
                for (const auto& d : *catchup)
                    session.send_squad_registry_to(ready.player_id, d);
            }
            else
            {
                for (const auto& chunk : stage7_squads.snapshot_for_new_peer())
                    session.send_join_squad_registry_to(ready.player_id, chunk);
            }
            stage7_squads.mark_peer_synced(ready.player_id);
            for (const auto& chunk : stage8_destroyed.snapshot_chunks())
                session.send_join_destroyed_objects_to(ready.player_id, chunk);
            for (const auto& name : collect_stage7_lua_strings("collect_achievements"))
                stage7_progress.earn_achievement(name);
            for (const auto& bulk : stage7_progress.achievement_bulks())
                session.send_join_achievements_to(ready.player_id, bulk);
            for (const auto& sec : collect_stage7_lua_strings("collect_encyclopedia"))
                stage7_progress.unlock_encyclopedia(sec);
            for (const auto& bulk : stage7_progress.encyclopedia_bulks())
                session.send_join_encyclopedia_to(ready.player_id, bulk);
            if (auto rf = stage7_progress.rf_bulk_snapshot(); !rf.stashes.empty() || !rf.targets.empty())
                session.send_rf_bind_to(ready.player_id, rf);
            for (const auto& ch : stage7_progress.radio_channels())
                session.send_radio_channel_state_to(ready.player_id, ch);
            if (squad_camp.active)
                broadcast_squad_camp_sync(ready.player_id);
            for (const auto wpid : wounded_player_ids)
            {
                if (wpid == ready.player_id)
                    continue;
                WoundedStateEvent wev;
                wev.sub = WoundedSub::enter;
                wev.target_id = wpid;
                wev.cause = WoundedCause::lethal_clamp;
                const auto left = host_life_arbiter.bleedout_ms_left(wpid);
                wev.bleedout_ms = left > 0 ? left : default_bleedout_ms;
                session.send_wounded_state_to(ready.player_id, wev);
            }
            for (const auto& [rpid, ms_left] : respawning_player_ms)
            {
                if (rpid == ready.player_id)
                    continue;
                WoundedStateEvent rev;
                rev.sub = WoundedSub::respawn_wait;
                rev.target_id = rpid;
                rev.respawn_ms = ms_left > 0 ? ms_left : 1000u;
                rev.dest_kind = resolve_host_respawn_target().kind;
                session.send_wounded_state_to(ready.player_id, rev);
            }

            broadcast_player_roster();
        }
        for (const auto live_id : session.take_peer_lives())
        {
            if (auto it = host_peers.find(live_id); it != host_peers.end())
            {
                it->second.saw_peer_live = true;
                Msg("[xrRazom] HOST: PEER_LIVE received id=%llu nick=%s",
                    static_cast<unsigned long long>(live_id), it->second.nickname.c_str());
                broadcast_player_roster();
            }
        }
    }

    for (const auto& state : session.take_player_states())
    {
        if (session.is_host())
        {
            auto it = host_peers.find(state.player_id);
            if (it == host_peers.end())
                continue;
            auto& peer = it->second;
            peer.last_state = state;
            if (peer.avatar_id != no_entity_id && !apply_peer_avatar_state(peer.avatar_id, state))
                peer.deferred_avatar_state = state;
            if (peer.saw_peer_live && host_life_arbiter.state_of(peer.peer_id) != PlayerLifeState::respawning)
            {
                if (auto* rec = host_peer_db.find_for_peer(peer.peer_id, peer.nickname))
                {
                    if (state.mask & ai_pos)
                    {
                        rec->pos = state.pos;
                        rec->level_name = current_level_name_str();
                        sync_peer_record_avatar_vertices(*rec, peer.avatar_id);
                    }
                    if (state.mask & ai_yaw)
                        rec->yaw = state.body_yaw;
                    if (state.mask & ai_health)
                        rec->health = state.health;
                }
            }
            session.send_player_state(state, false, state.player_id);
        }
        else
        {
            auto& rp = remote_players[state.player_id];
            rp.player_id = state.player_id;
            if (rp.nickname.empty())
            {
                if (state.player_id == session.peer_id())
                {
                    rp.is_host = true;
                    rp.nickname = session.peer_nickname().empty()
                        ? std::string("Host") : std::string(session.peer_nickname());
                }
                else
                {
                    rp.nickname = "Guest";
                }
            }
            if (rp.avatar_id == no_entity_id)
            {
                const std::string_view avatar_comm = desired_avatar_community(state.player_id, rp.faction);
                rp.avatar_id = spawn_peer_avatar(state.pos, static_cast<std::uint32_t>(-1),
                                                 current_local_gvid(), "", rp.nickname, avatar_comm);
                rp.avatar_identity_dirty =
                    (rp.avatar_id != no_entity_id) &&
                    !sync_peer_avatar_identity(rp.avatar_id, state.player_id, rp.nickname, avatar_comm);
            }
            if (rp.avatar_id != no_entity_id && !apply_peer_avatar_state(rp.avatar_id, state))
                rp.deferred_state = state;
        }
    }

    if (session.is_host())
    {
        for (auto& [pid, peer] : host_peers)
        {
            if (peer.avatar_identity_dirty && peer.avatar_id != no_entity_id &&
                sync_peer_avatar_identity(peer.avatar_id, pid, peer.nickname,
                                          desired_avatar_community(pid, peer.faction)))
                peer.avatar_identity_dirty = false;
            if (peer.deferred_avatar_state && peer.avatar_id != no_entity_id &&
                apply_peer_avatar_state(peer.avatar_id, *peer.deferred_avatar_state))
                peer.deferred_avatar_state.reset();
        }
        for (const auto& action : session.take_player_actions())
        {
            const auto pid = action_player_id(action);
            auto it = host_peers.find(pid);
            if (it == host_peers.end())
                continue;
            auto& peer = it->second;
            if (const auto* eq = std::get_if<PlayerEquipped>(&action))
            {
                peer.last_equipped = *eq;
                if (peer_avatar_online(peer.avatar_id))
                    apply_peer_avatar_equipped(peer.avatar_id, *eq);
                session.send_player_equipped(*eq, pid);
            }
            else if (const auto* edge = std::get_if<WeaponStateEdge>(&action))
            {
                if (peer_avatar_online(peer.avatar_id))
                    apply_peer_avatar_weapon_state(peer.avatar_id, *edge);
                session.send_weapon_state_edge(*edge, pid);
            }
            else
            {
                peer.dead = true;
                if (peer_avatar_online(peer.avatar_id))
                    apply_peer_avatar_death(peer.avatar_id);
                session.send_player_died_for(pid, pid);
            }
        }
    }
    else
    {
        for (auto& [pid, rp] : remote_players)
        {
            if (rp.avatar_identity_dirty && rp.avatar_id != no_entity_id &&
                sync_peer_avatar_identity(rp.avatar_id, pid, rp.nickname,
                                          desired_avatar_community(pid, rp.faction)))
                rp.avatar_identity_dirty = false;
            if (rp.deferred_state && rp.avatar_id != no_entity_id &&
                apply_peer_avatar_state(rp.avatar_id, *rp.deferred_state))
                rp.deferred_state.reset();
        }
        for (const auto& action : session.take_player_actions())
        {
            const auto pid = action_player_id(action);
            if (pid == 0)
                continue;
            auto& rp = remote_players[pid];
            rp.player_id = pid;
            if (peer_avatar_online(rp.avatar_id))
            {
                for (const auto& queued : std::exchange(rp.deferred_actions, {}))
                    apply_remote_action(rp.avatar_id, queued);
                apply_remote_action(rp.avatar_id, action);
            }
            else
            {
                if (rp.deferred_actions.size() < 64)
                    rp.deferred_actions.push_back(action);
            }
        }
        for (auto& [pid, rp] : remote_players)
        {
            if (!rp.deferred_actions.empty() && peer_avatar_online(rp.avatar_id))
            {
                for (const auto& queued : std::exchange(rp.deferred_actions, {}))
                    apply_remote_action(rp.avatar_id, queued);
            }
        }
    }

    if (session.is_host())
    {
        if (any_host_peer_ready())
        {
            if (auto sync = sample_host_time_sync(false, Device.dwTimeGlobal))
                session.send_time_sync(*sync);
            weather_poll_accum_ms += current_time_delta_ms();
            if (weather_poll_accum_ms >= weather_poll_period_ms)
            {
                weather_poll_accum_ms %= weather_poll_period_ms;
                if (auto weather = sample_host_weather_sync(false))
                    session.send_weather_sync(*weather);
            }
            for (const auto& ev : session.take_peer_info_portion_events())
            {
                apply_remote_info_portion_event(ev.value);
                if (const auto* batch = std::get_if<InfoPortionBatch>(&ev.value))
                    session.send_info_portions(*batch, ev.peer_id);
                else if (const auto* disable = std::get_if<InfoPortionDisable>(&ev.value))
                    session.send_info_portion_disable(*disable, ev.peer_id);
            }
            for (const auto& ev : take_local_info_portion_events())
                send_info_portion_event(ev);
            for (const auto& ev : session.take_peer_interact_events())
            {
                apply_remote_interact(ev.value);
                session.send_interact(ev.value, ev.peer_id);
            }
            for (const auto& ev : session.take_peer_logic_sections())
            {
                apply_remote_logic_section(ev.value);
                session.send_logic_section(ev.value, ev.peer_id);
            }
            for (const auto& ev : session.take_peer_task_events())
            {
                apply_remote_task_event(ev.value, true);
                if (const auto* forced = std::get_if<ForcedTaskEvent>(&ev.value))
                    session.send_forced_task(*forced, ev.peer_id);
            }
            for (const auto& ev : take_local_interact_events())
                session.send_interact(ev);
            for (const auto& ev : take_local_logic_sections())
                session.send_logic_section(ev);
            for (const auto& ev : take_local_task_events())
                send_task_sync_event(ev);
        }
        std::vector<std::uint16_t> live_avatars;
        live_avatars.reserve(host_peers.size());
        for (const auto& [pid, peer] : host_peers)
            if (peer.saw_peer_live && peer.avatar_id != no_entity_id)
                live_avatars.push_back(peer.avatar_id);
        refresh_guest_switch_view(live_avatars);
        if (any_host_peer_live())
        {
            if (auto key = world_mdata_rotator.next_due_key(Device.dwTimeGlobal))
            {
                if (auto blob = encode_host_world_mdata_key(*key))
                {
                    if (auto entry = world_mdata_rotator.commit_if_changed(*key, std::move(*blob)))
                        session.send_world_mdata(*entry);
                }
            }
            const std::uint32_t creature_dt_ms = current_time_delta_ms();
            creature_state_accum_ms += creature_dt_ms;
            if (creature_state_accum_ms >= creature_state_period_ms)
            {
                creature_state_accum_ms %= creature_state_period_ms;
                for (const auto& bulk : sample_host_creature_states(creature_state_seq, Device.dwTimeGlobal))
                    session.send_creature_state_bulk(bulk);
            }
            creature_weapon_accum_ms += creature_dt_ms;
            if (creature_weapon_accum_ms >= creature_weapon_period_ms)
            {
                creature_weapon_accum_ms %= creature_weapon_period_ms;
                for (const auto& change : sample_host_creature_weapons())
                    session.send_creature_weapon_change(change);
            }
            for (const auto& hit : session.take_peer_npc_hits_from())
            {
                std::uint16_t av_id = no_entity_id;
                if (const auto it = host_peers.find(hit.peer_id); it != host_peers.end())
                    av_id = it->second.avatar_id;
                if (auto echo = apply_host_peer_npc_hit(hit.value, av_id))
                    session.send_peer_npc_hit_echo(*echo);
            }
            for (auto& [pid, peer] : host_peers)
            {
                for (const auto& hit : std::exchange(peer.pending_avatar_hits, {}))
                    session.send_npc_hit_peer_to(pid, hit);
            }
            for (const auto& prog : session.take_peer_progresses())
            {
                if (const auto it = host_peers.find(prog.peer_id); it != host_peers.end())
                    if (auto* rec = host_peer_db.find_for_peer(prog.peer_id, it->second.nickname))
                    {
                        auto merged_rewards = std::move(rec->progress.claimed_rewards);
                        merge_claimed_rewards(merged_rewards, prog.value.claimed_rewards);
                        rec->progress = prog.value;
                        rec->progress.claimed_rewards = std::move(merged_rewards);
                    }
            }
            for (auto& inv : session.take_player_inventories())
            {
                if (host_life_arbiter.state_of(inv.peer_id) == PlayerLifeState::respawning)
                    continue;
                if (const auto it = host_peers.find(inv.peer_id); it != host_peers.end())
                {
                    if (auto* rec = host_peer_db.find_for_peer(inv.peer_id, it->second.nickname))
                    {
                        if (!inv.value.faction.empty())
                            rec->faction = inv.value.faction;
                        if (!inv.value.visual.empty())
                            rec->visual = inv.value.visual;
                        rec->active_slot = inv.value.active_slot;
                        rec->items = std::move(inv.value.items);
                    }
                }
            }
            // Drain the first inventory/progress snapshots before writing the host save.
            const auto save_now = std::chrono::steady_clock::now();
            if (Actor()->g_Alive() && !host_world_load_pending && new_character_save.take_due(save_now))
            {
                Msg("[xrRazom] HOST: Autosaving new guest character");
                Console->Execute((std::string("save ") + Core.UserName + " - autosave").c_str());
            }
            for (const auto& entry : session.take_peer_name_changes())
            {
                const auto& change = entry.value;
                if (change.kind != NameChangeKind::request)
                    continue;
                auto it = host_peers.find(entry.peer_id);
                if (it == host_peers.end())
                    continue;
                const auto old_nick = it->second.nickname;
                const std::string new_key = normalize_peer_key(change.name);
                bool collision = false;
                for (const auto& [other_id, other_peer] : host_peers)
                {
                    if (other_id != entry.peer_id && !new_key.empty() &&
                        normalize_peer_key(other_peer.nickname) == new_key)
                    {
                        collision = true;
                        break;
                    }
                }
                if (collision)
                {
                    session.send_player_name_change_to(entry.peer_id, {NameChangeKind::reject, "Nickname already in use"});
                    continue;
                }
                const auto res = host_peer_db.rename_by_id(entry.peer_id, old_nick, change.name, session.local_nickname());
                if (res)
                {
                    session.set_peer_nickname(entry.peer_id, change.name);
                    it->second.nickname = change.name;
                    if (it->second.avatar_id != no_entity_id &&
                        !apply_peer_avatar_name(it->second.avatar_id, change.name))
                        it->second.avatar_identity_dirty = true;
                    session.send_player_name_change_to(entry.peer_id, {NameChangeKind::notify, change.name});
                    broadcast_player_roster();
                    Msg("[xrRazom] HOST: Renamed peer '%s' -> '%s'", old_nick.c_str(), change.name.c_str());
                }
                else
                {
                    session.send_player_name_change_to(entry.peer_id, {NameChangeKind::reject, res.error()});
                }
            }
            if (auto save_req = session.take_peer_quicksave_request(); save_req && xrr_allow_save_load() &&
                !(new_character_save.covers_autosave(save_now) &&
                  stricmp(save_req->save_name.c_str(), (std::string(Core.UserName) + " - autosave").c_str()) == 0))
            {
                Msg("[xrRazom] HOST: Executing guest save request '%s'", save_req->save_name.c_str());
                if (save_req->save_name.empty())
                    Console->Execute("save");
                else
                    Console->Execute(("save " + save_req->save_name).c_str());
            }
            if (auto load_req = session.take_peer_load_last_save_request(); load_req && xrr_allow_save_load())
            {
                Msg("[xrRazom] HOST: Executing guest load request '%s'", load_req->save_name.c_str());
                if (load_req->save_name.empty())
                    Console->Execute("load_last_save");
                else
                    Console->Execute(("load " + load_req->save_name).c_str());
            }
            if (auto lvl_req = session.take_peer_level_request(); lvl_req && xrr_allow_level_change())
            {
                if (send_host_change_level_packet(*lvl_req))
                    Msg("[xrRazom] HOST: Executing guest level change request gvid=%u lvid=%u",
                        lvl_req->gvid, lvl_req->lvid);
            }
        }
    }
    else
    {
        if (auto sync = session.take_time_sync())
            apply_peer_time_sync(*sync);
        if (auto weather = session.take_weather_sync())
            apply_peer_weather_sync(*weather);
        for (const auto& ev : session.take_info_portion_events())
            apply_remote_info_portion_event(ev);
        if (peer_live_sent)
        {
            for (const auto& ev : take_local_info_portion_events())
                send_info_portion_event(ev);
        }
        for (const auto& ev : session.take_interact_events())
            apply_remote_interact(ev);
        if (peer_live_sent && g_pGameLevel)
        {
            for (const auto& ev : session.take_logic_sections())
                apply_remote_logic_section(ev);
            for (const auto& ev : session.take_task_events())
                apply_remote_task_event(ev, false);
        }
        if (peer_live_sent)
        {
            for (const auto& ev : take_local_interact_events())
                session.send_interact(ev);
            for (const auto& ev : take_local_logic_sections())
                session.send_logic_section(ev);
            for (const auto& ev : take_local_task_events())
                if (const auto* forced = std::get_if<ForcedTaskEvent>(&ev))
                    session.send_forced_task(*forced);
        }
        while (auto entry = session.take_world_mdata())
            apply_peer_world_mdata_key(entry->key, entry->blob);
        for (const auto& bulk : session.take_creature_state_bulks())
            apply_peer_creature_state_bulk(bulk);
        for (const auto& change : session.take_creature_weapon_changes())
            apply_peer_creature_weapon_change(change);
        for (const auto& echo : session.take_peer_npc_hit_echoes())
            apply_peer_npc_hit_echo(echo);
        std::uint16_t host_avatar_id = no_entity_id;
        if (const auto it = remote_players.find(session.peer_id()); it != remote_players.end())
            host_avatar_id = it->second.avatar_id;
        for (const auto& hit : session.take_npc_hit_peers())
            apply_peer_actor_hit(hit, host_avatar_id);
        if (peer_live_sent)
        {
            for (const auto& hit : take_pending_peer_npc_hits())
                session.send_peer_npc_hit(hit);
            for (const auto& change : session.take_player_name_changes())
            {
                if (change.kind == NameChangeKind::notify)
                {
                    persist_local_nickname(change.name);
                    Msg("[xrRazom] GUEST: Nickname changed to '%s'", change.name.c_str());
                }
                else if (change.kind == NameChangeKind::reject)
                {
                    Msg("![xrRazom] GUEST: Nickname change rejected: %s", change.name.c_str());
                }
            }
            if (auto saved = session.take_host_game_saved())
            {
                last_host_saved_name = saved->save_name;
                Msg("[xrRazom] GUEST: Host saved game '%s'", saved->save_name.c_str());
                show_guest_game_saved_notification(saved->save_name);
            }
            const bool forced_inv = session.take_request_inventory();
            peer_persist_accum_ms += current_time_delta_ms();
            if (forced_inv || peer_persist_accum_ms >= peer_persist_period_ms)
            {
                peer_persist_accum_ms = 0;
                if (auto prog = capture_guest_progress_with_rewards())
                {
                    if (forced_inv || last_sent_progress != prog)
                    {
                        if (session.send_peer_progress(*prog))
                            last_sent_progress = *prog;
                    }
                }
                if (auto inv = capture_local_peer_inventory())
                {
                    if (forced_inv || last_sent_inventory != inv)
                    {
                        if (session.send_player_inventory(*inv))
                            last_sent_inventory = std::move(*inv);
                    }
                }
            }
        }
        tick_creature_mirror_interpolation(current_time_delta_ms());
    }

    if (player_sync_active())
    {
        if (local_actor_dead())
        {
            if (!local_death_sent && session.send_player_died())
                local_death_sent = true;
            return;
        }
        local_death_sent = false;
        if (local_life_state == PlayerLifeState::respawning)
            return;

        const std::uint32_t dt_ms = current_time_delta_ms();
        send_accum_ms += dt_ms;
        if (send_accum_ms >= player_state_period_ms)
        {
            send_accum_ms %= player_state_period_ms;
            if (auto sample = sample_local_player_state(session.local_player_id(), ++local_state_seq, false))
                session.send_player_state(*sample, false);
        }

        equipped_accum_ms += dt_ms;
        if (equipped_accum_ms >= equipped_poll_period_ms)
        {
            equipped_accum_ms %= equipped_poll_period_ms;
            if (auto eq = sample_local_player_equipped(session.local_player_id()))
                send_equipped_if_changed(std::move(*eq));
        }
    }
}

u16 draw_leased_id()
{
    // Guest-local spawns during the world build (level-load scripts) must also use host leases:
    // host creature IDs are absent from WORLD_ROWS and look free to the local generator.
    if (session.is_host() || session.state() != LanSession::State::connected || !(peer_world_built || peer_boot_active))
        return no_entity_id;
    const auto result = peer_leases.draw(current_device_frame());
    if (!result.id && !std::exchange(lease_exhausted_warned, true))
        Msg("![xrRazom] Guest ID lease pool exhausted; falling back to the local ID generator (may collide with host IDs)");
    if (result.refill_wanted > 0)
        session.send_lease_refill(result.refill_wanted);
    return result.id.value_or(no_entity_id);
}

void on_level_unload()
{
    new_character_save.reset();
    reset_avatar_state();
    reset_level_life_state();
    host_world_tracking_active = false;
    host_env_sync_active = false;
    host_world_sync_active = false;
    reset_creature_sync();
    creature_destroy_deadline.reset();
    reset_fixture_sync();
    fixture_destroy_deadline.reset();
    reset_item_sync();
    host_trade_ledger.clear();
    host_money_ledger.clear();
    guest_debit_ledger.clear();
    guest_credit_ledger.clear();
    guest_pending_sells.clear();
    item_destroy_deadline.reset();
    item_intent_retry_deadline.reset();
    reset_env_sync();
    weather_poll_accum_ms = 0;
    reset_world_sync();
    reset_npc_behavior_state();
    clear_stage7_ping_spots();
    clear_stage7_focus_spots();
    stage7_pings.on_level_change();
    stage7_last_sent_focus.reset();
    stage7_ping_arrows_dirty = false;
    stage7_focus_dirty = false;
    reset_stage8_level_state();
    release_host_leases(host_leases);
    clear_peer_lease_pool(peer_leases);
    world_mdata_rotator.reset();
    creature_state_accum_ms = 0;
    creature_weapon_accum_ms = 0;
    creature_state_seq = 0;
    lease_exhausted_warned = false;
    clear_sleeping_peer_id_tracking();
}

void on_host_change_level(u16 dest_gvid, u32 dest_lvid, const Fvector& dest_pos, float dest_yaw)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    const std::string dest_level = lookup_level_name_for_gvid(dest_gvid);
    if (!dest_level.empty())
    {
        host_last_level_entry = LevelEntryPoint{
            .valid = true,
            .level_name = dest_level,
            .lvid = dest_lvid,
            .gvid = dest_gvid,
            .pos = {dest_pos.x, dest_pos.y, dest_pos.z},
            .yaw = dest_yaw,
        };
        save_last_level_entry_to_mdata();
    }
    const auto snaps = session.connected_peers();
    for (const auto& snap : snaps)
    {
        if (auto* rec = host_peer_db.find_for_peer(snap.peer_id, snap.nickname))
        {
            if (!dest_level.empty())
                rec->level_name = dest_level;
            rec->gvid = dest_gvid;
            rec->lvid = dest_lvid;
            rec->pos = {dest_pos.x, dest_pos.y, dest_pos.z};
            rec->yaw = dest_yaw;
        }
    }
    host_preserving_session = true;
    host_world_load_pending = true;
    if (!snaps.empty())
    {
        host_transition_barrier_active = true;
        host_transition_barrier_deadline = std::chrono::steady_clock::now() + transition_barrier_timeout;
        suppress_keypress_for_transition = true;
        for (auto& [_, peer] : host_peers)
        {
            peer.saw_peer_live = false;
            peer.saw_client_ready = false;
            peer.join_sent = false;
        }
    }
    on_level_unload();
    for (const auto& snap : snaps)
        session.set_returning_peer(snap.peer_id, host_peer_db.find_for_peer(snap.peer_id, snap.nickname) != nullptr);
    session.send_session_reset(SessionResetKind::level_transition);
    Msg("[xrRazom] HOST: Transitioning to %s, SESSION_RESET sent",
        dest_level.empty() ? "?" : dest_level.c_str());
}

void on_host_load_game()
{
    if (!session.is_host() || host_preserving_session)
        return;
    host_preserving_session = true;
    host_world_load_pending = true;
    if (!session.connected_peers().empty())
    {
        host_transition_barrier_active = true;
        host_transition_barrier_deadline = std::chrono::steady_clock::now() + transition_barrier_timeout;
        suppress_keypress_for_transition = true;
        for (auto& [_, peer] : host_peers)
        {
            peer.saw_peer_live = false;
            peer.saw_client_ready = false;
            peer.join_sent = false;
        }
    }
    on_level_unload();
    session.send_session_reset(SessionResetKind::save_load);
    Msg("[xrRazom] HOST: Loading save, SESSION_RESET sent");
}

void on_host_quick_load_begin()
{
    if (!session.is_host() || host_preserving_session)
        return;
    host_preserving_session = true;
    host_world_load_pending = true;
    if (!session.connected_peers().empty())
    {
        host_transition_barrier_active = true;
        host_transition_barrier_deadline = std::chrono::steady_clock::now() + transition_barrier_timeout;
        suppress_keypress_for_transition = true;
        for (auto& [_, peer] : host_peers)
        {
            peer.saw_peer_live = false;
            peer.saw_client_ready = false;
            peer.join_sent = false;
        }
    }
    on_level_unload();
    session.send_session_reset(SessionResetKind::save_load);
    Msg("[xrRazom] HOST: Quick-loading save, SESSION_RESET sent");
}

bool request_guest_level_change(u16 dest_gvid, u32 dest_lvid, const Fvector& dest_pos, const Fvector& dest_angles)
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
        return false;
    if (!session.rules().allow_level_change)
        return show_guest_rule_denied("ui_xrr_level_denied");
    PeerLevelRequest req{
        .gvid = dest_gvid,
        .lvid = dest_lvid,
        .x = dest_pos.x,
        .y = dest_pos.y,
        .z = dest_pos.z,
        .yaw = dest_angles.y,
    };
    const bool ok = session.send_peer_level_request(req);
    if (ok)
        Msg("[xrRazom] GUEST: Sent PEER_LEVEL_REQUEST gvid=%u lvid=%u", req.gvid, req.lvid);
    return ok;
}

bool request_guest_save(const char* save_name)
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
        return false;
    if (!session.rules().allow_save_load)
        return show_guest_rule_denied("ui_xrr_save_denied");
    if (auto prog = capture_guest_progress_with_rewards())
    {
        if (session.send_peer_progress(*prog))
            last_sent_progress = *prog;
    }
    if (auto inv = capture_local_peer_inventory())
    {
        if (session.send_player_inventory(*inv))
            last_sent_inventory = std::move(*inv);
    }
    std::string name = save_name ? save_name : "";
    const bool ok = session.send_peer_quicksave_request({name});
    if (ok)
        Msg("[xrRazom] GUEST: Sent PEER_QUICKSAVE_REQUEST '%s'", name.c_str());
    else
        Msg("![xrRazom] GUEST: Invalid or rejected save request '%s'", name.c_str());
    return ok;
}

bool request_guest_load_last_save(const char* save_name)
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
        return false;
    if (!session.rules().allow_save_load)
        return show_guest_rule_denied("ui_xrr_save_denied");
    std::string name = save_name ? save_name : "";
    const bool ok = session.send_peer_load_last_save_request({name});
    if (ok)
        Msg("[xrRazom] GUEST: Sent PEER_LOAD_LAST_SAVE_REQUEST '%s'", name.c_str());
    else
        Msg("![xrRazom] GUEST: Invalid or rejected load request '%s'", name.c_str());
    return ok;
}

void on_alife_before_save()
{
    if (is_lan_guest())
        return;
    if (host_peer_db.empty() && session.state() != LanSession::State::connected)
        return;
    if (host_peer_db.world_uid() == 0)
    {
        std::uint64_t uid = get_mdata_world_uid();
        if (!uid)
            uid = generate_world_uid();
        host_peer_db.set_world_uid(uid);
    }
    set_mdata_world_uid(host_peer_db.world_uid());
    if (const std::uint32_t crc = current_content_world_crc())
        host_peer_db.set_world_crc(crc);
}

void on_alife_after_save(const char* scop_path)
{
    if (is_lan_guest() || !scop_path || !*scop_path || host_peer_db.empty())
        return;
    if (host_peer_db.world_uid() == 0)
    {
        std::uint64_t uid = get_mdata_world_uid();
        if (!uid)
            uid = generate_world_uid();
        host_peer_db.set_world_uid(uid);
    }
    if (host_peer_db.world_crc() == 0)
        host_peer_db.set_world_crc(current_content_world_crc());
    save_peer_db_file(host_peer_db, scop_path);
    if (session.is_host() && session.state() == LanSession::State::connected &&
        (any_host_peer_live() || host_preserving_session))
    {
        std::string_view stem(scop_path);
        if (const auto slash = stem.find_last_of("/\\"); slash != std::string_view::npos)
            stem.remove_prefix(slash + 1);
        if (stem.size() > 5 && stem.substr(stem.size() - 5) == ".scop")
            stem.remove_suffix(5);
        if (!stem.empty())
            session.send_host_game_saved({std::string(stem)});
    }
}

void on_alife_ids_restored(const char* scop_path, xrServer& server)
{
    if (is_lan_guest())
        return;
    // The old level can still be active when the transition request is handled.
    host_world_load_pending = false;
    host_preserving_session = false;
    new_character_save.reset();
    host_peer_db.clear();
    clear_sleeping_peer_id_tracking();
    if (!scop_path || !*scop_path)
        return;
    const std::uint64_t uid = get_mdata_world_uid();
    const std::uint32_t world_crc = current_content_world_crc();
    if (auto loaded = load_peer_db_file(scop_path, uid, world_crc))
    {
        host_peer_db = std::move(*loaded);
        seed_host_task_runs_from_db(host_peer_db);
        reserve_sleeping_peer_ids(server, host_peer_db);
    }
    if (session.is_host() && session.state() == LanSession::State::connected)
    {
        for (const auto& snap : session.connected_peers())
        {
            const bool has_rec = host_peer_db.find_for_peer(snap.peer_id, snap.nickname) != nullptr;
            session.set_returning_peer(snap.peer_id, has_rec);
            Msg("[xrRazom] HOST: Save restored with connected peer '%s' (returning=%d)",
                snap.nickname.c_str(), int(has_rec));
        }
    }
}

void on_alife_new_game()
{
    host_world_load_pending = false;
    host_preserving_session = false;
    new_character_save.reset();
    host_peer_db.clear();
    clear_sleeping_peer_id_tracking();
}

bool is_peer_session_for_marks()
{
    return is_lan_guest();
}

bool forward_map_mark_edit(std::uint32_t id, const char* level, float x, float y, float z,
                           std::uint8_t icon, const char* text, std::uint32_t argb, bool remove)
{
    if (!is_lan_guest() || !peer_live_sent || session.state() != LanSession::State::connected)
        return false;
    MapMarkEvent ev;
    ev.op = remove ? MapMarkOp::remove : MapMarkOp::upsert;
    ev.mark.id = id;
    ev.mark.level = level ? level : "";
    ev.mark.pos = {x, y, z};
    ev.mark.icon = icon;
    ev.mark.text = text ? text : "";
    ev.mark.owner = 0;
    ev.mark.argb = argb;
    return session.send_map_mark(ev);
}

void on_map_mark_applied_local(std::uint32_t id, const char* level, float x, float y, float z,
                               std::uint8_t icon, const char* text, std::uint64_t owner,
                               std::uint32_t argb, bool remove)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    MapMarkEvent ev;
    ev.op = remove ? MapMarkOp::remove : MapMarkOp::upsert;
    ev.mark = {id, level ? level : "", {x, y, z}, icon, text ? text : "", owner, argb};
    if (remove)
        stage7_map_marks.remove(id);
    else
        stage7_map_marks.put_authoritative(ev.mark);
    session.send_map_mark(ev);
}

void on_lua_map_spot_added(std::uint16_t id, const char* spot_type, const char* hint, bool serializable)
{
    (void)serializable;
    if (applying_remote_map_spot || !spot_type || !spot_type[0] || !valid_stage7_entity_id(id))
        return;
    if (session.state() != LanSession::State::connected)
        return;
    const auto fam = classify_map_spot_family(spot_type);
    std::string sec;
    if (ai().get_alife())
        if (const auto* se = ai().alife().objects().object(id, true))
            sec = se->s_name.c_str() ? se->s_name.c_str() : "";
    MapSpotDelta d{MapSpotDeltaOp::add, fam, id, spot_type, hint ? hint : "", std::move(sec)};
    stage7_map_spots.apply_delta(d);
    if (session.is_host())
        session.send_map_spot_delta(d);
}

void on_lua_map_spot_removed(std::uint16_t id, const char* spot_type)
{
    if (applying_remote_map_spot || !spot_type || !spot_type[0] || !valid_stage7_entity_id(id))
        return;
    if (session.state() != LanSession::State::connected)
        return;
    const auto fam = classify_map_spot_family(spot_type);
    MapSpotDelta d{MapSpotDeltaOp::remove, fam, id, spot_type, {}, {}};
    stage7_map_spots.apply_delta(d);
    if (session.is_host() || (peer_live_sent && fam == MapSpotFamily::stash))
        session.send_map_spot_delta(d);
}

void on_lua_map_spot_hint_changed(std::uint16_t id, const char* spot_type, const char* hint)
{
    if (applying_remote_map_spot || !spot_type || !spot_type[0] || !valid_stage7_entity_id(id))
        return;
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    const auto fam = classify_map_spot_family(spot_type);
    MapSpotDelta d{MapSpotDeltaOp::change_hint, fam, id, spot_type, hint ? hint : "", {}};
    stage7_map_spots.apply_delta(d);
    session.send_map_spot_delta(d);
}

void on_lua_map_all_spots_removed(std::uint16_t id)
{
    if (applying_remote_map_spot || !valid_stage7_entity_id(id))
        return;
    if (session.state() != LanSession::State::connected)
        return;
    stage7_map_spots.remove_all_for_entity(id);
}

void register_remote_task_target(std::uint16_t id, std::uint16_t gvid, float x, float y, float z)
{
    if (id == no_entity_id || gvid == no_entity_id ||
        !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
        return;
    remote_task_targets[id] = RemoteTaskTarget{gvid, x, y, z};
}

void clear_remote_task_targets()
{
    remote_task_targets.clear();
}

bool lookup_remote_map_location(std::uint16_t id, std::uint16_t& out_gvid, float& out_x, float& out_y, float& out_z)
{
    if (id == no_entity_id)
        return false;
    if (const auto it = remote_task_targets.find(id); it != remote_task_targets.end())
    {
        out_gvid = it->second.gvid;
        out_x = it->second.x;
        out_y = it->second.y;
        out_z = it->second.z;
        return true;
    }
    if (const SquadEntry* sq = stage7_squads.find(id); sq && sq->gvid != no_entity_id)
    {
        out_gvid = sq->gvid;
        out_x = sq->pos.x;
        out_y = sq->pos.y;
        out_z = sq->pos.z;
        return true;
    }
    return false;
}

// Stage 8 bridge implementations (xrr_bridge_physics.h).
bool send_peer_destroyable_hit(std::uint16_t target_id, const SHit& hit)
{
    if (!is_lan_guest())
        return false;
    if (!g_pGameLevel || session.state() != LanSession::State::connected)
        return true;
    CObject* local_actor = Level().CurrentEntity();
    if (!local_actor || hit.who != local_actor)
        return true;
    PeerDestroyableHit h;
    h.sender_id = session.local_player_id();
    h.target_id = target_id;
    h.bone_id = static_cast<u16>(hit.boneID);
    h.hit_type = static_cast<u16>(hit.hit_type);
    h.power = hit.power;
    h.impulse = hit.impulse;
    h.dir = {hit.dir.x, hit.dir.y, hit.dir.z};
    h.pos_in_bone = {hit.p_in_bone_space.x, hit.p_in_bone_space.y, hit.p_in_bone_space.z};
    h.armor_piercing = hit.armor_piercing;
    h.aim_bullet = hit.aim_bullet;
    session.send_peer_destroyable_hit(h);
    return true;
}

void on_destroyable_destroyed(std::uint16_t object_id, const Fvector& hit_dir)
{
    if (!session.is_host() || is_lan_guest())
        return;
    stage8_destroyed.mark_destroyed(object_id);
    if (session.state() == LanSession::State::connected)
        session.send_destroyable_destroy({object_id, {hit_dir.x, hit_dir.y, hit_dir.z}});
}

void on_explosive_exploded(std::uint16_t object_id, std::uint16_t initiator_id,
                           const Fvector& pos, const Fvector& normal)
{
    if (!session.is_host() || is_lan_guest())
        return;
    CObject* obj = g_pGameLevel ? Level().Objects.net_Find(object_id) : nullptr;
    if (!obj || !is_explosive_item(obj))
        return;
    if (!stage8_destroyed.mark_exploded(object_id))
        return;
    if (session.state() == LanSession::State::connected)
    {
        stage8_mark_phys_explosion_area(pos, 10.f);
        session.send_explosive_explode({object_id, initiator_id, {pos.x, pos.y, pos.z},
                                        {normal.x, normal.y, normal.z}});
    }
}

bool is_peer_explosion()
{
    return stage8_peer_explosion_active;
}

void on_phys_impulse(std::uint16_t target_id, const Fvector& hit_pos,
                     const Fvector& dir, float impulse, std::uint16_t bone_id)
{
    if (session.state() != LanSession::State::connected || impulse < 0.01f)
        return;
    PhysImpulseEvent ev{target_id, {hit_pos.x, hit_pos.y, hit_pos.z},
                        {dir.x, dir.y, dir.z}, impulse, bone_id};
    if (session.is_host())
        stage8_mark_phys_interesting(target_id);
    session.send_phys_impulse(ev);
}

bool is_peer_kinematic_prop(std::uint16_t id)
{
    return is_lan_guest() && stage8_phys_kin.is_kinematic(id);
}

bool corpse_drag_capture(CPhysicsShellHolder* obj, std::uint16_t element)
{
    if (!is_lan_guest() || !obj || session.state() != LanSession::State::connected)
        return false;
    const u16 corpse_id = static_cast<u16>(obj->ID());
    if (!is_creature_mirror(corpse_id))
        return false;
    if (!session.send_corpse_drag({session.local_player_id(), corpse_id, true, element}))
        return false;
    stage8_peer_drag_corpse_id = corpse_id;
    return true;
}

bool corpse_drag_release()
{
    if (!is_lan_guest() || session.state() != LanSession::State::connected)
        return false;
    if (stage8_peer_drag_corpse_id == no_entity_id)
        return false;
    stage8_peer_drag_corpse_id = no_entity_id;
    return session.send_corpse_drag({session.local_player_id(), no_entity_id, false, 0});
}

void stage8_try_spawn_world_object(const WorldObjectSpawn& sp)
{
    if (!ai().get_alife())
        return;
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (const auto* existing = std::as_const(*alife).objects().object(sp.id, true))
    {
        if (WorldObjectTracker::section_matches(existing->s_name.c_str() ? existing->s_name.c_str() : "", sp.section))
            return;
    }
    const auto claim = claim_mirror_id(std::as_const(*alife), peer_leases, sp.id);
    if (claim == MirrorClaim::pending_destroy)
    {
        stage8_world_objects.park_spawn(sp);
        return;
    }
    if (claim == MirrorClaim::conflict)
        return;
    const bool split_copy = sp.source_id != no_entity_id;
    if (split_copy && g_pGameLevel)
    {
        auto* src = smart_cast<CPHSkeleton*>(Level().Objects.net_Find(sp.source_id));
        if (!src || sp.split_bone == no_entity_id || !src->xrr_split_at(sp.split_bone))
            return;
    }
    Fvector pos = Fvector().set(sp.pos.x, sp.pos.y, sp.pos.z);
    CSE_Abstract* se = F_entity_Create(sp.section.c_str());
    if (!se)
        return;
    se->ID = sp.id;
    se->o_Position = pos;
    if (!sp.visual.empty())
        if (auto* vis = smart_cast<CSE_Visual*>(se))
            vis->set_visual(sp.visual.c_str());
    if (auto* phs = smart_cast<CSE_PHSkeleton*>(se))
    {
        phs->_flags.set(CSE_PHSkeleton::flNotSave, TRUE);
        if (split_copy)
        {
            phs->_flags.set(CSE_PHSkeleton::flSpawnCopy, TRUE);
            phs->source_id = sp.source_id;
        }
    }
    if (auto* ao = smart_cast<CSE_ALifeObject*>(se))
        ao->m_flags.set(CSE_ALifeObject::flCanSave, FALSE);
    if (auto* dyn = smart_cast<CSE_ALifeDynamicObject*>(se))
    {
        dyn->m_tNodeID = sp.lvid;
        dyn->m_tGraphID = sp.gvid;
        alife->register_object(dyn, true);
        if (!split_copy)
        {
            Fquaternion q;
            q.set(sp.quat.x, sp.quat.y, sp.quat.z, sp.quat.w);
            stage8_pending_fixups.push_back({sp.id, pos, q, Device.dwFrame});
        }
    }
    else
    {
        F_entity_Destroy(se);
    }
}

void on_world_object_online(CSE_ALifeDynamicObject& object)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    if (!stage8_is_world_object_se(&object) || is_world_fixture(object))
        return;
    stage8_broadcast_world_object_spawn(&object);
}

void on_world_object_offline(CSE_ALifeDynamicObject& object)
{
    if (!session.is_host() || session.state() != LanSession::State::connected || !g_pGameLevel)
        return;
    stage8_phys_tracked.erase(object.ID);
    if (!stage8_is_world_object_se(&object) || is_world_fixture(object))
        return;
    if (object.s_name.c_str() && object.s_name.c_str()[0])
        session.send_world_object_remove({object.ID, object.s_name.c_str()});
}

void on_world_object_released(CSE_Abstract& object)
{
    stage8_phys_tracked.erase(object.ID);
    stage8_phys_kin.erase(object.ID);
    stage8_corpse_drags.on_corpse_removed(object.ID);
    stage8_corpse_ids_known.erase(object.ID);
    stage8_corpse_tracked.erase(object.ID);
    if (!session.is_host() || session.state() != LanSession::State::connected || !g_pGameLevel)
        return;
    if (!object.s_name.c_str() || !object.s_name.c_str()[0])
        return;
    if (stage8_is_world_object_se(&object))
        session.send_world_object_remove({object.ID, object.s_name.c_str()});
    else if (!smart_cast<CSE_ALifeCreatureAbstract*>(&object) &&
             object.m_tSpawnID != ALife::_SPAWN_ID(-1))
        session.send_static_released({{{object.ID, object.s_name.c_str()}}});
}

void on_alife_entity_spawned_id(std::uint16_t id)
{
    stage8_destroyed.prune(id);
}

void on_corpse_died(std::uint16_t id)
{
    if (session.is_host() && valid_stage8_entity_id(id))
        stage8_corpse_ids_known.insert(id);
}
}
