#include "pch_script.h"
#include "map_sticky_pointers.h"
#include "Level.h"
#include "map_manager.h"
#include "map_location.h"
#include "GametaskManager.h"
#include "GameTask.h"
#include "GameTaskDefs.h"
#include "ai_space.h"
#include "script_engine.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace
{
struct SSnapshot
{
	xr_vector<SStickyPointer> entries;
	bool hide_active_task = false;
};

// Main thread only.
xr_vector<SStickyPointer> s_sources[sticky_pointers::eSourceCount];
bool s_hide_active_task[sticky_pointers::eSourceCount] = {};

std::mutex s_lock;
std::shared_ptr<const SSnapshot> s_published;

std::atomic<bool> s_rebase{true};
std::atomic<u32> s_generation{0};

// Pass thread only.
shared_str s_last_active_task;
xr_vector<CMapLocation*> s_handled;

LPCSTR source_name(u8 source)
{
	switch (source)
	{
	case sticky_pointers::eSourceMarks: return "mark";
	case sticky_pointers::eSourcePings: return "ping";
	case sticky_pointers::eSourceParty: return "party";
	default: return "";
	}
}

::luabind::object script_sticky_list()
{
	lua_State* L = ai().script_engine().lua();
	::luabind::object list = ::luabind::newtable(L);
	if (!g_pGameLevel)
		return list;

	xr_vector<CMapLocation*> seen;
	int i = 0;
	for (const SStickyPointer& e : sticky_pointers::published())
	{
		CMapLocation* ml = sticky_pointers::resolve(e);
		if (!ml || !ml->GetLevelName().size() || std::find(seen.begin(), seen.end(), ml) != seen.end())
			continue;
		seen.push_back(ml);

		string32 id;
		xr_sprintf(id, "%llu", static_cast<unsigned long long>(e.kind == SStickyPointer::ePoint ? e.point_id : u64(e.object_id)));
		::luabind::object entry = ::luabind::newtable(L);
		entry["source"] = source_name(e.source);
		entry["id"] = (LPCSTR)id;
		entry["rgb"] = e.rgb;
		entry["level"] = ml->GetLevelName().c_str();
		entry["pos"] = ml->GetLastPosition();
		const GameGraph::_GRAPH_ID gvid = ml->RouteVertex();
		if (gvid != GameGraph::_GRAPH_ID(-1))
			entry["gvid"] = u32(gvid);
		list[++i] = entry;
	}
	return list;
}
} // namespace

CMapLocation* sticky_pointers::resolve(const SStickyPointer& e)
{
	if (!g_pGameLevel)
		return NULL;
	if (e.kind == SStickyPointer::ePoint)
		return Level().MapManager().GetPointLocation(e.point_kind, e.point_id);
	return Level().MapManager().GetMapLocation(e.spot_type, e.object_id);
}

void sticky_pointers::publish(ESource source, xr_vector<SStickyPointer>&& entries, bool hide_active_task)
{
	for (SStickyPointer& e : entries)
		e.source = u8(source);
	s_sources[source] = std::move(entries);
	s_hide_active_task[source] = hide_active_task;

	auto snap = std::make_shared<SSnapshot>();
	for (int i = 0; i < eSourceCount; ++i)
	{
		snap->entries.insert(snap->entries.end(), s_sources[i].begin(), s_sources[i].end());
		snap->hide_active_task |= s_hide_active_task[i];
	}

	std::lock_guard<std::mutex> guard(s_lock);
	s_published = std::move(snap);
}

void sticky_pointers::rebase_active_task()
{
	s_rebase = true;
}

u32 sticky_pointers::active_task_generation()
{
	return s_generation;
}

xr_vector<SStickyPointer> sticky_pointers::published()
{
	std::lock_guard<std::mutex> guard(s_lock);
	return s_published ? s_published->entries : xr_vector<SStickyPointer>();
}

void sticky_pointers::update()
{
	if (Device.Paused() || !g_pGameLevel)
		return;

	if (s_rebase.exchange(false))
		s_last_active_task = g_active_task_id;
	else if (s_last_active_task != g_active_task_id)
	{
		s_last_active_task = g_active_task_id;
		++s_generation;
	}

	std::shared_ptr<const SSnapshot> snap;
	{
		std::lock_guard<std::mutex> guard(s_lock);
		snap = s_published;
	}

	if (snap && snap->hide_active_task)
	{
		CGameTask* active = Level().GameTaskManager().ActiveTask();
		if (CMapLocation* active_ml = active ? active->LinkedMapLocation() : NULL)
			active_ml->DisablePointer();
	}

	s_handled.clear();
	if (snap)
	{
		for (const SStickyPointer& e : snap->entries)
		{
			CMapLocation* ml = resolve(e);
			if (!ml)
				continue;
			if (std::find(s_handled.begin(), s_handled.end(), ml) != s_handled.end())
				continue;
			s_handled.push_back(ml);

			ml->EnablePointer();
			if (e.rgb)
				ml->SetPointerColor(e.rgb);
		}
	}
}

void sticky_pointers::script_register(lua_State* L)
{
	::luabind::module(L, "sticky_pointers")
	[
		::luabind::def("list", &script_sticky_list)
	];
}
