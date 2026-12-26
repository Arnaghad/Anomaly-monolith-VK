-- Run with lua tests/xrr_lan_menu_contract.lua [path to the packaged script].
local peering, in_game = true, true
local init
xrrazom_lan = { is_peering = function() return peering end }
level = { present = function() return in_game end }
ui_events = { BUTTON_CLICKED = 1, MESSAGE_BOX_QUIT_GAME_CLICKED = 2, MESSAGE_BOX_QUIT_WIN_CLICKED = 3 }
ui_main_menu = { main_menu = {
    Update = function() end,
    OnButton_save_clicked = function() return "saved" end,
    OnButton_load_clicked = function() return "loaded" end,
} }
function class(name)
    return function() _G[name] = {} end
end
function RegisterScriptCallback(name, fn)
    if name == "main_menu_on_init" then init = fn end
end

local script_path = arg[1] or "gamedata/scripts/modxml_xrr_lan_menu.script"
dofile(script_path)
on_xml_read()
local function open_menu(has_save)
    local buttons = { btn_load = { enabled = true } }
    if has_save then buttons.btn_save = { enabled = true } end
    for _, button in pairs(buttons) do
        function button:Enable(value) self.enabled = value end
    end
    local menu = {
        xrr_err_box = {},
        shniaga = { FindChild = function(_, name) return buttons[name] end },
        AddCallback = function(self, name, _, fn) self[name] = fn end,
    }
    init(menu)
    assert(buttons.btn_load.enabled == (not peering or not in_game))
    if has_save then assert(buttons.btn_save.enabled == buttons.btn_load.enabled) end
    return menu
end
local peer = open_menu(true)
assert(peer:btn_save() == nil and peer:btn_load() == nil)
open_menu(false)
in_game = false
open_menu(true)
peering, in_game = false, true
local solo = open_menu(true)
assert(solo:btn_save() == "saved" and solo:btn_load() == "loaded")
assert(type(XrrSteamInviteDialog) == "table", "XrrSteamInviteDialog class missing")
assert(type(XrrSteamInviteDialog.Refresh) == "function", "XrrSteamInviteDialog.Refresh missing")
assert(type(XrrSteamInviteDialog.OnInvite) == "function", "XrrSteamInviteDialog.OnInvite missing")
assert(type(XrrLanMenuDialog.OnSteamInvite) == "function", "XrrLanMenuDialog.OnSteamInvite missing")
assert(type(XrrLanMenuDialog.OnSteamOverlay) == "function", "XrrLanMenuDialog.OnSteamOverlay missing")
-- Both layouts can be read repeatedly on UI reload. Only the pause menu gets a shortcut.
function log() end
for _, filename in ipairs({[[ui\ui_mm_main.xml]], [[ui\ui_mm_main_16.xml]]}) do
    local lists = {
        menu_main = {},
        menu_main_last_save = {},
        menu_main_single = {},
        shniaga_wnd = { attr = { y = "419", height = "280" } },
        static_disclaimer = { attr = { y = "640", height = "100" } },
    }
    local xml = {
        query = function(_, name) return {lists[name]} end,
        iterateChildren = function(_, list, fn)
            for i, button in ipairs(list) do if fn(button, i) then break end end
        end,
        getElement = function(_, child) return child end,
        insertElement = function(_, button, list) table.insert(list, button) end,
        getElementAttr = function(_, el) return el.attr end,
        setElementAttr = function(_, el, args)
            for k, v in pairs(args) do el.attr[k] = v end
        end,
    }
    inject_lan_button(filename, xml)
    inject_lan_button(filename, xml)
    assert(#lists.menu_main == 1 and #lists.menu_main_last_save == 1)
    assert(#lists.menu_main_single == 1 and lists.menu_main_single[1].attr.name == "btn_xrr_lan")
    assert(lists.shniaga_wnd.attr.y == "390" and lists.shniaga_wnd.attr.height == "290")
    assert(lists.static_disclaimer.attr.y == "685" and lists.static_disclaimer.attr.height == "80")
end

local state, sid = "idle", nil
function xrrazom_lan.status() return state, false end
function xrrazom_lan.character_status() return "unavailable", "", false end
function xrrazom_lan.is_connecting() return state == "checking" or state == "connecting" end
function xrrazom_lan.cancel_connect()
    if not xrrazom_lan.is_connecting() then return false end
    state = "idle"
    return true
end
function xrrazom_lan.take_pending_steam_join()
    local result = sid
    sid = nil
    return result
end
function xrrazom_lan.join_auto(target)
    assert(target == "76561198000000001" and level.present())
    state = "checking"
    return true
end
setmetatable(XrrLanMenuDialog, {__call = function(cls, owner)
    return setmetatable({
        owner = owner,
        ShowDialog = function() end, HideDialog = function() end,
    }, {__index = cls})
end})
DIK_keys = {DIK_ESCAPE = 1}
ui_events.WINDOW_KEY_PRESSED = 1
solo:btn_xrr_lan()
assert(solo.xrr_lan_menu)
state = "connecting"
assert(solo.xrr_lan_menu:OnKeyboard(DIK_keys.DIK_ESCAPE, ui_events.WINDOW_KEY_PRESSED))
assert(state == "idle" and not solo.xrr_lan_menu)
sid = "76561198000000001"
ui_main_menu.main_menu.Update(solo)
assert(state == "checking" and solo.xrr_lan_menu and not sid)
state = "connected"
function xrrazom_lan.world_join_status() return "booting" end
ui_main_menu.main_menu.Update(solo)
assert(state == "connected" and not solo.xrr_lan_menu)
solo:btn_xrr_lan()
assert(solo.xrr_lan_menu)
solo.xrr_lan_menu:Close()
assert(state == "connected" and not solo.xrr_lan_menu)

local function strings(lang)
    local dir = assert(script_path:match("^(.*[/\\])scripts[/\\]"))
    local file = assert(io.open(dir .. "configs/text/" .. lang .. "/ui_xrr_lan.xml", "r"))
    local xml = file:read("*a")
    file:close()
    local keys = {}
    for id in xml:gmatch('<string%s+id="([^"]+)"') do
        assert(not keys[id], "duplicate " .. lang .. " key " .. id)
        keys[id] = true
    end
    assert(keys.ui_xrr_lan_btn_join and keys.ui_xrr_lan_btn_cancel_connect)
    return keys
end
local eng, ukr = strings("eng"), strings("ukr")
for id in pairs(eng) do assert(ukr[id], "missing Ukrainian key " .. id) end
for id in pairs(ukr) do assert(eng[id], "missing English key " .. id) end
print("[PASS] xrr_lan_menu_contract")
