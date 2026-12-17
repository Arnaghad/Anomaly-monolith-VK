#ifndef XRAY_LMARSHAL_H
#define XRAY_LMARSHAL_H

#include <stdint.h>
#include <lua.h>

#ifdef __cplusplus
extern "C" {
#endif

int luaopen_marshal(lua_State *L);
uint64_t lmarshal_get_migrated_closure_count(void);
void lmarshal_reset_migrated_closure_count(void);

#ifdef __cplusplus
}
#endif

#endif /* XRAY_LMARSHAL_H */
