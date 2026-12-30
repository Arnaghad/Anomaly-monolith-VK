local root = assert(arg[1])
log = print

local host_mode, guest_mode = true, false
local sent_accepts, sent_rewards, sent_forced = {}, {}, {}
local given_tasks, skipped_tasks, spawned_items = {}, {}, {}
local actor_money = 0
local pick_calls = 0

local fake_npc = {id = function() return 500 end}
db = {
    actor = {
        id = function() return 0 end,
        afterFirstUpdate = true,
        give_money = function(_, amount) actor_money = actor_money + amount end,
        get_task = function() return nil end,
    },
    storage = {},
}
level = {
    object_by_id = function(id) return id == 500 and fake_npc or nil end,
}
ini_sys = {
    section_exist = function(_, sec) return sec == "medkit" or sec == "bandage" end,
}
parse_names = function(csv)
    local out = {}
    for entry in csv:gmatch("[^,%s]+") do
        out[#out + 1] = entry
    end
    return out
end
alife_create_item = function(sec, owner)
    assert(owner == db.actor)
    spawned_items[#spawned_items + 1] = sec
end
xr_logic = {
    pick_section_from_condlist = function(_, _, cond)
        pick_calls = pick_calls + 1
        if cond == "cond_money" then return "1500" end
        if cond == "cond_items" then return "medkit, invalid_sec, bandage" end
        return nil
    end,
}
task = {completed = 1, fail = 2}
task_objects = {
    CGeneralTask = {
        give_reward = function(self)
            xr_logic.pick_section_from_condlist(db.actor, db.actor, self.reward_money)
            xr_logic.pick_section_from_condlist(db.actor, db.actor, self.reward_item)
        end,
    },
}
local task_info = {
    esc_m_task_1 = {
        id = "esc_m_task_1",
        status = "selected",
        task_giver_id = 500,
        reward_money = "cond_money",
        reward_item = "cond_items",
    },
    esc_other = {
        id = "esc_other",
        status = "selected",
        task_giver_id = 600,
    },
}
task_manager = {
    task_ini = {section_exist = function(_, id) return id == "esc_m_task_1" or id == "esc_m_task_2" end},
    get_task_manager = function()
        return {
            task_info = task_info,
            give_task = function(_, id, giver)
                given_tasks[#given_tasks + 1] = {id, giver}
            end,
        }
    end,
    task_callback = function() end,
}
axr_task_manager = {
    available_tasks = {[500] = {"esc_m_task_2"}},
    skip_task = function(id, giver)
        skipped_tasks[#skipped_tasks + 1] = {id, giver}
    end,
}
local sent_disguises, sent_comm_rels, sent_factions = {}, {}, {}
xrrazom_lan = {
    is_host = function() return host_mode end,
    is_guest = function() return guest_mode end,
    active_npc_id = function() return 500 end,
    accept_quest = function(npc_id, task_id) sent_accepts[#sent_accepts + 1] = {npc_id, task_id} end,
    notify_forced_task = function(id, st) sent_forced[#sent_forced + 1] = {id, st} end,
    broadcast_quest_reward = function(id, money, items) sent_rewards[#sent_rewards + 1] = {id, money, items} end,
    set_disguise = function(active, comm) sent_disguises[#sent_disguises + 1] = {active, comm} end,
    set_community_relation = function(f, t, v) sent_comm_rels[#sent_comm_rels + 1] = {f, t, v} end,
    set_faction = function(fac) sent_factions[#sent_factions + 1] = fac end,
}
local added_callbacks = {}
AddScriptCallback = function(name)
    added_callbacks[name] = true
end
local actor_disguised = false
local expose_calls = {}
gameplay_disguise = {
    set_disguise = function() return true end,
    reset_disguise = function() return true end,
    set_comm = function(comm) actor_disguised = (comm ~= "stalker") end,
    is_actor_disguised = function() return actor_disguised end,
    get_default_comm = function() return "stalker" end,
    update_default = function() end,
    expose_actor = function(npc, comm, is_enem)
        expose_calls[#expose_calls + 1] = { npc = npc, comm = comm, is_enem = is_enem }
        actor_disguised = false
    end,
}
game_relations = {
    set_factions_community = function() return true end,
    change_faction = function() return true end,
}

local dlg_runs = {}
test_dlg = {
    give_story = function(actor, npc)
        dlg_runs[#dlg_runs + 1] = {actor == db.actor, npc == fake_npc}
    end,
}

dofile(root .. "/xrr_world_sync.script")
on_game_start()
assert(delegate_dialog("test_dlg", "give_story"))

-- Host: capture_quest_list splits available and ongoing for the requested NPC only.
local avail, ongoing = capture_quest_list(500)
assert(#avail == 1 and avail[1] == "esc_m_task_2")
assert(#ongoing == 1 and ongoing[1] == "esc_m_task_1")

-- Host: give_reward records condlist picks once, and task_callback merges pending dialog rewards.
add_pending_dialog_reward("esc_m_task_1", 500, {"bandage", "missing_item"})
task_objects.CGeneralTask.give_reward(task_info.esc_m_task_1)
assert(pick_calls == 2)
task_manager.task_callback({get_id = function() return "esc_m_task_1" end}, task.completed)
assert(pick_calls == 2) -- did not re-roll condlist!
assert(#sent_forced == 1 and sent_forced[1][1] == "esc_m_task_1" and sent_forced[1][2] == "completed")
assert(#sent_rewards == 1)
assert(sent_rewards[1][1] == "esc_m_task_1")
assert(sent_rewards[1][2] == 2000)
assert(sent_rewards[1][3] == "medkit,bandage,bandage")
assert(take_pending_dialog_reward("esc_m_task_1") == nil)

-- Host: accept/skip validation and __dlg delegation.
assert(host_accept_quest(500, "esc_m_task_1"))
assert(not host_accept_quest(500, "unknown_task"))
assert(not host_accept_quest(500, "__dlg:missing.fn"))
assert(host_accept_quest(500, "__dlg:test_dlg.give_story"))
assert(not host_accept_quest(999, "__dlg:test_dlg.give_story")) -- NPC offline
assert(#dlg_runs == 1 and dlg_runs[1][1] and dlg_runs[1][2])
assert(host_skip_quest(500, "esc_m_task_2"))
assert(#skipped_tasks == 1 and skipped_tasks[1][1] == "esc_m_task_2" and skipped_tasks[1][2] == 500)

-- Guest: give_reward blocked, delegated dialog forwards via accept_quest, reward applies valid items only.
host_mode, guest_mode = false, true
assert(not host_accept_quest(500, "esc_m_task_1"))
local prev_picks = pick_calls
task_objects.CGeneralTask.give_reward(task_info.esc_m_task_1)
assert(pick_calls == prev_picks)
test_dlg.give_story(db.actor, fake_npc)
assert(#sent_accepts == 1 and sent_accepts[1][1] == 500 and sent_accepts[1][2] == "__dlg:test_dlg.give_story")
apply_quest_reward("esc_m_task_1", 2000, {"medkit", "bad_sec", "bandage"})
assert(actor_money == 2000)
assert(#spawned_items == 2 and spawned_items[1] == "medkit" and spawned_items[2] == "bandage")

-- Stage 5: disguise, faction change, and host-only community relation forwarding.
for _, cb_name in ipairs({
    "xrr_on_pulse_anomaly",
    "xrr_on_level_music",
    "xrr_on_detector_beep",
    "xrr_on_teleport_all",
    "xrr_on_route_opened",
}) do
    assert(added_callbacks[cb_name] == true, "missing AddScriptCallback for " .. cb_name)
end
gameplay_disguise.set_disguise(true, "bandit")
gameplay_disguise.reset_disguise()
assert(#sent_disguises == 2 and sent_disguises[1][1] == true and sent_disguises[1][2] == "bandit")
assert(sent_disguises[2][1] == false and sent_disguises[2][2] == "")
gameplay_disguise.set_comm("bandit")
assert(#sent_disguises == 3 and sent_disguises[3][1] == true and sent_disguises[3][2] == "bandit")
on_disguise_exposed(500)
assert(stage5_state.last_disguise_expose and stage5_state.last_disguise_expose.spotter_npc_id == 500)
assert(#expose_calls == 1 and expose_calls[1].npc == fake_npc and not actor_disguised)
assert(#sent_disguises == 3) -- remote expose must not echo set_disguise back
gameplay_disguise.update_default("freedom")
assert(#sent_factions == 1 and sent_factions[1] == "freedom")
game_relations.change_faction(db.actor, "dolg")
assert(#sent_factions == 2 and sent_factions[2] == "dolg")
game_relations.set_factions_community("stalker", "bandit", -1000)
assert(#sent_comm_rels == 0) -- guest does not emit community relations
host_mode, guest_mode = true, false
game_relations.set_factions_community("stalker", "bandit", -1000)
game_relations.set_factions_community("stalker", "bandit", "enemy")
assert(#sent_comm_rels == 2 and sent_comm_rels[1][1] == "stalker" and sent_comm_rels[1][3] == -1000)
assert(sent_comm_rels[2][3] == -5000)

-- Stage 6: sleep FX, emissions, anomaly zones, pulse, effectors, music, detector beep, teleport, restrictor, routes.
local pp_calls, cam_calls, route_calls, cb_events = {}, {}, {}, {}
level.add_pp_effector = function(name, id, loop) pp_calls[#pp_calls + 1] = { "add", name, id, loop } end
level.set_pp_effector_factor = function(id, factor) pp_calls[#pp_calls + 1] = { "factor", id, factor } end
level.remove_pp_effector = function(id) pp_calls[#pp_calls + 1] = { "remove", id } end
level.add_cam_effector = function(name, id, loop, cb) cam_calls[#cam_calls + 1] = { "add", name, id, loop, cb } end
level.remove_cam_effector = function(id) cam_calls[#cam_calls + 1] = { "remove", id } end
SendScriptCallback = function(name, ...) cb_events[#cb_events + 1] = { name, ... } end
local dyn_updates = 0
bind_anomaly_field = { dyn_anomalies_update = function() dyn_updates = dyn_updates + 1 end }
local surge_starts, surge_ends = 0, 0
local surge_obj = {
    started = false,
    start = function(self) self.started = true; surge_starts = surge_starts + 1 end,
    end_surge = function(self) self.started = false; surge_ends = surge_ends + 1 end,
}
surge_manager = {
    get_surge_manager = function() return surge_obj end,
}
txr_routes = { open_route = function(f, t) route_calls[#route_calls + 1] = { f, t } end }
xr_logic.parse_condlist = function(_, _, _, cond) return cond end

local tips = {}
game = { translate_string = function(id) return "tr:" .. id end }
news_manager = {
    send_tip = function(_, text, _, icon, duration)
        tips[#tips + 1] = { text = text, icon = icon, duration = duration }
    end,
}

on_sleep_waiting(6, 1, 2)
assert(stage6_state.last_sleep_wait and stage6_state.last_sleep_wait.ready_count == 1 and stage6_state.last_sleep_wait.total_count == 2)
assert(#tips == 1 and tips[1].text:find("st_xrr_sleep_waiting", 1, true))
on_sleep_begin(6, 123456789)
assert(stage6_state.last_sleep and stage6_state.last_sleep.hours == 6 and stage6_state.last_sleep_wait == nil)
assert(#pp_calls >= 1 and pp_calls[1][2] == "black.ppe")
assert(#tips == 2 and tips[2].text:find("st_xrr_sleep_begin", 1, true))
on_emission_state(1, 2, 1500, 60000, 42)
assert(stage6_state.emissions[1].phase == 2 and stage6_state.emissions[1].seed == 42)
assert(surge_starts == 1)
assert(#tips == 3 and tips[3].text == "tr:st_xrr_emission_surge_active")
-- Re-delivering the same phase must not spam duplicate UI tips.
on_emission_state(1, 2, 2500, 60000, 42)
assert(#tips == 3)
on_emission_state(1, 0, 0, 0, 42)
assert(surge_ends == 1 and #tips == 4 and tips[4].text == "tr:st_xrr_emission_surge_end")
on_anomaly_zones_sync(5, true)
assert(stage6_state.last_anomaly_gen == 5 and dyn_updates == 1)
on_pulse_anomaly(1200, 1.0, 2.0, 3.0, 1.5)
on_world_effector(1, "surge_fade.ppe", 0.75, 1000, true, false)
on_world_effector(1, "surge_fade.ppe", 0.75, 1000, true, true)
on_world_effector(2, "camera_effects\\earthquake.anm", 1.0, 500, false, false)
assert(#cam_calls == 1 and cam_calls[1][1] == "add")
on_level_music("music\\wasteland2", 4000, false)
assert(stage6_state.last_music.track == "music\\wasteland2" and stage6_state.last_music.offset_ms == 4000)
on_detector_beep(2, 1300, 3.5)
on_teleport_all(99, 10, 200, 1.0, 2.0, 3.0, 0.5, 50.0)
assert(stage6_state.last_teleport and stage6_state.last_teleport.request_id == 99)
on_restrictor_effect(500, 1, "cond_money")
on_route_opened("l01_escape", "l02_garbage")
assert(stage6_state.routes["l01_escape->l02_garbage"] == true)
assert(#route_calls == 1 and route_calls[1][1] == "l01_escape" and route_calls[1][2] == "l02_garbage")
assert(#cb_events >= 4)

-- Stage 7: PDA map spots/tombstones, squads, news, screen msg, stats, rankings, stash reveal, RF, radio, achievements, encyclopedia.
for _, cb_name in ipairs({
    "xrr_on_map_spot_delta",
    "xrr_on_squad_registry",
    "xrr_on_game_news",
    "xrr_on_peer_screen_msg",
    "xrr_on_stat_increment",
    "xrr_on_ranking_response",
    "xrr_on_rf_bind",
    "xrr_on_radio_channel_state",
    "xrr_on_achievement_earned",
    "xrr_on_encyclopedia_unlocked",
}) do
    assert(added_callbacks[cb_name] == true, "missing AddScriptCallback for " .. cb_name)
end

local map_spots_live = {}
level.map_add_object_spot = function(id, spot, hint) map_spots_live[id .. "|" .. spot] = hint end
level.map_remove_object_spot = function(id, spot) map_spots_live[id .. "|" .. spot] = nil end
level.map_has_object_spot = function(id, spot) return map_spots_live[id .. "|" .. spot] and 1 or 0 end
level.map_change_spot_hint = function(id, spot, hint) map_spots_live[id .. "|" .. spot] = hint end

on_map_spot_delta(0, 2, 101, "treasure", "st_stash_1", "inv_box")
assert(map_spots_live["101|treasure"] == "tr:st_stash_1")
on_map_spot_delta(1, 2, 101, "treasure", "", "")
assert(map_spots_live["101|treasure"] == nil)
-- Removed stash spot must NOT resurrect from a stale join snapshot.
on_join_stash_spots({{ box_id = 101, spot_type = "treasure", section = "inv_box", hint = "st_stash_1" }})
assert(map_spots_live["101|treasure"] == nil and stage7_state.removed_spots["101|treasure"] == true)

on_join_squad_registry(1, true, {{ squad_id = 200, commander_id = 201, faction = "stalker", gvid = 77, lvid = 555, x = 1, y = 2, z = 3 }})
on_squad_registry(2, 1, { squad_id = 200, gvid = 78, lvid = 556, x = 10, y = 2, z = 30 })
assert(stage7_state.squads[200].x == 10 and stage7_state.squad_rev == 2)
on_squad_registry(3, 2, { squad_id = 200 })
assert(stage7_state.squads[200] == nil)

local news_calls = {}
db.actor.give_game_news = function(_, cap, msg, tex, delay, show_t, ntype)
    news_calls[#news_calls + 1] = { cap, msg, tex, delay, show_t, ntype }
end
on_game_news("st_cap", "st_body", "ui_icon", 100, 5000, 1, "", true, true)
assert(#news_calls == 1 and news_calls[1][1] == "tr:st_cap" and news_calls[1][2] == "tr:st_body")

local screen_msgs = {}
actor_menu = { set_msg = function(kind, text) screen_msgs[#screen_msgs + 1] = { kind, text } end }
on_peer_screen_msg(1, "Cordon")
assert(#screen_msgs == 1 and screen_msgs[1][2]:find("st_xrr_stash_revealed", 1, true))

local stat_inc_calls = {}
game_statistics = {
    actor_achievements = {},
    increment_statistic = function(k, c) stat_inc_calls[#stat_inc_calls + 1] = { k, c } end,
}
on_stat_increment("killed_stalkers", 2, 10, -5)
assert(#stat_inc_calls == 1 and stat_inc_calls[1][1] == "killed_stalkers" and stat_inc_calls[1][2] == 2)

on_ranking_response(3, {{ name = "Host", rank = 1500 }})
assert(stage7_state.ranking_place == 3 and #stage7_state.rankings == 1)

local stash_rolls = 0
treasure_manager = {
    caches = { [150] = false, [151] = true },
    set_random_stash = function() stash_rolls = stash_rolls + 1 end,
}
assert(on_pda_stash_reveal(150, "hint") == true and stash_rolls == 1)
assert(on_pda_stash_reveal(151, "hint") == false and stash_rolls == 1)

local alife_objs = {}
alife_object = function(id) return alife_objs[id] end
item_radio = { RF_stashes = {}, RF_targets = {} }
on_rf_bind(true, {{ level = "l01_escape", id = 160, freq = 240 }}, {{ id = 161, freq = 180, dist = 200 }}, {})
assert(item_radio.RF_stashes["l01_escape"][160] == 240 and item_radio.RF_targets[161] == nil)
alife_objs[161] = true
on_rf_bind(false, {}, {}, {})
assert(item_radio.RF_targets[161] and item_radio.RF_targets[161].freq == 180)
on_rf_bind(false, {}, {}, { 161 })
assert(item_radio.RF_targets[161] == nil)

on_radio_channel_state(2, 1, "ident_01")
assert(stage7_state.radio_channels[2].track_name == "ident_01")

local achv_rewards = 0
game_achievements = { tourist_rewards = function() achv_rewards = achv_rewards + 1 end }
on_achievement_bulk({ "detective" })
assert(game_statistics.actor_achievements.detective.unlocked == true and achv_rewards == 0)
on_achievement_earned("tourist")
on_achievement_earned("tourist") -- idempotent
assert(game_statistics.actor_achievements.tourist.unlocked == true and achv_rewards == 1)

local enc_unlocked = {}
ui_pda_encyclopedia_tab = {
    unlock_note = function(sec)
        enc_unlocked[sec] = true
        game_statistics.increment_statistic("notes", 1)
    end,
}
local prev_stats = #stat_inc_calls
on_encyclopedia_unlocked("encyclopedia__notes_1")
assert(enc_unlocked["encyclopedia__notes_1"] == true and #stat_inc_calls == prev_stats)

-- Stage 8: txr_mines & request_despawn
local mine_sent = {}
local released_mines = {}
local created_mines = {}
local trigger_calls = 0
local killer_calls = 0
local fx_played = {}
actor_effects = { play_item_fx = function(sfx) fx_played[#fx_played + 1] = sfx end }
CreateTimeEvent = function(_, _, _, fn, id) released_mines[#released_mines + 1] = id; fn(id) end
alife_create = function(sec, pos, lvid, gvid)
    local id = 3000 + #created_mines
    created_mines[#created_mines + 1] = { id = id, sec = sec, lvid = lvid, gvid = gvid }
    return { id = id }
end
txr_mines = {
    _mines = {},
    plant_bomb = function() error("vanilla plant_bomb must not run on guest") end,
    release_item = function(id) released_mines[#released_mines + 1] = "rel:" .. tostring(id) end,
    trigger_mine = function() trigger_calls = trigger_calls + 1 end,
    mine_killer = function() killer_calls = killer_calls + 1 end,
    generic_on_update = function() end,
}
db.actor = {
    position = function() return { x = 1, y = 2, z = 3 } end,
    level_vertex_id = function() return 444 end,
    game_vertex_id = function() return 55 end,
}
xrrazom_lan.is_guest = function() return true end
xrrazom_lan.is_host = function() return false end
xrrazom_lan.send_mine_plant = function(sec, mode, delay, x, y, z, lvid, gvid)
    mine_sent[#mine_sent + 1] = { sec = sec, mode = mode, delay = delay, lvid = lvid, gvid = gvid }
    return true
end
local despawn_sent = {}
xrrazom_lan.request_despawn = function(id, sec)
    despawn_sent[#despawn_sent + 1] = { id = id, sec = sec }
    return true
end
install_stage8_hooks()
txr_mines.plant_bomb({ section = function() return "mine_new" end, id = function() return 901 end }, 1, 7)
assert(#mine_sent == 1 and mine_sent[1].sec == "mine_new" and mine_sent[1].delay == 7 and fx_played[1] == "mine")
assert(released_mines[1] == 901 and released_mines[2] == "rel:901")
txr_mines.trigger_mine(3000)
txr_mines.mine_killer()
assert(trigger_calls == 0 and killer_calls == 0)

assert(request_despawn(2550, "item_sleepbag") == true and #despawn_sent == 1 and despawn_sent[1].id == 2550)
assert(request_despawn(0, "actor") == false and #despawn_sent == 1)

xrrazom_lan.is_guest = function() return false end
xrrazom_lan.is_host = function() return true end
assert(on_peer_mine_plant("bad_section", 0, 5, 1, 2, 3, 444, 55) == false and #created_mines == 0)
assert(on_peer_mine_plant("mine_new", 1, 5, 1, 2, 3, 444, 55) == true and #created_mines == 1)
assert(created_mines[1].sec == "mine_new_blow" and txr_mines._mines[3000] ~= nil)
txr_mines.trigger_mine(3000)
assert(trigger_calls == 1)

-- Squad respawn & camp callbacks
local pp_added, pp_removed = {}, {}
level.add_pp_effector = function(name, id, loop) pp_added[#pp_added + 1] = { name, id, loop } end
level.remove_pp_effector = function(id) pp_removed[#pp_removed + 1] = id end
game = game or {}
game.translate_string = function(id) return "tr:" .. tostring(id) end
on_local_respawn_wait(30000, "camp")
assert(#pp_added == 1 and pp_added[1][1] == "black.ppe" and pp_added[1][2] == 106 and pp_added[1][3] == true)
on_local_respawn("camp")
assert(#pp_removed == 1 and pp_removed[1] == 106)
on_squad_wipe()
assert(#pp_removed == 2 and pp_removed[2] == 106)
local camp_msgs, camp_tips = {}, {}
local prev_actor_menu = actor_menu
local prev_news_manager = news_manager
local prev_db_actor = db and db.actor
db = db or {}
db.actor = {}
actor_menu = { set_msg = function(typ, msg, tm) camp_msgs[#camp_msgs + 1] = { typ, msg, tm } end }
news_manager = { send_tip = function(_, text, _, icon) camp_tips[#camp_tips + 1] = { text, icon } end }
local prev_translate = game.translate_string
game.translate_string = function(id)
    if id == "st_xrr_camp_set_news" then return "%s set camp (%s)" end
    return "tr:" .. tostring(id)
end
on_squad_camp_updated("Wolf", "l01_escape")
game.translate_string = prev_translate
actor_menu = prev_actor_menu
news_manager = prev_news_manager
db.actor = prev_db_actor
assert(#camp_msgs == 1 and camp_msgs[1][1] == 1 and camp_msgs[1][3] == 4 and camp_msgs[1][2] == "Wolf set camp (tr:l01_escape)")
assert(#camp_tips == 1 and camp_tips[1][2] == "default" and camp_tips[1][1] == camp_msgs[1][2])

local storage = { se_object = { [501] = { name = "host_item", uses = 2 } } }
local item_name = "host_item"
alife_storage_manager = { get_state = function() return storage end }
alife = function() return { object = function(_, id)
    if id == 501 then return { name = function() return item_name end } end
end } end
marshal = {
    encode = function(t) return "item\0" .. t.uses end,
    decode = function(blob)
        assert(blob == "item\0" .. "2")
        return { name = "host_item", uses = 2 }
    end,
}
local blob = capture_item_data(501)
assert(blob == "item\0" .. "2")
item_name = "guest_item"
assert(capture_item_data(501) == nil)
local applied = 0
SendScriptCallback = function(name, id)
    if name == "xrr_on_item_data_applied" and id == 501 and
       storage.se_object[id].name == "guest_item" and storage.se_object[id].uses == 2 then
        applied = applied + 1
    end
end
assert(not apply_item_data(501, "invalid") and not apply_item_data(502, blob))
assert(applied == 0 and storage.se_object[501].name == "host_item")
assert(apply_item_data(501, blob) and applied == 1)

-- Guest quest dialog/accept/skip/apply_task_update safety tests
do
    local prev_host, prev_guest = host_mode, guest_mode
    local prev_is_host, prev_is_guest = xrrazom_lan.is_host, xrrazom_lan.is_guest
    local prev_accept, prev_skip = xrrazom_lan.accept_quest, xrrazom_lan.skip_quest
    local prev_active = xrrazom_lan.active_npc_id
    local prev_tm_give = task_manager.CRandomTask and task_manager.CRandomTask.give_task
    local g_accepts, g_skips = {}, {}
    local job_descr_ran = false
    local task_give_calls = 0

    host_mode, guest_mode = false, true
    xrrazom_lan.is_host = function() return false end
    xrrazom_lan.is_guest = function() return true end
    xrrazom_lan.active_npc_id = function() return 500 end
    xrrazom_lan.accept_quest = function(npc_id, task_id) g_accepts[#g_accepts + 1] = {npc_id, task_id} end
    xrrazom_lan.skip_quest = function(npc_id, task_id) g_skips[#g_skips + 1] = {npc_id, task_id} end

    dialogs = {
        who_is_npc = function() return fake_npc end,
        last_task_id = "esc_story_1",
        text_npc_has_task = function()
            job_descr_ran = true
            return "host_only"
        end,
        npc_give_task = function() error("must not run local give on guest") end,
        npc_skip_task = function() error("must not run local skip on guest") end,
        drx_sl_dont_has_npc_task = function()
            local nil_giver = nil
            return "drx_sl_task_giver_" .. nil_giver
        end,
        drx_sl_give_sl_task = function()
            local nil_giver = nil
            return "drx_sl_task_giver_" .. nil_giver
        end,
    }
    task_manager.task_ini.r_string_ex = function(_, tid, key)
        if tid == "esc_m_task_2" and key == "job_descr" then return "st_job_2" end
        return nil
    end
    local prev_gt = game.translate_string
    game.translate_string = function(id) return "tr:" .. tostring(id) end
    local prev_alife = alife
    alife = function() return { object = function() return nil end } end

    local fake_engine_task = {
        set_title = function(self, s) assert(type(s) == "string"); self.title = s end,
        set_description = function(self, s) assert(type(s) == "string"); self.descr = s end,
        remove_map_locations = function() end,
        change_map_location = function() end,
    }
    local prev_after_first = db.actor.afterFirstUpdate
    db.actor.afterFirstUpdate = true
    local prev_get_task = db.actor.get_task
    db.actor.get_task = function(_, id) return id == "esc_m_task_2" and fake_engine_task or nil end
    task_objects.CGeneralTask = setmetatable({
        give_task = function() task_give_calls = task_give_calls + 1 end,
    }, {
        __call = function(_, id)
            return {
                id = id,
                title = "t_" .. id,
                descr = "d_" .. id,
                give_task = function() task_give_calls = task_give_calls + 1 end,
            }
        end,
    })
    local prev_tm_get = task_manager.get_task_manager
    local g_task_info = {}
    task_manager.get_task_manager = function()
        return {
            task_info = g_task_info,
            give_task = function() task_give_calls = task_give_calls + 1 end,
        }
    end
    task_manager.CRandomTask = { give_task = function() task_give_calls = task_give_calls + 1 end }
    axr_task_manager.available_tasks[500] = {"esc_m_task_2", "esc_m_task_3"}

    on_game_start()

    -- text_npc_has_task skips on_job_descr on guest
    assert(dialogs.text_npc_has_task(db.actor, fake_npc) == "tr:st_job_2")
    assert(not job_descr_ran)
    -- npc_give_task forwards accept_quest and pops offered task
    dialogs.npc_give_task(db.actor, fake_npc)
    assert(#g_accepts == 1 and g_accepts[1][1] == 500 and g_accepts[1][2] == "esc_m_task_2")
    -- npc_skip_task forwards skip_quest
    dialogs.npc_skip_task(db.actor, fake_npc)
    assert(#g_skips == 1 and g_skips[1][1] == 500 and g_skips[1][2] == "esc_m_task_3")
    -- drx_sl_dont_has_npc_task handles nil giver_id safely
    assert(dialogs.drx_sl_dont_has_npc_task(db.actor, fake_npc) == true)
    -- drx_sl_give_sl_task forwards last_task_id safely without crashing on nil alife object
    dialogs.drx_sl_give_sl_task(db.actor, fake_npc)
    assert(#g_accepts == 2 and g_accepts[2][2] == "esc_story_1" and dialogs.last_task_id == nil)
    -- CRandomTask:give_task on guest forwards to host instead of dropping silently
    task_manager.CRandomTask.give_task(task_manager.get_task_manager(), "esc_m_task_1", 500)
    assert(#g_accepts == 3 and g_accepts[3][2] == "esc_m_task_1")
    -- apply_task_update with existing engine_task does not call give_task() again and handles empty title
    apply_task_update("esc_m_task_2", 1, 65535, 500, "", "")
    assert(task_give_calls == 0 and g_task_info.esc_m_task_2 ~= nil and g_task_info.esc_m_task_2.t == fake_engine_task)

    -- apply_task_update syncs icon, spot, descr, title, and remote target coords
    local applied_icon, applied_loc, applied_target, applied_descr = nil, nil, nil, nil
    local registered_loc = nil
    xrrazom_lan.set_task_target_location = function(id, gvid, x, y, z)
        registered_loc = {id, gvid, x, y, z}
    end
    fake_engine_task.set_icon_name = function(_, ic) applied_icon = ic end
    fake_engine_task.set_description = function(_, d) applied_descr = d end
    fake_engine_task.change_map_location = function(_, sp, tid) applied_loc = sp; applied_target = tid end
    apply_task_update("esc_m_task_2", 2, 1234, 500, "st_t", "st_d", "ui_iconsTotal_mutant", "primary_task_location", 42, 10.0, 2.0, -5.0)
    assert(registered_loc and registered_loc[1] == 1234 and registered_loc[2] == 42)
    assert(applied_icon == "ui_iconsTotal_mutant" and applied_loc == "primary_task_location" and applied_target == 1234)
    assert(applied_descr == "tr:st_d")
    assert(g_task_info.esc_m_task_2.icon == "ui_iconsTotal_mutant" and g_task_info.esc_m_task_2.spot == "primary_task_location")
    xrrazom_lan.set_task_target_location = nil

    -- axr_task_manager.generate_available_tasks handles missing db.storage[npc:id()] safely
    local prev_gen_avail = axr_task_manager.generate_available_tasks
    local prev_gen_flag = axr_task_manager._xrr_gen_hook_installed
    local prev_st_500 = db.storage[500]
    local gen_rand_calls = 0
    db.storage[500] = nil
    axr_task_manager._xrr_gen_hook_installed = nil
    axr_task_manager.generate_available_tasks = function(npc, is_sim)
        local st = db.storage[npc:id()]
        if is_sim and st.dyn_quest_rand == nil then
            gen_rand_calls = gen_rand_calls + 1
            st.dyn_quest_rand = "sim_t1"
        end
        axr_task_manager.available_tasks[npc:id()] = { st.dyn_quest_rand }
    end
    on_game_start()
    axr_task_manager.generate_available_tasks(fake_npc, true)
    assert(axr_task_manager.available_tasks[500][1] == "sim_t1" and gen_rand_calls == 1 and db.storage[500] == nil)
    axr_task_manager.generate_available_tasks(fake_npc, true)
    assert(axr_task_manager.available_tasks[500][1] == "sim_t1" and gen_rand_calls == 1 and db.storage[500] == nil)
    axr_task_manager.generate_available_tasks = prev_gen_avail
    axr_task_manager._xrr_gen_hook_installed = prev_gen_flag
    db.storage[500] = prev_st_500

    -- Restore globals
    alife = prev_alife
    game.translate_string = prev_gt
    db.actor.get_task = prev_get_task
    db.actor.afterFirstUpdate = prev_after_first
    task_manager.get_task_manager = prev_tm_get
    task_manager.CRandomTask = prev_tm_give and { give_task = prev_tm_give } or nil
    dialogs = nil
    xrrazom_lan.is_host, xrrazom_lan.is_guest = prev_is_host, prev_is_guest
    xrrazom_lan.accept_quest, xrrazom_lan.skip_quest = prev_accept, prev_skip
    xrrazom_lan.active_npc_id = prev_active
    host_mode, guest_mode = prev_host, prev_guest
end

print("xrr_world_sync_contract PASS")
