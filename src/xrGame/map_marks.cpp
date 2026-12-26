#include "pch_script.h"
#include "map_marks.h"
#include "map_manager.h"
#include "map_location.h"
#include "map_sticky_pointers.h"
#include "Level.h"
#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "xrServer_Objects_ALife.h"
#include "game_graph.h"
#include "level_graph.h"
#include "script_engine.h"
#include "GameTaskDefs.h"
#ifdef XRAY_ENABLE_XRRAZOM
#include "xrRazom/bridge/xrr_bridge_pda.h"
#endif

#include <cstdlib>

using namespace luabind;

namespace
{
inline bool xrr_marks_peer()
{
#ifdef XRAY_ENABLE_XRRAZOM
	return xrr::is_peer_session_for_marks();
#else
	return false;
#endif
}

inline bool xrr_marks_forward(const SMapMark& m, bool remove)
{
#ifdef XRAY_ENABLE_XRRAZOM
	return xrr::forward_map_mark_edit(m.id, m.level.c_str(), m.pos.x, m.pos.y, m.pos.z,
	                                  m.icon, m.text.c_str(), m.argb, remove);
#else
	(void)m; (void)remove;
	return false;
#endif
}

inline void xrr_marks_applied(const SMapMark& m, bool remove)
{
#ifdef XRAY_ENABLE_XRRAZOM
	xrr::on_map_mark_applied_local(m.id, m.level.c_str(), m.pos.x, m.pos.y, m.pos.z,
	                               m.icon, m.text.c_str(), m.owner, m.argb, remove);
#else
	(void)m; (void)remove;
#endif
}

struct SMarkConfig
{
	xr_vector<shared_str> spots;
	xr_vector<shared_str> textures;
	xr_vector<u32> palette;
};

xr_vector<shared_str> read_list(LPCSTR section, LPCSTR key, u32 max_count)
{
	xr_vector<shared_str> items;
	LPCSTR list = pSettings->line_exist(section, key) ? pSettings->r_string(section, key) : "";
	const u32 count = std::min(u32(_GetItemCount(list)), max_count);
	string256 item;
	for (u32 i = 0; i < count; ++i)
		if (*_GetItem(list, i, item))
			items.push_back(item);
	return items;
}

const SMarkConfig& config()
{
	static const SMarkConfig config = [] {
		SMarkConfig c;
		LPCSTR section = "map_marks";
		if (!pSettings->section_exist(section))
			return c;
		c.spots = read_list(section, "spots", 255);
		c.textures = read_list(section, "textures", 255);
		if (c.textures.size() != c.spots.size())
			Msg("! [map_marks] textures has %u entries for %u spots", u32(c.textures.size()), u32(c.spots.size()));
		for (const shared_str& rgb : read_list(section, "palette", 255))
		{
			char* end = nullptr;
			const u32 value = static_cast<u32>(std::strtoul(rgb.c_str(), &end, 16));
			if (end && *end)
				Msg("! [map_marks] palette entry '%s' is not RRGGBB hex", rgb.c_str());
			c.palette.push_back(0xFF000000u | (value & 0x00FFFFFFu));
		}
		return c;
	}();
	return config;
}

CSE_ALifeDynamicObject* find_alife_object(u16 id)
{
	const CALifeSimulator* alife = ai().get_alife();
	return alife && id != u16(-1) ? alife->objects().object(id, true) : NULL;
}

xr_string clamp_text(LPCSTR text)
{
	xr_string s = text ? text : "";
	if (s.size() > CMapMarkManager::max_text)
		s.resize(CMapMarkManager::max_text);
	return s;
}

u32 to_u32(double d)
{
	return (d >= 0.0 && d <= 4294967295.0) ? u32(d) : 0;
}

void set_number(lua_State* L, LPCSTR key, double value)
{
	lua_pushnumber(L, value);
	lua_setfield(L, -2, key);
}

void set_string(lua_State* L, LPCSTR key, LPCSTR value)
{
	lua_pushstring(L, value);
	lua_setfield(L, -2, key);
}

double get_number(lua_State* L, LPCSTR key, double def)
{
	lua_getfield(L, -1, key);
	const double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : def;
	lua_pop(L, 1);
	return v;
}

xr_string get_string(lua_State* L, LPCSTR key)
{
	lua_getfield(L, -1, key);
	xr_string v = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
	lua_pop(L, 1);
	return v;
}

bool push_m_data(lua_State* L)
{
	if (!L)
		return false;
	::luabind::functor<::luabind::object> get_state;
	if (!ai().script_engine().functor("alife_storage_manager.get_state", get_state))
		return false;
	::luabind::object m_data = get_state();
	if (!m_data.is_valid() || m_data.type() != LUA_TTABLE)
		return false;
	m_data.pushvalue();
	return true;
}
} // namespace

u32 CMapMarkManager::icon_count() { return u32(config().spots.size()); }

LPCSTR CMapMarkManager::spot_type(u32 icon)
{
	return icon < icon_count() ? config().spots[icon].c_str() : NULL;
}

LPCSTR CMapMarkManager::icon_texture(u32 icon)
{
	const auto& textures = config().textures;
	return icon < textures.size() ? textures[icon].c_str() : NULL;
}

u32 CMapMarkManager::palette_size() { return u32(config().palette.size()); }

u32 CMapMarkManager::palette_color(u32 index)
{
	return index < palette_size() ? config().palette[index] : 0;
}

CMapMarkManager& MapMarks()
{
	static CMapMarkManager instance;
	return instance;
}

u32 CMapMarkManager::add(const shared_str& level, const Fvector& pos, u8 icon, LPCSTR text, u32 argb, u64 owner)
{
	if (m_marks.size() >= max_marks || !spot_type(icon) || !level.size() || !_valid(pos))
		return 0;

	SMapMark m;
	m.level = level;
	m.pos = pos;
	m.icon = icon;
	m.text = clamp_text(text);
	m.argb = argb;
	if (xrr_marks_forward(m, false))
		return requested;

	m.id = m_next_id;
	m.owner = owner;
	put(m);
	xrr_marks_applied(m, false);
	return m.id;
}

bool CMapMarkManager::change(u32 id, u8 icon, LPCSTR text, u32 argb)
{
	auto it = m_marks.find(id);
	if (it == m_marks.end() || !spot_type(icon))
		return false;

	SMapMark m = it->second;
	m.icon = icon;
	m.text = clamp_text(text);
	m.argb = argb;
	if (xrr_marks_forward(m, false))
		return true;

	put(m);
	xrr_marks_applied(m, false);
	return true;
}

bool CMapMarkManager::remove(u32 id)
{
	auto it = m_marks.find(id);
	if (it == m_marks.end())
		return false;

	const SMapMark m = it->second;
	if (xrr_marks_forward(m, true))
		return true;

	erase(id);
	xrr_marks_applied(m, true);
	return true;
}

void CMapMarkManager::apply_upsert(const SMapMark& m)
{
	if (!m.id || !spot_type(m.icon) || !m.level.size() || !_valid(m.pos))
		return;
	if (!m_marks.count(m.id) && m_marks.size() >= max_marks)
		return;
	put(m);
}

void CMapMarkManager::apply_remove(u32 id)
{
	erase(id);
}

void CMapMarkManager::apply_snapshot(u32 next_id, const xr_vector<SMapMark>& marks)
{
	const u32 keep = m_selected ? m_selected : m_pending_select;
	m_pending_select = 0;
	m_marks.clear();
	m_selected = 0;
	m_next_id = std::max(next_id, u32(1));
	for (const SMapMark& m : marks)
		if (m.id && spot_type(m.icon) && m.level.size() && _valid(m.pos) && m_marks.size() < max_marks)
			m_marks[m.id] = m;
	m_spots_dirty = true;
	if (m_marks.count(keep))
		select(keep);
	else
		publish_selection();
}

void CMapMarkManager::put(const SMapMark& m)
{
	if (m_marks.count(m.id))
		remove_spot(m.id);
	m_marks[m.id] = m;
	m_next_id = std::max(m_next_id, m.id + 1);
	add_spot(m);
}

void CMapMarkManager::erase(u32 id)
{
	if (!m_marks.erase(id))
		return;
	remove_spot(id);
	if (m_selected == id)
		select(0);
}

void CMapMarkManager::select(u32 id)
{
	if (id && !m_marks.count(id))
		return;
	set_target(id, 0);
}

bool CMapMarkManager::select_object(u16 id)
{
	if (id && !followable(id))
		return false;
	set_target(0, id);
	return true;
}

bool CMapMarkManager::followable(u16 id)
{
	CSE_ALifeDynamicObject* o = find_alife_object(id);
	return o && !o->cast_creature_abstract() && !o->cast_trader_abstract() && !o->cast_online_offline_group();
}

void CMapMarkManager::set_target(u32 mark, u16 object)
{
	set_spot_selected(m_selected, false);
	set_spot_selected(mark, true);
	if (object != m_selected_object)
	{
		remove_waypoint_spot(m_selected_object);
		add_waypoint_spot(object);
	}
	m_selected = mark;
	m_selected_object = object;
	m_object_spot_removed = false;
	m_seen_task_generation = sticky_pointers::active_task_generation();
	m_task_at_select = g_active_task_id;
	publish_selection();
}

const shared_str& CMapMarkManager::waypoint_spot_type()
{
	static const shared_str type("xrr_waypoint_location");
	return type;
}

bool CMapMarkManager::object_point(u16 id, shared_str& level, Fvector& pos)
{
	const CSE_ALifeDynamicObject* o = find_alife_object(id);
	if (!o || !ai().get_game_graph() || !ai().game_graph().valid_vertex_id(o->m_tGraphID))
		return false;
	level = ai().game_graph().header().level(ai().game_graph().vertex(o->m_tGraphID)->level_id()).name();
	pos = o->Position();
	return true;
}

bool CMapMarkManager::travel_point(u32 id, Fvector& pos, u32& lvid, u32& gvid) const
{
	const SMapMark* m = get(id);
	if (!m)
		return false;
	GameGraph::_GRAPH_ID vertex;
	if (!nearest_game_vertex_point(m->level, m->pos, vertex, pos, lvid))
		return false;
	gvid = vertex;

	const CLevelGraph* lg = ai().get_level_graph();
	if (g_pGameLevel && m->level == Level().name() && lg && lg->valid_vertex_position(m->pos))
	{
		const u32 node = lg->vertex_id(m->pos);
		if (lg->valid_vertex_id(node))
		{
			lvid = node;
			pos = lg->vertex_position(node);
		}
	}
	return true;
}

const SMapMark* CMapMarkManager::get(u32 id) const
{
	auto it = m_marks.find(id);
	return it == m_marks.end() ? NULL : &it->second;
}

void CMapMarkManager::clear()
{
	const bool peer = xrr_marks_peer();
	m_pending_select = peer ? (m_selected ? m_selected : m_pending_select) : 0;
	if (!peer)
		m_selected_object = 0;
	m_marks.clear();
	m_next_id = 1;
	m_selected = 0;
	m_spots_dirty = true;
	publish_selection();
	sticky_pointers::rebase_active_task();
}

void CMapMarkManager::save()
{
	lua_State* L = ai().script_engine().lua();
	if (!push_m_data(L))
		return;

	if (m_marks.empty() && !m_selected_object)
		lua_pushnil(L);
	else
	{
		lua_createtable(L, (int)m_marks.size(), 3);
		set_number(L, "next_id", m_next_id);
		set_number(L, "selected", m_selected);
		set_number(L, "selected_object", m_selected_object);
		int i = 0;
		for (const auto& it : m_marks)
		{
			const SMapMark& m = it.second;
			string32 owner;
			xr_sprintf(owner, "%llu", static_cast<unsigned long long>(m.owner));

			lua_createtable(L, 0, 9);
			set_number(L, "id", m.id);
			set_string(L, "level", m.level.c_str());
			set_number(L, "x", m.pos.x);
			set_number(L, "y", m.pos.y);
			set_number(L, "z", m.pos.z);
			set_number(L, "icon", m.icon);
			set_string(L, "text", m.text.c_str());
			set_string(L, "owner", owner);
			set_number(L, "argb", m.argb);
			lua_rawseti(L, -2, ++i);
		}
	}
	lua_setfield(L, -2, "map_marks");
	lua_pop(L, 1);
}

void CMapMarkManager::load()
{
	lua_State* L = ai().script_engine().lua();
	if (!push_m_data(L))
		return;

	lua_getfield(L, -1, "map_marks");
	u32 selected_object = lua_istable(L, -1) ? to_u32(get_number(L, "selected_object", 0)) : 0;
	if (selected_object >= u16(-1))
		selected_object = 0;
	if (!xrr_marks_peer())
		m_selected_object = 0;
	if (lua_istable(L, -1) && xrr_marks_peer())
	{
		m_pending_select = to_u32(get_number(L, "selected", 0));
		m_selected_object = u16(selected_object);
	}
	else if (lua_istable(L, -1))
	{
		u32 next_id = std::max(to_u32(get_number(L, "next_id", 1)), u32(1));
		const u32 selected = to_u32(get_number(L, "selected", 0));
		for (int i = 1; m_marks.size() < max_marks; ++i)
		{
			lua_rawgeti(L, -1, i);
			if (!lua_istable(L, -1))
			{
				lua_pop(L, 1);
				break;
			}
			SMapMark m;
			m.id = to_u32(get_number(L, "id", 0));
			m.level = get_string(L, "level").c_str();
			m.pos.set(float(get_number(L, "x", 0)), float(get_number(L, "y", 0)), float(get_number(L, "z", 0)));
			const u32 icon = to_u32(get_number(L, "icon", 0));
			m.icon = u8(icon);
			m.text = clamp_text(get_string(L, "text").c_str());
			m.owner = std::strtoull(get_string(L, "owner").c_str(), nullptr, 10);
			m.argb = to_u32(get_number(L, "argb", palette_color(0)));
			lua_pop(L, 1);

			if (!m.id || icon >= icon_count() || !m.level.size() || !_valid(m.pos) || m_marks.count(m.id))
				continue;
			m_marks[m.id] = m;
			next_id = std::max(next_id, m.id + 1);
		}
		m_next_id = next_id;
		if (m_marks.count(selected))
			select(selected);
		else if (selected_object)
			set_target(0, u16(selected_object));
	}
	lua_pop(L, 2);
	m_spots_dirty = true;
}

void CMapMarkManager::on_frame()
{
	if (!g_pGameLevel)
		return;
	if (m_spots_dirty)
		rebuild_spots();

	const bool spot_removed = m_object_spot_removed;
	m_object_spot_removed = false;
	if (m_selected_object && (!Level().MapManager().HasMapLocation(waypoint_spot_type(), m_selected_object) ||
	                          (spot_removed && !has_own_spot(m_selected_object))))
		select(0);

	if ((m_selected || m_selected_object) && sticky_pointers::active_task_generation() != m_seen_task_generation)
	{
		if (g_active_task_id != m_task_at_select)
			select(0);
		else
			m_seen_task_generation = sticky_pointers::active_task_generation();
	}
}

void CMapMarkManager::add_spot(const SMapMark& m)
{
	if (m_spots_dirty || !g_pGameLevel)
	{
		m_spots_dirty = true;
		return;
	}
	LPCSTR st = spot_type(m.icon);
	if (!st)
		return;
	CPointMapLocation* l = Level().MapManager().AddPointLocation(st, CPointMapLocation::eMark, m.id,
	                                                             m.level, m.pos);
	l->SetSpotColor(m.argb);
	l->SetText(m.text.c_str());
	l->SetSelected(m.id == m_selected);
}

void CMapMarkManager::set_spot_selected(u32 id, bool selected)
{
	if (!id || m_spots_dirty || !g_pGameLevel)
		return;
	if (CPointMapLocation* l = Level().MapManager().GetPointLocation(CPointMapLocation::eMark, id))
		l->SetSelected(selected);
}

void CMapMarkManager::on_object_spot_removed(const shared_str& spot_type, u16 id)
{
	if (m_selected_object && id == m_selected_object && spot_type != waypoint_spot_type())
		m_object_spot_removed = true;
}

bool CMapMarkManager::has_own_spot(u16 id)
{
	for (SLocationKey& key : Level().MapManager().Locations())
		if (key.object_id == id && key.spot_type != waypoint_spot_type())
			return true;
	return false;
}

void CMapMarkManager::add_waypoint_spot(u16 id)
{
	if (!id)
		return;
	if (m_spots_dirty || !g_pGameLevel)
	{
		m_spots_dirty = true;
		return;
	}
	CMapManager& mm = Level().MapManager();
	if (!mm.HasMapLocation(waypoint_spot_type(), id))
		mm.AddObjectLocation(waypoint_spot_type(), id);
}

void CMapMarkManager::remove_waypoint_spot(u16 id)
{
	if (!id)
		return;
	if (m_spots_dirty || !g_pGameLevel)
	{
		m_spots_dirty = true;
		return;
	}
	Level().MapManager().RemoveMapLocation(waypoint_spot_type(), id);
}

void CMapMarkManager::remove_spot(u32 id)
{
	if (m_spots_dirty || !g_pGameLevel)
	{
		m_spots_dirty = true;
		return;
	}
	Level().MapManager().RemovePointLocation(CPointMapLocation::eMark, id);
}

void CMapMarkManager::rebuild_spots()
{
	CMapManager& mm = Level().MapManager();
	xr_vector<CMapLocation*> stale;
	for (SLocationKey& key : mm.Locations())
	{
		if (key.spot_type == waypoint_spot_type())
		{
			stale.push_back(key.location);
			continue;
		}
		if (key.object_id != u16(-1))
			continue;
		CPointMapLocation* l = smart_cast<CPointMapLocation*>(key.location);
		if (l && l->PointKind() == CPointMapLocation::eMark)
			stale.push_back(l);
	}
	for (CMapLocation* l : stale)
		mm.RemoveMapLocation(l);

	m_spots_dirty = false;
	for (const auto& it : m_marks)
		add_spot(it.second);
	if (m_selected_object && !followable(m_selected_object))
		m_selected_object = 0;
	add_waypoint_spot(m_selected_object);
	m_task_at_select = g_active_task_id;
	publish_selection();
}

bool CMapMarkManager::hides_active_task() const
{
	if (m_selected_object)
		return g_pGameLevel && !m_spots_dirty &&
			Level().MapManager().HasMapLocation(waypoint_spot_type(), m_selected_object);
	const SMapMark* m = get(m_selected);
	if (!m || !g_pGameLevel || m_spots_dirty)
		return false;
	if (m->level == Level().name())
		return true;
	CPointMapLocation* l = Level().MapManager().GetPointLocation(CPointMapLocation::eMark, m->id);
	return l && l->Routable();
}

void CMapMarkManager::publish_selection()
{
	xr_vector<SStickyPointer> entries;
	if (m_selected)
	{
		SStickyPointer p;
		p.kind = SStickyPointer::ePoint;
		p.point_kind = CPointMapLocation::eMark;
		p.point_id = m_selected;
		entries.push_back(p);
	}
	else if (m_selected_object)
	{
		SStickyPointer p;
		p.kind = SStickyPointer::eObject;
		p.spot_type = waypoint_spot_type();
		p.object_id = m_selected_object;
		entries.push_back(p);
	}
	sticky_pointers::publish(sticky_pointers::eSourceMarks, std::move(entries), hides_active_task());
}

namespace
{
lua_State* lua() { return ai().script_engine().lua(); }

object nil_object()
{
	object o(lua());
	lua_pushnil(lua());
	o.set();
	return o;
}

object mark_table(const SMapMark& m)
{
	string32 owner;
	xr_sprintf(owner, "%llu", static_cast<unsigned long long>(m.owner));

	object t = newtable(lua());
	t["id"] = m.id;
	t["level"] = m.level.c_str();
	t["pos"] = m.pos;
	t["icon"] = u32(m.icon);
	t["text"] = m.text.c_str();
	t["owner"] = (LPCSTR)owner;
	t["argb"] = m.argb;
	t["selected"] = m.id == MapMarks().selected();
	return t;
}

u32 script_add(LPCSTR level, const Fvector& pos, u32 icon, LPCSTR text, u32 argb)
{
	return icon < CMapMarkManager::icon_count() ? MapMarks().add(level ? level : "", pos, u8(icon), text, argb) : 0;
}

bool script_change(u32 id, u32 icon, LPCSTR text, u32 argb)
{
	return icon < CMapMarkManager::icon_count() && MapMarks().change(id, u8(icon), text, argb);
}

bool script_remove(u32 id) { return MapMarks().remove(id); }
void script_select(u32 id) { MapMarks().select(id); }
u32 script_selected() { return MapMarks().selected(); }
bool script_select_object(u32 id) { return id < u16(-1) && MapMarks().select_object(u16(id)); }
u32 script_selected_object() { return MapMarks().selected_object(); }
bool script_takes_arrow() { return MapMarks().hides_active_task(); }

object script_travel_point(u32 id)
{
	Fvector pos;
	u32 lvid, gvid;
	if (!MapMarks().travel_point(id, pos, lvid, gvid))
		return nil_object();
	object t = newtable(lua());
	t["pos"] = pos;
	t["lvid"] = lvid;
	t["gvid"] = gvid;
	return t;
}

object script_get(u32 id)
{
	const SMapMark* m = MapMarks().get(id);
	return m ? mark_table(*m) : nil_object();
}

object script_list()
{
	object t = newtable(lua());
	int i = 0;
	for (const auto& it : MapMarks().marks())
		t[++i] = mark_table(it.second);
	return t;
}

object script_palette()
{
	object t = newtable(lua());
	for (u32 i = 0; i < CMapMarkManager::palette_size(); ++i)
		t[i + 1] = CMapMarkManager::palette_color(i);
	return t;
}

object script_icons()
{
	object t = newtable(lua());
	for (u32 i = 0; i < CMapMarkManager::icon_count(); ++i)
	{
		object icon = newtable(lua());
		icon["spot"] = CMapMarkManager::spot_type(i);
		LPCSTR texture = CMapMarkManager::icon_texture(i);
		icon["texture"] = texture ? texture : "";
		t[i + 1] = icon;
	}
	return t;
}
} // namespace

void CMapMarkManager::script_register(lua_State* L)
{
	module(L, "map_marks")
	[
		def("add", &script_add),
		def("change", &script_change),
		def("remove", &script_remove),
		def("select", &script_select),
		def("selected", &script_selected),
		def("select_object", &script_select_object),
		def("selected_object", &script_selected_object),
		def("travel_point", &script_travel_point),
		def("takes_arrow", &script_takes_arrow),
		def("get", &script_get),
		def("list", &script_list),
		def("palette", &script_palette),
		def("icons", &script_icons)
	];
}
