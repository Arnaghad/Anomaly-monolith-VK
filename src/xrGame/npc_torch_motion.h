#pragma once

#include "../xrCore/xrCore.h"
#include <cmath>

// Filter the beam orientation only. The emitter must stay on the head even
// when the owner runs, and the light's right axis must follow the same turn.
class npc_torch_motion
{
public:
    void reset() { initialized = false; }

    void update(Fmatrix& guide, u32 now_ms)
    {
        Fquaternion target;
        target.set(guide).normalize();
        u32 const elapsed = now_ms - last_ms;
        if (!initialized || elapsed > 250 || last_position.distance_to_sqr(guide.c) > 4.f)
            orientation = target;
        else
        {
            // 65 ms time constant, independent of frame rate and yaw wrapping.
            float const alpha = 1.f - std::exp(-float(elapsed) / 65.f);
            Fquaternion next;
            orientation = next.slerp(orientation, target, alpha).normalize();
        }
        last_position = guide.c;
        last_ms = now_ms;
        initialized = true;
        guide.mk_xform(orientation, last_position);
    }

private:
    Fquaternion orientation{};
    Fvector last_position{};
    u32 last_ms = 0;
    bool initialized = false;
};
