#include "../../StdAfx.h"
#include "../../Level.h"
#include "../../ZoneCampfire.h"
#include "../../ai_space.h"
#include "../bridge/xrr_bridge_pda.h"
#include "../bridge/xrr_bridge_world_sync.h"
#include "../core/xrr_id_space.h"
#include "xrServerEntities/script_engine.h"
#include "xrr_world_sync.h"

#include <cmath>
#include <deque>
#include <string>

extern "C"
{
#include "lua.h"
}

namespace xrr
{
namespace
{
constexpr std::size_t max_pending_local_interacts = 1024;
constexpr std::size_t max_pending_local_logic = 512;
constexpr std::size_t max_pending_local_tasks = 512;

bool world_sync_active = false;
int suppress_campfire_echo_depth = 0;

std::deque<InteractEvent> pending_local_interacts;
std::deque<LogicSectionEvent> pending_local_logic;
std::deque<TaskSyncEvent> pending_local_tasks;

struct SuppressCampfireEchoGuard
{
    SuppressCampfireEchoGuard() { ++suppress_campfire_echo_depth; }
    ~SuppressCampfireEchoGuard() { --suppress_campfire_echo_depth; }
};

lua_State* push_world_sync_fn(const char* name, int& saved_top)
{
    lua_State* L = ai().script_engine().lua();
    if (!L)
        return nullptr;
    saved_top = lua_gettop(L);
    lua_getglobal(L, "xrr_world_sync");
    if (!lua_istable(L, -1))
    {
        lua_settop(L, saved_top);
        return nullptr;
    }
    lua_getfield(L, -1, name);
    lua_remove(L, -2);
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, saved_top);
        return nullptr;
    }
    return L;
}

std::string read_lua_field_str(lua_State* L, int idx, const char* field)
{
    std::string out;
    lua_getfield(L, idx, field);
    if (lua_isstring(L, -1))
    {
        std::size_t len = 0;
        if (const char* s = lua_tolstring(L, -1, &len); s && len > 0)
            out.assign(s, len);
    }
    lua_pop(L, 1);
    return out;
}

std::uint16_t read_lua_field_u16(lua_State* L, int idx, const char* field, std::uint16_t fallback)
{
    lua_getfield(L, idx, field);
    std::uint16_t out = fallback;
    if (lua_isnumber(L, -1))
    {
        const auto val = lua_tointeger(L, -1);
        if (val >= 0 && val <= 0xffff)
            out = static_cast<std::uint16_t>(val);
    }
    lua_pop(L, 1);
    return out;
}

float read_lua_field_f32(lua_State* L, int idx, const char* field, float fallback = 0.0f)
{
    lua_getfield(L, idx, field);
    float out = fallback;
    if (lua_isnumber(L, -1))
    {
        const double val = lua_tonumber(L, -1);
        if (std::isfinite(val))
            out = static_cast<float>(val);
    }
    lua_pop(L, 1);
    return out;
}

void truncate_utf8(std::string& s, std::size_t max_len)
{
    if (s.size() <= max_len)
        return;
    std::size_t cut = max_len;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
        --cut;
    s.resize(cut);
}

std::size_t estimate_task_entry_bytes(const TaskSnapshotEntry& e)
{
    return 18 + e.task_id.size() + e.title.size() + e.descr.size() + e.icon.size() + e.spot.size() + 16;
}

bool valid_text(std::string_view text, std::size_t max_len, bool allow_empty)
{
    if (!allow_empty && text.empty())
        return false;
    return text.size() <= max_len && text.find('\0') == std::string_view::npos;
}

bool valid_task_entity_id(std::uint16_t id)
{
    return id == no_entity_id || id == 0 || is_leasable_id(id);
}

const char* forced_status_name(ForcedTaskStatus status)
{
    switch (status)
    {
    case ForcedTaskStatus::completed: return "completed";
    case ForcedTaskStatus::failed: return "failed";
    case ForcedTaskStatus::cancelled: return "cancelled";
    }
    return "completed";
}

void apply_task_update_lua(const TaskSnapshotEntry& task)
{
    if (!valid_text(task.task_id, max_task_id_len, false) ||
        !valid_task_entity_id(task.target_id) ||
        !valid_task_entity_id(task.giver_id) ||
        !valid_text(task.title, max_task_text_len, true) ||
        !valid_text(task.descr, max_task_text_len, true) ||
        !valid_text(task.icon, max_task_icon_len, true) ||
        !valid_text(task.spot, max_task_spot_len, true) ||
        !std::isfinite(task.target_x) ||
        !std::isfinite(task.target_y) ||
        !std::isfinite(task.target_z))
        return;

    if (task.target_id != no_entity_id && task.target_gvid != no_entity_id)
        register_remote_task_target(task.target_id, task.target_gvid, task.target_x, task.target_y, task.target_z);

    int top = 0;
    lua_State* L = push_world_sync_fn("apply_task_update", top);
    if (!L)
        return;
    lua_pushlstring(L, task.task_id.data(), task.task_id.size());
    lua_pushinteger(L, task.stage);
    lua_pushinteger(L, task.target_id);
    lua_pushinteger(L, task.giver_id);
    lua_pushlstring(L, task.title.data(), task.title.size());
    lua_pushlstring(L, task.descr.data(), task.descr.size());
    lua_pushlstring(L, task.icon.data(), task.icon.size());
    lua_pushlstring(L, task.spot.data(), task.spot.size());
    lua_pushinteger(L, task.target_gvid);
    lua_pushnumber(L, task.target_x);
    lua_pushnumber(L, task.target_y);
    lua_pushnumber(L, task.target_z);
    if (lua_pcall(L, 12, 0, 0) != 0)
        Msg("![xrRazom] xrr_world_sync.apply_task_update error: %s", lua_tostring(L, -1));
    lua_settop(L, top);
}
}

void on_local_campfire_toggled(std::uint16_t entity_id, bool lit)
{
    if (!world_sync_active || suppress_campfire_echo_depth > 0 || !is_leasable_id(entity_id))
        return;
    if (pending_local_interacts.size() >= max_pending_local_interacts)
        return;
    pending_local_interacts.push_back({entity_id, InteractKind::campfire, static_cast<std::uint8_t>(lit ? 1 : 0)});
}

void set_world_sync_active(bool active)
{
    world_sync_active = active;
    if (!active)
    {
        pending_local_interacts.clear();
        pending_local_logic.clear();
        pending_local_tasks.clear();
    }
}

void reset_world_sync()
{
    world_sync_active = false;
    suppress_campfire_echo_depth = 0;
    pending_local_interacts.clear();
    pending_local_logic.clear();
    pending_local_tasks.clear();
}

std::vector<JoinInteractables> capture_host_interactables()
{
    std::vector<JoinInteractables> bulks;
    if (!g_pGameLevel)
        return bulks;

    JoinInteractables current;
    const u32 count = Level().Objects.o_count();
    for (u32 i = 0; i < count; ++i)
    {
        CObject* obj = Level().Objects.o_get_by_iterator(i);
        if (!obj || obj->getDestroy())
            continue;
        auto* fire = smart_cast<CZoneCampfire*>(obj);
        if (!fire || !is_leasable_id(fire->ID()))
            continue;
        current.entries.push_back({fire->ID(), InteractKind::campfire, static_cast<std::uint8_t>(fire->is_on() ? 1 : 0)});
        if (current.entries.size() >= max_interactables_per_packet)
        {
            bulks.push_back(std::move(current));
            current = {};
        }
    }
    if (!current.entries.empty())
        bulks.push_back(std::move(current));
    return bulks;
}

std::vector<InteractEvent> take_local_interact_events()
{
    std::vector<InteractEvent> out;
    out.reserve(pending_local_interacts.size());
    for (const auto& ev : pending_local_interacts)
        out.push_back(ev);
    pending_local_interacts.clear();
    return out;
}

void apply_remote_interact(const InteractEvent& event)
{
    if (!g_pGameLevel || event.kind != InteractKind::campfire || !is_leasable_id(event.entity_id))
        return;
    CObject* obj = Level().Objects.net_Find(event.entity_id);
    if (!obj || obj->getDestroy())
        return;
    auto* fire = smart_cast<CZoneCampfire*>(obj);
    if (!fire)
        return;
    const bool want_on = event.state != 0;
    if (fire->is_on() == want_on)
        return;

    SuppressCampfireEchoGuard guard;
    if (want_on)
        fire->turn_on_script();
    else
        fire->turn_off_script();
}

void queue_local_logic_section(std::uint16_t entity_id, std::string_view section)
{
    if (!world_sync_active || !is_leasable_id(entity_id) || !valid_text(section, max_logic_section_len, false))
        return;
    if (pending_local_logic.size() >= max_pending_local_logic)
        return;
    pending_local_logic.push_back({entity_id, std::string(section)});
}

std::vector<LogicSectionEvent> capture_host_logic_sections()
{
    std::vector<LogicSectionEvent> result;
    int top = 0;
    lua_State* L = push_world_sync_fn("capture_logic_sections", top);
    if (!L)
        return result;
    if (lua_pcall(L, 0, 1, 0) != 0)
    {
        Msg("![xrRazom] xrr_world_sync.capture_logic_sections error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
        return result;
    }
    if (lua_istable(L, -1))
    {
        const int count = static_cast<int>(lua_objlen(L, -1));
        result.reserve(count > 0 ? static_cast<std::size_t>(count) : 0);
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1))
            {
                const int tbl = lua_gettop(L);
                const u16 id = read_lua_field_u16(L, tbl, "id", no_entity_id);
                std::string section = read_lua_field_str(L, tbl, "section");
                if (is_leasable_id(id) && valid_text(section, max_logic_section_len, false))
                    result.push_back({id, std::move(section)});
            }
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top);
    return result;
}

std::vector<LogicSectionEvent> take_local_logic_sections()
{
    std::vector<LogicSectionEvent> out;
    out.reserve(pending_local_logic.size());
    for (auto& ev : pending_local_logic)
        out.push_back(std::move(ev));
    pending_local_logic.clear();
    return out;
}

void apply_remote_logic_section(const LogicSectionEvent& event)
{
    if (!is_leasable_id(event.entity_id) || !valid_text(event.section, max_logic_section_len, false))
        return;
    int top = 0;
    lua_State* L = push_world_sync_fn("apply_logic_section", top);
    if (!L)
        return;
    lua_pushinteger(L, event.entity_id);
    lua_pushlstring(L, event.section.data(), event.section.size());
    if (lua_pcall(L, 2, 0, 0) != 0)
        Msg("![xrRazom] xrr_world_sync.apply_logic_section error: %s", lua_tostring(L, -1));
    lua_settop(L, top);
}

void queue_local_task_update(TaskSnapshotEntry entry)
{
    if (!world_sync_active || pending_local_tasks.size() >= max_pending_local_tasks)
        return;
    if (!valid_text(entry.task_id, max_task_id_len, false) ||
        !valid_task_entity_id(entry.target_id) ||
        !valid_task_entity_id(entry.giver_id))
        return;
    truncate_utf8(entry.title, max_task_text_len);
    truncate_utf8(entry.descr, max_task_text_len);
    truncate_utf8(entry.icon, max_task_icon_len);
    truncate_utf8(entry.spot, max_task_spot_len);
    if (!std::isfinite(entry.target_x) || !std::isfinite(entry.target_y) || !std::isfinite(entry.target_z))
    {
        entry.target_gvid = no_entity_id;
        entry.target_x = 0.0f;
        entry.target_y = 0.0f;
        entry.target_z = 0.0f;
    }
    pending_local_tasks.emplace_back(TaskUpdate{std::move(entry)});
}

void queue_local_forced_task(ForcedTaskEvent event)
{
    if (!world_sync_active || pending_local_tasks.size() >= max_pending_local_tasks)
        return;
    if (!valid_text(event.task_id, max_task_id_len, false))
        return;
    pending_local_tasks.emplace_back(std::move(event));
}

std::vector<JoinTaskBulk> capture_host_task_bulks()
{
    std::vector<JoinTaskBulk> bulks;
    int top = 0;
    lua_State* L = push_world_sync_fn("capture_active_tasks", top);
    if (!L)
        return bulks;
    if (lua_pcall(L, 0, 1, 0) != 0)
    {
        Msg("![xrRazom] xrr_world_sync.capture_active_tasks error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
        return bulks;
    }
    if (lua_istable(L, -1))
    {
        JoinTaskBulk current;
        std::size_t current_bytes = 0;
        constexpr std::size_t max_task_bulk_bytes = 384 * 1024;
        const int count = static_cast<int>(lua_objlen(L, -1));
        for (int i = 1; i <= count; ++i)
        {
            lua_rawgeti(L, -1, i);
            if (lua_istable(L, -1))
            {
                const int tbl = lua_gettop(L);
                TaskSnapshotEntry entry;
                entry.task_id = read_lua_field_str(L, tbl, "task_id");
                entry.stage = read_lua_field_u16(L, tbl, "stage", 0);
                entry.target_id = read_lua_field_u16(L, tbl, "target_id", no_entity_id);
                entry.giver_id = read_lua_field_u16(L, tbl, "giver_id", no_entity_id);
                entry.title = read_lua_field_str(L, tbl, "title");
                entry.descr = read_lua_field_str(L, tbl, "descr");
                entry.icon = read_lua_field_str(L, tbl, "icon");
                entry.spot = read_lua_field_str(L, tbl, "spot");
                entry.target_gvid = read_lua_field_u16(L, tbl, "target_gvid", no_entity_id);
                entry.target_x = read_lua_field_f32(L, tbl, "target_x", 0.0f);
                entry.target_y = read_lua_field_f32(L, tbl, "target_y", 0.0f);
                entry.target_z = read_lua_field_f32(L, tbl, "target_z", 0.0f);
                truncate_utf8(entry.title, max_task_text_len);
                truncate_utf8(entry.descr, max_task_text_len);
                truncate_utf8(entry.icon, max_task_icon_len);
                truncate_utf8(entry.spot, max_task_spot_len);
                if (valid_text(entry.task_id, max_task_id_len, false) &&
                    valid_task_entity_id(entry.target_id) &&
                    valid_task_entity_id(entry.giver_id))
                {
                    const std::size_t entry_bytes = estimate_task_entry_bytes(entry);
                    if (!current.tasks.empty() &&
                        (current.tasks.size() >= max_tasks_per_bulk || current_bytes + entry_bytes > max_task_bulk_bytes))
                    {
                        bulks.push_back(std::move(current));
                        current = {};
                        current_bytes = 0;
                    }
                    current_bytes += entry_bytes;
                    current.tasks.push_back(std::move(entry));
                }
            }
            lua_pop(L, 1);
        }
        if (!current.tasks.empty())
            bulks.push_back(std::move(current));
    }
    lua_settop(L, top);
    return bulks;
}

std::vector<TaskSyncEvent> take_local_task_events()
{
    std::vector<TaskSyncEvent> out;
    out.reserve(pending_local_tasks.size());
    for (auto& ev : pending_local_tasks)
        out.push_back(std::move(ev));
    pending_local_tasks.clear();
    return out;
}

void apply_remote_task_event(const TaskSyncEvent& event, bool is_host)
{
    if (const auto* bulk = std::get_if<JoinTaskBulk>(&event))
    {
        if (is_host)
            return;
        for (const auto& task : bulk->tasks)
            apply_task_update_lua(task);
    }
    else if (const auto* update = std::get_if<TaskUpdate>(&event))
    {
        if (is_host)
            return;
        apply_task_update_lua(update->task);
    }
    else if (const auto* forced = std::get_if<ForcedTaskEvent>(&event))
    {
        if (!valid_text(forced->task_id, max_task_id_len, false))
            return;
        int top = 0;
        lua_State* L = push_world_sync_fn("apply_forced_task", top);
        if (!L)
            return;
        lua_pushlstring(L, forced->task_id.data(), forced->task_id.size());
        const char* status = forced_status_name(forced->status);
        lua_pushstring(L, status);
        lua_pushboolean(L, is_host ? 1 : 0);
        if (lua_pcall(L, 3, 0, 0) != 0)
            Msg("![xrRazom] xrr_world_sync.apply_forced_task error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
    }
}

namespace
{
void read_lua_string_list(lua_State* L, int idx, std::vector<std::string>& out, std::size_t max_count, std::size_t max_len)
{
    if (!lua_istable(L, idx))
        return;
    const int n = static_cast<int>(lua_objlen(L, idx));
    for (int i = 1; i <= n && out.size() < max_count; ++i)
    {
        lua_rawgeti(L, idx, i);
        if (lua_isstring(L, -1))
        {
            std::size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            if (s && valid_text(std::string_view(s, len), max_len, false))
                out.emplace_back(s, len);
        }
        lua_pop(L, 1);
    }
}
}

QuestListResponse capture_host_quest_list(std::uint16_t npc_id)
{
    QuestListResponse rsp;
    rsp.npc_id = npc_id;
    int top = 0;
    lua_State* L = push_world_sync_fn("capture_quest_list", top);
    if (!L)
        return rsp;
    lua_pushinteger(L, npc_id);
    if (lua_pcall(L, 1, 2, 0) != 0)
    {
        Msg("![xrRazom] xrr_world_sync.capture_quest_list error: %s", lua_tostring(L, -1));
        lua_settop(L, top);
        return rsp;
    }
    read_lua_string_list(L, -2, rsp.available_task_ids, max_quest_list_ids, max_task_id_len);
    read_lua_string_list(L, -1, rsp.ongoing_task_ids, max_quest_list_ids, max_task_id_len);
    lua_settop(L, top);
    return rsp;
}

bool apply_host_quest_accept(std::uint16_t npc_id, std::string_view task_id)
{
    if (!valid_text(task_id, max_task_id_len, false))
        return false;
    int top = 0;
    lua_State* L = push_world_sync_fn("host_accept_quest", top);
    if (!L)
        return false;
    lua_pushinteger(L, npc_id);
    lua_pushlstring(L, task_id.data(), task_id.size());
    bool ok = false;
    if (lua_pcall(L, 2, 1, 0) != 0)
        Msg("![xrRazom] xrr_world_sync.host_accept_quest error: %s", lua_tostring(L, -1));
    else
        ok = lua_toboolean(L, -1) != 0;
    lua_settop(L, top);
    return ok;
}

bool apply_host_quest_skip(std::uint16_t npc_id, std::string_view task_id)
{
    if (!valid_text(task_id, max_task_id_len, false))
        return false;
    int top = 0;
    lua_State* L = push_world_sync_fn("host_skip_quest", top);
    if (!L)
        return false;
    lua_pushinteger(L, npc_id);
    lua_pushlstring(L, task_id.data(), task_id.size());
    bool ok = false;
    if (lua_pcall(L, 2, 1, 0) != 0)
        Msg("![xrRazom] xrr_world_sync.host_skip_quest error: %s", lua_tostring(L, -1));
    else
        ok = lua_toboolean(L, -1) != 0;
    lua_settop(L, top);
    return ok;
}

void apply_guest_quest_list(const QuestListResponse& rsp)
{
    int top = 0;
    lua_State* L = push_world_sync_fn("apply_quest_list", top);
    if (!L)
        return;
    lua_pushinteger(L, rsp.npc_id);
    lua_createtable(L, static_cast<int>(rsp.available_task_ids.size()), 0);
    for (std::size_t i = 0; i < rsp.available_task_ids.size(); ++i)
    {
        lua_pushlstring(L, rsp.available_task_ids[i].data(), rsp.available_task_ids[i].size());
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    lua_createtable(L, static_cast<int>(rsp.ongoing_task_ids.size()), 0);
    for (std::size_t i = 0; i < rsp.ongoing_task_ids.size(); ++i)
    {
        lua_pushlstring(L, rsp.ongoing_task_ids[i].data(), rsp.ongoing_task_ids[i].size());
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    if (lua_pcall(L, 3, 0, 0) != 0)
        Msg("![xrRazom] xrr_world_sync.apply_quest_list error: %s", lua_tostring(L, -1));
    lua_settop(L, top);
}

void apply_guest_quest_reward(const QuestReward& reward)
{
    int top = 0;
    lua_State* L = push_world_sync_fn("apply_quest_reward", top);
    if (!L)
        return;
    lua_pushlstring(L, reward.task_id.data(), reward.task_id.size());
    lua_pushinteger(L, reward.money);
    lua_createtable(L, static_cast<int>(reward.items.size()), 0);
    for (std::size_t i = 0; i < reward.items.size(); ++i)
    {
        lua_pushlstring(L, reward.items[i].data(), reward.items[i].size());
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
    if (lua_pcall(L, 3, 0, 0) != 0)
        Msg("![xrRazom] xrr_world_sync.apply_quest_reward error: %s", lua_tostring(L, -1));
    lua_settop(L, top);
}
}
