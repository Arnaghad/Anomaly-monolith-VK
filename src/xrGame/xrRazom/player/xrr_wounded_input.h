#pragma once

#include "../../xr_level_controller.h"
#include "../bridge/xrr_bridge_player.h"

// Physical T/Y are handled by the LAN HUD script. Only allow the bound
// game action through to the actor if it is independently safe.
inline bool xrr_wounded_input_blocked(int action)
{
    if (!xrr::is_local_actor_incapacitated())
        return false;
    switch (action)
    {
    case kLEFT: case kRIGHT: case kUP: case kDOWN:
    case kFWD: case kBACK: case kL_STRAFE: case kR_STRAFE:
    case kCROUCH: case kACCEL: case kFREELOOK:
    case kCAM_1: case kCAM_2: case kCAM_3:
    case kCAM_ZOOM_IN: case kCAM_ZOOM_OUT:
    case kTORCH: case kNIGHT_VISION:
    case kPAUSE: case kSCREENSHOT: case kQUIT: case kCONSOLE:
    case kQUICK_SAVE: case kQUICK_LOAD:
    case kCHAT: case kCHAT_TEAM: case kXRR_VOICE_PTT:
        return false;
    default:
        return true;
    }
}
