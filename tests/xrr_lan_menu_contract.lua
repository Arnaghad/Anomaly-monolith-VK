-- Run with lua tests/xrr_lan_menu_contract.lua [path to the packaged script].
local peering, in_game = true, true
local init
xrrazom_lan = { is_peering = function() return peering end }
level = { present = function() return in_game end }
ui_events = { BUTTON_CLICKED = 1, MESSAGE_BOX_QUIT_GAME_CLICKED = 2, MESSAGE_BOX_QUIT_WIN_CLICKED = 3 }
ui_main_menu = { main_menu = {
    OnButton_save_clicked = function() return "saved" end,
    OnButton_load_clicked = function() return "loaded" end,
} }
function class(name)
    return function() _G[name] = {} end
end
function RegisterScriptCallback(name, fn)
    if name == "main_menu_on_init" then init = fn end
end

dofile(arg[1] or "gamedata/scripts/modxml_xrr_lan_menu.script")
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
print("[PASS] xrr_lan_menu_contract")
