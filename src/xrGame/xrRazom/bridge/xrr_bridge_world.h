#pragma once

#include "xrCore/_stl_extensions.h"
#include "xrCore/_vector3d.h"

class CSE_ALifeCreatureActor;
class xrServer;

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
bool is_lan_guest();
bool is_coop_session_active();
bool is_preserving_session_across_unload();
bool is_transition_load_screen_active();
bool is_awaiting_transition_barrier();
bool is_host_transition_barrier_active();
bool suppress_transition_keypress_prompt();
void tick_level();
u16 draw_leased_id();
void on_level_unload();
void on_host_change_level(u16 dest_gvid, u32 dest_lvid, const Fvector& dest_pos, float dest_yaw);
void on_host_load_game();
void on_host_quick_load_begin();
bool request_guest_level_change(u16 dest_gvid, u32 dest_lvid, const Fvector& dest_pos, const Fvector& dest_angles);
bool request_guest_save(const char* save_name);
bool request_guest_load_last_save(const char* save_name = nullptr);
void on_alife_before_save();
void on_alife_after_save(const char* scop_path);
void on_alife_ids_restored(const char* scop_path, xrServer& server);
void on_alife_new_game();
}
