#include "pal_input_sdl3.h"
#include "xr_input_keys.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace xray::pal
{

namespace
{

struct ScancodePair
{
    SDL_Scancode sdl;
    std::uint8_t dik;
};

constexpr ScancodePair kScancodeMap[] = {
    {SDL_SCANCODE_ESCAPE, DIK_ESCAPE},
    {SDL_SCANCODE_1, DIK_1},
    {SDL_SCANCODE_2, DIK_2},
    {SDL_SCANCODE_3, DIK_3},
    {SDL_SCANCODE_4, DIK_4},
    {SDL_SCANCODE_5, DIK_5},
    {SDL_SCANCODE_6, DIK_6},
    {SDL_SCANCODE_7, DIK_7},
    {SDL_SCANCODE_8, DIK_8},
    {SDL_SCANCODE_9, DIK_9},
    {SDL_SCANCODE_0, DIK_0},
    {SDL_SCANCODE_MINUS, DIK_MINUS},
    {SDL_SCANCODE_EQUALS, DIK_EQUALS},
    {SDL_SCANCODE_BACKSPACE, DIK_BACK},
    {SDL_SCANCODE_TAB, DIK_TAB},
    {SDL_SCANCODE_Q, DIK_Q},
    {SDL_SCANCODE_W, DIK_W},
    {SDL_SCANCODE_E, DIK_E},
    {SDL_SCANCODE_R, DIK_R},
    {SDL_SCANCODE_T, DIK_T},
    {SDL_SCANCODE_Y, DIK_Y},
    {SDL_SCANCODE_U, DIK_U},
    {SDL_SCANCODE_I, DIK_I},
    {SDL_SCANCODE_O, DIK_O},
    {SDL_SCANCODE_P, DIK_P},
    {SDL_SCANCODE_LEFTBRACKET, DIK_LBRACKET},
    {SDL_SCANCODE_RIGHTBRACKET, DIK_RBRACKET},
    {SDL_SCANCODE_RETURN, DIK_RETURN},
    {SDL_SCANCODE_LCTRL, DIK_LCONTROL},
    {SDL_SCANCODE_A, DIK_A},
    {SDL_SCANCODE_S, DIK_S},
    {SDL_SCANCODE_D, DIK_D},
    {SDL_SCANCODE_F, DIK_F},
    {SDL_SCANCODE_G, DIK_G},
    {SDL_SCANCODE_H, DIK_H},
    {SDL_SCANCODE_J, DIK_J},
    {SDL_SCANCODE_K, DIK_K},
    {SDL_SCANCODE_L, DIK_L},
    {SDL_SCANCODE_SEMICOLON, DIK_SEMICOLON},
    {SDL_SCANCODE_APOSTROPHE, DIK_APOSTROPHE},
    {SDL_SCANCODE_GRAVE, DIK_GRAVE},
    {SDL_SCANCODE_LSHIFT, DIK_LSHIFT},
    {SDL_SCANCODE_BACKSLASH, DIK_BACKSLASH},
    {SDL_SCANCODE_Z, DIK_Z},
    {SDL_SCANCODE_X, DIK_X},
    {SDL_SCANCODE_C, DIK_C},
    {SDL_SCANCODE_V, DIK_V},
    {SDL_SCANCODE_B, DIK_B},
    {SDL_SCANCODE_N, DIK_N},
    {SDL_SCANCODE_M, DIK_M},
    {SDL_SCANCODE_COMMA, DIK_COMMA},
    {SDL_SCANCODE_PERIOD, DIK_PERIOD},
    {SDL_SCANCODE_SLASH, DIK_SLASH},
    {SDL_SCANCODE_RSHIFT, DIK_RSHIFT},
    {SDL_SCANCODE_KP_MULTIPLY, DIK_MULTIPLY},
    {SDL_SCANCODE_LALT, DIK_LMENU},
    {SDL_SCANCODE_SPACE, DIK_SPACE},
    {SDL_SCANCODE_CAPSLOCK, DIK_CAPITAL},
    {SDL_SCANCODE_F1, DIK_F1},
    {SDL_SCANCODE_F2, DIK_F2},
    {SDL_SCANCODE_F3, DIK_F3},
    {SDL_SCANCODE_F4, DIK_F4},
    {SDL_SCANCODE_F5, DIK_F5},
    {SDL_SCANCODE_F6, DIK_F6},
    {SDL_SCANCODE_F7, DIK_F7},
    {SDL_SCANCODE_F8, DIK_F8},
    {SDL_SCANCODE_F9, DIK_F9},
    {SDL_SCANCODE_F10, DIK_F10},
    {SDL_SCANCODE_NUMLOCKCLEAR, DIK_NUMLOCK},
    {SDL_SCANCODE_SCROLLLOCK, DIK_SCROLL},
    {SDL_SCANCODE_KP_7, DIK_NUMPAD7},
    {SDL_SCANCODE_KP_8, DIK_NUMPAD8},
    {SDL_SCANCODE_KP_9, DIK_NUMPAD9},
    {SDL_SCANCODE_KP_MINUS, DIK_SUBTRACT},
    {SDL_SCANCODE_KP_4, DIK_NUMPAD4},
    {SDL_SCANCODE_KP_5, DIK_NUMPAD5},
    {SDL_SCANCODE_KP_6, DIK_NUMPAD6},
    {SDL_SCANCODE_KP_PLUS, DIK_ADD},
    {SDL_SCANCODE_KP_1, DIK_NUMPAD1},
    {SDL_SCANCODE_KP_2, DIK_NUMPAD2},
    {SDL_SCANCODE_KP_3, DIK_NUMPAD3},
    {SDL_SCANCODE_KP_0, DIK_NUMPAD0},
    {SDL_SCANCODE_KP_PERIOD, DIK_DECIMAL},
    {SDL_SCANCODE_NONUSBACKSLASH, DIK_OEM_102},
    {SDL_SCANCODE_F11, DIK_F11},
    {SDL_SCANCODE_F12, DIK_F12},
    {SDL_SCANCODE_F13, DIK_F13},
    {SDL_SCANCODE_F14, DIK_F14},
    {SDL_SCANCODE_F15, DIK_F15},
    {SDL_SCANCODE_KP_EQUALS, DIK_NUMPADEQUALS},
    {SDL_SCANCODE_KP_ENTER, DIK_NUMPADENTER},
    {SDL_SCANCODE_RCTRL, DIK_RCONTROL},
    {SDL_SCANCODE_MUTE, DIK_MUTE},
    {SDL_SCANCODE_MEDIA_PLAY_PAUSE, DIK_PLAYPAUSE},
    {SDL_SCANCODE_MEDIA_STOP, DIK_MEDIASTOP},
    {SDL_SCANCODE_VOLUMEDOWN, DIK_VOLUMEDOWN},
    {SDL_SCANCODE_VOLUMEUP, DIK_VOLUMEUP},
    {SDL_SCANCODE_KP_COMMA, DIK_NUMPADCOMMA},
    {SDL_SCANCODE_KP_DIVIDE, DIK_DIVIDE},
    {SDL_SCANCODE_PRINTSCREEN, DIK_SYSRQ},
    {SDL_SCANCODE_RALT, DIK_RMENU},
    {SDL_SCANCODE_PAUSE, DIK_PAUSE},
    {SDL_SCANCODE_HOME, DIK_HOME},
    {SDL_SCANCODE_UP, DIK_UP},
    {SDL_SCANCODE_PAGEUP, DIK_PRIOR},
    {SDL_SCANCODE_LEFT, DIK_LEFT},
    {SDL_SCANCODE_RIGHT, DIK_RIGHT},
    {SDL_SCANCODE_END, DIK_END},
    {SDL_SCANCODE_DOWN, DIK_DOWN},
    {SDL_SCANCODE_PAGEDOWN, DIK_NEXT},
    {SDL_SCANCODE_INSERT, DIK_INSERT},
    {SDL_SCANCODE_DELETE, DIK_DELETE},
    {SDL_SCANCODE_LGUI, DIK_LWIN},
    {SDL_SCANCODE_RGUI, DIK_RWIN},
    {SDL_SCANCODE_APPLICATION, DIK_APPS},
};

} // namespace

std::uint8_t sdl_scancode_to_dik(SDL_Scancode scancode) noexcept
{
    for (const auto& entry : kScancodeMap)
    {
        if (entry.sdl == scancode)
            return entry.dik;
    }
    return 0;
}

SDL_Scancode dik_to_sdl_scancode(std::uint8_t dik) noexcept
{
    for (const auto& entry : kScancodeMap)
    {
        if (entry.dik == dik)
            return entry.sdl;
    }
    return SDL_SCANCODE_UNKNOWN;
}

int sdl_mouse_button_to_xray(std::uint8_t sdl_button) noexcept
{
    switch (sdl_button)
    {
    case SDL_BUTTON_LEFT:
        return 0;
    case SDL_BUTTON_RIGHT:
        return 1;
    case SDL_BUTTON_MIDDLE:
        return 2;
    case SDL_BUTTON_X1:
        return 3;
    case SDL_BUTTON_X2:
        return 4;
    case 6:
        return 5;
    case 7:
        return 6;
    case 8:
        return 7;
    default:
        return -1;
    }
}

SdlInputBackend::SdlInputBackend() = default;

void SdlInputBackend::feed_sdl_event(const SDL_Event& ev)
{
    switch (ev.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    {
        if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.repeat)
            break;

        const std::uint8_t dik = sdl_scancode_to_dik(ev.key.scancode);
        if (dik != 0)
            pending_keys_.push_back({dik, ev.type == SDL_EVENT_KEY_DOWN});
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
    {
        accum_rel_x_ += ev.motion.xrel;
        accum_rel_y_ += ev.motion.yrel;
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    {
        const int btn = sdl_mouse_button_to_xray(ev.button.button);
        if (btn >= 0 && btn < static_cast<int>(COUNT_MOUSE_BUTTONS))
            pending_mouse_buttons_.push_back({static_cast<std::uint8_t>(btn), ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN});
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
    {
        // DirectInput reports +/-120 per wheel detent.
        const int wheel_delta = static_cast<int>(std::lround(ev.wheel.y * 120.0f));
        accum_offs_[2] += wheel_delta;
        break;
    }
    default:
        break;
    }
}

void SdlInputBackend::dispatch_frame(std::uint32_t now_ms, bool allow_dispatch, const SdlInputCallbacks& callbacks)
{
    last_event_time_ms_ = now_ms;

    // Keyboard state update + DIK_PAUSE one-frame guard matching CInput::KeyUpdate.
    std::vector<PendingKeyEvent> filtered_keys;
    filtered_keys.reserve(pending_keys_.size());

    bool pause_pressed_this_frame = false;
    for (const auto& ev : pending_keys_)
    {
        if (ev.dik == DIK_PAUSE)
        {
            if (ev.down)
                pause_pressed_this_frame = true;
            if (pause_pressed_this_frame && !ev.down)
                continue;
        }
        kb_state_[ev.dik] = ev.down ? 1 : 0;
        filtered_keys.push_back(ev);
    }
    pending_keys_.clear();

    if (!alt_f4_triggered_ && kb_state_[DIK_F4] && (kb_state_[DIK_RMENU] || kb_state_[DIK_LMENU]))
    {
        alt_f4_triggered_ = true;
        if (callbacks.on_alt_f4)
            callbacks.on_alt_f4();
    }

    bool alt_tab_detected = false;
    if (!alt_f4_triggered_ && allow_dispatch)
    {
        for (const auto& ev : filtered_keys)
        {
            if (ev.down)
            {
                if (callbacks.on_key_press)
                    callbacks.on_key_press(ev.dik);
            }
            else
            {
                if (callbacks.on_key_release)
                    callbacks.on_key_release(ev.dik);
                if (ev.dik == DIK_TAB && (kb_state_[DIK_RMENU] || kb_state_[DIK_LMENU]))
                    alt_tab_detected = true;
            }
        }

        for (std::size_t i = 0; i < COUNT_KB_BUTTONS; ++i)
        {
            if (kb_state_[i] && callbacks.on_key_hold)
                callbacks.on_key_hold(static_cast<int>(i));
        }

        if (alt_tab_detected && callbacks.on_alt_tab)
            callbacks.on_alt_tab(true);
    }

    // Mouse update matching CInput::MouseUpdate.
    if (!allow_dispatch)
    {
        pending_mouse_buttons_.clear();
        accum_offs_.fill(0);
        accum_rel_x_ = 0.0f;
        accum_rel_y_ = 0.0f;
        return;
    }

    if (ignore_motion_frames_ > 0)
    {
        --ignore_motion_frames_;
        accum_rel_x_ = 0.0f;
        accum_rel_y_ = 0.0f;
        accum_offs_[0] = 0;
        accum_offs_[1] = 0;
    }
    else
    {
        const int dx = static_cast<int>(std::trunc(accum_rel_x_));
        const int dy = static_cast<int>(std::trunc(accum_rel_y_));
        accum_rel_x_ -= static_cast<float>(dx);
        accum_rel_y_ -= static_cast<float>(dy);
        accum_offs_[0] += dx;
        accum_offs_[1] += dy;
    }

    prev_mouse_state_ = mouse_state_;
    mouse_offs_ = accum_offs_;
    accum_offs_.fill(0);

    const bool any_mouse_activity =
        !pending_mouse_buttons_.empty() ||
        mouse_offs_[0] != 0 ||
        mouse_offs_[1] != 0 ||
        mouse_offs_[2] != 0;

    if (mouse_offs_[0] != 0)
        mouse_timestamp_[0] = now_ms;
    if (mouse_offs_[1] != 0)
        mouse_timestamp_[1] = now_ms;
    if (mouse_offs_[2] != 0)
        mouse_timestamp_[2] = now_ms;

    for (const auto& ev : pending_mouse_buttons_)
    {
        if (ev.down)
        {
            mouse_state_[ev.button] = 1;
            if (callbacks.on_mouse_press)
                callbacks.on_mouse_press(ev.button);
        }
        else
        {
            mouse_state_[ev.button] = 0;
            if (callbacks.on_mouse_release)
                callbacks.on_mouse_release(ev.button);
        }
    }
    pending_mouse_buttons_.clear();

    for (std::size_t btn = 0; btn < COUNT_MOUSE_BUTTONS; ++btn)
    {
        if (mouse_state_[btn] && prev_mouse_state_[btn] && callbacks.on_mouse_hold)
            callbacks.on_mouse_hold(static_cast<int>(btn));
    }

    if (any_mouse_activity)
    {
        if ((mouse_offs_[0] != 0 || mouse_offs_[1] != 0) && callbacks.on_mouse_move)
            callbacks.on_mouse_move(mouse_offs_[0], mouse_offs_[1]);
        if (mouse_offs_[2] != 0 && callbacks.on_mouse_wheel)
            callbacks.on_mouse_wheel(mouse_offs_[2]);
    }
    else
    {
        if (mouse_timestamp_[1] && (now_ms - mouse_timestamp_[1]) >= mouse_stop_delay_ms_)
        {
            mouse_timestamp_[1] = 0;
            if (callbacks.on_mouse_stop)
                callbacks.on_mouse_stop(DIMOFS_Y);
        }
        if (mouse_timestamp_[0] && (now_ms - mouse_timestamp_[0]) >= mouse_stop_delay_ms_)
        {
            mouse_timestamp_[0] = 0;
            if (callbacks.on_mouse_stop)
                callbacks.on_mouse_stop(DIMOFS_X);
        }
    }
}

void SdlInputBackend::on_focus_lost()
{
    kb_state_.fill(0);
    mouse_state_.fill(0);
    prev_mouse_state_.fill(0);
    reset_deltas();
    pending_keys_.clear();
    pending_mouse_buttons_.clear();
}

void SdlInputBackend::on_focus_gained()
{
    alt_f4_triggered_ = false;
    on_focus_lost();
}

void SdlInputBackend::reset_mouse_state()
{
    mouse_state_.fill(0);
    prev_mouse_state_.fill(0);
    pending_mouse_buttons_.clear();
}

void SdlInputBackend::reset_deltas()
{
    mouse_offs_.fill(0);
    accum_offs_.fill(0);
    mouse_timestamp_.fill(0);
    accum_rel_x_ = 0.0f;
    accum_rel_y_ = 0.0f;
}

bool SdlInputBackend::is_key_down(int dik) const noexcept
{
    if (dik < 0 || dik >= static_cast<int>(COUNT_KB_BUTTONS))
        return false;
    return kb_state_[static_cast<std::size_t>(dik)] != 0;
}

bool SdlInputBackend::is_mouse_btn_down(int btn) const noexcept
{
    if (btn < 0 || btn >= static_cast<int>(COUNT_MOUSE_BUTTONS))
        return false;
    return mouse_state_[static_cast<std::size_t>(btn)] != 0;
}

void SdlInputBackend::get_last_mouse_delta(int& dx, int& dy) const noexcept
{
    dx = mouse_offs_[0];
    dy = mouse_offs_[1];
}

bool SdlInputBackend::get_dik_name(int dik, char* dest, int dest_sz) const
{
    if (!dest || dest_sz <= 0 || dik <= 0 || dik >= static_cast<int>(COUNT_KB_BUTTONS))
        return false;

    const SDL_Scancode sc = dik_to_sdl_scancode(static_cast<std::uint8_t>(dik));
    if (sc == SDL_SCANCODE_UNKNOWN)
        return false;

    const char* name = SDL_GetScancodeName(sc);
    if (!name || !name[0])
        return false;

    std::strncpy(dest, name, static_cast<std::size_t>(dest_sz - 1));
    dest[dest_sz - 1] = '\0';
    return true;
}

bool sdl_dik_to_cp1251(int dik, bool shift, bool caps, bool ctrl, bool alt, bool altgr, char* dest, int dest_sz) noexcept
{
    if (!dest || dest_sz <= 1 || dik < 0 || dik >= static_cast<int>(SdlInputBackend::COUNT_KB_BUTTONS))
        return false;

    dest[0] = '\0';

    if ((ctrl && !altgr) || (alt && !altgr))
        return false;

    const SDL_Scancode sc = dik_to_sdl_scancode(static_cast<std::uint8_t>(dik));
    if (sc == SDL_SCANCODE_UNKNOWN)
        return false;

    SDL_Keymod mod = SDL_KMOD_NONE;
    if (shift)
        mod |= SDL_KMOD_SHIFT;
    if (altgr)
        mod |= SDL_KMOD_MODE;

    SDL_Keycode keycode = SDL_GetKeyFromScancode(sc, mod, false);
    if (keycode == SDLK_UNKNOWN || (keycode & SDLK_SCANCODE_MASK) != 0)
        return false;

    if (caps)
        keycode = toggle_unicode_letter_case(static_cast<std::uint32_t>(keycode));

    char ch = 0;
    if (!unicode_to_cp1251(static_cast<std::uint32_t>(keycode), ch))
        return false;

    dest[0] = ch;
    dest[1] = '\0';
    return true;
}

bool SdlInputBackend::set_relative_mouse_mode(SDL_Window* window, bool enabled) noexcept
{
    if (!window)
        return false;
    return SDL_SetWindowRelativeMouseMode(window, enabled);
}

} // namespace xray::pal
