#include "../../StdAfx.h"
#include "xrr_player_engine.h"
#include "xrr_peer_avatar.h"

#include "../../Actor.h"
#include "../../ActorCondition.h"
#include "../../Inventory.h"
#include "../../InventoryOwner.h"
#include "../../Level.h"
#include "../../Weapon.h"
#include "../../ai_object_location.h"
#include "../../ai_space.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../../alife_switch_manager.h"
#include "xrServerEntities/character_info.h"
#include "../../game_graph.h"
#include "../../holder_custom.h"
#include "../../level_graph.h"
#include "../../xrServer.h"
#include "xrEngine/CameraBase.h"
#include "xrPhysics/IPHWorld.h"
#include "xrServerEntities/PHSynchronize.h"
#include "xrServerEntities/xrMessages.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

#include <cmath>
#include <string>

namespace xrr
{
namespace
{
constexpr std::uint16_t invalid_entity_id = 0xffff;
constexpr float overlap_dist = 1.5f;
constexpr float offset_dist = 2.0f;
constexpr float probe_lift = 1.0f;

Fvector find_free_spawn_pos(const Fvector& wanted, u32& lvid)
{
    const CLevelGraph& lg = ai().level_graph();
    if (lvid == u32(-1) || !lg.valid_vertex_id(lvid))
        lvid = lg.vertex_id(Fvector().set(wanted.x, wanted.y + probe_lift, wanted.z));

    CObject* actor = Level().CurrentEntity();
    if (!actor || !lg.valid_vertex_id(lvid))
        return wanted;

    const Fvector& actor_pos = actor->Position();
    if (wanted.distance_to_sqr(actor_pos) > overlap_dist * overlap_dist)
        return wanted;

    const u32 start = lvid;
    Fvector best = wanted;
    float best_dist_sq = 0.f;
    for (int i = 0; i < 8; ++i)
    {
        const float angle = float(i) * (PI_MUL_2 / 8.f);
        Fvector candidate;
        candidate.x = wanted.x + offset_dist * std::cos(angle);
        candidate.y = wanted.y;
        candidate.z = wanted.z + offset_dist * std::sin(angle);

        const u32 vertex = lg.vertex_id(Fvector().set(candidate.x, candidate.y + probe_lift, candidate.z));
        if (!lg.valid_vertex_id(vertex) || !lg.check_vertex_in_direction(start, wanted, vertex))
            continue;
        const float dist_sq = candidate.distance_to_sqr(actor_pos);
        if (dist_sq > best_dist_sq)
        {
            best = candidate;
            best.y = EPS_L + lg.vertex_plane_y(vertex, candidate.x, candidate.z);
            best_dist_sq = dist_sq;
            lvid = vertex;
        }
    }
    return best;
}

std::uint8_t derive_flags(CActor* actor)
{
    std::uint8_t flags = 0;
    const u32 mstate = actor->MovingState();
    if (mstate & mcCrouch)
        flags |= flag_crouch;
    if (actor->is_safemode())
        flags |= flag_safe;
    if (CWeapon* weapon = smart_cast<CWeapon*>(actor->inventory().ActiveItem()))
    {
        if (weapon->strapped_mode())
            flags |= flag_strapped;
        if (weapon->IsZoomed())
            flags |= flag_aim;
        if (weapon->GetState() == CWeapon::eFire)
            flags |= flag_firing;
        if (weapon->GetState() == CWeapon::eReload)
            flags |= flag_reload;
    }
    return flags;
}
} // namespace

bool local_actor_ready()
{
    return g_pGameLevel && Actor() && !Actor()->getDestroy() && ai().get_alife();
}

std::uint32_t current_time_delta_ms()
{
    return Device.dwTimeDelta;
}

std::uint32_t current_local_gvid()
{
    if (!local_actor_ready())
        return 0;
    return static_cast<std::uint32_t>(Actor()->ai_location().game_vertex_id());
}

std::optional<ClientReady> build_local_client_ready(std::uint64_t player_id, std::string_view fallback_faction)
{
    if (!local_actor_ready() || !player_id)
        return std::nullopt;

    CActor* actor = Actor();
    ClientReady ready;
    ready.player_id = player_id;
    ready.visual = actor->cNameVisual().c_str() ? actor->cNameVisual().c_str() : "";
    ready.faction = std::string(fallback_faction);
    if (auto* owner = smart_cast<CInventoryOwner*>(actor))
    {
        if (const char* comm = *owner->CharacterInfo().Community().id(); comm && comm[0])
            ready.faction = comm;
        ready.reputation = owner->CharacterInfo().Reputation().value();
        ready.rank = owner->CharacterInfo().Rank().value();
    }
    const Fvector& pos = actor->Position();
    ready.pos = {pos.x, pos.y, pos.z};
    ready.lvid = actor->ai_location().level_vertex_id();
    ready.gvid = static_cast<std::uint32_t>(actor->ai_location().game_vertex_id());
    if (CInventoryItem* active = actor->inventory().ActiveItem())
    {
        ready.weapon = active->object().cNameSect().c_str() ? active->object().cNameSect().c_str() : "";
        ready.slot = static_cast<std::uint8_t>(actor->inventory().GetActiveSlot());
    }
    return ready;
}

std::optional<PlayerState> sample_local_player_state(std::uint64_t player_id, std::uint16_t seq, bool join_seed)
{
    if (!local_actor_ready() || !player_id)
        return std::nullopt;

    CActor* actor = Actor();
    PlayerState state;
    state.player_id = player_id;
    state.seq = seq;
    state.mask = join_seed ? player_join_seed_mask : player_full_tick_mask;

    const Fvector& pos = actor->Position();
    state.pos = {pos.x, pos.y, pos.z};
    const Fvector vel = actor->GetMovementSpeed();
    state.vel = {vel.x, vel.y, vel.z};

    state.body_yaw = -angle_normalize_signed(actor->xrr_model_yaw());
    if (CCameraBase* cam = actor->cam_Active())
    {
        state.torso_yaw = cam->yaw;
        state.torso_pitch = cam->pitch;
    }
    else
    {
        state.torso_yaw = state.body_yaw;
        state.torso_pitch = 0.f;
    }
    state.torso_roll = actor->Orientation().roll;
    state.health = actor->GetfHealth();
    state.radiation = actor->conditions().GetRadiation();
    state.flags = derive_flags(actor);
    const u16 active_slot = actor->inventory().GetActiveSlot();
    state.slot = (active_slot == NO_ACTIVE_SLOT) ? 0 : static_cast<std::uint8_t>(active_slot);
    state.mstate = actor->MovingState();
    const bool seated = actor->Holder() != nullptr;
    if (seated)
        state.mstate |= xrr_mstate_seated;

    if (join_seed)
    {
        if (CWeapon* weapon = smart_cast<CWeapon*>(actor->inventory().ActiveItem()))
        {
            state.weapon_state = static_cast<std::uint8_t>(weapon->GetState() & 0xFF);
            state.weapon_substate = static_cast<std::uint8_t>(weapon->GetReloadState() & 0xFF);
        }
    }
    else if (seated)
    {
        state.mask &= static_cast<std::uint16_t>(~player_phys);
    }
    else if (CPHSynchronize* sync = actor->PHGetSyncItem(0))
    {
        SPHNetState phys{};
        sync->get_State(phys);
        state.phys_lin_vel = {phys.linear_vel.x, phys.linear_vel.y, phys.linear_vel.z};
        state.phys_quat = {phys.quaternion.x, phys.quaternion.y, phys.quaternion.z, phys.quaternion.w};
    }
    else
    {
        state.mask &= static_cast<std::uint16_t>(~player_phys);
    }
    return state;
}

std::uint16_t spawn_peer_avatar(const Vec3& pos, std::uint32_t lvid, std::uint32_t gvid,
                                std::string_view visual, std::string_view nickname)
{
    if (!local_actor_ready())
        return invalid_entity_id;
    if (!pSettings || !pSettings->section_exist("xrr_avatar"))
    {
        Msg("![xrRazom] Missing [xrr_avatar] section; cannot spawn peer avatar");
        return invalid_entity_id;
    }

    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife)
        return invalid_entity_id;

    u32 resolved_lvid = lvid;
    Fvector wanted;
    wanted.set(pos.x, pos.y, pos.z);
    const Fvector spawn_pos = find_free_spawn_pos(wanted, resolved_lvid);
    const u32 vertex_count = ai().game_graph().header().vertex_count();
    const auto resolved_gvid = static_cast<GameGraph::_GRAPH_ID>(
        gvid < vertex_count ? gvid : Actor()->ai_location().game_vertex_id());

    CSE_Abstract* se = alife->spawn_item("xrr_avatar", spawn_pos, resolved_lvid, resolved_gvid,
                                         ALife::_OBJECT_ID(-1), true);
    if (!se)
    {
        Msg("![xrRazom] spawn_peer_avatar: alife->spawn_item failed");
        return invalid_entity_id;
    }

    if (!visual.empty())
    {
        if (auto* sev = smart_cast<CSE_Visual*>(se))
            sev->set_visual(std::string(visual).c_str(), false);
    }
    if (!nickname.empty())
    {
        if (auto* trader = smart_cast<CSE_ALifeTraderAbstract*>(se))
            trader->m_character_name = std::string(nickname).c_str();
    }

    if (auto* dyn = smart_cast<CSE_ALifeDynamicObject*>(se))
        alife->switch_online(dyn);
    if (auto* ao = smart_cast<CSE_ALifeObject*>(se))
        ao->m_flags.set(CSE_ALifeObject::flCanSave, FALSE);
    if (auto* dyn = smart_cast<CSE_ALifeDynamicObject*>(se))
    {
        dyn->can_switch_offline(false);
        dyn->can_switch_online(false);
    }

    Msg("[xrRazom] Spawned peer avatar id=%u pos=(%.2f,%.2f,%.2f) lvid=%u gvid=%u",
        u32(se->ID), spawn_pos.x, spawn_pos.y, spawn_pos.z, resolved_lvid, u32(resolved_gvid));
    return se->ID;
}

bool apply_peer_avatar_state(std::uint16_t avatar_id, const PlayerState& state)
{
    if (!g_pGameLevel || avatar_id == invalid_entity_id)
        return false;
    CObject* obj = Level().Objects.net_Find(avatar_id);
    auto* avatar = smart_cast<CXrrPeerAvatar*>(obj);
    if (!avatar || avatar->getDestroy())
        return false;
    if (avatar->accept_state_seq(state.seq))
        avatar->apply_player_state(state);
    return true;
}

void despawn_peer_avatar(std::uint16_t avatar_id)
{
    if (avatar_id == invalid_entity_id)
        return;

    if (const CALifeSimulator* calife = ai().get_alife())
    {
        if (CSE_Abstract* se = calife->objects().object(avatar_id, true))
        {
            auto* ao = smart_cast<CSE_ALifeObject*>(se);
            if (ao && ao->m_bOnline && g_pGameLevel)
            {
                NET_Packet packet;
                packet.w_begin(M_EVENT);
                packet.w_u32(Level().timeServer());
                packet.w_u16(GE_DESTROY);
                packet.w_u16(avatar_id);
                Level().Send(packet, net_flags(TRUE, TRUE));
                Msg("[xrRazom] Despawning online peer avatar id=%u", u32(avatar_id));
                return;
            }
            const_cast<CALifeSimulator*>(calife)->release(se, true);
            Msg("[xrRazom] Released offline peer avatar id=%u", u32(avatar_id));
            return;
        }
    }

    if (g_pGameLevel && Level().Server && Level().Server->ID_to_entity(avatar_id))
    {
        NET_Packet packet;
        packet.w_begin(M_EVENT);
        packet.w_u32(Level().timeServer());
        packet.w_u16(GE_DESTROY);
        packet.w_u16(avatar_id);
        Level().Send(packet, net_flags(TRUE, TRUE));
        Msg("[xrRazom] Despawning non-ALife peer avatar id=%u", u32(avatar_id));
    }
}

AvatarTelemetry query_peer_avatar_telemetry(std::uint16_t avatar_id)
{
    AvatarTelemetry info{};
    info.id = avatar_id;
    if (avatar_id == invalid_entity_id)
        return info;
    info.spawned = true;
    if (!g_pGameLevel)
        return info;
    CObject* obj = Level().Objects.net_Find(avatar_id);
    auto* avatar = smart_cast<CXrrPeerAvatar*>(obj);
    if (!avatar || avatar->getDestroy())
        return info;
    info.online = true;
    info.alive = avatar->g_Alive();
    info.third_person = avatar->xrr_is_third_person();
    const Fvector& pos = avatar->Position();
    info.pos = {pos.x, pos.y, pos.z};
    info.body_yaw = avatar->xrr_model_yaw();
    info.mstate = avatar->xrr_wire_mstate();
    info.applied = avatar->xrr_applied_count();
    return info;
}
} // namespace xrr
