#include "../../StdAfx.h"
#include "xrr_phased_gesture.h"
#include "Include/xrRender/KinematicsAnimated.h"
#include "../../actor_defs.h"

namespace xrr
{
namespace
{
pcstr phase_name(u8 phase)
{
    static pcstr names[] = { "none", "in", "idle", "out" };
    return phase < 4 ? names[phase] : "unknown";
}
} // namespace

void XrrPhasedGesture::reset()
{
    m_in.invalidate();
    m_idle.invalidate();
    m_out.invalidate();
    m_action.invalidate();
    m_action_out.invalidate();
    m_motion.invalidate();
    m_phase = eNone;
    m_pending = eExitNone;
    m_seen = false;
    m_armed = false;
    m_ka = nullptr;
}

bool XrrPhasedGesture::plays(pcstr base) const
{
    return active() && base && 0 == xr_strcmp(m_base.c_str(), base);
}

void XrrPhasedGesture::start(EPhase phase, const MotionID& motion)
{
    m_phase = phase;
    m_motion = motion;
    m_pending = eExitNone;
    m_seen = false;
    Msg("[xrRazom][peer-anim] phased '%s' on %u -> %s", m_base.c_str(), m_owner_id, phase_name(phase));
}

void XrrPhasedGesture::start_out(EExit exit, u32 mstate)
{
    if (mstate & ACTOR_DEFS::mcCrouch)
    {
        if (exit == eExitAction && m_action.valid())
            start(eOut, m_action);
        else
            release("crouched");
        return;
    }

    const MotionID& motion = (exit == eExitAction && m_action_out.valid()) ? m_action_out : m_out;
    if (motion.valid())
        start(eOut, motion);
    else
        release("no out clip");
}

void XrrPhasedGesture::release(pcstr why)
{
    Msg("[xrRazom][peer-anim] phased '%s' on %u released from %s - %s",
        m_base.c_str(), m_owner_id, phase_name(m_phase), why);
    reset();
}

void XrrPhasedGesture::on_edge(IKinematicsAnimated* ka, u16 owner_id, pcstr base, GestureEdge edge, u32 mstate)
{
    if (!base || !base[0])
        return;

    if (edge == GestureEdge::confirm || edge == GestureEdge::exit)
    {
        if (!plays(base))
            return;
        const EExit want = (edge == GestureEdge::confirm) ? eExitAction : eExitOut;
        if (m_phase == eIdle)
            start_out(want, mstate);
        else if (want == eExitOut && (m_phase == eOut || m_pending == eExitOut))
            release("exit");
        else if (m_phase == eIn && (want == eExitAction || m_pending == eExitNone))
            m_pending = want;
        return;
    }

    if (plays(base) && m_phase == eIdle)
        return;
    if (plays(base) && m_phase == eIn)
    {
        m_pending = eExitNone;
        return;
    }

    if (!ka)
        return;

    string256 name;
    xr_sprintf(name, "%s_in", base);
    const MotionID in = ka->ID_Cycle_Safe(name);
    xr_sprintf(name, "%s_idle", base);
    const MotionID idle = ka->ID_Cycle_Safe(name);
    const MotionID single = idle.valid() ? MotionID() : ka->ID_Cycle_Safe(base);
    if (!idle.valid() && !single.valid())
    {
        Msg("![xrRazom][peer-anim] phased '%s' skipped on %u - no idle or single clip in its OMF set",
            base, owner_id);
        reset();
        return;
    }
    xr_sprintf(name, "%s_out", base);
    const MotionID out = ka->ID_Cycle_Safe(name);
    xr_sprintf(name, "%s_action", base);
    const MotionID action = ka->ID_Cycle_Safe(name);
    xr_sprintf(name, "%s_action_out", base);
    const MotionID action_out = ka->ID_Cycle_Safe(name);

    m_in = in;
    m_idle = idle;
    m_out = out;
    m_action = action;
    m_action_out = action_out;
    m_ka = ka;
    m_base = base;
    m_owner_id = owner_id;
    m_armed = false;

    if (single.valid())
        start(eOut, single);
    else if (m_in.valid() && !(mstate & ACTOR_DEFS::mcCrouch))
        start(eIn, m_in);
    else
        start(eIdle, m_idle);
}

MotionID XrrPhasedGesture::resolve(IKinematicsAnimated* ka, const MotionID& current_legs, u32 mstate, bool is_wounded)
{
    if (m_phase == eNone)
        return MotionID();

    if (ka != m_ka)
    {
        release("visual changed");
        return MotionID();
    }

    if (is_wounded)
    {
        release("wounded");
        return MotionID();
    }

    if (m_phase == eIn || m_phase == eOut)
    {
        if (current_legs == m_motion)
            m_seen = true;
        else if (m_seen)
        {
            if (m_phase == eOut)
                release("clip ended");
            else if (m_pending != eExitNone)
                start_out(m_pending, mstate);
            else
                start(eIdle, m_idle);
            if (m_phase == eNone)
                return MotionID();
        }
    }

    if (!(mstate & ACTOR_DEFS::mcAnyMove))
        m_armed = true;
    else if (m_armed)
    {
        release("moved");
        return MotionID();
    }

    return m_motion;
}
} // namespace xrr
