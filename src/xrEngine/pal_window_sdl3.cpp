#include "pal_window_sdl3.h"
#include "../xrCore/pal/platform.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace xray::pal
{

namespace
{

std::atomic<int> g_sdl_video_refcount{0};

bool acquire_sdl_video() noexcept
{
    if (g_sdl_video_refcount.fetch_add(1, std::memory_order_acq_rel) == 0)
    {
        SDL_SetAppMetadata("S.T.A.L.K.E.R.: Anomaly", "1.5.3", "org.anomaly.monolith");
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        {
            g_sdl_video_refcount.fetch_sub(1, std::memory_order_acq_rel);
            return false;
        }
    }
    return true;
}

void release_sdl_video() noexcept
{
    const int prev = g_sdl_video_refcount.fetch_sub(1, std::memory_order_acq_rel);
    if (prev == 1)
    {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

std::uint16_t read_u16_le(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t read_u32_le(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0])
        | (static_cast<std::uint32_t>(p[1]) << 8)
        | (static_cast<std::uint32_t>(p[2]) << 16)
        | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::int32_t read_i32_le(const std::uint8_t* p) noexcept
{
    const std::uint32_t u = read_u32_le(p);
    std::int32_t v = 0;
    std::memcpy(&v, &u, sizeof(v));
    return v;
}

SDL_Surface* decode_ico_dib32(const std::uint8_t* img, std::size_t img_size) noexcept
{
    if (img_size < 40)
        return nullptr;

    const std::uint32_t bi_size = read_u32_le(img);
    const std::int32_t bi_width = read_i32_le(img + 4);
    const std::int32_t bi_height = read_i32_le(img + 8);
    const std::uint16_t bi_planes = read_u16_le(img + 12);
    const std::uint16_t bi_bpp = read_u16_le(img + 14);
    const std::uint32_t bi_compression = read_u32_le(img + 16);

    if (bi_size < 40 || bi_size > img_size || bi_planes != 1 || bi_bpp != 32 || bi_compression != 0)
        return nullptr;

    if (bi_width <= 0 || bi_width > 512)
        return nullptr;

    const std::int64_t raw_h = bi_height < 0 ? -static_cast<std::int64_t>(bi_height) : static_cast<std::int64_t>(bi_height);
    const std::int64_t h = raw_h / 2;
    if (h <= 0 || h > 512)
        return nullptr;

    const std::size_t w_sz = static_cast<std::size_t>(bi_width);
    const std::size_t h_sz = static_cast<std::size_t>(h);
    const std::size_t row_bytes = w_sz * 4;
    if (h_sz > (img_size - bi_size) / row_bytes)
        return nullptr;

    SDL_Surface* surface = SDL_CreateSurface(static_cast<int>(w_sz), static_cast<int>(h_sz), SDL_PIXELFORMAT_BGRA32);
    if (!surface)
        return nullptr;

    const std::uint8_t* src = img + bi_size;
    const bool bottom_up = (bi_height > 0);
    if (SDL_MUSTLOCK(surface) && !SDL_LockSurface(surface))
    {
        SDL_DestroySurface(surface);
        return nullptr;
    }

    auto* dst_base = static_cast<std::uint8_t*>(surface->pixels);
    for (std::size_t y = 0; y < h_sz; ++y)
    {
        const std::size_t src_row = bottom_up ? (h_sz - 1 - y) : y;
        std::memcpy(dst_base + y * static_cast<std::size_t>(surface->pitch), src + src_row * row_bytes, row_bytes);
    }

    if (SDL_MUSTLOCK(surface))
        SDL_UnlockSurface(surface);

    return surface;
}

} // namespace

SdlWindow::~SdlWindow()
{
    destroy();
}

bool SdlWindow::initialize_video()
{
    if (!video_initialized_)
        video_initialized_ = acquire_sdl_video();
    return video_initialized_;
}

bool SdlWindow::create(const SdlWindowConfig& cfg)
{
    if (window_)
        destroy();
    if (!initialize_video())
        return false;

    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (cfg.resizable)
        flags |= SDL_WINDOW_RESIZABLE;
    if (cfg.hidden)
        flags |= SDL_WINDOW_HIDDEN;
    if (cfg.vulkan)
    {
        const char* drv = SDL_GetCurrentVideoDriver();
        if (!drv || std::strcmp(drv, "dummy") != 0)
            flags |= SDL_WINDOW_VULKAN;
    }
    if (cfg.mode == WindowMode::Borderless)
        flags |= SDL_WINDOW_BORDERLESS;
    else if (cfg.mode == WindowMode::Fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN;

    const int w = cfg.width ? static_cast<int>(cfg.width) : 640;
    const int h = cfg.height ? static_cast<int>(cfg.height) : 480;
    const char* title = (cfg.title && cfg.title[0]) ? cfg.title : "S.T.A.L.K.E.R.: Anomaly";

    if (cfg.display)
    {
        // Wayland needs the output in the initial fullscreen request, before mapping.
        const int center = SDL_WINDOWPOS_CENTERED_DISPLAY(cfg.display);
        const SDL_PropertiesID props = SDL_CreateProperties();
        if (props && SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title)
            && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, w)
            && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, h)
            && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, flags)
            && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, center)
            && SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, center))
            window_ = SDL_CreateWindowWithProperties(props);
        if (props)
            SDL_DestroyProperties(props);
    }
    else
        window_ = SDL_CreateWindow(title, w, h, flags);
    if (!window_)
    {
        release_sdl_video();
        video_initialized_ = false;
        return false;
    }

    if (cfg.display && !cfg.hidden)
    {
        if (!SDL_SyncWindow(window_))
            SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Window sync timed out: %s", SDL_GetError());
        SDL_PumpEvents();
    }
    return true;
}

void SdlWindow::destroy()
{
    if (window_)
    {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    if (video_initialized_)
    {
        release_sdl_video();
        video_initialized_ = false;
    }
}

native_surface_handle SdlWindow::surface_handle() const noexcept
{
    if (!window_)
        return {};

    const SDL_PropertiesID props = SDL_GetWindowProperties(window_);
    if (props != 0)
    {
#if XRAY_PLATFORM_WINDOWS
        if (void* hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))
        {
            void* hinst = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
            return native_surface_handle::from_win32_hwnd(hwnd, hinst);
        }
#elif XRAY_PLATFORM_LINUX
        if (void* wl_surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr))
        {
            void* wl_display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
            if (wl_display)
            {
                return native_surface_handle::from_wayland(
                    static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(wl_display)),
                    static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(wl_surface))
                );
            }
        }
        if (const Sint64 x11_win = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0); x11_win != 0)
        {
            void* x11_display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
            return native_surface_handle::from_x11_xlib(
                static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(x11_display)),
                static_cast<std::uint64_t>(x11_win)
            );
        }
#endif
    }

    return native_surface_handle::from_sdl_window(window_);
}

void* SdlWindow::win32_hwnd() const noexcept
{
#if XRAY_PLATFORM_WINDOWS
    if (!window_)
        return nullptr;
    const SDL_PropertiesID props = SDL_GetWindowProperties(window_);
    return props ? SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr;
#else
    return nullptr;
#endif
}

void SdlWindow::set_title(const char* title)
{
    if (window_ && title)
        SDL_SetWindowTitle(window_, title);
}

bool SdlWindow::set_icon_from_ico(const void* data, std::size_t size) noexcept
{
    if (!window_ || !data || size < 6)
        return false;

    const auto* bytes = static_cast<const std::uint8_t*>(data);
    const std::uint16_t reserved = read_u16_le(bytes);
    const std::uint16_t type = read_u16_le(bytes + 2);
    const std::uint16_t count = read_u16_le(bytes + 4);
    if (reserved != 0 || type != 1 || count == 0)
        return false;

    const std::size_t dir_bytes = 6u + static_cast<std::size_t>(count) * 16u;
    if (dir_bytes > size)
        return false;

    static constexpr std::uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

    std::vector<SDL_Surface*> surfaces;
    surfaces.reserve(count);

    for (std::uint16_t i = 0; i < count; ++i)
    {
        const std::uint8_t* entry = bytes + 6 + static_cast<std::size_t>(i) * 16u;
        const std::uint32_t img_size = read_u32_le(entry + 8);
        const std::uint32_t img_offset = read_u32_le(entry + 12);
        if (img_offset > size || img_size > size - img_offset)
            continue;

        const std::uint8_t* img = bytes + img_offset;
        SDL_Surface* surf = nullptr;
        if (img_size >= sizeof(kPngMagic) && std::memcmp(img, kPngMagic, sizeof(kPngMagic)) == 0)
        {
#if defined(SDL_VERSION_ATLEAST) && SDL_VERSION_ATLEAST(3, 4, 0)
            SDL_IOStream* io = SDL_IOFromConstMem(img, img_size);
            if (io)
                surf = SDL_LoadPNG_IO(io, true);
#endif
        }
        else
        {
            surf = decode_ico_dib32(img, img_size);
        }

        if (surf)
            surfaces.push_back(surf);
    }

    if (surfaces.empty())
        return false;

    std::sort(surfaces.begin(), surfaces.end(), [](const SDL_Surface* a, const SDL_Surface* b) noexcept {
        return static_cast<std::int64_t>(a->w) * a->h > static_cast<std::int64_t>(b->w) * b->h;
    });

    for (std::size_t i = 1; i < surfaces.size(); ++i)
        SDL_AddSurfaceAlternateImage(surfaces[0], surfaces[i]);

    const bool ok = SDL_SetWindowIcon(window_, surfaces[0]);

    for (SDL_Surface* surf : surfaces)
        SDL_DestroySurface(surf);

    return ok;
}

void SdlWindow::set_mode(WindowMode mode, std::uint32_t width, std::uint32_t height)
{
    if (!window_)
        return;

    if (mode != WindowMode::Fullscreen)
        SDL_SetWindowFullscreen(window_, false);
    SDL_SetWindowBordered(window_, mode != WindowMode::Borderless);
    if (width && height)
        SDL_SetWindowSize(window_, static_cast<int>(width), static_cast<int>(height));
    if (mode == WindowMode::Fullscreen)
        SDL_SetWindowFullscreen(window_, true);

    // The renderer queries the drawable size immediately after a mode change.
    if (!SDL_SyncWindow(window_))
        SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Window mode sync timed out: %s", SDL_GetError());
}

void SdlWindow::set_position(int x, int y)
{
    if (window_)
        SDL_SetWindowPosition(window_, x, y);
}

void SdlWindow::get_client_size(std::uint32_t& out_w, std::uint32_t& out_h) const noexcept
{
    out_w = 0;
    out_h = 0;
    if (!window_)
        return;

    int w = 0;
    int h = 0;
    if (SDL_GetWindowSizeInPixels(window_, &w, &h) && w > 0 && h > 0)
    {
        out_w = static_cast<std::uint32_t>(w);
        out_h = static_cast<std::uint32_t>(h);
        return;
    }

    if (SDL_GetWindowSize(window_, &w, &h) && w > 0 && h > 0)
    {
        out_w = static_cast<std::uint32_t>(w);
        out_h = static_cast<std::uint32_t>(h);
    }
}

void SdlWindow::get_mouse_position(int& out_x, int& out_y) const noexcept
{
    float fx = 0.0f;
    float fy = 0.0f;
    SDL_GetMouseState(&fx, &fy);

    if (window_)
    {
        int lw = 0;
        int lh = 0;
        int pw = 0;
        int ph = 0;
        if (SDL_GetWindowSize(window_, &lw, &lh) &&
            SDL_GetWindowSizeInPixels(window_, &pw, &ph) &&
            lw > 0 && lh > 0 && pw > 0 && ph > 0 &&
            (lw != pw || lh != ph))
        {
            fx *= static_cast<float>(pw) / static_cast<float>(lw);
            fy *= static_cast<float>(ph) / static_cast<float>(lh);
        }
    }

    out_x = static_cast<int>(std::lround(fx));
    out_y = static_cast<int>(std::lround(fy));
}

void SdlWindow::set_cursor_visible(bool visible) noexcept
{
    if (visible)
        SDL_ShowCursor();
    else
        SDL_HideCursor();
}

void SdlWindow::set_mouse_grab(bool grabbed) noexcept
{
    if (window_)
        SDL_SetWindowMouseGrab(window_, grabbed);
}

void SdlWindow::warp_mouse_pixels(int px, int py) noexcept
{
    if (!window_)
        return;

    float fx = static_cast<float>(px);
    float fy = static_cast<float>(py);

    int lw = 0;
    int lh = 0;
    int pw = 0;
    int ph = 0;
    if (SDL_GetWindowSize(window_, &lw, &lh) &&
        SDL_GetWindowSizeInPixels(window_, &pw, &ph) &&
        lw > 0 && lh > 0 && pw > 0 && ph > 0 &&
        (lw != pw || lh != ph))
    {
        fx *= static_cast<float>(lw) / static_cast<float>(pw);
        fy *= static_cast<float>(lh) / static_cast<float>(ph);
    }

    SDL_WarpMouseInWindow(window_, fx, fy);
}

void SdlWindow::set_text_input(bool enabled) noexcept
{
    if (!window_)
        return;
    if (enabled)
        SDL_StartTextInput(window_);
    else
        SDL_StopTextInput(window_);
}

void SdlWindow::raise_window() noexcept
{
    if (window_)
        SDL_RaiseWindow(window_);
}

bool SdlWindow::is_minimized() const noexcept
{
    if (!window_)
        return false;
    return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0;
}

bool SdlWindow::has_input_focus() const noexcept
{
    if (!window_)
        return false;
    return (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

void SdlWindow::pump_events(const SdlWindowEvents& callbacks)
{
    bool size_changed = false;
    SDL_Event ev{};
    while (SDL_PollEvent(&ev))
    {
        if (ev.type >= SDL_EVENT_WINDOW_FIRST && ev.type <= SDL_EVENT_WINDOW_LAST
            && ev.window.windowID != SDL_GetWindowID(window_))
            continue;

        switch (ev.type)
        {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (callbacks.on_quit)
                callbacks.on_quit();
            break;

        case SDL_EVENT_WINDOW_RESTORED:
            size_changed = true;
            [[fallthrough]];
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            if (callbacks.on_focus_changed)
                callbacks.on_focus_changed(has_input_focus() && !is_minimized());
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_MINIMIZED:
            if (callbacks.on_focus_changed)
                callbacks.on_focus_changed(false);
            break;

        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        case SDL_EVENT_WINDOW_SHOWN:
            size_changed = true;
            break;

        case SDL_EVENT_DISPLAY_ADDED:
        case SDL_EVENT_DISPLAY_REMOVED:
        case SDL_EVENT_DISPLAY_ORIENTATION:
        case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
            if (callbacks.on_display_changed)
                callbacks.on_display_changed();
            break;

        case SDL_EVENT_TEXT_INPUT:
            if (callbacks.on_text_input && ev.text.text)
                callbacks.on_text_input(ev.text.text);
            break;

        default:
            break;
        }

        if (callbacks.on_sdl_event)
            callbacks.on_sdl_event(ev);
    }

    // A single configure can queue stale sizes in both logical units and pixels.
    if (size_changed && callbacks.on_resized && !is_minimized())
    {
        std::uint32_t w, h;
        get_client_size(w, h);
        if (w && h)
            callbacks.on_resized(w, h);
    }
}

} // namespace xray::pal
