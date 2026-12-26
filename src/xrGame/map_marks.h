#pragma once

struct lua_State;

struct SMapMark
{
	u32 id = 0;
	shared_str level;
	Fvector pos{};
	u8 icon = 0;
	xr_string text;
	u64 owner = 0;
	u32 argb = 0;
};

// Player-placed map marks. The board belongs to the a-life world: cleared with it, kept in
// the save as m_data.map_marks, shown as point spots on every level's map. One mark can be
// selected, taking the player's arrow from the active task. Main thread only.
class CMapMarkManager
{
public:
	static const u32 max_marks = 256;
	static const u32 max_text = 64;
	static u32 icon_count();
	static LPCSTR spot_type(u32 icon);
	static LPCSTR icon_texture(u32 icon);
	static u32 palette_size();
	static u32 palette_color(u32 index);

	static const u32 requested = u32(-1);
	u32 add(const shared_str& level, const Fvector& pos, u8 icon, LPCSTR text, u32 argb, u64 owner = 0);
	bool change(u32 id, u8 icon, LPCSTR text, u32 argb);
	bool remove(u32 id);

	void apply_upsert(const SMapMark& m);
	void apply_remove(u32 id);
	void apply_snapshot(u32 next_id, const xr_vector<SMapMark>& marks);

	void select(u32 id);
	u32 selected() const { return m_selected; }
	bool select_object(u16 id);
	static bool followable(u16 id);
	u16 selected_object() const { return m_selected_object; }
	bool hides_active_task() const;
	static const shared_str& waypoint_spot_type();
	void on_object_spot_removed(const shared_str& spot_type, u16 id);
	static bool object_point(u16 id, shared_str& level, Fvector& pos);
	bool travel_point(u32 id, Fvector& pos, u32& lvid, u32& gvid) const;
	const SMapMark* get(u32 id) const;
	const xr_map<u32, SMapMark>& marks() const { return m_marks; }
	u32 next_id() const { return m_next_id; }

	void clear();
	void save();
	void load();
	void on_frame();

	static void script_register(lua_State* L);

private:
	void put(const SMapMark& m);
	void erase(u32 id);
	void add_spot(const SMapMark& m);
	void remove_spot(u32 id);
	void set_spot_selected(u32 id, bool selected);
	static bool has_own_spot(u16 id);
	void add_waypoint_spot(u16 id);
	void remove_waypoint_spot(u16 id);
	void set_target(u32 mark, u16 object);
	void rebuild_spots();
	void publish_selection();

	xr_map<u32, SMapMark> m_marks;
	u32 m_next_id = 1;
	u32 m_selected = 0;
	u16 m_selected_object = 0;
	bool m_object_spot_removed = false;
	u32 m_pending_select = 0;
	u32 m_seen_task_generation = 0;
	shared_str m_task_at_select;
	bool m_spots_dirty = true;
};

CMapMarkManager& MapMarks();
