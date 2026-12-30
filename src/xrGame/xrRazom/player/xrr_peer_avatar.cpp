#include "../../StdAfx.h"
#include "xrr_peer_avatar.h"
#include "xrr_player_combat.h"

#include "../../ActorCondition.h"
#include "../../CharacterPhysicsSupport.h"
#include "../../Hit.h"
#include "../../Inventory.h"
#include "../bridge/xrr_bridge_creatures.h"
#include "../bridge/xrr_bridge_voice.h"
#include "Include/xrRender/KinematicsAnimated.h"
#include "../../inventory_item.h"
#include "../../Level.h"
#include "../../PHMovementControl.h"
#include "../../Weapon.h"
#include "../../WeaponMagazined.h"
#include "../../WeaponMagazinedWGrenade.h"
#include "../../map_manager.h"
#include "xrServerEntities/xrMessages.h"
#include "xrEngine/CameraBase.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr s16 xrr_state_seq_reorder_window = 64;
constexpr u32 xrr_remote_fire_anim_ms = 110;
constexpr float xrr_snap_dist_sqr = 16.f;
constexpr float xrr_max_extrap_s = 0.14f;
constexpr std::size_t xrr_max_samples = 20;

float lerp_angle_shortest(float a, float b, float t)
{
    return angle_normalize_signed(a + angle_normalize_signed(b - a) * t);
}

void clamp_vec_length(Fvector& v, float max_len)
{
    const float mag = v.magnitude();
    if (mag > max_len && mag > EPS_S)
        v.mul(max_len / mag);
}

void compute_monotone_axis_vel(float prev_v, float seg_v, float next_v, float delta, float& out_v0, float& out_v1)
{
    if (std::abs(delta) < 1e-4f)
    {
        out_v0 = 0.f;
        out_v1 = 0.f;
        return;
    }
    const float max_v = 1.25f * std::abs(seg_v);
    out_v0 = (prev_v * seg_v > 0.f) ? std::clamp(0.5f * (prev_v + seg_v), -max_v, max_v) : 0.f;
    out_v1 = (next_v * seg_v > 0.f) ? std::clamp(0.5f * (seg_v + next_v), -max_v, max_v) : 0.f;
}

void clear_reload_pose(CWeapon& weapon)
{
    if (weapon.GetState() == CWeapon::eReload && weapon.GetNextState() == CWeapon::eReload)
    {
        weapon.SetState(CWeapon::eIdle);
        weapon.SetNextState(CWeapon::eIdle);
    }
}
}

BOOL CXrrPeerAvatar::net_Spawn(CSE_Abstract* DC)
{
    // Strip before CActor::net_Spawn reads it so g_actor, Level().SetEntity,
    // and the ALife graph actor stay bound to the local player (ID 0).
    DC->s_flags.set(M_SPAWN_OBJECT_ASPLAYER, FALSE);

    if (!inherited::net_Spawn(DC))
        return FALSE;

    DisableTalk();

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
    if (!g_Alive())
        return;

    m_bInInterpolation = false;
    setVisible(TRUE);
    setEnabled(TRUE);

    const PoseSample* prev_sample = m_xrr_samples.empty() ? nullptr : &m_xrr_samples.back();

    u32 sample_mstate = prev_sample ? prev_sample->mstate : mstate_real;
    u32 sample_wire_mstate = prev_sample ? prev_sample->wire_mstate : m_xrr_wire_mstate;
    bool sample_safemode = prev_sample ? prev_sample->safemode : (m_bSafemode != 0);
    if (state.mask & xrr::ai_flags)
    {
        if ((state.mstate & xrr::xrr_mstate_wounded) != 0)
        {
            sample_mstate = (state.mstate & ~(mcAnyMove | mcJump | mcSprint)) | mcCrouch | mcAccel;
            if (inventory().GetActiveSlot() != NO_ACTIVE_SLOT)
                inventory().Activate(NO_ACTIVE_SLOT);
        }
        else
        {
            sample_mstate = state.mstate;
        }
        sample_wire_mstate = state.mstate;
        sample_safemode = (state.flags & xrr::flag_safe) != 0;
    }

    if ((state.mask & xrr::ai_health) && g_Alive())
        SetfHealth(_max(state.health, EPS));
    if (state.mask & xrr::player_radiation)
        m_xrr_radiation = state.radiation;

    ++m_xrr_applied_count;

    Fvector target_pos = prev_sample ? prev_sample->pos : Position();
    if (state.mask & xrr::ai_pos)
        target_pos.set(state.pos.x, state.pos.y, state.pos.z);

    Fvector target_vel;
    if (state.mask & xrr::player_phys)
        target_vel.set(state.phys_lin_vel.x, state.phys_lin_vel.y, state.phys_lin_vel.z);
    else if (state.mask & xrr::player_vel)
        target_vel.set(state.vel.x, state.vel.y, state.vel.z);
    else
        target_vel.set(0.f, 0.f, 0.f);
    clamp_vec_length(target_vel, 15.f);

    const float target_model_yaw = (state.mask & xrr::ai_yaw)
        ? angle_normalize_signed(-state.body_yaw)
        : (prev_sample ? prev_sample->model_yaw : angle_normalize_signed(r_model_yaw));

    SRotation target_torso = prev_sample ? prev_sample->torso : unaffected_r_torso;
    if (state.mask & xrr::ai_aim)
    {
        target_torso.yaw = angle_normalize_signed(-state.torso_yaw);
        target_torso.pitch = state.torso_pitch;
    }
    if (state.mask & xrr::player_lean)
        target_torso.roll = state.torso_roll;

    const bool hard_snap = !m_xrr_pose_valid ||
        m_xrr_samples.empty() ||
        !(state.mask & xrr::player_phys) ||
        Holder() != nullptr ||
        (state.mstate & xrr::xrr_mstate_seated) != 0 ||
        m_xrr_samples.back().pos.distance_to_sqr(target_pos) > xrr_snap_dist_sqr;

    if (hard_snap)
    {
        if (!m_xrr_pose_valid)
            m_xrr_clock_s = static_cast<double>(Device.dwTimeGlobal) * 0.001;
        m_xrr_samples.clear();
        PoseSample s{};
        s.seq = state.seq;
        s.time_s = m_xrr_clock_s;
        s.pos = target_pos;
        s.vel = target_vel;
        s.model_yaw = target_model_yaw;
        s.torso = target_torso;
        s.mstate = sample_mstate;
        s.wire_mstate = sample_wire_mstate;
        s.safemode = sample_safemode;
        m_xrr_samples.push_back(s);
        m_xrr_render_time_s = m_xrr_clock_s;
        m_xrr_last_arrival_s = m_xrr_clock_s;
        m_xrr_cur_pos = target_pos;
        m_xrr_cur_vel = target_vel;
        m_xrr_cur_model_yaw = target_model_yaw;
        m_xrr_cur_torso = target_torso;
        mstate_wishful = mstate_real = sample_mstate;
        m_xrr_wire_mstate = sample_wire_mstate;
        m_bSafemode = sample_safemode;
        m_xrr_pose_valid = true;
        m_xrr_last_box_mstate = u32(-1);
        apply_pose_to_actor(0.f);
    }
    else
    {
        const double arrival_s = m_xrr_clock_s;
        const double raw_dt = arrival_s - m_xrr_last_arrival_s;
        u16 seq_diff = static_cast<u16>(state.seq - m_xrr_samples.back().seq);
        if (seq_diff == 0 || seq_diff > 16)
            seq_diff = 1;
        if (raw_dt > 0.004 && raw_dt < 0.30)
        {
            const float per_pkt = std::clamp(
                static_cast<float>(raw_dt) / static_cast<float>(seq_diff), 0.015f, 0.120f);
            m_xrr_avg_interval_s = m_xrr_avg_interval_s * 0.85f + per_pkt * 0.15f;
            const float dev = std::abs(
                static_cast<float>(raw_dt) - m_xrr_avg_interval_s * static_cast<float>(seq_diff));
            m_xrr_jitter_s = m_xrr_jitter_s * 0.85f + std::min(dev, 0.080f) * 0.15f;
        }
        const double expected_t = m_xrr_samples.back().time_s +
            static_cast<double>(seq_diff) * static_cast<double>(m_xrr_avg_interval_s);
        double sample_t = expected_t + (arrival_s - expected_t) * 0.12;
        sample_t = std::max(sample_t, m_xrr_samples.back().time_s + 0.005);

        PoseSample s{};
        s.seq = state.seq;
        s.time_s = sample_t;
        s.pos = target_pos;
        s.vel = target_vel;
        s.model_yaw = target_model_yaw;
        s.torso = target_torso;
        s.mstate = sample_mstate;
        s.wire_mstate = sample_wire_mstate;
        s.safemode = sample_safemode;
        m_xrr_samples.push_back(s);
        while (m_xrr_samples.size() > xrr_max_samples)
            m_xrr_samples.pop_front();
        m_xrr_last_arrival_s = arrival_s;
    }
}

void CXrrPeerAvatar::apply_pose_to_actor(float dt)
{
    r_model_yaw = m_xrr_cur_model_yaw;
    unaffected_r_torso = m_xrr_cur_torso;
    r_torso = m_xrr_cur_torso;
    if (CCameraBase* cam = cam_Active())
    {
        cam->yaw = -r_torso.yaw;
        cam->pitch = r_torso.pitch;
    }
    if (CCameraBase* eye = cam_FirstEye())
    {
        eye->yaw = -r_torso.yaw;
        eye->pitch = r_torso.pitch;
    }

    Position().set(m_xrr_cur_pos);
    if (character_physics_support() && character_physics_support()->movement())
    {
        CPHMovementControl* movement = character_physics_support()->movement();
        movement->SetPosition(m_xrr_cur_pos);
        movement->SetVelocity(0.f, 0.f, 0.f);
    }

    g_Orientate(mstate_real, dt);
    spatial_move();
    g_SetAnimation(mstate_real);
    const u32 box_key = mstate_real & (mcCrouch | mcAccel);
    if (box_key != m_xrr_last_box_mstate)
    {
        set_state_box(mstate_real);
        m_xrr_last_box_mstate = box_key;
    }
    mstate_old = mstate_real;
}

void CXrrPeerAvatar::advance_smooth_pose(float dt)
{
    m_xrr_clock_s += static_cast<double>(dt);
    if (!m_xrr_pose_valid || m_xrr_samples.empty() || !g_Alive() || Holder())
        return;

    const double target_delay = std::clamp(
        2.1 * static_cast<double>(m_xrr_avg_interval_s) + 1.5 * static_cast<double>(m_xrr_jitter_s),
        0.055, 0.150);
    const double head_t = m_xrr_samples.back().time_s;
    const double desired_t = head_t - target_delay;
    const double err = desired_t - m_xrr_render_time_s;

    if (m_xrr_samples.size() == 1)
    {
        m_xrr_render_time_s = head_t;
    }
    else if (std::abs(err) > 0.35)
    {
        m_xrr_render_time_s = desired_t;
    }
    else
    {
        const double rate = std::clamp(1.0 + err * 2.5, 0.90, 1.12);
        m_xrr_render_time_s += static_cast<double>(dt) * rate;
    }

    while (m_xrr_samples.size() > 4 && m_xrr_samples[2].time_s <= m_xrr_render_time_s)
        m_xrr_samples.pop_front();

    if (m_xrr_render_time_s <= m_xrr_samples.front().time_s)
    {
        const PoseSample& s = m_xrr_samples.front();
        m_xrr_cur_pos = s.pos;
        m_xrr_cur_vel = s.vel;
        m_xrr_cur_model_yaw = s.model_yaw;
        m_xrr_cur_torso = s.torso;
        mstate_wishful = mstate_real = s.mstate;
        m_xrr_wire_mstate = s.wire_mstate;
        m_bSafemode = s.safemode;
    }
    else if (m_xrr_render_time_s >= m_xrr_samples.back().time_s)
    {
        const PoseSample& back = m_xrr_samples.back();
        Fvector extrap_vel = back.vel;
        if (m_xrr_samples.size() >= 2)
        {
            const PoseSample& prev = m_xrr_samples[m_xrr_samples.size() - 2];
            const float dt_last = static_cast<float>(back.time_s - prev.time_s);
            if (dt_last > 0.004f && dt_last <= 0.25f)
            {
                Fvector chord_vel;
                chord_vel.sub(back.pos, prev.pos).div(dt_last);
                extrap_vel.x = chord_vel.x * 0.7f + back.vel.x * 0.3f;
                extrap_vel.y = chord_vel.y * 0.7f + back.vel.y * 0.3f;
                extrap_vel.z = chord_vel.z * 0.7f + back.vel.z * 0.3f;
            }
        }
        clamp_vec_length(extrap_vel, 12.f);
        const float over = std::min(static_cast<float>(m_xrr_render_time_s - back.time_s), xrr_max_extrap_s);
        constexpr float k = 8.f;
        const float decay = std::exp(-k * over);
        const float scale = (1.f - decay) / k;
        m_xrr_cur_pos.mad(back.pos, extrap_vel, scale);
        m_xrr_cur_vel.mul(extrap_vel, decay);
        m_xrr_cur_model_yaw = back.model_yaw;
        m_xrr_cur_torso = back.torso;
        mstate_wishful = mstate_real = back.mstate;
        m_xrr_wire_mstate = back.wire_mstate;
        m_bSafemode = back.safemode;
    }
    else
    {
        std::size_t idx = 0;
        while (idx + 2 < m_xrr_samples.size() && m_xrr_samples[idx + 1].time_s < m_xrr_render_time_s)
            ++idx;
        const PoseSample& s0 = m_xrr_samples[idx];
        const PoseSample& s1 = m_xrr_samples[idx + 1];
        const float seg_dt = std::max(static_cast<float>(s1.time_s - s0.time_s), 0.005f);
        const float inv_seg_dt = 1.f / seg_dt;
        const float t = std::clamp(static_cast<float>((m_xrr_render_time_s - s0.time_s) * inv_seg_dt), 0.f, 1.f);
        const float t2 = t * t;
        const float t3 = t2 * t;

        Fvector delta;
        delta.sub(s1.pos, s0.pos);
        Fvector seg_v;
        seg_v.mul(delta, inv_seg_dt);

        Fvector prev_v = seg_v;
        if (idx > 0)
        {
            const PoseSample& sm1 = m_xrr_samples[idx - 1];
            const float dt_prev = static_cast<float>(s0.time_s - sm1.time_s);
            if (dt_prev <= 0.25f)
                prev_v.sub(s0.pos, sm1.pos).div(std::max(dt_prev, 0.005f));
        }

        Fvector next_v = seg_v;
        if (idx + 2 < m_xrr_samples.size())
        {
            const PoseSample& s2 = m_xrr_samples[idx + 2];
            const float dt_next = static_cast<float>(s2.time_s - s1.time_s);
            if (dt_next <= 0.25f)
                next_v.sub(s2.pos, s1.pos).div(std::max(dt_next, 0.005f));
        }

        float vx0, vx1, vy0, vy1, vz0, vz1;
        compute_monotone_axis_vel(prev_v.x, seg_v.x, next_v.x, delta.x, vx0, vx1);
        compute_monotone_axis_vel(prev_v.y, seg_v.y, next_v.y, delta.y, vy0, vy1);
        compute_monotone_axis_vel(prev_v.z, seg_v.z, next_v.z, delta.z, vz0, vz1);

        const Fvector m0{vx0 * seg_dt, vy0 * seg_dt, vz0 * seg_dt};
        const Fvector m1{vx1 * seg_dt, vy1 * seg_dt, vz1 * seg_dt};

        const float h00 = 2.f * t3 - 3.f * t2 + 1.f;
        const float h10 = t3 - 2.f * t2 + t;
        const float h01 = -2.f * t3 + 3.f * t2;
        const float h11 = t3 - t2;

        m_xrr_cur_pos.x = h00 * s0.pos.x + h10 * m0.x + h01 * s1.pos.x + h11 * m1.x;
        m_xrr_cur_pos.y = h00 * s0.pos.y + h10 * m0.y + h01 * s1.pos.y + h11 * m1.y;
        m_xrr_cur_pos.z = h00 * s0.pos.z + h10 * m0.z + h01 * s1.pos.z + h11 * m1.z;

        const float dh00 = 6.f * t2 - 6.f * t;
        const float dh10 = 3.f * t2 - 4.f * t + 1.f;
        const float dh01 = -6.f * t2 + 6.f * t;
        const float dh11 = 3.f * t2 - 2.f * t;

        m_xrr_cur_vel.x = (dh00 * s0.pos.x + dh10 * m0.x + dh01 * s1.pos.x + dh11 * m1.x) * inv_seg_dt;
        m_xrr_cur_vel.y = (dh00 * s0.pos.y + dh10 * m0.y + dh01 * s1.pos.y + dh11 * m1.y) * inv_seg_dt;
        m_xrr_cur_vel.z = (dh00 * s0.pos.z + dh10 * m0.z + dh01 * s1.pos.z + dh11 * m1.z) * inv_seg_dt;
        clamp_vec_length(m_xrr_cur_vel, 15.f);

        m_xrr_cur_model_yaw = lerp_angle_shortest(s0.model_yaw, s1.model_yaw, t);
        m_xrr_cur_torso.yaw = lerp_angle_shortest(s0.torso.yaw, s1.torso.yaw, t);
        m_xrr_cur_torso.pitch = s0.torso.pitch + (s1.torso.pitch - s0.torso.pitch) * t;
        m_xrr_cur_torso.roll = s0.torso.roll + (s1.torso.roll - s0.torso.roll) * t;

        const PoseSample& state_src = (t < 0.5f) ? s0 : s1;
        mstate_wishful = mstate_real = state_src.mstate;
        m_xrr_wire_mstate = state_src.wire_mstate;
        m_bSafemode = state_src.safemode;
    }

    apply_pose_to_actor(dt);
}

void CXrrPeerAvatar::apply_equipped(const xrr::PlayerEquipped& equipped)
{
    if (!equipped.visual.empty() && xr_strcmp(cNameVisual().c_str(), equipped.visual.c_str()) != 0)
        ChangeVisual(equipped.visual.c_str());

    if (m_xrr_want_weapon_id != equipped.weapon_item_id || m_xrr_want_slot != equipped.active_slot ||
        m_xrr_want_weapon.c_str() != std::string_view(equipped.weapon))
    {
        m_xrr_pending_weapon_state.reset();
        clear_remote_fire_pose();
        if (auto* weapon = smart_cast<CWeapon*>(inventory().ActiveItem()))
            clear_reload_pose(*weapon);
    }

    m_xrr_equipped_known = true;
    m_xrr_want_weapon = equipped.weapon.c_str();
    m_xrr_want_weapon_id = equipped.weapon_item_id;
    m_xrr_want_slot = equipped.active_slot;
    m_xrr_want_addons = equipped.addon_state;
    m_xrr_want_fire_mode = equipped.fire_mode;
    m_xrr_want_gl_mode = equipped.gl_mode;
    ++m_xrr_equipped_count;
    reconcile_equipped_weapon();
}

void CXrrPeerAvatar::apply_weapon_state(const xrr::WeaponStateEdge& edge)
{
    if (!g_Alive() || m_xrr_want_weapon.empty())
        return;

    m_xrr_pending_weapon_state = edge;
    reconcile_weapon_state();
}

void CXrrPeerAvatar::reconcile_weapon_state()
{
    if (!m_xrr_pending_weapon_state || inventory().GetActiveSlot() != m_xrr_want_slot ||
        inventory().GetNextActiveSlot() != m_xrr_want_slot)
        return;

    auto* weapon = smart_cast<CWeapon*>(inventory().ActiveItem());
    if (!weapon || weapon->getDestroy() || xr_strcmp(weapon->cNameSect().c_str(), m_xrr_want_weapon.c_str()) != 0)
        return;

    const u32 state = weapon->GetState();
    if (state != weapon->GetNextState() || (state != CWeapon::eIdle && state != CWeapon::eReload))
        return;

    // The third-person torso animation reads the state and substate. The owner's
    // reload event is presentation only here, so no ammo or HUD callbacks run.
    const auto& edge = *m_xrr_pending_weapon_state;
    if (edge.state == xrr::WeaponEdgeState::reload)
    {
        clear_remote_fire_pose();
        weapon->m_sub_state = edge.reload_substate;
        if (state != CWeapon::eReload)
        {
            weapon->SetState(CWeapon::eReload);
            weapon->SetNextState(CWeapon::eReload);
        }
    }
    else
        clear_reload_pose(*weapon);
    m_xrr_pending_weapon_state.reset();
}

void CXrrPeerAvatar::clear_remote_fire_pose()
{
    if (m_xrr_fire_anim_until_ms == 0)
        return;
    m_xrr_fire_anim_until_ms = 0;
    if (auto* weapon = smart_cast<CWeapon*>(inventory().ActiveItem());
        weapon && !weapon->getDestroy() && weapon->GetState() == CWeapon::eFire)
    {
        weapon->SetState(CWeapon::eIdle);
        weapon->SetNextState(CWeapon::eIdle);
    }
}

void CXrrPeerAvatar::apply_remote_shot(const xrr::ActorShots& /*shots*/)
{
    if (!g_Alive())
        return;
    if (m_xrr_equipped_known && !m_xrr_want_weapon.empty())
    {
        const u16 want = static_cast<u16>(m_xrr_want_slot);
        if (inventory().GetActiveSlot() != want && inventory().GetNextActiveSlot() != want)
            reconcile_equipped_weapon();
    }
    auto* wpn = smart_cast<CWeaponMagazined*>(inventory().ActiveItem());
    if (!wpn || wpn->getDestroy())
        return;
    wpn->xrr_play_remote_shot();
    if (wpn->GetState() == CWeapon::eIdle && wpn->GetNextState() == CWeapon::eIdle)
    {
        wpn->SetState(CWeapon::eFire);
        wpn->SetNextState(CWeapon::eFire);
        m_xrr_fire_anim_until_ms = Device.dwTimeGlobal + xrr_remote_fire_anim_ms;
    }
    else if (wpn->GetState() == CWeapon::eFire)
    {
        m_xrr_fire_anim_until_ms = Device.dwTimeGlobal + xrr_remote_fire_anim_ms;
    }
}

bool CXrrPeerAvatar::reconcile_equipped_weapon()
{
    if (!m_xrr_equipped_known)
        return true;
    if ((m_xrr_wire_mstate & xrr::xrr_mstate_wounded) != 0)
    {
        CInventory& inv = inventory();
        if (inv.GetActiveSlot() != NO_ACTIVE_SLOT || inv.GetNextActiveSlot() != NO_ACTIVE_SLOT)
            inv.Activate(NO_ACTIVE_SLOT);
        return true;
    }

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
    m_xrr_pending_weapon_state.reset();
    clear_remote_fire_pose();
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

void CXrrPeerAvatar::shedule_Update(u32 DT)
{
    setSVU(OnServer());
    CEntityAlive::shedule_Update(DT);
    if (character_physics_support() && !character_physics_support()->IsRemoved())
        setVisible(TRUE);
    if (m_pPhysics_support)
        m_pPhysics_support->in_shedule_Update(DT);
}

void CXrrPeerAvatar::UpdateCL()
{
    reconcile_weapon_state();
    if (m_xrr_fire_anim_until_ms != 0 && Device.dwTimeGlobal >= m_xrr_fire_anim_until_ms)
        clear_remote_fire_pose();

    advance_smooth_pose(std::clamp(Device.fTimeDelta, 0.f, 0.1f));
    inherited::UpdateCL();

    if (m_xrr_pose_valid && g_Alive() && !Holder())
    {
        Position().set(m_xrr_cur_pos);
        XFORM().c.set(m_xrr_cur_pos);
    }

    if (m_xrr_equipped_known && !m_xrr_want_weapon.empty())
    {
        const u16 want = static_cast<u16>(m_xrr_want_slot);
        if (inventory().GetActiveSlot() != want && inventory().GetNextActiveSlot() != want)
            reconcile_equipped_weapon();
    }
}

void CXrrPeerAvatar::Hit(SHit* pHDS)
{
    if (pHDS && g_Alive() && pHDS->power > 0.f && pHDS->whoID != ID())
        xrr::on_host_avatar_hit(ID(), *pHDS);
}

void CXrrPeerAvatar::Die(CObject* who)
{
    conditions().SetHealth(0.f);
    CEntityAlive::Die(who);
    ::Sound->play_at_pos(sndDie[Random.randI(SND_DIE_COUNT)], this, Position());
    m_HeavyBreathSnd.stop();
    m_BloodSnd.stop();
    m_DangerSnd.stop();
    m_xrr_phased_gesture.reset();
    m_xrr_emote_sound.destroy();
    mstate_wishful &= ~mcAnyMove;
    mstate_real &= ~mcAnyMove;
}

MotionID CXrrPeerAvatar::xrr_full_body_motion()
{
    IKinematicsAnimated* ka = smart_cast<IKinematicsAnimated*>(Visual());
    return m_xrr_phased_gesture.resolve(ka, m_current_legs, m_xrr_wire_mstate, !g_Alive());
}

void CXrrPeerAvatar::apply_peer_anim(const xrr::PeerAnim& anim)
{
    xrr::GestureEdge edge = xrr::GestureEdge::enter;
    std::string_view base;
    if (!xrr::decode_phased_gesture_tag(anim.gesture, edge, base))
        return;

    IKinematicsAnimated* ka = smart_cast<IKinematicsAnimated*>(Visual());
    const std::string base_str(base);
    m_xrr_phased_gesture.on_edge(ka, ID(), base_str.c_str(), edge, m_xrr_wire_mstate);
    if (edge == xrr::GestureEdge::enter && !anim.item_section.empty())
    {
        string_path fn;
        if (FS.exist(fn, "$game_sounds$", anim.item_section.c_str(), ".ogg"))
        {
            m_xrr_emote_sound.destroy();
            m_xrr_emote_sound.create(anim.item_section.c_str(), st_Effect, sg_SourceType);
            m_xrr_emote_sound.play_at_pos(this, Position());
        }
    }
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

MotionID CXrrPeerAvatar::xrr_head_motion()
{
    if (m_xrr_player_id == 0)
        return MotionID();
    IRenderVisual* vis = Visual();
    if (vis != m_xrr_head_visual)
    {
        m_xrr_head_visual = vis;
        m_xrr_head_talk.invalidate();
        m_xrr_head_idle.invalidate();
        if (auto* ka = vis ? smart_cast<IKinematicsAnimated*>(vis) : nullptr)
        {
            m_xrr_head_talk = ka->ID_Cycle_Safe("head_talk_0");
            m_xrr_head_idle = ka->ID_Cycle_Safe("head_idle_0");
        }
    }
    const bool talking = xrr::is_voice_talking(m_xrr_player_id);
    if (talking)
    {
        m_xrr_was_talking = true;
        return m_xrr_head_talk;
    }
    if (m_xrr_was_talking)
    {
        m_xrr_was_talking = false;
        return m_xrr_head_idle;
    }
    return MotionID();
}
