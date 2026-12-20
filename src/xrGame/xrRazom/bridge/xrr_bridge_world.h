#pragma once

#include "xrCore/_stl_extensions.h"

class CSE_ALifeCreatureActor;

namespace xrr
{
enum class BootHold { proceed, wait, abort };

BootHold await_world_cut();
BootHold await_world_create();
void apply_world_create();
void peer_build_begin(xr_vector<u16>& spawns);
void peer_build_end();
bool relocate_join_actor(CSE_ALifeCreatureActor* actor);
bool peer_world_build_active();
void tick_level();
u16 draw_leased_id();
void on_level_unload();
}
