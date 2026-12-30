#pragma once

struct lua_State;

namespace xrr
{
void register_lan_commands();
void register_lan_lua(lua_State* lua);
void preinit_steam_for_overlay();
void sync_steam_startup();
void poll_lan();
bool tick_menu(bool active);
void close_lan();
void shutdown_lan();
bool is_transition_load_screen_active();
bool is_awaiting_transition_barrier();
bool is_host_transition_barrier_active();
bool suppress_transition_keypress_prompt();
}
