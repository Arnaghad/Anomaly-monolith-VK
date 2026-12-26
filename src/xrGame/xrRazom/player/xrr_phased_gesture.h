#pragma once

#include "Include/xrRender/animation_motion.h"
#include "xrr_player_combat.h"

class IKinematicsAnimated;

namespace xrr
{
// A full-body clip family <base>_in / _idle / _out / _action / _action_out, or one
// clip named <base>, which plays as an OUT. The sender sends only edges; phases hand
// off here on the clip-end signal.
class XrrPhasedGesture
{
public:
    bool active() const { return m_phase != eNone; }
    bool plays(pcstr base) const;
    void reset();

    void on_edge(IKinematicsAnimated* ka, u16 owner_id, pcstr base, GestureEdge edge, u32 mstate);
    MotionID resolve(IKinematicsAnimated* ka, const MotionID& current_legs, u32 mstate, bool is_wounded);

private:
    enum EPhase : u8 { eNone, eIn, eIdle, eOut };
    enum EExit : u8 { eExitNone, eExitOut, eExitAction };

    void start(EPhase phase, const MotionID& motion);
    void start_out(EExit exit, u32 mstate);
    void release(pcstr why);

    MotionID m_in, m_idle, m_out, m_action, m_action_out;
    MotionID m_motion;
    EPhase m_phase{ eNone };
    EExit m_pending{ eExitNone };
    bool m_seen{ false };
    bool m_armed{ false };
    IKinematicsAnimated* m_ka{ nullptr };
    shared_str m_base;
    u16 m_owner_id{ u16(-1) };
};
} // namespace xrr
