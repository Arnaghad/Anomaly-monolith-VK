#pragma once

#include "pal/cp1251.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_scancode.h>

struct SDL_Window;

namespace xray::pal
{

std::uint8_t sdl_scancode_to_dik(SDL_Scancode scancode) noexcept;
SDL_Scancode dik_to_sdl_scancode(std::uint8_t dik) noexcept;
int sdl_mouse_button_to_xray(std::uint8_t sdl_button) noexcept;

bool sdl_dik_to_cp1251(int dik, bool shift, bool caps, bool ctrl, bool alt, bool altgr, char* dest, int dest_sz) noexcept;

struct SdlInputCallbacks
{
    std::function<void(int)> on_key_press;
    std::function<void(int)> on_key_release;
    std::function<void(int)> on_key_hold;

    std::function<void(int)> on_mouse_press;
    std::function<void(int)> on_mouse_release;
    std::function<void(int)> on_mouse_hold;
    std::function<void(int, int)> on_mouse_move;
    std::function<void(int)> on_mouse_wheel;
    std::function<void(int)> on_mouse_stop;

    std::function<void()> on_alt_f4;
    std::function<void(bool)> on_alt_tab;
};

class SdlInputBackend
{
public:
    static constexpr std::size_t COUNT_KB_BUTTONS = 256;
    static constexpr std::size_t COUNT_MOUSE_BUTTONS = 8;
    static constexpr std::size_t COUNT_MOUSE_AXIS = 3;

    SdlInputBackend();

    void feed_sdl_event(const SDL_Event& ev);
    void dispatch_frame(std::uint32_t now_ms, bool allow_dispatch, const SdlInputCallbacks& callbacks);

    void on_focus_lost();
    void on_focus_gained();
    void reset_mouse_state();
    void reset_deltas();

    bool is_key_down(int dik) const noexcept;
    bool is_mouse_btn_down(int btn) const noexcept;
    void get_last_mouse_delta(int& dx, int& dy) const noexcept;
    bool get_dik_name(int dik, char* dest, int dest_sz) const;

    void set_mouse_stop_delay_ms(std::uint32_t delay_ms) noexcept { mouse_stop_delay_ms_ = delay_ms; }
    std::uint32_t mouse_stop_delay_ms() const noexcept { return mouse_stop_delay_ms_; }
    void ignore_motion_for_frames(std::uint32_t frames) noexcept { ignore_motion_frames_ = frames; }

    static bool set_relative_mouse_mode(SDL_Window* window, bool enabled) noexcept;

private:
    struct PendingKeyEvent
    {
        std::uint8_t dik = 0;
        bool down = false;
    };

    struct PendingMouseButtonEvent
    {
        std::uint8_t button = 0;
        bool down = false;
    };

    std::array<std::uint8_t, COUNT_KB_BUTTONS> kb_state_{};
    std::array<std::uint8_t, COUNT_MOUSE_BUTTONS> mouse_state_{};
    std::array<std::uint8_t, COUNT_MOUSE_BUTTONS> prev_mouse_state_{};
    std::array<int, COUNT_MOUSE_AXIS> mouse_offs_{};
    std::array<int, COUNT_MOUSE_AXIS> accum_offs_{};
    std::array<std::uint32_t, COUNT_MOUSE_AXIS> mouse_timestamp_{};
    float accum_rel_x_ = 0.0f;
    float accum_rel_y_ = 0.0f;
    std::uint32_t ignore_motion_frames_ = 0;
    std::uint32_t mouse_stop_delay_ms_ = 25;
    std::uint32_t last_event_time_ms_ = 0;
    bool alt_f4_triggered_ = false;

    std::vector<PendingKeyEvent> pending_keys_;
    std::vector<PendingMouseButtonEvent> pending_mouse_buttons_;
};

} // namespace xray::pal
