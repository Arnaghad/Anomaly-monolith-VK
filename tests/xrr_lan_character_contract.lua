-- Run with lua tests/xrr_lan_character_contract.lua gamedata/scripts
local root = assert(arg[1])
log = print

local function make_ctrl(name)
    return {
        name = name,
        enabled = true,
        checked = false,
        text = "",
        texture = "",
        shown = true,
        Enable = function(self, v) self.enabled = v end,
        SetCheck = function(self, v) self.checked = v end,
        GetCheck = function(self) return self.checked end,
        SetText = function(self, v) self.text = v end,
        GetText = function(self) return self.text end,
        ClearList = function(self) self.items = {} end,
        AddItem = function(self, label) self.items = self.items or {}; self.items[#self.items + 1] = label end,
        InitTexture = function(self, tex) self.texture = tex end,
        SetStretchTexture = function() end,
        SetWndSize = function() end,
        GetWidth = function() return 100 end,
        GetHeight = function() return 100 end,
        Show = function(self, v) self.shown = v end,
        IsShown = function(self) return self.shown end,
    }
end

local registered_cbs = {}
function RegisterScriptCallback(name, fn)
    registered_cbs[name] = registered_cbs[name] or {}
    registered_cbs[name][#registered_cbs[name] + 1] = fn
end

game = { translate_string = function(id) return "T:" .. tostring(id) end }
level = { present = function() return false end }
device = function() return { pause = function() end } end
exec_console_cmd = function() end
vector2 = function() return { set = function(_, x, y) return {x, y} end } end
random_choice = function(a) return a end
DIK_keys = { DIK_Z = 44, DIK_ESCAPE = 1 }
ui_events = { WINDOW_KEY_PRESSED = 1 }
CUIScriptWnd = { OnKeyboard = function() return false end }

local last_msg_box_text = nil
function CUIMessageBoxEx()
    return {
        InitMessageBox = function() end,
        SetText = function(_, t) last_msg_box_text = t end,
        ShowDialog = function() end,
    }
end

local axr_writes = 0
axr_main = { config = { w_value = function() axr_writes = axr_writes + 1 end, save = function() axr_writes = axr_writes + 1 end } }

ini_sys = {
    sections = {
        stalker_names_private = { name_cnt = 1, last_name_cnt = 1 },
        stalker_names_stalker = { name_cnt = 1, last_name_cnt = 1 },
        dolg_novice_outfit = {},
        wpn_fort = { ammo_class = "ammo_9x18_fmj", slot = 1, animation_slot = 1 },
        medkit = {},
        ammo_9x18_fmj = { box_size = 24 },
    },
    section_exist = function(self, s) return self.sections[s] ~= nil end,
    r_float_ex = function(self, s, k) return self.sections[s] and self.sections[s][k] or nil end,
    r_string_ex = function(self, s, k) return self.sections[s] and self.sections[s][k] or nil end,
}

local char_state = "choosing"
local char_err_key = ""
local submitted_choice = nil
local leave_called = false
local join_state = "idle"
local host_info = {
    level_name = "l05_bar",
    faction = "dolg",
    difficulty = 2,
    economy = 3,
    story = false,
    hardcore = true,
    azazel = false,
    survival = false,
    warfare = false,
    campfire = true,
    routes = true,
    conditions = false,
    hardcore_lives = 3,
    hardcore_regen = 72,
    timer = 20,
}

local peering = false
local returning = false
local pending_choice = nil

xrrazom_lan = {
    is_peering = function() return peering end,
    is_returning_peer = function() return returning end,
    character_status = function() return char_state, host_info.faction, false, char_err_key end,
    clear_character_error = function() char_err_key = "" end,
    show_start_info = function() return host_info end,
    world_join_status = function() return join_state, host_info.level_name, 0, 1 end,
    nickname = function() return "GuestNick" end,
    utf8_to_ui = function(s) return s end,
    select_character = function(choice)
        submitted_choice = choice
        char_state = "submitting"
        return true
    end,
    leave = function() leave_called = true end,
    take_pending_character_choice = function()
        local c = pending_choice
        pending_choice = nil
        return c
    end,
}

local vanilla_calls = {}
local function make_new_game_instance(owner)
    local buttons = {
        btn_faction = make_ctrl("btn_faction"),
        btn_start = make_ctrl("btn_start"),
        btn_back = make_ctrl("btn_back"),
        btn_random = make_ctrl("btn_random"),
        btn_icon = make_ctrl("btn_icon"),
    }
    local inst = {
        owner = owner,
        access = true,
        selected_faction = "stalker",
        selected_icon = "ui_inGame2_dolg_1",
        selected_money = 1400,
        selected_difficulty = "st_diff_1",
        selected_economy = "st_econ_1",
        selected_map = "random_location",
        table_faction = { stalker = true, dolg = true },
        table_hardcore_lives = { {1, "life"}, {3, "lives"} },
        table_hardcore_regen = { {nil, "off"}, {72, "days"} },
        table_timer = { {nil, "off"}, {20, "mins"} },
        dialog = { FindChild = function(_, name) return buttons[name] end },
        character_name = make_ctrl("character_name"),
        box_map = make_ctrl("box_map"),
        list_map = make_ctrl("list_map"),
        list_difficulty = make_ctrl("list_difficulty"),
        list_economy = make_ctrl("list_economy"),
        ck_story = make_ctrl("ck_story"),
        ck_hardcore = make_ctrl("ck_hardcore"),
        ck_azazel_mode = make_ctrl("ck_azazel_mode"),
        ck_survival = make_ctrl("ck_survival"),
        ck_warfare = make_ctrl("ck_warfare"),
        ck_campfire = make_ctrl("ck_campfire"),
        ck_routes = make_ctrl("ck_routes"),
        ck_conditions = make_ctrl("ck_conditions"),
        list_hardcore_lives = make_ctrl("list_hardcore_lives"),
        list_hardcore_regen = make_ctrl("list_hardcore_regen"),
        list_timer = make_ctrl("list_timer"),
        ck_reset = make_ctrl("ck_reset"),
        CC = {
            inventory = {
                IsShown = function() return true end,
                OnKeyboard = function() end,
                cell = {
                    { section = "dolg_novice_outfit", IsShown = function() return true end, CountChilds = function() return 0 end },
                    { section = "medkit", IsShown = function() return true end, CountChilds = function() return 1 end },
                },
            },
        },
        Register = function() end,
        ShowDialog = function(self) self.shown_dlg = true end,
        HideDialog = function(self) self.shown_dlg = false end,
        Show = function(self, v) self.shown = v end,
    }
    return setmetatable(inst, { __index = ui_mm_faction_select.UINewGame })
end

local vanilla_on_game_load_calls = 0
ui_mm_faction_select = {
    on_game_load = function() vanilla_on_game_load_calls = vanilla_on_game_load_calls + 1 end,
    UINewGame = setmetatable({
        OnFactionClicked = function(self) vanilla_calls.OnFactionClicked = true end,
        OnFactionSelect = function(self, fac) self.selected_faction = fac; vanilla_calls.OnFactionSelect = true end,
        PopupFaction_Show = function(self, st) self.popup_faction_state = st end,
        PopupIcon_Show = function(self, st) self.popup_icon_state = st; self.access = not st end,
        OnSelectMap = function(self) self.selected_map = "hacked" end,
        OnSelectDifficulty = function(self) self.selected_difficulty = "st_diff_3" end,
        OnSelectEconomy = function(self) self.selected_economy = "st_econ_1" end,
        OnSelectHardcoreLives = function() vanilla_calls.lives = true end,
        OnSelectHardcoreRegen = function() vanilla_calls.regen = true end,
        OnSelectTimer = function() vanilla_calls.timer = true end,
        OnCheckSetStory = function() vanilla_calls.story = true end,
        OnCheckSetAzazel = function() vanilla_calls.azazel = true end,
        OnCheckSetWarfare = function() vanilla_calls.warfare = true end,
        OnCheckSetSurvival = function() vanilla_calls.survival = true end,
        OnIconClicked = function(self) self.icon_clicked = true end,
        OnCheckResetList = function(self) self.reset_clicked = true end,
        On_CC_Mouse1 = function(self) self.cc_clicked = true end,
        LoadMap = function(self) self.selected_map = "random_location" end,
        UpdateMap = function(self) self.box_map:InitTexture("fallback") end,
        LoadIcon = function(self, rand) self.selected_icon = rand and "rand_icon" or "def_icon" end,
        LoadLoadout = function(self, rand) self.loadout_randomized = rand end,
        UpdateAll = function(self, _, fac) self.selected_faction = fac; self:LoadIcon(false); self:LoadMap(false) end,
        OnRandomize = function(self) self.selected_faction = "bandit" end,
        OnKeyboard = function(self) self.selected_faction = "zombied"; return false end,
        OnQuit = function(self) vanilla_calls.OnQuit = true end,
        OnStartGame = function(self) self.owner:StartGame() end,
        Update = function(self) self.base_updated = true end,
    }, {
        __call = function(_, owner) return make_new_game_instance(owner) end,
    }),
}

local menu_started_game = false
ui_main_menu = {
    main_menu = {
        Update = function() end,
        IsShown = function() return true end,
        StartGame = function() menu_started_game = true end,
    },
}

dofile(root .. "/modxml_xrr_lan_character.script")
on_xml_read()
local menu = setmetatable({}, { __index = ui_main_menu.main_menu })
for _, fn in ipairs(registered_cbs["main_menu_on_init"]) do fn(menu) end
menu:Update()

local dlg = assert(menu.xrr_lan_character, "peer dialog did not open")
assert(dlg._xrr_peer_mode == true)
assert(dlg.selected_faction == "dolg")
assert(dlg.selected_map == "l05_bar")
assert(dlg.box_map.texture == "ui_new_game_map_l05_bar")
assert(dlg.selected_difficulty == "st_diff_2")
assert(dlg.selected_economy == "st_econ_3")
assert(dlg.ck_story.checked == false and dlg.ck_hardcore.checked == true)
assert(dlg.ck_campfire.checked == true and dlg.ck_routes.checked == true)
assert(dlg.character_name.text == "GuestNick")

-- All locked controls must be disabled; editable controls stay enabled.
for _, locked in ipairs({
    dlg._xrr_btn_faction, dlg.list_map, dlg.list_difficulty, dlg.list_economy,
    dlg.ck_story, dlg.ck_hardcore, dlg.ck_azazel_mode, dlg.ck_survival,
    dlg.ck_warfare, dlg.ck_campfire, dlg.ck_routes, dlg.ck_conditions,
    dlg.list_hardcore_lives, dlg.list_hardcore_regen, dlg.list_timer,
}) do
    assert(locked.enabled == false, "control must be disabled: " .. locked.name)
end
assert(dlg.character_name.enabled == true)
assert(dlg._xrr_btn_icon.enabled == true)
assert(dlg._xrr_btn_random.enabled == true)
assert(dlg._xrr_btn_start.enabled == true)

-- Locked callbacks and DIK_Z must have zero effect.
dlg:OnFactionClicked()
dlg:OnFactionSelect("bandit")
dlg:PopupFaction_Show(true)
dlg:OnSelectMap()
dlg:OnSelectDifficulty()
dlg:OnSelectEconomy()
dlg:OnSelectHardcoreLives()
dlg:OnSelectHardcoreRegen()
dlg:OnSelectTimer()
dlg:OnCheckSetStory()
dlg:OnCheckSetAzazel()
dlg:OnCheckSetWarfare()
dlg:OnCheckSetSurvival()
dlg:OnKeyboard(DIK_keys.DIK_Z, ui_events.WINDOW_KEY_PRESSED)
assert(dlg.selected_faction == "dolg" and dlg.selected_map == "l05_bar")
assert(dlg.selected_difficulty == "st_diff_2" and dlg.selected_economy == "st_econ_3")
assert(dlg.popup_faction_state == false and not next(vanilla_calls))

-- OnRandomize changes ONLY name, icon, and loadout.
dlg:OnRandomize()
assert(dlg.selected_faction == "dolg" and dlg.selected_map == "l05_bar")
assert(dlg.selected_difficulty == "st_diff_2" and dlg.selected_economy == "st_econ_3")
assert(dlg.selected_icon == "rand_icon" and dlg.loadout_randomized == true)
assert(dlg.character_name.text == "T:name_private_0 T:lname_private_0")

-- OnStartGame submits via xrrazom_lan.select_character without touching axr_main or owner:StartGame.
dlg.character_name:SetText("  Вовк  ")
dlg:OnStartGame()
assert(submitted_choice and submitted_choice.faction == "dolg")
assert(submitted_choice.name == "Вовк" and submitted_choice.icon == "rand_icon")
assert(submitted_choice.money == 1400 and #submitted_choice.loadout == 3)
assert(axr_writes == 0 and not menu_started_game)
assert(dlg._xrr_submitting == true and dlg._xrr_btn_start.enabled == false)

-- Host rejection restores editable state and shows error.
char_state = "choosing"
char_err_key = "ui_xrr_err_duplicate_nickname"
dlg:Update()
assert(dlg._xrr_submitting == false and dlg._xrr_btn_start.enabled == true)
assert(last_msg_box_text == "T:ui_xrr_err_duplicate_nickname")

-- Solo UINewGame instance still works unmodified.
local solo_owner = { StartGame = function() menu_started_game = true end }
local solo_dlg = ui_mm_faction_select.UINewGame(solo_owner)
solo_dlg:OnFactionSelect("freedom")
assert(solo_dlg.selected_faction == "freedom")
solo_dlg:OnStartGame()
assert(menu_started_game == true)

-- Transition to loading closes peer dialog immediately.
join_state = "loading"
menu:Update()
assert(menu.xrr_lan_character == nil and dlg.shown_dlg == false)

-- Test xrr_core on_game_load bypass and character application order.
local call_order = {}
local spawned = {}
local saved_state = {}
alife_storage_manager = { get_state = function() return saved_state end }
local fake_se_actor = {
    set_profile_name = function(_, p) call_order[#call_order + 1] = "profile:" .. p end,
    set_character_name = function(_, n) call_order[#call_order + 1] = "name:" .. n end,
}
alife = function() return { actor = function() return fake_se_actor end } end
local actor_money = 999
db = {
    actor_binder = {},
    actor = {
        set_character_community = function(_, c) call_order[#call_order + 1] = "comm:" .. c end,
        set_character_icon = function(_, i) call_order[#call_order + 1] = "icon:" .. i end,
        money = function() return actor_money end,
        give_money = function(_, delta) actor_money = actor_money + delta end,
    },
}
alife_create_item = function(sec, _, extra)
    spawned[#spawned + 1] = { sec = sec, ammo = extra and extra.ammo }
    return { id = #spawned }
end
xrr_peer_state = { flush_shared = function() end }
registered_cbs["on_game_load"] = {}
registered_cbs["actor_on_first_update"] = {}
dofile(root .. "/xrr_core.script")

peering = true
ui_mm_faction_select.on_game_load()
assert(vanilla_on_game_load_calls == 0)
peering = false
ui_mm_faction_select.on_game_load()
assert(vanilla_on_game_load_calls == 1)

peering = true
returning = false
pending_choice = {
    faction = "dolg",
    name = "Вовк",
    icon = "ui_inGame2_dolg_1",
    money = 1400,
    loadout = {"dolg_novice_outfit", "wpn_fort", "medkit"},
}
on_game_start()
for _, fn in ipairs(registered_cbs["on_game_load"]) do fn() end
assert(call_order[1] == "name:GuestNick")
assert(call_order[2] == "comm:actor_dolg")
assert(call_order[3] == "profile:actor_dolg")
assert(call_order[4] == "name:Вовк")
assert(call_order[5] == "icon:ui_inGame2_dolg_1")
assert(db.actor_binder.character_icon == "ui_inGame2_dolg_1")
assert(saved_state.default_faction == "dolg")
-- Simulate CActor::net_Spawn overwriting m_money with pTA->m_dwMoney (1) right after on_game_load.
actor_money = 1
for _, fn in ipairs(registered_cbs["actor_on_first_update"]) do fn() end
assert(actor_money == 1400)
-- Confirm single-shot behavior on subsequent updates.
actor_money = 500
for _, fn in ipairs(registered_cbs["actor_on_first_update"]) do fn() end
assert(actor_money == 500)
assert(#spawned == 5)
assert(spawned[4].sec == "ammo_9x18_fmj" and spawned[4].ammo == 24)
assert(spawned[5].sec == "ammo_9x18_fmj" and spawned[5].ammo == 24)
-- Two identical weapons share a total of 50 rounds, including a partial box.
ini_file = function() return {
    r_string_ex = function() end,
    r_float_ex = function() return 25 end,
} end
spawned = {}
pending_choice = { loadout = {"wpn_fort", "wpn_fort"} }
for _, fn in ipairs(registered_cbs["on_game_load"]) do fn() end
assert(#spawned == 5 and spawned[3].ammo == 24 and spawned[4].ammo == 24 and spawned[5].ammo == 2)
returning = true
saved_state.default_faction = nil
host_info.faction = "actor_dolg"
for _, fn in ipairs(registered_cbs["on_game_load"]) do fn() end
assert(saved_state.default_faction == "dolg" and #spawned == 5)
print("[PASS] xrr_lan_character_contract")
