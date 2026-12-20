#include "../../StdAfx.h"
#include "xrr_peer_avatar.h"

#include "../../ActorCondition.h"
#include "../../CharacterPhysicsSupport.h"
#include "../../Inventory.h"
#include "../../inventory_item.h"
#include "../../Level.h"
#include "../../PHMovementControl.h"
#include "../../Weapon.h"
#include "../../WeaponMagazined.h"
#include "../../WeaponMagazinedWGrenade.h"
#include "../../map_manager.h"
#include "xrServerEntities/xrMessages.h"
#include "xrEngine/CameraBase.h"
#include "xrPhysics/IPHWorld.h"

extern float g_cl_lvInterp;

namespace
{
constexpr s16 xrr_state_seq_reorder_window = 64;
}

BOOL CXrrPeerAvatar::net_Spawn(CSE_Abstract* DC)
{
    // Strip before CActor::net_Spawn reads it so g_actor, Level().SetEntity,
    // and the ALife graph actor stay bound to the local player (ID 0).
    DC->s_flags.set(M_SPAWN_OBJECT_ASPLAYER, FALSE);

    if (!inherited::net_Spawn(DC))
        return FALSE;

    // CActor::net_Spawn adds the local player's PDA spots to every actor.
    Level().MapManager().RemoveMapLocation("actor_location", ID());
    Level().MapManager().RemoveMapLocation("actor_location_p", ID());

    // Animate immediately rather than holding bind pose until first PLAYER_STATE.
    g_SetAnimation(mstate_real);
    return TRUE;
}

void CXrrPeerAvatar::cam_Set(EActorCameras /*style*/)
{
    // renderable_Render draws the full third-person body only when
    // cam_active != eacFirstEye, which CActorMP otherwise pins.
    CCameraBase* old_cam = cam_Active();
    cam_active = eacLookAt;
    if (old_cam)
        old_cam->OnDeactivate();
    if (CCameraBase* new_cam = cam_Active())
        new_cam->OnActivate(old_cam);
}

bool CXrrPeerAvatar::accept_state_seq(u16 seq)
{
    const s16 ahead = static_cast<s16>(static_cast<u16>(seq - m_xrr_state_seq));
    if (m_xrr_state_seq_known && ahead <= 0 && ahead >= -xrr_state_seq_reorder_window)
        return false;
    m_xrr_state_seq = seq;
    m_xrr_state_seq_known = true;
    return true;
}

void CXrrPeerAvatar::apply_player_state(const xrr::PlayerState& state)
{
    // Local clock only: sender timestamps never enter interpolation buffers.
    u32 ts = Level().timeServer();
    if (!NET.empty() && ts <= NET.back().dwTimeStamp)
        ts = NET.back().dwTimeStamp + 1;

    Fvector pos;
    pos.set(state.pos.x, state.pos.y, state.pos.z);

    net_update update{};
    update.dwTimeStamp = ts;
    update.p_pos = (state.mask & xrr::ai_pos) ? pos : Position();
    update.o_model = (state.mask & xrr::ai_yaw) ? -state.body_yaw : r_model_yaw;
    update.o_torso.yaw = (state.mask & xrr::ai_aim) ? angle_normalize_signed(-state.torso_yaw) : unaffected_r_torso.yaw;
    update.o_torso.pitch = (state.mask & xrr::ai_aim) ? state.torso_pitch : unaffected_r_torso.pitch;
    update.o_torso.roll = (state.mask & xrr::player_lean) ? state.torso_roll : unaffected_r_torso.roll;
    update.mstate = (state.mask & xrr::ai_flags) ? state.mstate : mstate_real;
    update.fHealth = GetfHealth();
    if (state.mask & xrr::player_vel)
    {
        Fvector vel;
        vel.set(state.vel.x, state.vel.y, state.vel.z);
        update.p_velocity = vel;
        update.p_accel = vel;
    }

    unaffected_r_torso.yaw = update.o_torso.yaw;
    unaffected_r_torso.pitch = update.o_torso.pitch;
    unaffected_r_torso.roll = update.o_torso.roll;
    if (CCameraBase* cam = cam_Active())
    {
        cam->yaw = -update.o_torso.yaw;
        cam->pitch = update.o_torso.pitch;
    }
    if (CCameraBase* eye = cam_FirstEye())
    {
        eye->yaw = -update.o_torso.yaw;
        eye->pitch = update.o_torso.pitch;
    }

    process_packet(update);
    NET_Last = update;

    if (state.mask & xrr::ai_flags)
    {
        mstate_wishful = mstate_real = state.mstate;
        m_xrr_wire_mstate = state.mstate;
        m_bSafemode = (state.flags & xrr::flag_safe) != 0;
    }

    if ((state.mask & xrr::ai_health) && g_Alive())
        SetfHealth(_max(state.health, EPS));

    ++m_xrr_applied_count;

    if (Holder() || (state.mstate & xrr::xrr_mstate_seated))
        return;

    if ((state.mask & xrr::player_phys) && (state.mask & xrr::ai_pos))
    {
        net_update_A N_A{};
        N_A.State.position = pos;
        N_A.State.previous_position = pos;
        N_A.State.linear_vel.set(state.phys_lin_vel.x, state.phys_lin_vel.y, state.phys_lin_vel.z);
        N_A.State.angular_vel.set(0.f, 0.f, 0.f);
        N_A.State.force.set(0.f, 0.f, 0.f);
        N_A.State.torque.set(0.f, 0.f, 0.f);
        N_A.State.quaternion.set(state.phys_quat.x, state.phys_quat.y, state.phys_quat.z, state.phys_quat.w);
        N_A.State.previous_quaternion = N_A.State.quaternion;
        N_A.State.enabled = true;
        postprocess_packet(N_A);

        Level().UpdateDeltaUpd(Level().timeServer());
        if (g_cl_lvInterp == 0.f)
            Level().SetInterpolationSteps(u32(iCeil(0.1f / fixed_step)));

        u32 num_steps = physics_world()->CalcNumSteps(state.lag_ms);
        if (num_steps < 1)
            num_steps = 1;
        Level().SetNumCrSteps(num_steps);
        CrPr_SetActivated(false);
        if (physics_world()->StepsNum() >= num_steps)
            CrPr_SetActivationStep(u32(physics_world()->StepsNum()) - num_steps);
        else
            CrPr_SetActivationStep(0);
        Level().AddActor_To_Actors4CrPr(this);
    }
    else if (state.mask & xrr::ai_pos)
    {
        // Join-seed packets carry no PLAYER_PHYS: hard-place immediately.
        if (character_physics_support() && character_physics_support()->movement())
            character_physics_support()->movement()->SetPosition(pos);
        Position().set(pos);
    }
}

void CXrrPeerAvatar::apply_equipped(const xrr::PlayerEquipped& equipped)
{
    if (!equipped.visual.empty() && xr_strcmp(cNameVisual().c_str(), equipped.visual.c_str()) != 0)
        ChangeVisual(equipped.visual.c_str());

    m_xrr_equipped_known = true;
    m_xrr_want_weapon = equipped.weapon.c_str();
    m_xrr_want_slot = equipped.active_slot;
    m_xrr_want_addons = equipped.addon_state;
    m_xrr_want_fire_mode = equipped.fire_mode;
    m_xrr_want_gl_mode = equipped.gl_mode;
    ++m_xrr_equipped_count;
    reconcile_equipped_weapon();
}

bool CXrrPeerAvatar::reconcile_equipped_weapon()
{
    if (!m_xrr_equipped_known)
        return true;

    CInventory& inv = inventory();
    if (m_xrr_want_weapon.empty() || m_xrr_want_slot == 0 || m_xrr_want_slot == NO_ACTIVE_SLOT)
    {
        if (inv.GetActiveSlot() != NO_ACTIVE_SLOT || inv.GetNextActiveSlot() != NO_ACTIVE_SLOT)
            inv.Activate(NO_ACTIVE_SLOT);
        return true;
    }

    CInventoryItem* found = nullptr;
    for (CInventoryItem* item : inv.m_all)
    {
        if (item && xr_strcmp(item->object().cNameSect().c_str(), m_xrr_want_weapon.c_str()) == 0)
        {
            found = item;
            break;
        }
    }
    if (!found)
        return false;

    const u16 slot = static_cast<u16>(m_xrr_want_slot);
    if (PIItem occupant = inv.ItemFromSlot(slot); occupant && occupant != found)
        inv.Ruck(occupant);
    if (inv.ItemFromSlot(slot) != found)
        inv.Slot(slot, found, true, true);
    if (inv.GetActiveSlot() != slot && inv.GetNextActiveSlot() != slot)
        inv.Activate(slot);

    if (CWeapon* wpn = smart_cast<CWeapon*>(found))
    {
        if (m_xrr_want_addons != xrr::xrr_addons_unstated && wpn->GetAddonsState() != m_xrr_want_addons)
        {
            wpn->SetAddonsState(m_xrr_want_addons);
            wpn->InitAddons();
            wpn->UpdateAddonsVisibility();
        }
        if (CWeaponMagazined* mag = smart_cast<CWeaponMagazined*>(wpn))
        {
            if (m_xrr_want_fire_mode != xrr::xrr_wpn_mode_unstated && mag->HasFireModes())
                mag->SetFireMode(static_cast<int>(m_xrr_want_fire_mode));
        }
        if (CWeaponMagazinedWGrenade* gl = smart_cast<CWeaponMagazinedWGrenade*>(wpn))
            gl->SetGrenadeLauncherMode(m_xrr_want_gl_mode != 0);
    }
    return true;
}

void CXrrPeerAvatar::apply_death()
{
    if (g_Alive())
        Die(this);
}

void CXrrPeerAvatar::OnItemTake(CInventoryItem* inventory_item)
{
    inherited::OnItemTake(inventory_item);
    reconcile_equipped_weapon();
}

pcstr CXrrPeerAvatar::xrr_active_weapon_section() const
{
    if (const CInventoryItem* active = inventory().ActiveItem())
        return active->object().cNameSect().c_str();
    return "";
}

u16 CXrrPeerAvatar::xrr_active_slot() const
{
    const u16 slot = inventory().GetActiveSlot();
    return slot == NO_ACTIVE_SLOT ? 0 : slot;
}

void CXrrPeerAvatar::UpdateCL()
{
    inherited::UpdateCL();

    if (m_xrr_equipped_known && !m_xrr_want_weapon.empty())
    {
        const u16 want = static_cast<u16>(m_xrr_want_slot);
        if (inventory().GetActiveSlot() != want && inventory().GetNextActiveSlot() != want)
            reconcile_equipped_weapon();
    }

    if (!Holder())
    {
        make_Interpolation();
        if (g_Alive() && character_physics_support() && character_physics_support()->movement())
        {
            Fvector body_pos;
            character_physics_support()->movement()->GetPosition(body_pos);
            Position().set(body_pos);
        }
    }
}

void CXrrPeerAvatar::Die(CObject* who)
{
    conditions().SetHealth(0.f);
    CEntityAlive::Die(who);
    ::Sound->play_at_pos(sndDie[Random.randI(SND_DIE_COUNT)], this, Position());
    m_HeavyBreathSnd.stop();
    m_BloodSnd.stop();
    m_DangerSnd.stop();
    mstate_wishful &= ~mcAnyMove;
    mstate_real &= ~mcAnyMove;
}

void CXrrPeerAvatar::TransferInfo(shared_str info_id, bool add_info) const
{
    if (const CActor* actor = g_actor)
        actor->TransferInfo(info_id, add_info);
}

bool CXrrPeerAvatar::HasInfo(shared_str info_id) const
{
    const CActor* actor = g_actor;
    return actor && actor->HasInfo(info_id);
}
