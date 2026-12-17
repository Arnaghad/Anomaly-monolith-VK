#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>

struct SDL_Window;

namespace xray::pal
{

enum class native_surface_kind : std::uint32_t
{
    none = 0,
    sdl_window = 1,
    win32_hwnd = 2,
    x11_xlib = 3,
    x11_xcb = 4,
    wayland = 5,
    offscreen = 6,
};

struct native_surface_handle
{
    native_surface_kind kind = native_surface_kind::none;
    std::uint64_t handle = 0;   // SDL_Window* / HWND / X11 Window / wl_surface*
    std::uint64_t display = 0;  // HINSTANCE / Display* / xcb_connection_t* / wl_display*

    constexpr bool valid() const noexcept
    {
        return kind != native_surface_kind::none && handle != 0;
    }

    constexpr explicit operator bool() const noexcept
    {
        return valid();
    }

    constexpr bool operator==(const native_surface_handle& other) const noexcept
    {
        return kind == other.kind && handle == other.handle && display == other.display;
    }

    constexpr bool operator!=(const native_surface_handle& other) const noexcept
    {
        return !(*this == other);
    }

    static inline native_surface_handle from_sdl_window(SDL_Window* const window) noexcept
    {
        if (!window)
            return {};
        native_surface_handle result;
        result.kind = native_surface_kind::sdl_window;
        result.handle = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(window));
        return result;
    }

    inline SDL_Window* as_sdl_window() const noexcept
    {
        if (kind != native_surface_kind::sdl_window || handle == 0)
            return nullptr;
        return reinterpret_cast<SDL_Window*>(static_cast<std::uintptr_t>(handle));
    }

    static constexpr native_surface_handle from_x11_xlib(std::uint64_t const dpy, std::uint64_t const window) noexcept
    {
        if (!window)
            return {};
        native_surface_handle result;
        result.kind = native_surface_kind::x11_xlib;
        result.handle = window;
        result.display = dpy;
        return result;
    }

    static constexpr native_surface_handle from_x11_xcb(std::uint64_t const connection, std::uint64_t const window) noexcept
    {
        if (!window)
            return {};
        native_surface_handle result;
        result.kind = native_surface_kind::x11_xcb;
        result.handle = window;
        result.display = connection;
        return result;
    }

    static constexpr native_surface_handle from_wayland(std::uint64_t const wl_display, std::uint64_t const wl_surface) noexcept
    {
        if (!wl_surface || !wl_display)
            return {};
        native_surface_handle result;
        result.kind = native_surface_kind::wayland;
        result.handle = wl_surface;
        result.display = wl_display;
        return result;
    }

    static constexpr native_surface_handle from_offscreen(std::uint64_t const id) noexcept
    {
        if (!id)
            return {};
        native_surface_handle result;
        result.kind = native_surface_kind::offscreen;
        result.handle = id;
        result.display = 0;
        return result;
    }

    static inline native_surface_handle from_win32_hwnd(void* const hwnd, void* const hinstance = nullptr) noexcept
    {
        if (!hwnd)
            return {};
        native_surface_handle result;
        result.kind = native_surface_kind::win32_hwnd;
        result.handle = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwnd));
        result.display = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hinstance));
        return result;
    }

    inline void* as_win32_hwnd_raw() const noexcept
    {
        if (kind != native_surface_kind::win32_hwnd || handle == 0)
            return nullptr;
        return reinterpret_cast<void*>(static_cast<std::uintptr_t>(handle));
    }
};

static_assert(std::is_trivially_copyable_v<native_surface_handle>,
    "native_surface_handle must stay trivially copyable");

} // namespace xray::pal

namespace std
{

template <>
struct hash<xray::pal::native_surface_handle>
{
    std::size_t operator()(const xray::pal::native_surface_handle& value) const noexcept
    {
        std::size_t h1 = std::hash<std::uint32_t>{}(static_cast<std::uint32_t>(value.kind));
        std::size_t h2 = std::hash<std::uint64_t>{}(value.handle);
        std::size_t h3 = std::hash<std::uint64_t>{}(value.display);
        std::size_t seed = h1;
        seed ^= h2 + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        seed ^= h3 + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        return seed;
    }
};

} // namespace std
