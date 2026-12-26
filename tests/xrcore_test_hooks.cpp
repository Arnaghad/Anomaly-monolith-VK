#include "xrCore.h"

// Extern globals/hooks referenced by xrCore (normally defined in xrEngine / xrGame).
enum Console_mark : int;
bool is_console_mark(Console_mark) { return false; }
void printLuaStack() {}
XRCORE_API u32 build_id = 0;
XRCORE_API LPCSTR build_date = __DATE__;
int get_modded_exes_version() { return 0; }
xr_string get_modded_exes_version_string() { return "0.0-h0"; }
LPCSTR get_modded_exes_name() { return "monolith-vk"; }
