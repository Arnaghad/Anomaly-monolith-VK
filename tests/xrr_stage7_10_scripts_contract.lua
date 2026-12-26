local root = assert(arg[1])

local callbacks = {}
function RegisterScriptCallback(name, fn)
    callbacks[name] = callbacks[name] or {}
    table.insert(callbacks[name], fn)
end
function log() end

-- 1. modxml_xrr_map_spots.script
do
    callbacks = {}
    local env = setmetatable({}, { __index = _G })
    local fn = assert(loadfile(root .. "/modxml_xrr_map_spots.script"))
    setfenv(fn, env)
    fn()
    env.on_xml_read()
    local inserted = {}
    local fake_xml = {
        insertFromXMLString = function(_, s) table.insert(inserted, s) end,
    }
    assert(callbacks.on_xml_read and #callbacks.on_xml_read == 1)
    callbacks.on_xml_read[1]([[ui\map_spots.xml]], fake_xml)
    callbacks.on_xml_read[1]([[ui\map_spots_16.xml]], fake_xml)
    callbacks.on_xml_read[1]([[ui\map_spots_21.xml]], fake_xml)
    callbacks.on_xml_read[1]([[ui\other.xml]], fake_xml)
    assert(#inserted == 6, "expected 6 map spot includes, got " .. #inserted)
    assert(inserted[1]:find("map_spots_xrr.xml", 1, true))
    assert(inserted[2]:find("map_spots_marks.xml", 1, true))
    assert(inserted[3]:find("map_spots_xrr.xml", 1, true))
    assert(inserted[4]:find("map_spots_marks.xml", 1, true))
    assert(inserted[5]:find("map_spots_xrr.xml", 1, true))
    assert(inserted[6]:find("map_spots_marks.xml", 1, true))
end

-- Shared UI helpers for scripts 2 and 4.
game = {
    translate_string = function(s) return "TR:" .. s end,
    world2ui_with_depth = function() return { x = 500, y = 300, z = 10 } end,
}
vector = function()
    return {
        set = function(_, a, b, c)
            if type(a) == "table" then return { x = a.x, y = a.y, z = a.z } end
            return { x = a or 0, y = b or 0, z = c or 0 }
        end,
    }
end
vector2 = function()
    return { set = function(_, x, y) return { x = x, y = y } end }
end
Frect = function()
    return { set = function(self) return self end }
end
DIK_keys = { DIK_ESCAPE = 1, DIK_RETURN = 28, DIK_NUMPADENTER = 156, DIK_F = 33, DIK_T = 20, DIK_Y = 21 }
ui_events = { BUTTON_CLICKED = 1, WINDOW_KEY_PRESSED = 2 }
GetARGB = function(a, r, g, b) return a * 16777216 + r * 65536 + g * 256 + b end
time_global = function() return 1000 end
device = function() return { is_paused = function() return false end, precache_frame = 0 } end

function class(name)
    return function()
        local c = {}
        c.__index = c
        setmetatable(c, {
            __call = function(cls, ...)
                local o = setmetatable({}, cls)
                if o.__init then o:__init(...) end
                return o
            end,
        })
        _G[name] = c
        _G.super = function() end
        return c
    end
end
CUIScriptWnd = { OnKeyboard = function() return false end }

local function mk_ctrl()
    return {
        _text = "", _shown = false, _pos = { x = 0, y = 0 }, _w = 224, _h = 58,
        SetWndRect = function() end, SetAutoDelete = function() end, Enable = function() end,
        GetWidth = function(self) return self._w end, GetHeight = function(self) return self._h end,
        GetWndPos = function(self) return self._pos end, SetWndPos = function(self, p) self._pos = p end,
        SetWndSize = function() end, InitTexture = function() end,
        SetTextureColor = function() end, SetTextColor = function() end,
        Show = function(self, b) self._shown = b end, IsShown = function(self) return self._shown end,
        ShowDialog = function(self) self._shown = true end, HideDialog = function(self) self._shown = false end,
        SetText = function(self, t) self._text = t end, GetText = function(self) return self._text end,
        Register = function() end, AddCallback = function() end,
    }
end
CScriptXmlInit = function()
    return {
        ParseFile = function() end,
        InitStatic = function() return mk_ctrl() end,
        InitTextWnd = function() return mk_ctrl() end,
        InitEditBox = function() return mk_ctrl() end,
        Init3tButton = function() return mk_ctrl() end,
    }
end

-- 2. xrr_map_marks.script
do
    callbacks = {}
    local marks = {}
    local next_id = 1
    local selected_id = 0
    map_marks = {
        icons = function() return { { texture = "t1" }, { texture = "t2" } } end,
        palette = function() return { 0xFFFFCC55, 0xFF55CCFF } end,
        add = function(lvl, pos, icon, txt, argb)
            local id = next_id
            next_id = next_id + 1
            marks[id] = { id = id, level = lvl, pos = pos, icon = icon, text = txt, argb = argb, selected = false }
            return id
        end,
        change = function(id, icon, txt, argb)
            marks[id].icon = icon
            marks[id].text = txt
            marks[id].argb = argb
        end,
        remove = function(id) marks[id] = nil end,
        get = function(id) return marks[id] end,
        select = function(id)
            selected_id = id
            for k, v in pairs(marks) do v.selected = (k == id) end
        end,
        selected_object = function() return 0 end,
    }
    xrrazom_lan = { my_color = function() return 0xFF55CCFF end }
    assert(loadfile(root .. "/xrr_map_marks.script"))()
    for k, v in pairs(mk_ctrl()) do
        if not UIMapMarkDialog[k] then UIMapMarkDialog[k] = v end
    end
    on_game_start()

    local items = {}
    local prop_ui = { AddItem = function(_, txt, tag) table.insert(items, { txt = txt, tag = tag }) end }
    callbacks.on_map_right_click[1](prop_ui, { object_id = 65535, level_name = "l01_escape", pos = { x = 1, y = 2, z = 3 } })
    assert(#items == 1 and items[1].tag == 0x4D4B0001)
    callbacks.map_spot_menu_property_clicked[1](prop_ui, 65535, "l01_escape", "", 0x4D4B0001)
    assert(GUI and GUI:IsShown())
    GUI.input:SetText("Camp Alpha")
    GUI:OnAccept()
    assert(not GUI:IsShown() and marks[1] and marks[1].text == "Camp Alpha" and marks[1].argb == 0xFF55CCFF)

    items = {}
    _G.COnMapMarkRightClick(prop_ui, 1)
    assert(#items == 3)
    _G.COnMapMarkMenuClicked(prop_ui, 1, "", 0x4D4B0002)
    assert(selected_id == 1)
    _G.COnMapMarkMenuClicked(prop_ui, 1, "", 0x4D4B0004)
    assert(GUI:IsShown() and GUI.input:GetText() == "Camp Alpha")
    GUI.input:SetText("Camp Beta")
    GUI:OnAccept()
    assert(marks[1].text == "Camp Beta")
    _G.COnMapMarkMenuClicked(prop_ui, 1, "", 0x4D4B0005)
    assert(marks[1] == nil)
end

-- 3. modxml_xrr_options.script
do
    callbacks = {}
    local selftest_on = false
    local ui_converted = {}
    xrrazom_lan = {
        voice_devices = function() return { "fifine Microphone Аналогове стерео", "Brio 100 Моно" } end,
        utf8_to_ui = function(s)
            ui_converted[#ui_converted + 1] = s
            return "CP1251:" .. s
        end,
        voice_selftest = function(on) selftest_on = on; return true, "" end,
        voice_selftest_active = function() return selftest_on end,
    }
    local coded = false
    ui_options = {
        options = {},
        init_opt_coder = function() coded = true end,
    }
    local env = setmetatable({}, { __index = _G })
    local fn = assert(loadfile(root .. "/modxml_xrr_options.script"))
    setfenv(fn, env)
    fn()
    env.on_xml_read()
    env.on_xml_read() -- idempotent check
    assert(callbacks.on_xml_read and #callbacks.on_xml_read == 1)

    local kb_inserts = {}
    local group_node = { kids = { {}, {} } }
    local fake_xml = {
        query = function(_, sel)
            if sel == "group[name=kb_grp_common]" then return { group_node } end
            return {}
        end,
        insertFromXMLString = function(_, s, parent, idx)
            table.insert(kb_inserts, { s = s, parent = parent, idx = idx })
        end,
    }
    callbacks.on_xml_read[1]([[ui\ui_keybinding.xml]], fake_xml)
    callbacks.on_xml_read[1]([[ui\other.xml]], fake_xml)
    assert(#kb_inserts == 1)
    assert(kb_inserts[1].s == [[<command id="kb_xrr_voice_ptt" exe="xrr_voice_ptt"/>]])
    assert(kb_inserts[1].parent == group_node and kb_inserts[1].idx == 2)

    ui_options.init_opt_coder()
    assert(coded and #ui_options.options == 1 and ui_options.options[1].id == "xrrazom")
    assert(ui_options.options[1].gr[1].id == "xrr_general")
    local voice_page = ui_options.options[1].gr[2]
    assert(voice_page.id == "xrr_voice")

    local dev_opt, test_opt
    for _, o in ipairs(voice_page.gr) do
        if o.id == "xrr_voice_device" then dev_opt = o end
        if o.id == "xrr_voice_selftest" then test_opt = o end
    end
    local devs = dev_opt.content[1]()
    assert(#devs == 3)
    assert(devs[1][1] == "default" and devs[1][2] == "ui_xrr_voice_dev_default")
    assert(devs[2][1] == "fifine Microphone Аналогове стерео")
    assert(devs[2][2] == "CP1251:fifine Microphone Аналогове стерео")
    assert(#ui_converted == 2)

    test_opt.functor_ui[1]()
    assert(selftest_on == true)
    test_opt.functor_ui[1]()
    assert(selftest_on == false)
end

-- 4. xrr_lan_hud.script (Stage 10 voice HUD badges & disconnect cleanup)
do
    callbacks = {}
    local talk_state = { [2] = 1 }
    local mic_state = 1
    local remotes = {
        { id = 100, player_id = 2, nickname = "Wolf", online = true, alive = true, health = 0.8, x = 5, y = 0, z = 0, is_host = false },
    }
    local hud_inst = nil
    db = { actor = { position = function() return { distance_to = function() return 10 end } end } }
    level = {
        map_has_object_spot = function() return 0 end,
        map_add_object_spot = function() end,
        map_remove_object_spot = function() end,
    }
    get_hud = function()
        return {
            AddDialogToRender = function(_, w) hud_inst = w end,
            RemoveDialogToRender = function() hud_inst = nil end,
        }
    end
    xrrazom_lan = {
        online_enabled = function() return true end,
        status = function() return "connected", true end,
        remote_players = function() return remotes end,
        show_party_hud = function() return true end,
        show_names = function() return true end,
        voice_talk_state = function(pid) return talk_state[pid] or 0 end,
        voice_mic_state = function() return mic_state end,
        wounded_status = function() return nil end,
        active_pings = function() return {} end,
    }
    assert(loadfile(root .. "/xrr_lan_hud.script"))()
    for k, v in pairs(mk_ctrl()) do
        if not XrrLanHud[k] then XrrLanHud[k] = v end
    end
    on_game_start()

    callbacks.actor_on_update[1]()
    assert(hud_inst ~= nil)
    assert(hud_inst.party_slots[1].voice_badge:GetText() == "TR:ui_xrr_voice_tag_direct")
    assert(hud_inst.local_mic_panel:IsShown() == true)
    assert(hud_inst.local_mic_text:GetText() == "TR:ui_xrr_voice_mic_on")
    assert(hud_inst.nametags[1]:GetText():find("TR:ui_xrr_voice_tag_direct", 1, true))

    talk_state[2] = 2
    mic_state = 2
    callbacks.actor_on_update[1]()
    assert(hud_inst.party_slots[1].voice_badge:GetText() == "TR:ui_xrr_voice_tag_radio")
    assert(hud_inst.local_mic_text:GetText() == "TR:ui_xrr_voice_mic_muted")

    talk_state[2] = 3
    callbacks.actor_on_update[1]()
    assert(hud_inst.party_slots[1].voice_badge:GetText() == "TR:ui_xrr_voice_tag_muted")

    -- When all peers disconnect while host waits, stale voice UI must be cleared.
    remotes = {}
    callbacks.actor_on_update[1]()
    assert(hud_inst.party_slots[1].voice_badge:GetText() == "", "expected voice_badge cleared on disconnect")
    assert(hud_inst.local_mic_panel:IsShown() == false, "expected local_mic_panel hidden on disconnect")
end

print("[PASS] xrr_stage7_10_scripts_contract")
