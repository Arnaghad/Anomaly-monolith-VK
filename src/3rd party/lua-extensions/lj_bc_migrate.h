#ifndef XRAY_LJ_BC_MIGRATE_H
#define XRAY_LJ_BC_MIGRATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include <lua.h>

/*
** Returns 1 if [data, len) is a legacy LuaJIT bytecode dump that cannot be
** loaded directly by LuaJIT 2.1 GC64 (either BCDUMP_VERSION == 1 from
** LuaJIT 2.0.x, or BCDUMP_VERSION == 2 without BCDUMP_F_FR2).
** Returns 0 otherwise (including valid GC64 bytecode or Lua source text).
*/
int lj_bc_needs_migration(const char *data, size_t len);

/*
** Translates a legacy LuaJIT 2.0 / 2.1-non-GC64 bytecode dump into equivalent
** Lua source code whose execution produces a closure with the exact same
** parameter count and upvalue slot layout (1..nups).
** On success returns 0 and writes a malloc-allocated NUL-terminated string
** into *out_src (and its byte length into *out_len). Caller must free(*out_src).
** On failure returns non-zero and writes a short diagnostic into errbuf (if non-NULL).
*/
int lj_bc_migrate_to_lua_source(
    const char *data,
    size_t len,
    char **out_src,
    size_t *out_len,
    char *errbuf,
    size_t errbuf_sz);

/*
** Loads a legacy LuaJIT bytecode dump into LuaJIT 2.1 GC64 and leaves the
** migrated Lua closure on top of the stack (ready for lua_setupvalue).
** Returns 0 on success; on error leaves an error message on the stack and
** returns a non-zero Lua error code (LUA_ERRSYNTAX / LUA_ERRRUN / LUA_ERRMEM).
*/
int lj_bc_load_migrated(
    lua_State *L,
    const char *data,
    size_t len,
    const char *chunkname);

#ifdef __cplusplus
}
#endif

#endif /* XRAY_LJ_BC_MIGRATE_H */
