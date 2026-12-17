#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "../xrCore/pal/platform_surface.h"

#include <SDL3/SDL_events.h>

struct SDL_Window;

namespace xray::pal
{

enum class WindowMode : std::uint32_t
{
    Windowed = 0,
    Borderless = 1,
    Fullscreen = 2,
};

struct SdlWindowConfig
{
    const char* title = "S.T.A.L.K.E.R.: Anomaly";
    std::uint32_t width = 640;
    std::uint32_t height = 480;
    WindowMode mode = WindowMode::Windowed;
    bool resizable = false;
    bool hidden = false;
    bool vulkan = false;
    SDL_DisplayID display = 0;
};

struct SdlWindowEvents
{
    std::function<void()> on_quit;
    std::function<void(bool)> on_focus_changed;
    std::function<void(std::uint32_t, std::uint32_t)> on_resized;
    std::function<void()> on_display_changed;
    std::function<void(const char*)> on_text_input;
    std::function<void(const SDL_Event&)> on_sdl_event;
};

class SdlWindow
{
public:
    SdlWindow() = default;
    ~SdlWindow();

    SdlWindow(const SdlWindow&) = delete;
    SdlWindow& operator=(const SdlWindow&) = delete;

    bool initialize_video();
    bool create(const SdlWindowConfig& cfg);
    void destroy();

    bool valid() const noexcept { return window_ != nullptr; }
    SDL_Window* sdl_handle() const noexcept { return window_; }

    native_surface_handle surface_handle() const noexcept;
    void* win32_hwnd() const noexcept;

    void set_title(const char* title);
    bool set_icon_from_ico(const void* data, std::size_t size) noexcept;
    void set_mode(WindowMode mode, std::uint32_t width, std::uint32_t height);
    void set_position(int x, int y);
    void get_client_size(std::uint32_t& out_w, std::uint32_t& out_h) const noexcept;
    void get_mouse_position(int& out_x, int& out_y) const noexcept;
    void set_cursor_visible(bool visible) noexcept;
    void set_mouse_grab(bool grabbed) noexcept;
    void warp_mouse_pixels(int px, int py) noexcept;
    void set_text_input(bool enabled) noexcept;
    void raise_window() noexcept;
    bool is_minimized() const noexcept;
    bool has_input_focus() const noexcept;

    void pump_events(const SdlWindowEvents& callbacks);

private:
    SDL_Window* window_ = nullptr;
    bool video_initialized_ = false;
};

} // namespace xray::pal
