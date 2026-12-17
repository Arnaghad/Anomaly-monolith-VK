#include "pal_input_sdl3.h"
#include "pal_window_sdl3.h"
#include "xr_input_keys.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

#define TEST_CHECK(cond)                                                              \
    do                                                                                \
    {                                                                                 \
        if (!(cond))                                                                  \
        {                                                                             \
            std::fprintf(stderr, "TEST_CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::abort();                                                             \
        }                                                                             \
    } while (0)

namespace
{

void test_scancode_and_mouse_mapping()
{
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_W) == DIK_W);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_A) == DIK_A);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_S) == DIK_S);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_D) == DIK_D);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_ESCAPE) == DIK_ESCAPE);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_GRAVE) == DIK_GRAVE);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_LSHIFT) == DIK_LSHIFT);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_RSHIFT) == DIK_RSHIFT);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_LCTRL) == DIK_LCONTROL);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_RCTRL) == DIK_RCONTROL);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_LALT) == DIK_LMENU);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_RALT) == DIK_RMENU);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_F12) == DIK_F12);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_KP_ENTER) == DIK_NUMPADENTER);
    TEST_CHECK(xray::pal::sdl_scancode_to_dik(SDL_SCANCODE_PAUSE) == DIK_PAUSE);

    TEST_CHECK(xray::pal::dik_to_sdl_scancode(DIK_W) == SDL_SCANCODE_W);
    TEST_CHECK(xray::pal::dik_to_sdl_scancode(DIK_ESCAPE) == SDL_SCANCODE_ESCAPE);
    TEST_CHECK(xray::pal::dik_to_sdl_scancode(DIK_SPACE) == SDL_SCANCODE_SPACE);

    TEST_CHECK(xray::pal::sdl_mouse_button_to_xray(SDL_BUTTON_LEFT) == 0);
    TEST_CHECK(xray::pal::sdl_mouse_button_to_xray(SDL_BUTTON_RIGHT) == 1);
    TEST_CHECK(xray::pal::sdl_mouse_button_to_xray(SDL_BUTTON_MIDDLE) == 2);
    TEST_CHECK(xray::pal::sdl_mouse_button_to_xray(SDL_BUTTON_X1) == 3);
    TEST_CHECK(xray::pal::sdl_mouse_button_to_xray(SDL_BUTTON_X2) == 4);
    TEST_CHECK(xray::pal::sdl_mouse_button_to_xray(99) == -1);
}

void test_input_backend_pipeline()
{
    xray::pal::SdlInputBackend input;

    std::vector<int> pressed;
    std::vector<int> held;
    std::vector<int> released;
    int last_dx = 0;
    int last_dy = 0;
    int last_wheel = 0;
    int mouse_pressed = -1;
    int mouse_released = -1;
    bool alt_f4_fired = false;

    xray::pal::SdlInputCallbacks cb;
    cb.on_key_press = [&](int dik) { pressed.push_back(dik); };
    cb.on_key_hold = [&](int dik) { held.push_back(dik); };
    cb.on_key_release = [&](int dik) { released.push_back(dik); };
    cb.on_mouse_press = [&](int btn) { mouse_pressed = btn; };
    cb.on_mouse_release = [&](int btn) { mouse_released = btn; };
    cb.on_mouse_move = [&](int dx, int dy) { last_dx += dx; last_dy += dy; };
    cb.on_mouse_wheel = [&](int dz) { last_wheel += dz; };
    cb.on_alt_f4 = [&]() { alt_f4_fired = true; };

    SDL_Event key_down{};
    key_down.type = SDL_EVENT_KEY_DOWN;
    key_down.key.scancode = SDL_SCANCODE_W;
    key_down.key.down = true;
    input.feed_sdl_event(key_down);

    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.xrel = 15.0f;
    motion.motion.yrel = -8.0f;
    input.feed_sdl_event(motion);

    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = 1.0f;
    input.feed_sdl_event(wheel);

    SDL_Event mb_down{};
    mb_down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mb_down.button.button = SDL_BUTTON_RIGHT;
    input.feed_sdl_event(mb_down);

    input.dispatch_frame(100, true, cb);

    TEST_CHECK(pressed.size() == 1 && pressed[0] == DIK_W);
    TEST_CHECK(held.size() == 1 && held[0] == DIK_W);
    TEST_CHECK(input.is_key_down(DIK_W));
    TEST_CHECK(mouse_pressed == 1);
    TEST_CHECK(input.is_mouse_btn_down(1));
    TEST_CHECK(last_dx == 15 && last_dy == -8);
    TEST_CHECK(last_wheel == 120);

    // Same-frame DIK_PAUSE down+up suppresses immediate release flicker
    SDL_Event pause_down{};
    pause_down.type = SDL_EVENT_KEY_DOWN;
    pause_down.key.scancode = SDL_SCANCODE_PAUSE;
    pause_down.key.down = true;
    input.feed_sdl_event(pause_down);

    SDL_Event pause_up{};
    pause_up.type = SDL_EVENT_KEY_UP;
    pause_up.key.scancode = SDL_SCANCODE_PAUSE;
    pause_up.key.down = false;
    input.feed_sdl_event(pause_up);

    SDL_Event mb_up{};
    mb_up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    mb_up.button.button = SDL_BUTTON_RIGHT;
    input.feed_sdl_event(mb_up);

    released.clear();
    input.dispatch_frame(116, true, cb);
    TEST_CHECK(mouse_released == 1);
    TEST_CHECK(!input.is_mouse_btn_down(1));
    TEST_CHECK(released.empty()); // DIK_PAUSE release suppressed

    // Focus loss clears stuck keys
    input.on_focus_lost();
    TEST_CHECK(!input.is_key_down(DIK_W));

    // Alt+F4 trigger
    SDL_Event alt_down{};
    alt_down.type = SDL_EVENT_KEY_DOWN;
    alt_down.key.scancode = SDL_SCANCODE_LALT;
    alt_down.key.down = true;
    input.feed_sdl_event(alt_down);

    SDL_Event f4_down{};
    f4_down.type = SDL_EVENT_KEY_DOWN;
    f4_down.key.scancode = SDL_SCANCODE_F4;
    f4_down.key.down = true;
    input.feed_sdl_event(f4_down);

    input.dispatch_frame(132, true, cb);
    TEST_CHECK(alt_f4_fired);

    // Fractional relative mouse accumulation (0.4 x 3 = 1.2 -> dx=1 rem 0.2; +0.8 = 1.0 -> dx=1)
    input.on_focus_gained();
    last_dx = 0;
    last_dy = 0;
    SDL_Event frac_motion{};
    frac_motion.type = SDL_EVENT_MOUSE_MOTION;
    frac_motion.motion.xrel = 0.4f;
    frac_motion.motion.yrel = -0.4f;
    input.feed_sdl_event(frac_motion);
    input.feed_sdl_event(frac_motion);
    input.feed_sdl_event(frac_motion);
    input.dispatch_frame(148, true, cb);
    TEST_CHECK(last_dx == 1 && last_dy == -1);

    last_dx = 0;
    last_dy = 0;
    frac_motion.motion.xrel = 0.8f;
    frac_motion.motion.yrel = -0.8f;
    input.feed_sdl_event(frac_motion);
    input.dispatch_frame(164, true, cb);
    TEST_CHECK(last_dx == 1 && last_dy == -1);

    // Transition suppression discards motion for N frames after mode toggle / warp
    input.ignore_motion_for_frames(1);
    last_dx = 0;
    last_dy = 0;
    motion.motion.xrel = 100.0f;
    motion.motion.yrel = -100.0f;
    input.feed_sdl_event(motion);
    input.dispatch_frame(180, true, cb);
    TEST_CHECK(last_dx == 0 && last_dy == 0);

    motion.motion.xrel = 5.0f;
    motion.motion.yrel = 3.0f;
    input.feed_sdl_event(motion);
    input.dispatch_frame(196, true, cb);
    TEST_CHECK(last_dx == 5 && last_dy == 3);
}

void test_display_startup()
{
    using namespace xray::pal;
    SdlWindow window;
    TEST_CHECK(window.initialize_video());
    TEST_CHECK(!window.valid());
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    TEST_CHECK(displays && count > 0);
    SdlWindowConfig cfg;
    cfg.display = displays[count - 1];
    SDL_free(displays);
    cfg.mode = WindowMode::Fullscreen;
    TEST_CHECK(window.create(cfg));
    SDL_Window* handle = window.sdl_handle();
    TEST_CHECK(SDL_GetDisplayForWindow(handle) == cfg.display);
    TEST_CHECK(SDL_GetWindowFlags(handle) & SDL_WINDOW_FULLSCREEN);
    int pw = 0, ph = 0;
    TEST_CHECK(SDL_GetWindowSizeInPixels(handle, &pw, &ph));
    TEST_CHECK(pw > 0 && ph > 0);

    // SDL can queue several sizes before the first pump, including logical units.
    SDL_Event event{};
    event.window.windowID = SDL_GetWindowID(handle);
    event.window.data1 = 1932;
    event.window.data2 = 1087;
    event.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    TEST_CHECK(SDL_PushEvent(&event));
    event.type = SDL_EVENT_WINDOW_RESIZED;
    event.window.data1 = 640;
    event.window.data2 = 480;
    TEST_CHECK(SDL_PushEvent(&event));
    SdlWindowEvents events;
    int resize_count = 0;
    events.on_resized = [&](std::uint32_t w, std::uint32_t h) {
        ++resize_count;
        TEST_CHECK(w == static_cast<std::uint32_t>(pw));
        TEST_CHECK(h == static_cast<std::uint32_t>(ph));
    };
    window.pump_events(events);
    TEST_CHECK(resize_count == 1);

    event.window.windowID += 1;
    TEST_CHECK(SDL_PushEvent(&event));
    window.pump_events(events);
    TEST_CHECK(resize_count == 1);
}

void test_sdl_window_lifecycle()
{
    xray::pal::SdlWindow window;
    xray::pal::SdlWindowConfig cfg;
    cfg.title = "Monolith-VK H1 Test Window";
    cfg.width = 640;
    cfg.height = 480;
    cfg.mode = xray::pal::WindowMode::Windowed;
    cfg.hidden = true;

    TEST_CHECK(window.create(cfg));
    TEST_CHECK(window.valid());
    TEST_CHECK(window.sdl_handle() != nullptr);

    const auto surf = window.surface_handle();
    TEST_CHECK(surf.valid());

    std::uint32_t w = 0;
    std::uint32_t h = 0;
    window.get_client_size(w, h);
    TEST_CHECK(w > 0 && h > 0);

    window.set_title("Monolith-VK H1 Renamed");

    (void)window.has_input_focus();
    window.set_mouse_grab(true);
    window.warp_mouse_pixels(static_cast<int>(w / 2), static_cast<int>(h / 2));
    const bool rel_ok = xray::pal::SdlInputBackend::set_relative_mouse_mode(window.sdl_handle(), true);
    std::printf("[INFO] h1_sdl3_window_input_contract: relative_mouse_mode=%d\n", rel_ok ? 1 : 0);
    xray::pal::SdlInputBackend::set_relative_mouse_mode(window.sdl_handle(), false);
    window.set_mouse_grab(false);

    xray::pal::SdlWindowEvents events;
    window.pump_events(events);

    window.destroy();
    TEST_CHECK(!window.valid());
}

} // namespace

int main()
{
    test_scancode_and_mouse_mapping();
    test_input_backend_pipeline();
    test_sdl_window_lifecycle();
    test_display_startup();
    std::puts("[PASS] h1_sdl3_window_input_contract");
    return 0;
}
