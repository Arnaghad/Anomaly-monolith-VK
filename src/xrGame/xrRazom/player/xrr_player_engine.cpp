#include "../../StdAfx.h"
#include "xrr_player_engine.h"
#include "xrr_peer_avatar.h"
#include "xrr_player_combat.h"
#include "../bridge/xrr_bridge_player.h"
#include "../mirror/xrr_npc_behavior.h"
#include "../../../xrCore/pal/cp1251.h"

#include "../../Actor.h"
#include "../../ActorCondition.h"
#include "../../CharacterPhysicsSupport.h"
#include "../../CustomDevice.h"
#include "../../Flashlight.h"
#include "../../Inventory.h"
#include "../../InventoryOwner.h"
#include "../../Level.h"
#include "../../Missile.h"
#include "../../PDA.h"
#include "../../PHMovementControl.h"
#include "../../Torch.h"
#include "../../Weapon.h"
#include "../../WeaponMagazined.h"
#include "../../WeaponMagazinedWGrenade.h"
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
std::uint16_t slot_item_id(CActor* actor, u16 slot)
{
    PIItem item = actor->inventory().ItemFromSlot(slot);
    return item ? static_cast<std::uint16_t>(item->object().ID()) : xrr_no_item_id;
}

std::uint16_t read_active_device_id(CActor* actor)
{
    if (PIItem det = actor->inventory().ItemFromSlot(DETECTOR_SLOT))
    {
        if (auto* dev = smart_cast<CCustomDevice*>(det); dev && dev->GetState() != CHUDState::eHidden)
            return static_cast<std::uint16_t>(det->object().ID());
    }
    if (PIItem binoc = actor->inventory().ItemFromSlot(BINOCULAR_SLOT))
    {
        if (auto* hud = smart_cast<CHudItemObject*>(binoc); hud && hud->GetState() != CHUDState::eHidden)
            return static_cast<std::uint16_t>(binoc->object().ID());
    }
    if (PIItem active = actor->inventory().ActiveItem())
    {
        if (auto* pda = smart_cast<CPda*>(active); pda && pda->GetState() != CHUDState::eHidden)
            return static_cast<std::uint16_t>(active->object().ID());
    }
    return xrr_no_item_id;
}

std::uint8_t read_actor_lights(CActor* actor)
{
    std::uint8_t lights = 0;
    if (auto* torch = smart_cast<CTorch*>(actor->inventory().ItemFromSlot(TORCH_SLOT)))
        if (torch->torch_active())
            lights |= xrr_light_head_torch;
    if (auto* fl = smart_cast<CFlashlight*>(actor->inventory().ItemFromSlot(DETECTOR_SLOT)))
        if (fl->IsWorking())
            lights |= xrr_light_hand_light;
    return lights;
}

void release_alife_entity(u16 id)
{
    if (const CALifeSimulator* calife = ai().get_alife())
    {
        if (CSE_Abstract* se = calife->objects().object(id, true))
        {
            auto* ao = smart_cast<CSE_ALifeObject*>(se);
            if (ao && ao->m_bOnline && g_pGameLevel)
            {
                NET_Packet packet;
                packet.w_begin(M_EVENT);
                packet.w_u32(Level().timeServer());
                packet.w_u16(GE_DESTROY);
                packet.w_u16(id);
                Level().Send(packet, net_flags(TRUE, TRUE));
                return;
            }
            const_cast<CALifeSimulator*>(calife)->release(se, true);
            return;
        }
    }
    if (g_pGameLevel && Level().Server && Level().Server->ID_to_entity(id))
    {
        NET_Packet packet;
        packet.w_begin(M_EVENT);
        packet.w_u32(Level().timeServer());
        packet.w_u16(GE_DESTROY);
        packet.w_u16(id);
        Level().Send(packet, net_flags(TRUE, TRUE));
    }
}
} // namespace

bool local_actor_ready()
{
    return g_pGameLevel && Actor() && !Actor()->getDestroy() && ai().get_alife();
}

bool local_actor_dead()
{
    return local_actor_ready() && Actor()->AlreadyDie();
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
    Fvector vel{0.f, 0.f, 0.f};
    if (actor->character_physics_support() && actor->character_physics_support()->movement())
        vel = actor->character_physics_support()->movement()->GetVelocity();
    state.vel = {vel.x, vel.y, vel.z};

    state.body_yaw = -angle_normalize_signed(actor->xrr_model_yaw());
    if (CCameraBase* cam = (actor->active_cam() == eacFreeLook) ? actor->cam_FirstEye() : actor->cam_Active())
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
    if (is_local_actor_downed())
        state.mstate |= xrr_mstate_wounded;
    if (is_local_actor_respawning())
        state.mstate |= xrr_mstate_respawning;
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

std::optional<PlayerEquipped> sample_local_player_equipped(std::uint64_t player_id, const CWeapon* expected_weapon)
{
    if (!local_actor_ready() || !player_id)
        return std::nullopt;

    CActor* actor = Actor();
    PIItem active = actor->inventory().ActiveItem();
    if (expected_weapon && (!actor->g_Alive() || active != expected_weapon))
        return std::nullopt;
    PlayerEquipped eq;
    eq.player_id = player_id;
    eq.visual = actor->cNameVisual().c_str() ? actor->cNameVisual().c_str() : "";
    if (PIItem outfit = actor->inventory().ItemFromSlot(OUTFIT_SLOT))
        eq.armor = outfit->object().cNameSect().c_str() ? outfit->object().cNameSect().c_str() : "";
    if (PIItem helmet = actor->inventory().ItemFromSlot(HELMET_SLOT))
        eq.helmet = helmet->object().cNameSect().c_str() ? helmet->object().cNameSect().c_str() : "";

    eq.device_id = read_active_device_id(actor);
    eq.lights = read_actor_lights(actor);
    eq.outfit_item_id = slot_item_id(actor, OUTFIT_SLOT);
    eq.helmet_item_id = slot_item_id(actor, HELMET_SLOT);
    eq.torch_item_id = slot_item_id(actor, TORCH_SLOT);

    if (active && !smart_cast<CPda*>(active) &&
        (smart_cast<CWeapon*>(active) || smart_cast<CMissile*>(active)))
    {
        eq.weapon = active->object().cNameSect().c_str() ? active->object().cNameSect().c_str() : "";
        eq.active_slot = static_cast<std::uint8_t>(actor->inventory().GetActiveSlot());
        eq.weapon_item_id = static_cast<std::uint16_t>(active->object().ID());
        if (CWeapon* wpn = smart_cast<CWeapon*>(active))
        {
            eq.addon_state = wpn->GetAddonsState();
            if (CWeaponMagazined* mag = smart_cast<CWeaponMagazined*>(wpn); mag && mag->HasFireModes())
                eq.fire_mode = static_cast<std::uint8_t>(mag->GetCurrentFireModeIndex());
            if (CWeaponMagazinedWGrenade* gl = smart_cast<CWeaponMagazinedWGrenade*>(wpn))
                eq.gl_mode = gl->GetGrenadeLauncherMode() ? 1 : 0;
        }
    }
    return eq;
}

std::string avatar_ui_name(std::string_view nickname)
{
    std::string cp1251_nick;
    if (xray::pal::try_convert_utf8_to_cp1251_lossless(nickname, cp1251_nick))
        return cp1251_nick;
    return std::string(nickname);
}

CHARACTER_COMMUNITY_INDEX resolve_peer_avatar_community_index(std::string_view community)
{
    if (community.empty())
        return NO_COMMUNITY_INDEX;
    const std::string preferred = preferred_actor_community_id(community);
    CHARACTER_COMMUNITY_INDEX idx =
        CHARACTER_COMMUNITY::IdToIndex(shared_str(preferred.c_str()), NO_COMMUNITY_INDEX, true);
    if (idx == NO_COMMUNITY_INDEX && preferred != community)
    {
        const std::string raw(community);
        idx = CHARACTER_COMMUNITY::IdToIndex(shared_str(raw.c_str()), NO_COMMUNITY_INDEX, true);
    }
    return idx;
}

CSE_Abstract* find_server_avatar_entity(std::uint16_t avatar_id)
{
    if (!g_pGameLevel || avatar_id == invalid_entity_id)
        return nullptr;
    if (Level().Server)
        if (CSE_Abstract* se = Level().Server->ID_to_entity(avatar_id))
            return se;
    if (const CALifeSimulator* calife = ai().get_alife())
        return calife->objects().object(avatar_id, true);
    return nullptr;
}

void apply_server_avatar_name(CSE_ALifeTraderAbstract& trader, std::string_view nickname)
{
    const std::string ui_nick = avatar_ui_name(nickname);
    if (avatar_name_safe_for_server_str(ui_nick))
        trader.m_character_name_str = ui_nick.c_str();
    trader.m_character_name = ui_nick.c_str();
}

void apply_server_avatar_community(CSE_Abstract& se, CHARACTER_COMMUNITY_INDEX comm_idx)
{
    if (comm_idx == NO_COMMUNITY_INDEX)
        return;
    CHARACTER_COMMUNITY comm;
    comm.set(comm_idx);
    if (auto* trader = smart_cast<CSE_ALifeTraderAbstract*>(&se))
        trader->m_community_index = comm_idx;
    if (auto* creature = smart_cast<CSE_ALifeCreatureAbstract*>(&se))
        creature->s_team = comm.team();
}

std::uint16_t spawn_peer_avatar(const Vec3& pos, std::uint32_t lvid, std::uint32_t gvid,
                                std::string_view visual, std::string_view nickname,
                                std::string_view community)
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

    const CHARACTER_COMMUNITY_INDEX comm_idx = resolve_peer_avatar_community_index(community);
    shared_str resolved_comm_id;
    if (comm_idx != NO_COMMUNITY_INDEX)
        resolved_comm_id = CHARACTER_COMMUNITY::IndexToId(comm_idx, NULL, true);

    if (auto* trader = smart_cast<CSE_ALifeTraderAbstract*>(se))
    {
        if (comm_idx != NO_COMMUNITY_INDEX && resolved_comm_id.size() &&
            CCharacterInfo::GetById(resolved_comm_id, true) != nullptr)
        {
            trader->set_character_profile(resolved_comm_id);
            trader->m_SpecificCharacter = NULL;
        }
        // Populate m_SpecificCharacter before overriding visual/community/name so
        // CSE_ALifeTraderAbstract::STATE_Read won't reset them from profile defaults.
        trader->specific_character();
        apply_server_avatar_community(*se, comm_idx);
        if (!nickname.empty())
            apply_server_avatar_name(*trader, nickname);
    }

    if (!visual.empty())
    {
        if (auto* sev = smart_cast<CSE_Visual*>(se))
            sev->set_visual(std::string(visual).c_str(), false);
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

    Msg("[xrRazom] Spawned peer avatar id=%u comm=%s pos=(%.2f,%.2f,%.2f) lvid=%u gvid=%u",
        u32(se->ID), resolved_comm_id.size() ? resolved_comm_id.c_str() : "default",
        spawn_pos.x, spawn_pos.y, spawn_pos.z, resolved_lvid, u32(resolved_gvid));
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

bool apply_peer_avatar_equipped(std::uint16_t avatar_id, const PlayerEquipped& equipped)
{
    if (!g_pGameLevel || avatar_id == invalid_entity_id)
        return false;
    CObject* obj = Level().Objects.net_Find(avatar_id);
    auto* avatar = smart_cast<CXrrPeerAvatar*>(obj);
    if (!avatar || avatar->getDestroy())
        return false;

    const bool want_weapon = !equipped.weapon.empty() && equipped.active_slot != 0 &&
        equipped.active_slot != NO_ACTIVE_SLOT && pSettings &&
        pSettings->section_exist(equipped.weapon.c_str());

    if (const CALifeSimulator* calife = ai().get_alife(); calife && Level().Server)
    {
        CSE_Abstract* se_avatar = Level().Server->ID_to_entity(avatar_id);
        if (!se_avatar)
            se_avatar = calife->objects().object(avatar_id, true);
        if (se_avatar)
        {
            bool have_child = false;
            xr_vector<u16> stale_children;
            for (const u16 child_id : se_avatar->children)
            {
                CSE_Abstract* child_se = Level().Server->ID_to_entity(child_id);
                if (!child_se)
                    child_se = calife->objects().object(child_id, true);
                if (!child_se)
                    continue;
                if (want_weapon && xr_strcmp(child_se->s_name.c_str(), equipped.weapon.c_str()) == 0)
                    have_child = true;
                else if (auto* child_ao = smart_cast<CSE_ALifeObject*>(child_se);
                         child_ao && !child_ao->m_flags.test(CSE_ALifeObject::flCanSave))
                    stale_children.push_back(child_id);
            }
            for (const u16 stale_id : stale_children)
                release_alife_entity(stale_id);

            if (want_weapon && !have_child)
            {
                auto* alife = const_cast<CALifeSimulator*>(calife);
                CSE_Abstract* tmpl = alife->spawn_item(
                    equipped.weapon.c_str(), avatar->Position(),
                    avatar->ai_location().level_vertex_id(),
                    avatar->ai_location().game_vertex_id(),
                    avatar_id, false);
                if (tmpl)
                {
                    if (auto* ao = smart_cast<CSE_ALifeObject*>(tmpl))
                        ao->m_flags.set(CSE_ALifeObject::flCanSave, FALSE);

                    NET_Packet packet;
                    packet.w_begin(M_SPAWN);
                    packet.w_stringZ(equipped.weapon.c_str());
                    tmpl->Spawn_Write(packet, FALSE);
                    Level().Server->FreeID(tmpl->ID, 0);
                    F_entity_Destroy(tmpl);

                    ClientID clientID;
                    clientID.set(0xffff);
                    u16 dummy = 0;
                    packet.r_begin(dummy);
                    if (CSE_Abstract* spawned = Level().Server->Process_spawn(packet, clientID))
                    {
                        Msg("[xrRazom] Spawned online avatar proxy weapon '%s' id=%u for avatar=%u (slot=%u)",
                            equipped.weapon.c_str(), u32(spawned->ID), u32(avatar_id), u32(equipped.active_slot));
                    }
                }
            }
        }
    }

    Msg("[xrRazom] Applying PLAYER_EQUIPPED to avatar=%u visual='%s' weapon='%s' slot=%u",
        u32(avatar_id), equipped.visual.c_str(), equipped.weapon.c_str(), u32(equipped.active_slot));
    avatar->apply_equipped(equipped);
    return true;
}

namespace
{
CXrrPeerAvatar* find_peer_avatar(std::uint16_t avatar_id)
{
    if (!g_pGameLevel || avatar_id == invalid_entity_id)
        return nullptr;
    auto* avatar = smart_cast<CXrrPeerAvatar*>(Level().Objects.net_Find(avatar_id));
    return avatar && !avatar->getDestroy() ? avatar : nullptr;
}
}

bool peer_avatar_online(std::uint16_t avatar_id)
{
    return find_peer_avatar(avatar_id) != nullptr;
}

bool apply_peer_avatar_name(std::uint16_t avatar_id, std::string_view nickname)
{
    if (avatar_id == invalid_entity_id || nickname.empty())
        return false;
    if (CSE_Abstract* se = find_server_avatar_entity(avatar_id))
        if (auto* trader = smart_cast<CSE_ALifeTraderAbstract*>(se))
            apply_server_avatar_name(*trader, nickname);
    auto* avatar = find_peer_avatar(avatar_id);
    if (!avatar)
        return false;
    const std::string ui_nick = avatar_ui_name(nickname);
    if (avatar_name_safe_for_server_str(ui_nick))
        avatar->ChangeName(ui_nick.c_str());
    avatar->SetDisplayName(ui_nick.c_str());
    return true;
}

bool apply_peer_avatar_community(std::uint16_t avatar_id, std::string_view community)
{
    if (avatar_id == invalid_entity_id || community.empty())
        return false;
    const CHARACTER_COMMUNITY_INDEX comm_idx = resolve_peer_avatar_community_index(community);
    if (comm_idx == NO_COMMUNITY_INDEX)
        return false;
    if (CSE_Abstract* se = find_server_avatar_entity(avatar_id))
        apply_server_avatar_community(*se, comm_idx);
    auto* avatar = find_peer_avatar(avatar_id);
    if (!avatar)
        return false;
    // on_host_npc_community_change() skips peer avatar IDs, so SetCommunity() will not
    // broadcast a spurious NPC community delta.
    avatar->SetCommunity(comm_idx);
    return true;
}

bool sync_peer_avatar_identity(std::uint16_t avatar_id, std::uint64_t player_id,
                               std::string_view nickname, std::string_view community)
{
    auto* avatar = find_peer_avatar(avatar_id);
    if (!avatar)
        return false;
    if (player_id != 0)
        avatar->set_xrr_player_id(player_id);
    if (!nickname.empty())
        apply_peer_avatar_name(avatar_id, nickname);
    if (!community.empty())
        apply_peer_avatar_community(avatar_id, community);
    return true;
}

std::optional<Vec3> sample_live_avatar_position(std::uint16_t avatar_id)
{
    const auto* avatar = find_peer_avatar(avatar_id);
    if (!avatar || !avatar->g_Alive())
        return std::nullopt;
    const auto& pos = avatar->Position();
    if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
        return std::nullopt;
    return Vec3{pos.x, pos.y, pos.z};
}

void apply_peer_avatar_weapon_state(std::uint16_t avatar_id, const WeaponStateEdge& edge)
{
    if (auto* avatar = find_peer_avatar(avatar_id))
        avatar->apply_weapon_state(edge);
}

void apply_peer_avatar_shot(std::uint16_t avatar_id, const ActorShots& shots)
{
    if (auto* avatar = find_peer_avatar(avatar_id))
        avatar->apply_remote_shot(shots);
}

void apply_peer_avatar_death(std::uint16_t avatar_id)
{
    if (auto* avatar = find_peer_avatar(avatar_id))
        avatar->apply_death();
}

void despawn_peer_avatar(std::uint16_t avatar_id)
{
    if (avatar_id == invalid_entity_id)
        return;
    release_alife_entity(avatar_id);
    Msg("[xrRazom] Released peer avatar id=%u", u32(avatar_id));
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
    info.health = avatar->GetfHealth();
    info.radiation = avatar->xrr_radiation();
    const Fvector& pos = avatar->Position();
    info.pos = {pos.x, pos.y, pos.z};
    info.body_yaw = avatar->xrr_model_yaw();
    info.mstate = avatar->xrr_wire_mstate();
    info.applied = avatar->xrr_applied_count();
    info.visual = avatar->cNameVisual().c_str() ? avatar->cNameVisual().c_str() : "";
    info.weapon = avatar->xrr_active_weapon_section();
    info.slot = avatar->xrr_active_slot();
    info.equipped_applied = avatar->xrr_equipped_count();
    if (const auto* weapon = smart_cast<const CWeapon*>(avatar->inventory().ActiveItem()))
    {
        info.weapon_state = static_cast<std::uint8_t>(weapon->GetState());
        info.weapon_reload_substate = static_cast<std::uint8_t>(weapon->GetReloadState());
    }
    return info;
}
} // namespace xrr
