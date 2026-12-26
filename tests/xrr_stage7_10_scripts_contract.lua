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
    assert(#kb_inserts == 3)
    assert(kb_inserts[1].s == [[<command id="kb_xrr_voice_ptt" exe="xrr_voice_ptt"/>]])
    assert(kb_inserts[1].parent == group_node and kb_inserts[1].idx == 2)
    assert(kb_inserts[2].s == [[<command id="kb_xrr_set_camp" exe="xrr_set_camp"/>]])
    assert(kb_inserts[2].parent == group_node and kb_inserts[2].idx == 2)
    assert(kb_inserts[3].s == [[<command id="kb_xrr_emote" exe="xrr_emote"/>]])
    assert(kb_inserts[3].parent == group_node and kb_inserts[3].idx == 2)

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
    local gen_ids = {}
    for _, o in ipairs(ui_options.options[1].gr[1].gr) do
        gen_ids[o.id] = o
    end
    assert(gen_ids.xrr_nameplate_distance and gen_ids.xrr_nameplate_distance.cmd == "xrr_nameplate_distance")
    assert(gen_ids.xrr_ads_overlay_alpha and gen_ids.xrr_ads_overlay_alpha.cmd == "xrr_ads_overlay_alpha")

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

    -- Row dependency: xrr_nameplate_distance enabled state follows xrr_show_names.
    local show_checked = false
    local track_enabled = true
    local ui_callbacks = {}
    ui_options = {
        options = {},
        _xrr_options_hooked = false,
        init_opt_coder = function() end,
        UIOptions = {
            Reset_opt = function() end,
            Callback_Check = function() end,
        },
    }
    local env2 = setmetatable({}, { __index = _G })
    local fn2 = assert(loadfile(root .. "/modxml_xrr_options.script"))
    setfenv(fn2, env2)
    fn2()
    env2.on_xml_read()
    local fake_dlg = {
        _Check = { ["xrrazom/xrr_general/xrr_show_names"] = { GetCheck = function() return show_checked end } },
        _Track = { ["xrrazom/xrr_general/xrr_nameplate_distance"] = { ctrl = { Enable = function(_, v) track_enabled = v end } } },
    }
    ui_options.UIOptions.Reset_opt(fake_dlg, nil, "xrrazom/xrr_general", nil)
    assert(track_enabled == false)
    show_checked = true
    ui_options.UIOptions.Callback_Check(fake_dlg, nil, "xrrazom/xrr_general", "xrr_show_names", true)
    assert(track_enabled == true)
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

    -- Stage D (#162, E12): nameplate distance fade, ADS lift/opacity, and CHoldProgress rescue ring.
    local proj_calls = 0
    local tag_color, tag_pos
    local ping_color, ping_pos
    local cur_dist = 50
    local cur_time = 1000
    local aiming = false
    local max_np_dist = 100
    local ads_alpha_pct = 15
    local hold_prompt, hold_progress
    _G.time_global = function() return cur_time end
    _G.device = function() return { precache_frame = 0, is_paused = function() return false end, width = 1920, height = 1080 } end
    _G.vector = function()
        return { set = function(self, x, y, z) self.x, self.y, self.z = x, y, z; return self end }
    end
    _G.vector2 = function()
        return { set = function(self, x, y) self.x, self.y = x, y; return self end }
    end
    _G.GetARGB = function(a, r, g, b) return a * 0x1000000 + r * 0x10000 + g * 0x100 + b end
    local function argb_alpha(c) return math.floor(c / 0x1000000) % 256 end

    db.actor.position = function() return { distance_to = function() return cur_dist end } end
    game.world2ui_with_depth = function()
        proj_calls = proj_calls + 1
        return { x = 512, y = 384, z = 10 }
    end
    level.show_hold_progress = function(txt, prog) hold_prompt, hold_progress = txt, prog end
    xrrazom_lan.nameplate_distance = function() return max_np_dist end
    xrrazom_lan.ads_overlay_alpha = function() return ads_alpha_pct end
    xrrazom_lan.is_aiming = function() return aiming end
    xrrazom_lan.wounded_status = function() return { life_state = "alive", has_medkit = true, rescue_hold_ms = 2000 } end
    xrrazom_lan.active_pings = function() return { { kind = 0, hostile = false, level = "", x = 1, y = 1, z = 1, nick = "Ping" } } end

    local orig_np_color = hud_inst.nametags[1].SetTextColor
    local orig_np_pos = hud_inst.nametags[1].SetWndPos
    hud_inst.nametags[1].SetTextColor = function(self, c) tag_color = c; if orig_np_color then orig_np_color(self, c) end end
    hud_inst.nametags[1].SetWndPos = function(self, p) tag_pos = p; if orig_np_pos then orig_np_pos(self, p) end end
    hud_inst.ping_tags[1].SetTextColor = function(_, c) ping_color = c end
    hud_inst.ping_tags[1].SetWndPos = function(_, p) ping_pos = p end

    remotes = {
        { id = 100, player_id = 2, player_id_str = "2", nickname = "Wolf", online = true, alive = true, wounded = true, health = 0.2, x = 1, y = 0, z = 0, is_host = false },
    }
    -- Below 70% distance: full alpha, no ADS lift.
    cur_dist = 50
    callbacks.actor_on_update[1]()
    assert(proj_calls == 2 and argb_alpha(tag_color) == 255 and tag_pos.y == 372)
    assert(argb_alpha(ping_color) == 255 and ping_pos.y == 373)

    -- Within rescue distance (<= 2.5m): CHoldProgress called and flat bar hidden.
    cur_dist = 2.0
    callbacks.actor_on_update[1]()
    assert(hold_prompt ~= nil and hold_progress == 0)
    assert(hud_inst.rescue_bg:IsShown() == false and hud_inst.rescue_fill:IsShown() == false)

    -- At 85% distance: half alpha (fade over outer 30%).
    cur_dist = 85
    callbacks.actor_on_update[1]()
    assert(argb_alpha(tag_color) == 127)

    -- At >= max distance: skipped BEFORE world2ui_with_depth.
    cur_dist = 100
    proj_calls = 0
    callbacks.actor_on_update[1]()
    assert(proj_calls == 1, "expected nametag projection skipped at max distance (only ping projected)")

    -- Aiming near center smoothly lifts and fades both nametag and ping.
    cur_dist = 20
    aiming = true
    for _ = 1, 5 do
        cur_time = cur_time + 50
        callbacks.actor_on_update[1]()
    end
    assert(argb_alpha(tag_color) < 50 and tag_pos.y < 350, "expected ADS fade & lift on nametag")
    assert(argb_alpha(ping_color) < 50 and ping_pos.y < 350, "expected ADS fade & lift on ping")
end

-- 5. Stage D (#158): modxml_xrr_message_box, xrr_patch_inventory Send To stack, burst gift tips
do
    -- 5a. modxml_xrr_message_box idempotent injection
    callbacks = {}
    local mb_inserts = {}
    local mb_present = false
    local mb_xml = {
        query = function(_, sel)
            if sel == "msg_box_xrr_amount" and mb_present then return { {} } end
            return {}
        end,
        insertFromXMLString = function(_, s)
            table.insert(mb_inserts, s)
            mb_present = true
        end,
    }
    local env_mb = setmetatable({}, { __index = _G })
    local fn_mb = assert(loadfile(root .. "/modxml_xrr_message_box.script"))
    setfenv(fn_mb, env_mb)
    fn_mb()
    env_mb.on_xml_read()
    callbacks.on_xml_read[1]([[ui\message_box.xml]], mb_xml)
    callbacks.on_xml_read[1]([[ui\message_box.xml]], mb_xml)
    mb_present = false
    callbacks.on_xml_read[1]([[ui\message_box_16.xml]], mb_xml)
    callbacks.on_xml_read[1]([[ui\other.xml]], mb_xml)
    assert(#mb_inserts == 2, "expected msg_box_xrr_amount injected once per message_box XML")

    -- 5b. xrr_patch_inventory Send To (single unstacked + stack best-condition first + out-of-range warning)
    local sent_gifts = {}
    local tips = {}
    local peer_dist = 2.0
    local cells = {
        [10] = { ID = 10, childs = nil }, -- single unstacked item
        [20] = { ID = 20, childs = { [21] = true, [22] = true } }, -- stack of 3
    }
    local objs = {
        [10] = { id = function() return 10 end, section = function() return "medkit" end, condition = function() return 0.5 end },
        [20] = { id = function() return 20 end, section = function() return "bandage" end, condition = function() return 0.4 end },
        [21] = { id = function() return 21 end, section = function() return "bandage" end, condition = function() return 0.95 end },
        [22] = { id = function() return 22 end, section = function() return "bandage" end, condition = function() return 0.7 end },
    }
    _G.db = { actor = { position = function() return { distance_to_sqr = function() return peer_dist * peer_dist end } end } }
    _G.level = { object_by_id = function(id) return objs[id] end }
    _G.news_manager = { send_tip = function(_, txt) table.insert(tips, txt) end }
    _G.ui_item = { get_sec_name = function(sec) return sec == "bandage" and "Bandage" or (sec == "medkit" and "Medkit" or sec) end }
    _G.xrrazom_lan = {
        status = function() return "connected", false end,
        remote_players = function()
            return { { id = 100, player_id = 42, player_id_str = "76561198000000042", nickname = "Strelok", online = true, alive = true, x = 0, y = 0, z = 0 } }
        end,
        give_item_to_peer = function(pid, iid) table.insert(sent_gifts, { pid = pid, iid = iid }); return true end,
    }
    local box_host_val = ""
    _G.CUIMessageBoxEx = function()
        return {
            InitMessageBox = function() end,
            SetText = function() end,
            SetHost = function(_, v) box_host_val = v end,
            GetHost = function() return box_host_val end,
            ShowDialog = function() end,
        }
    end
    _G.ui_events = { MESSAGE_BOX_YES_CLICKED = 99 }
    _G.ui_inventory = { UIInventory = { InitProperties = function() end } }

    local env_inv = setmetatable({}, { __index = _G })
    local fn_inv = assert(loadfile(root .. "/xrr_patch_inventory.script"))
    setfenv(fn_inv, env_inv)
    fn_inv()
    env_inv.on_game_start()

    local inv = setmetatable({
        properties = {},
        CC = { actor_bag = { GetCell_ID = function(_, id) return cells[id] end } },
        Register = function() end,
        AddCallback = function() end,
    }, { __index = _G.ui_inventory.UIInventory })

    inv:InitProperties(nil, "actor_bag")
    assert(inv:xrr_Cond_SendTo(nil, "actor_bag", nil, 1) == true)
    assert(inv:xrr_Name_SendTo(10, "actor_bag", nil, 1) == "TR:st_send_to Strelok")

    -- Single unstacked item with childs == nil sends immediately.
    inv:xrr_Action_SendTo(10, "actor_bag", nil, 1)
    assert(#sent_gifts == 1 and sent_gifts[1].iid == 10 and sent_gifts[1].pid == "76561198000000042")

    -- Stacked item opens msg_box_xrr_amount prefilled with "1", sends best-condition first.
    sent_gifts = {}
    inv:xrr_Action_SendTo(20, "actor_bag", nil, 1)
    assert(box_host_val == "1")
    box_host_val = "2"
    inv:xrr_ItemsConfirm()
    assert(#sent_gifts == 2 and sent_gifts[1].iid == 21 and sent_gifts[2].iid == 22)

    -- Moving >5m away cancels confirm and warns via st_xrr_send_no_target.
    sent_gifts = {}
    tips = {}
    inv:xrr_Action_SendTo(20, "actor_bag", nil, 1)
    peer_dist = 10.0
    box_host_val = "2"
    inv:xrr_ItemsConfirm()
    assert(#sent_gifts == 0 and #tips == 1 and tips[1]:find("st_xrr_send_no_target", 1, true))

    -- 5c. Burst gift tip coalescing in xrr_world_sync.script
    tips = {}
    local orig_tr = game.translate_string
    game.translate_string = function(id)
        if id == "st_xrr_gift_received" then return "%s sent you: %s" end
        return orig_tr(id)
    end
    local queued_fn, queued_arg
    _G.CreateTimeEvent = function(_, _, _, fn, arg) queued_fn, queued_arg = fn, arg end
    _G.ResetTimeEvent = function() end
    local env_ws = setmetatable({}, { __index = _G })
    local fn_ws = assert(loadfile(root .. "/xrr_world_sync.script"))
    setfenv(fn_ws, env_ws)
    fn_ws()
    env_ws.on_peer_gift_received("", "medkit") -- bounced return ignored
    assert(queued_fn == nil and #tips == 0)
    env_ws.on_peer_gift_received("Strelok", "bandage")
    env_ws.on_peer_gift_received("Strelok", "bandage")
    env_ws.on_peer_gift_received("Strelok", "medkit")
    assert(#tips == 0 and queued_fn ~= nil)
    queued_fn(queued_arg)
    game.translate_string = orig_tr
    assert(#tips == 1 and tips[1] == "Strelok sent you: Bandage x2, Medkit", "unexpected gift tip: " .. tostring(tips[1]))
end

-- 6. Stage E: compat globals (xrr_core), scripted rescue callbacks (xrr_world_sync), emote wheel (xrr_emotes)
do
    -- 6a. xrr_core compat globals
    local is_h, is_p = false, false
    _G.xrrazom_lan = {
        is_host = function() return is_h end,
        is_peering = function() return is_p end,
    }
    local env_core = setmetatable({}, { __index = _G })
    local fn_core = assert(loadfile(root .. "/xrr_core.script"))
    setfenv(fn_core, env_core)
    fn_core()
    assert(_G.XrrHosting == false and _G.XrrPeering == false and _G.XrrOwnsWorld == true)
    is_h, is_p = true, false
    env_core.refresh_compat_globals()
    assert(_G.XrrHosting == true and _G.XrrPeering == false and _G.XrrOwnsWorld == true)
    is_h, is_p = false, true
    env_core.refresh_compat_globals()
    assert(_G.XrrHosting == false and _G.XrrPeering == true and _G.XrrOwnsWorld == false)

    -- 6b. xrr_world_sync wounded/revived callbacks
    local sent_cbs = {}
    _G.SendScriptCallback = function(name, a, b, c)
        table.insert(sent_cbs, { name = name, a = a, b = b, c = c, nargs = select("#", a, b, c) })
    end
    local env_ws2 = setmetatable({}, { __index = _G })
    local fn_ws2 = assert(loadfile(root .. "/xrr_world_sync.script"))
    setfenv(fn_ws2, env_ws2)
    fn_ws2()
    env_ws2.on_player_wounded_changed("42", true, 0)
    env_ws2.on_player_wounded_changed("42", false, 0)
    env_ws2.on_actor_revived(0, "medkit", "")
    env_ws2.on_actor_revived(0, "", "Test medic")
    assert(#sent_cbs == 4)
    assert(sent_cbs[1].name == "xrr_on_player_wounded_changed" and sent_cbs[1].b == true and sent_cbs[1].c == nil)
    assert(sent_cbs[2].name == "xrr_on_player_wounded_changed" and sent_cbs[2].b == false and sent_cbs[2].c == 0)
    assert(sent_cbs[3].name == "xrr_on_actor_revived" and sent_cbs[3].b == "medkit" and sent_cbs[3].c == nil)
    assert(sent_cbs[4].name == "xrr_on_actor_revived" and sent_cbs[4].b == "" and sent_cbs[4].c == "Test medic")

    -- 6c. xrr_emotes wheel
    local played = {}
    local mask_toggles = 0
    _G.xrrazom_lan = {
        play_emote = function(clip, snd, low) table.insert(played, { clip = clip, snd = snd, low = low }) end,
    }
    _G.actor_effects = {
        switch_helm = function() mask_toggles = mask_toggles + 1 end,
        Update_Mask = function() end,
    }
    _G.ui_options = { get = function() return true end }
    _G.key_bindings = { kXRR_EMOTE = 500, kQUIT = 501 }
    _G.dik_to_bind = function(d) return d == 77 and 500 or 0 end
    _G.ui_events = { BUTTON_CLICKED = 1, WINDOW_KEY_RELEASED = 2, WINDOW_KEY_PRESSED = 3 }
    _G.DIK_keys = { DIK_ESCAPE = 1 }
    _G.Frect = function() return { set = function(s) return s end } end
    _G.CScriptXmlInit = function()
        return {
            ParseFile = function() end,
            InitStatic = function() return mk_ctrl() end,
            Init3tButton = function() return mk_ctrl() end,
            InitTextWnd = function() return mk_ctrl() end,
        }
    end
    local saved_class = _G.class
    _G.class = function(name)
        return function()
            local c = {}
            setmetatable(c, { __call = function(cls)
                local inst = mk_ctrl()
                inst.AllowMovement = function() end
                inst.ShowDialog = function(s) s:Show(true) end
                inst.HideDialog = function(s) s:Show(false) end
                inst.Register = function() end
                inst.AddCallback = function() end
                setmetatable(inst, { __index = cls })
                if cls.__init then cls.__init(inst) end
                return inst
            end })
            _G[name] = c
        end
    end
    _G.CUIScriptWnd = { Update = function() end, OnKeyboard = function() return false end }
    _G.GUI = nil
    local env_em = setmetatable({}, { __index = _G })
    local fn_em = assert(loadfile(root .. "/xrr_emotes.script"))
    setfenv(fn_em, env_em)
    fn_em()
    for k, v in pairs(mk_ctrl()) do
        if not _G.UIEmoteWheel[k] then _G.UIEmoteWheel[k] = v end
    end
    _G.class = saved_class

    _G.xrr_open_emote_wheel()
    assert(env_em.GUI ~= nil)
    env_em.GUI:Pick("sit")
    env_em.GUI:Pick("clapping")
    assert(#played == 2)
    assert(played[1].clip == "xrr_leer_sit_squat" and played[1].snd == "" and played[1].low == true)
    assert(played[2].clip == "xrr_leer_clapping" and played[2].snd == "xrr_emotes\\clapping" and played[2].low == false)
    _G.xrr_open_emote_wheel()
    env_em.GUI:Show(true)
    assert(env_em.GUI:OnKeyboard(77, ui_events.WINDOW_KEY_RELEASED) == true)
    assert(env_em.GUI:IsShown() == false)
    _G.xrr_on_emote_view(true)
    _G.xrr_on_emote_view(false)
    assert(mask_toggles == 2)
end

print("[PASS] xrr_stage7_10_scripts_contract")
