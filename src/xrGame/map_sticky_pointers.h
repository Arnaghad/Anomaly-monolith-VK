#pragma once

struct lua_State;
class CMapLocation;

// Map-spot arrows that stay on past the task manager's per-frame DisableAllPointers,
// optionally tinted. Entries are ids, resolved to locations on every pass.
struct SStickyPointer
{
	enum EKind : u8 { ePoint, eObject };

	EKind kind = ePoint;
	u8 point_kind = 0;    // ePoint: CPointMapLocation::PointKind()
	u64 point_id = 0;     // ePoint: CPointMapLocation::PointID()
	shared_str spot_type; // eObject
	u16 object_id = 0;    // eObject
	u32 rgb = 0;          // 0 keeps the spot type's own colour
	u8 source = 0;        // ESource, stamped by publish
};

namespace sticky_pointers
{
enum ESource { eSourceMarks, eSourcePings, eSourceParty, eSourceCount };

void publish(ESource source, xr_vector<SStickyPointer>&& entries, bool hide_active_task);
void rebase_active_task();
u32 active_task_generation();
xr_vector<SStickyPointer> published();
CMapLocation* resolve(const SStickyPointer& e);
void update();
void script_register(lua_State* L);
}
