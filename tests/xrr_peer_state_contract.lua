local root = assert(arg[1])
log = print
local actor = {id = function() return 0 end}
local store = {quest_01_fetch_count = 3, drx_sl_story = "start", weather_target_id = 12,
    local_note = "A:\nВовк", local_flag = false, local_value = 10.5}
local applied_icon = nil
actor.set_character_icon = function(_, icon) applied_icon = icon end
db = {actor = actor, actor_binder = {character_icon = "ui_inGame2_dolg_2"}, storage = {[0] = {pstor = store}}}
ini_file = function(path)
    assert(path == "misc\\task\\task_manager.ltx")
    return {section_exist = function(_, k) return k == "quest_01" end}
end
game_statistics = {actor_statistics = {kills = {count = 9}},
    actor_visited_levels = {escape = true}, actor_visited_smarts = {base = true}}
local drank, rested = 1500, 3600
actor_status_thirst = {
    save_state = function(t) t.drink = {last_drink = drank} end,
    load_state = function(t) drank = t.drink.last_drink end,
}
actor_status_sleep = {
    save_state = function(t) t.sleep = {last_sleep = rested} end,
    load_state = function(t) rested = t.sleep.last_sleep end,
}
dofile(root .. "/xrr_peer_state.script")
local peer = {shared_snapshot = shared_snapshot, queue_shared = queue_shared}
xrr_peer_state = peer
local first = capture()
assert(first == capture() and not first:find("quest_01") and not first:find("drx_sl"))
local world = shared_snapshot()
assert(world.quest_01_fetch_count == 3 and world.weather_target_id == 12 and world.local_note == nil)
store.local_flag, store.local_value, store.local_note = true, 0, ""
store.quest_01_fetch_count = 8
game_statistics.actor_statistics.kills.count = 1
drank, rested = 0, 0
db.actor_binder.character_icon = "ui_inGame2_no_data"
assert(not restore(first .. "n:drx_sl_story:42\n"))
assert(not restore("s:note:0\n") and not restore("n:key:1\nn:key:2\n"))
assert(not restore("i:other:41\n") and not restore("i:icon:zz\n"))
assert(game_statistics.actor_statistics.kills.count == 1 and store.local_flag)
assert(restore(first) and restore(first))
assert(store.local_flag == false and store.local_note == "A:\nВовк" and store.local_value == 10.5)
assert(game_statistics.actor_statistics.kills.count == 9 and drank == 1500 and rested == 3600)
assert(db.actor_binder.character_icon == "ui_inGame2_dolg_2" and applied_icon == "ui_inGame2_dolg_2")
assert(store.quest_01_fetch_count == 8)
local saved, encoded = {}, nil
alife_storage_manager = {get_state = function() return saved end}
marshal = {encode = function(t) encoded = t return "world" end,
    decode = function(s) assert(s == "world") return encoded end}
dofile(root .. "/xrr_world_mdata.script")
assert(capture_world_create_mdata() == "world")
db.actor = nil
store.quest_01_fetch_count, store.local_note = 1, "personal"
apply_world_create_mdata("world")
assert(not saved.xrr_shared_pstor)
db.actor = actor
flush_shared()
assert(store.quest_01_fetch_count == 8 and store.local_note == "personal")

-- Test capture_show_start_info and validate_peer_character_choice
saved.default_faction = "dolg"
saved.diff_game = {type = 2}
saved.diff_eco = {type = 2}
saved.ironman = {uuid = "test", death_limit = 3, life_feature = true, life_cycle = 72}
saved.enable_timer_mode = 20
saved.opened_routes = true
saved.enable_campfire_mode = true
has_alife_info = function(name) return name == "story_mode_disabled" end
local ss = capture_show_start_info()
assert(ss.faction == "dolg" and ss.difficulty == 2 and ss.economy == 2)
assert(ss.story == false and ss.hardcore == true and ss.hardcore_lives == 3 and ss.hardcore_regen == 72)
assert(ss.routes == true and ss.campfire == true and ss.timer == 20)

local fake_loadout = {
    dolg_loadout = {
        {"dolg_novice_outfit", "false,1,0"},
        {"wpn_fort", "false,1,0"},
        {"medkit", "true,2,100"},
        {"wpn_expensive", "true,1,800,1"},
    },
    dolg_money = { money = 1400 },
    points = { total_points_eco_1 = 1000, total_points_eco_2 = 700, total_points_eco_3 = 400 },
}
local orig_ini = ini_file
ini_file = function(path)
    assert(path == "items\\settings\\new_game_loadouts.ltx")
    return {
        section_exist = function(_, sec) return fake_loadout[sec] ~= nil end,
        line_count = function(_, sec) return fake_loadout[sec] and #fake_loadout[sec] or 0 end,
        r_line = function(_, sec, i) local e = fake_loadout[sec][i + 1] return true, e[1], e[2] end,
        r_float_ex = function(_, sec, k) return fake_loadout[sec] and fake_loadout[sec][k] or nil end,
    }
end
assert(validate_peer_character_choice("dolg", 2, 1400, {"dolg_novice_outfit", "wpn_fort", "medkit", "medkit"}))
local ok, err = validate_peer_character_choice("dolg", 2, 1401, {"dolg_novice_outfit"})
assert(not ok and err == "ui_xrr_lan_character_invalid_loadout")
ok, err = validate_peer_character_choice("dolg", 2, 1400, {"wpn_expensive"})
assert(not ok and err == "ui_xrr_lan_character_invalid_loadout")
ok, err = validate_peer_character_choice("dolg", 2, 1400, {"medkit", "medkit", "medkit"})
assert(not ok and err == "ui_xrr_lan_character_invalid_loadout")
ok, err = validate_peer_character_choice("dolg", 2, 1400, {"unknown_item"})
assert(not ok and err == "ui_xrr_lan_character_invalid_loadout")
ini_file = orig_ini
print("xrr_peer_state_contract PASS")
