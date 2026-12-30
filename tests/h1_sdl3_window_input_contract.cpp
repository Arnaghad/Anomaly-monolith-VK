#include "pal_input_sdl3.h"
#include "pal_window_sdl3.h"
#include "xr_input_keys.h"

#include <SDL3/SDL_keycode.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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

    // Reset reads the client size before the next event pump. Exercise a
    // resolution change without a mode switch, then a round trip via borderless.
    using xray::pal::WindowMode;
    const auto check_mode = [&](WindowMode mode, int width, int height) {
        window.set_mode(mode, width, height);
        int logical_w = 0, logical_h = 0;
        TEST_CHECK(SDL_GetWindowSize(window.sdl_handle(), &logical_w, &logical_h));
        TEST_CHECK(logical_w == width && logical_h == height);
        // The dummy driver used by CTest has no window decorations.
        if (std::strcmp(SDL_GetCurrentVideoDriver(), "windows") == 0)
            TEST_CHECK(bool(SDL_GetWindowFlags(window.sdl_handle()) & SDL_WINDOW_BORDERLESS)
                == (mode == WindowMode::Borderless));
        window.get_client_size(w, h);
        int pixel_w = 0, pixel_h = 0;
        TEST_CHECK(SDL_GetWindowSizeInPixels(window.sdl_handle(), &pixel_w, &pixel_h));
        TEST_CHECK(w == static_cast<unsigned>(pixel_w) && h == static_cast<unsigned>(pixel_h));
    };
    check_mode(WindowMode::Windowed, 800, 600);
    check_mode(WindowMode::Borderless, 1024, 768);
    check_mode(WindowMode::Windowed, 640, 480);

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

void test_cp1251_and_dik_to_text()
{
    using namespace xray::pal;

    char ch = 0;
    // ASCII + rejected controls / SDL scancode keys / unmappable glyphs
    TEST_CHECK(unicode_to_cp1251('a', ch) && ch == 'a');
    TEST_CHECK(unicode_to_cp1251('_', ch) && ch == '_');
    TEST_CHECK(unicode_to_cp1251(' ', ch) && ch == ' ');
    TEST_CHECK(!unicode_to_cp1251(0x1Fu, ch));
    TEST_CHECK(!unicode_to_cp1251(0x7Fu, ch));
    TEST_CHECK(!unicode_to_cp1251(SDLK_SCANCODE_MASK | SDL_SCANCODE_A, ch));
    TEST_CHECK(!unicode_to_cp1251(0x20B4u, ch)); // Ukrainian hryvnia sign not in CP1251

    // Cyrillic + Ukrainian extended letters + Numero sign
    TEST_CHECK(unicode_to_cp1251(0x0410u, ch) && static_cast<unsigned char>(ch) == 0xC0u); // А
    TEST_CHECK(unicode_to_cp1251(0x042Fu, ch) && static_cast<unsigned char>(ch) == 0xDFu); // Я
    TEST_CHECK(unicode_to_cp1251(0x0430u, ch) && static_cast<unsigned char>(ch) == 0xE0u); // а
    TEST_CHECK(unicode_to_cp1251(0x044Fu, ch) && static_cast<unsigned char>(ch) == 0xFFu); // я
    TEST_CHECK(unicode_to_cp1251(0x0401u, ch) && static_cast<unsigned char>(ch) == 0xA8u); // Ё
    TEST_CHECK(unicode_to_cp1251(0x0451u, ch) && static_cast<unsigned char>(ch) == 0xB8u); // ё
    TEST_CHECK(unicode_to_cp1251(0x0490u, ch) && static_cast<unsigned char>(ch) == 0xA5u); // Ґ
    TEST_CHECK(unicode_to_cp1251(0x0491u, ch) && static_cast<unsigned char>(ch) == 0xB4u); // ґ
    TEST_CHECK(unicode_to_cp1251(0x0404u, ch) && static_cast<unsigned char>(ch) == 0xAAu); // Є
    TEST_CHECK(unicode_to_cp1251(0x0454u, ch) && static_cast<unsigned char>(ch) == 0xBAu); // є
    TEST_CHECK(unicode_to_cp1251(0x0406u, ch) && static_cast<unsigned char>(ch) == 0xB2u); // І
    TEST_CHECK(unicode_to_cp1251(0x0456u, ch) && static_cast<unsigned char>(ch) == 0xB3u); // і
    TEST_CHECK(unicode_to_cp1251(0x0407u, ch) && static_cast<unsigned char>(ch) == 0xAFu); // Ї
    TEST_CHECK(unicode_to_cp1251(0x0457u, ch) && static_cast<unsigned char>(ch) == 0xBFu); // ї
    TEST_CHECK(unicode_to_cp1251(0x2116u, ch) && static_cast<unsigned char>(ch) == 0xB9u); // №

    // Case toggle for CapsLock handling
    TEST_CHECK(toggle_unicode_letter_case('a') == 'A');
    TEST_CHECK(toggle_unicode_letter_case('A') == 'a');
    TEST_CHECK(toggle_unicode_letter_case('1') == '1');
    TEST_CHECK(toggle_unicode_letter_case('-') == '-');
    TEST_CHECK(toggle_unicode_letter_case(0x0430u) == 0x0410u); // а <-> А
    TEST_CHECK(toggle_unicode_letter_case(0x0410u) == 0x0430u);
    TEST_CHECK(toggle_unicode_letter_case(0x0457u) == 0x0407u); // ї <-> Ї
    TEST_CHECK(toggle_unicode_letter_case(0x0407u) == 0x0457u);
    TEST_CHECK(toggle_unicode_letter_case(0x0454u) == 0x0404u); // є <-> Є
    TEST_CHECK(toggle_unicode_letter_case(0x0404u) == 0x0454u);
    TEST_CHECK(toggle_unicode_letter_case(0x0456u) == 0x0406u); // і <-> І
    TEST_CHECK(toggle_unicode_letter_case(0x0406u) == 0x0456u);
    TEST_CHECK(toggle_unicode_letter_case(0x0491u) == 0x0490u); // ґ <-> Ґ
    TEST_CHECK(toggle_unicode_letter_case(0x0490u) == 0x0491u);
    TEST_CHECK(toggle_unicode_letter_case(0x0451u) == 0x0401u); // ё <-> Ё
    TEST_CHECK(toggle_unicode_letter_case(0x0401u) == 0x0451u);

    // UTF-8 <-> CP1251 round-trip
    char cp_buf[64] = {};
    const char* ascii_cmd = "xrr_join 127.0.0.1";
    TEST_CHECK(utf8_to_cp1251(ascii_cmd, cp_buf, sizeof(cp_buf)));
    TEST_CHECK(std::strcmp(cp_buf, ascii_cmd) == 0);
    TEST_CHECK(cp1251_to_utf8(cp_buf) == ascii_cmd);

    const char* ua_utf8 = "Сталкер Їжак Ґанок Єнот Іван";
    TEST_CHECK(utf8_to_cp1251(ua_utf8, cp_buf, sizeof(cp_buf)));
    TEST_CHECK(cp1251_to_utf8(cp_buf) == ua_utf8);

    // Small-buffer truncation safety (never writes past dst_sz, always null-terminates)
    char small_buf[4] = {};
    TEST_CHECK(utf8_to_cp1251(ascii_cmd, small_buf, sizeof(small_buf)));
    TEST_CHECK(std::strcmp(small_buf, "xrr") == 0);
    TEST_CHECK(!utf8_to_cp1251(ascii_cmd, small_buf, 0));

    // sdl_dik_to_cp1251 with SDL video initialized
    SdlWindow window;
    TEST_CHECK(window.initialize_video());

    char out[16] = {};
    TEST_CHECK(sdl_dik_to_cp1251(DIK_X, false, false, false, false, false, out, sizeof(out)) && std::strcmp(out, "x") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_X, true, false, false, false, false, out, sizeof(out)) && std::strcmp(out, "X") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_X, false, true, false, false, false, out, sizeof(out)) && std::strcmp(out, "X") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_X, true, true, false, false, false, out, sizeof(out)) && std::strcmp(out, "x") == 0);

    TEST_CHECK(sdl_dik_to_cp1251(DIK_MINUS, false, false, false, false, false, out, sizeof(out)) && std::strcmp(out, "-") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_MINUS, true, false, false, false, false, out, sizeof(out)) && std::strcmp(out, "_") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_MINUS, false, true, false, false, false, out, sizeof(out)) && std::strcmp(out, "-") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_MINUS, true, true, false, false, false, out, sizeof(out)) && std::strcmp(out, "_") == 0);

    TEST_CHECK(sdl_dik_to_cp1251(DIK_1, false, false, false, false, false, out, sizeof(out)) && std::strcmp(out, "1") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_1, true, false, false, false, false, out, sizeof(out)) && std::strcmp(out, "!") == 0);
    TEST_CHECK(sdl_dik_to_cp1251(DIK_1, false, true, false, false, false, out, sizeof(out)) && std::strcmp(out, "1") == 0);

    TEST_CHECK(!sdl_dik_to_cp1251(DIK_X, false, false, true, false, false, out, sizeof(out)));
    TEST_CHECK(!sdl_dik_to_cp1251(DIK_X, false, false, false, true, false, out, sizeof(out)));
}

} // namespace

int main(int argc, char** argv)
{
    // Native window checks must also run on hosts with a non-US keyboard layout.
    if (argc == 2 && std::strcmp(argv[1], "--window-only") == 0)
    {
        test_sdl_window_lifecycle();
        test_display_startup();
        std::puts("[PASS] h1_sdl3_window_input_contract --window-only");
        return 0;
    }
    test_scancode_and_mouse_mapping();
    test_input_backend_pipeline();
    test_sdl_window_lifecycle();
    test_display_startup();
    test_cp1251_and_dik_to_text();
    std::puts("[PASS] h1_sdl3_window_input_contract");
    return 0;
}
