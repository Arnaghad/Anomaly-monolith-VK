#pragma once

struct lua_State;

namespace xrr
{
void register_lan_commands();
void register_lan_lua(lua_State* lua);
void poll_lan();
void close_lan();
void shutdown_lan();
}
