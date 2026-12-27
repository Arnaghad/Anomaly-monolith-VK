#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "launcher_config.h"

#include <windows.h>
#include <commctrl.h>

#include <algorithm>
using std::max;
using std::min;
#include <cctype>
#include <objidl.h>
#include <gdiplus.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "../xrGame/xrRazom/net/xrr_wine_steam_overlay.h"

namespace fs = std::filesystem;
using namespace xray::launcher;

namespace
{

constexpr int kBaseClientW = 961;
constexpr int kBaseClientH = 493;

constexpr int kResBgPng = 201;
constexpr int kResPanelPng = 202;

constexpr int kIdRadioDx8R1 = 1000;
constexpr int kIdRadioDx9R2 = 1001;
constexpr int kIdRadioDx10R3 = 1002;
constexpr int kIdRadioDx11R4 = 1018;
constexpr int kIdRadioVkR5 = 1019;
constexpr int kIdCheckAvx = 1020;
constexpr int kIdCheckR5Thread = 1003;
constexpr int kIdCheckDebugMode = 1004;
constexpr int kIdComboShadowMap = 1005;
constexpr int kIdCheckFixSound = 1006;
constexpr int kIdCheckPrefetchSounds = 1007;
constexpr int kIdCheckResetGfx = 1008;
constexpr int kIdEditResWidth = 1009;
constexpr int kIdEditResHeight = 1010;
constexpr int kIdComboWindowMode = 1011;
constexpr int kIdBtnPlay = 1012;
constexpr int kIdCheckDeleteCache = 1013;
constexpr int kIdCheckRestoreUser = 1014;
constexpr int kIdBtnVerify = 1015;
constexpr int kIdBtnSave = 1016;
constexpr int kIdBtnQuit = 1017;

constexpr UINT kMsgVerifyProgress = WM_APP + 1;
constexpr UINT kMsgVerifyDone = WM_APP + 2;

const COLORREF kColorDarkBg = RGB(32, 32, 32);
const COLORREF kColorHoverBg = RGB(48, 48, 48);
const COLORREF kColorPressBg = RGB(22, 22, 22);
const COLORREF kColorListSelBg = RGB(58, 58, 58);
const COLORREF kColorDarkGray = RGB(169, 169, 169);
const COLORREF kColorBorderGray = RGB(110, 110, 110);
const COLORREF kColorGroupBorder = RGB(90, 90, 90);
const COLORREF kColorDisabledText = RGB(105, 105, 105);
const COLORREF kColorOrangeRed = RGB(255, 69, 0);

struct VerifyDonePayload
{
    ChecksumReport report;
};

struct LauncherApp
{
    HINSTANCE hinst = nullptr;
    HWND hwnd = nullptr;
    int dpi = 96;

    HFONT ui_font = nullptr;
    HFONT warn_font = nullptr;
    HBRUSH dark_brush = nullptr;
    HBITMAP bg_bitmap = nullptr;

    std::unique_ptr<Gdiplus::Image> img_bg;
    std::unique_ptr<Gdiplus::Image> img_panel;

    fs::path root_dir;
    std::wstring forwarded_args;
    LauncherSettings settings;
    std::wstring status_text;

    bool verifying = false;
    HANDLE verify_thread = nullptr;
    int hovered_ctrl_id = 0;

    HWND radio_dx8 = nullptr;
    HWND radio_dx9 = nullptr;
    HWND radio_dx10 = nullptr;
    HWND radio_dx11 = nullptr;
    HWND radio_vk = nullptr;
    HWND chk_avx = nullptr;
    HWND chk_r5_thread = nullptr;
    HWND chk_debug = nullptr;
    HWND combo_smap = nullptr;
    HWND chk_fix_sound = nullptr;
    HWND chk_prefetch = nullptr;
    HWND chk_reset_gfx = nullptr;
    HWND edit_width = nullptr;
    HWND edit_height = nullptr;
    HWND combo_screen = nullptr;
    HWND btn_play = nullptr;
    HWND chk_del_cache = nullptr;
    HWND chk_restore_ltx = nullptr;
    HWND btn_verify = nullptr;
    HWND btn_save = nullptr;
    HWND btn_quit = nullptr;

    WNDPROC orig_combo_smap_proc = nullptr;
    WNDPROC orig_combo_screen_proc = nullptr;
    WNDPROC orig_btn_proc = nullptr;
};

int sx(const LauncherApp& app, int v)
{
    return MulDiv(v, app.dpi, 96);
}

std::wstring utf8_to_wide(const std::string& s)
{
    if (s.empty())
        return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0)
        return std::wstring(s.begin(), s.end());
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

fs::path get_executable_dir()
{
    std::wstring buf(1024, L'\0');
    for (;;)
    {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0)
            return fs::current_path();
        if (len < buf.size() - 1)
        {
            buf.resize(len);
            return fs::path(buf).parent_path();
        }
        buf.resize(buf.size() * 2);
    }
}

std::unique_ptr<Gdiplus::Image> load_png_from_rcdata(HINSTANCE hinst, int res_id)
{
    HRSRC hrsrc = FindResourceW(hinst, MAKEINTRESOURCEW(res_id), MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (!hrsrc)
        return nullptr;

    const DWORD size = SizeofResource(hinst, hrsrc);
    if (size == 0)
        return nullptr;

    HGLOBAL hres = LoadResource(hinst, hrsrc);
    if (!hres)
        return nullptr;

    const void* raw = LockResource(hres);
    if (!raw)
        return nullptr;

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hmem)
        return nullptr;

    void* dst = GlobalLock(hmem);
    if (!dst)
    {
        GlobalFree(hmem);
        return nullptr;
    }
    std::memcpy(dst, raw, size);
    GlobalUnlock(hmem);

    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(hmem, TRUE, &stream)) || !stream)
    {
        GlobalFree(hmem);
        return nullptr;
    }

    auto img = std::unique_ptr<Gdiplus::Image>(Gdiplus::Image::FromStream(stream));
    stream->Release();
    if (!img || img->GetLastStatus() != Gdiplus::Ok)
        return nullptr;
    return img;
}

void draw_groupbox_on_bg(const LauncherApp& app, HDC hdc, const wchar_t* title, int x, int y, int w, int h)
{
    const int rx = sx(app, x);
    const int ry = sx(app, y);
    const int rw = sx(app, w);
    const int rh = sx(app, h);

    HFONT old_font = static_cast<HFONT>(SelectObject(hdc, app.ui_font));
    SIZE text_sz{};
    GetTextExtentPoint32W(hdc, title, static_cast<int>(std::wcslen(title)), &text_sz);

    const int top_y = ry + text_sz.cy / 2;
    const int text_x = rx + sx(app, 8);
    const int gap_l = text_x - sx(app, 2);
    const int gap_r = text_x + text_sz.cx + sx(app, 2);

    HPEN pen = CreatePen(PS_SOLID, 1, kColorGroupBorder);
    HPEN old_pen = static_cast<HPEN>(SelectObject(hdc, pen));

    // Top-left segment before title
    MoveToEx(hdc, rx, top_y, nullptr);
    LineTo(hdc, gap_l, top_y);
    // Top-right segment after title -> right -> bottom -> left -> top
    MoveToEx(hdc, gap_r, top_y, nullptr);
    LineTo(hdc, rx + rw - 1, top_y);
    LineTo(hdc, rx + rw - 1, ry + rh - 1);
    LineTo(hdc, rx, ry + rh - 1);
    LineTo(hdc, rx, top_y);

    SelectObject(hdc, old_pen);
    DeleteObject(pen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, kColorDarkGray);
    RECT trc = {text_x, ry, gap_r, ry + text_sz.cy + 2};
    DrawTextW(hdc, title, -1, &trc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, old_font);
}

void build_background_cache(LauncherApp& app)
{
    if (app.bg_bitmap)
    {
        DeleteObject(app.bg_bitmap);
        app.bg_bitmap = nullptr;
    }

    const int cw = sx(app, kBaseClientW);
    const int ch = sx(app, kBaseClientH);

    HDC screen_dc = GetDC(app.hwnd);
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    app.bg_bitmap = CreateCompatibleBitmap(screen_dc, cw, ch);
    HBITMAP old_bmp = static_cast<HBITMAP>(SelectObject(mem_dc, app.bg_bitmap));

    // Base dark background fallback
    RECT full_rc = {0, 0, cw, ch};
    HBRUSH fallback_br = CreateSolidBrush(RGB(18, 18, 18));
    FillRect(mem_dc, &full_rc, fallback_br);
    DeleteObject(fallback_br);

    {
        Gdiplus::Graphics gfx(mem_dc);
        gfx.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

        if (app.img_bg)
            gfx.DrawImage(app.img_bg.get(), 0, 0, cw, ch);

        if (app.img_panel)
            gfx.DrawImage(app.img_panel.get(), sx(app, 16), sx(app, 40), sx(app, 541), sx(app, 413));
    }

    // GroupBox frames matching original WinForms layout
    draw_groupbox_on_bg(app, mem_dc, L" Renderer ", 25, 92, 192, 140);
    draw_groupbox_on_bg(app, mem_dc, L" Misc Settings ", 25, 268, 192, 161);
    draw_groupbox_on_bg(app, mem_dc, L" Graphics settings ", 255, 127, 267, 302);

    // "Screen Resolution" label inside Graphics settings (16+239+10, 40+87+20)
    {
        HFONT old_font = static_cast<HFONT>(SelectObject(mem_dc, app.ui_font));
        SetBkMode(mem_dc, TRANSPARENT);
        SetTextColor(mem_dc, kColorDarkGray);
        RECT lbl_rc = {sx(app, 265), sx(app, 147), sx(app, 265 + 251), sx(app, 147 + 23)};
        DrawTextW(mem_dc, L"Screen Resolution", -1, &lbl_rc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem_dc, old_font);
    }

    // Dark 1px borders and background behind resolution edit fields
    auto draw_edit_frame = [&](int x, int y, int w, int h) {
        RECT r = {sx(app, x), sx(app, y), sx(app, x + w), sx(app, y + h)};
        FillRect(mem_dc, &r, app.dark_brush);
        HBRUSH border_br = CreateSolidBrush(kColorBorderGray);
        FrameRect(mem_dc, &r, border_br);
        DeleteObject(border_br);
    };
    draw_edit_frame(268, 168, 115, 20);
    draw_edit_frame(394, 168, 115, 20);

    SelectObject(mem_dc, old_bmp);
    DeleteDC(mem_dc);
    ReleaseDC(app.hwnd, screen_dc);
}

void set_status(LauncherApp& app, const std::wstring& text)
{
    app.status_text = text;
    RECT rc = {sx(app, 25), sx(app, 460), sx(app, 25 + 912), sx(app, 460 + 23)};
    InvalidateRect(app.hwnd, &rc, FALSE);
}

void update_resolution_edits_from_settings(LauncherApp& app)
{
    wchar_t wbuf[32] = {};
    wchar_t hbuf[32] = {};
    std::swprintf(wbuf, 32, L"%d", app.settings.width);
    std::swprintf(hbuf, 32, L"%d", app.settings.height);
    SetWindowTextW(app.edit_width, wbuf);
    SetWindowTextW(app.edit_height, hbuf);
}

void sync_ui_from_settings(LauncherApp& app)
{
    update_resolution_edits_from_settings(app);
    SendMessageW(app.combo_screen, CB_SETCURSEL, static_cast<WPARAM>(app.settings.screen_mode), 0);
    SendMessageW(app.combo_smap, CB_SETCURSEL, static_cast<WPARAM>(std::clamp(app.settings.shadow_map_index, 0, 4)), 0);

    for (HWND h : {app.radio_dx8, app.radio_dx9, app.radio_dx10, app.radio_dx11, app.radio_vk,
                   app.chk_avx, app.chk_r5_thread, app.chk_debug,
                   app.chk_fix_sound, app.chk_prefetch, app.chk_reset_gfx,
                   app.chk_del_cache, app.chk_restore_ltx})
    {
        if (h)
            InvalidateRect(h, nullptr, FALSE);
    }
}

void read_settings_from_ui(LauncherApp& app)
{
    wchar_t wbuf[32] = {};
    wchar_t hbuf[32] = {};
    GetWindowTextW(app.edit_width, wbuf, 32);
    GetWindowTextW(app.edit_height, hbuf, 32);
    const int parsed_w = std::wcstol(wbuf, nullptr, 10);
    const int parsed_h = std::wcstol(hbuf, nullptr, 10);
    if (parsed_w >= 640 && parsed_w <= 16384)
        app.settings.width = parsed_w;
    if (parsed_h >= 480 && parsed_h <= 16384)
        app.settings.height = parsed_h;

    const LRESULT scr_idx = SendMessageW(app.combo_screen, CB_GETCURSEL, 0, 0);
    if (scr_idx == 0)
        app.settings.screen_mode = ScreenMode::Borderless;
    else if (scr_idx == 2)
        app.settings.screen_mode = ScreenMode::Windowed;
    else
        app.settings.screen_mode = ScreenMode::Fullscreen;

    const LRESULT smap_idx = SendMessageW(app.combo_smap, CB_GETCURSEL, 0, 0);
    if (smap_idx >= 0 && smap_idx <= 4)
        app.settings.shadow_map_index = static_cast<int>(smap_idx);
}

bool apply_and_save_settings(LauncherApp& app, bool show_error_dialog)
{
    read_settings_from_ui(app);

    if (app.settings.restore_default_user_ltx && !restore_default_user_ltx(app.root_dir))
    {
        if (show_error_dialog)
            MessageBoxW(app.hwnd, L"Failed to restore default appdata\\user.ltx.", L"Anomaly Launcher", MB_OK | MB_ICONERROR);
        return false;
    }

    if (app.settings.delete_shader_cache && !clear_shader_cache(app.root_dir))
    {
        if (show_error_dialog)
            MessageBoxW(app.hwnd, L"Failed to clear appdata\\shaders_cache.", L"Anomaly Launcher", MB_OK | MB_ICONERROR);
        return false;
    }

    if (!save_launcher_cfg(app.root_dir, app.settings, true) ||
        !write_commandline_txt(app.root_dir, app.settings, true) ||
        !update_user_ltx(app.root_dir, app.settings))
    {
        if (show_error_dialog)
            MessageBoxW(app.hwnd, L"Failed to save AnomalyLauncher.cfg / commandline.txt / user.ltx.", L"Anomaly Launcher", MB_OK | MB_ICONERROR);
        return false;
    }

    app.settings.reset_gfx_settings = false;
    app.settings.delete_shader_cache = false;
    app.settings.restore_default_user_ltx = false;
    InvalidateRect(app.chk_reset_gfx, nullptr, FALSE);
    InvalidateRect(app.chk_del_cache, nullptr, FALSE);
    InvalidateRect(app.chk_restore_ltx, nullptr, FALSE);
    return true;
}

bool should_enable_steam_overlay_env(const fs::path& root_dir)
{
    auto trim = [](std::string_view s) -> std::string
    {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
            s.remove_prefix(1);
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
            s.remove_suffix(1);
        return std::string(s);
    };
    auto lower = [](std::string_view s) -> std::string
    {
        std::string out(s);
        for (char& c : out)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    auto parse_bool = [&](std::string_view line, std::string_view key, bool& out_val)
    {
        const std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#')
            return;
        if (t.size() <= key.size() || lower(std::string_view(t).substr(0, key.size())) != key ||
            !std::isspace(static_cast<unsigned char>(t[key.size()])))
            return;
        const std::string v = lower(trim(std::string_view(t).substr(key.size())));
        if (v == "on" || v == "1" || v == "true")
            out_val = true;
        else if (v == "off" || v == "0" || v == "false")
            out_val = false;
    };

    std::error_code ec;
    const fs::path ltx_path = root_dir / L"appdata" / L"user.ltx";
    if (!fs::is_regular_file(ltx_path, ec))
        return false;
    std::ifstream in(ltx_path);
    if (!in)
        return false;
    bool online = true;
    bool steam = false;
    std::string line;
    while (std::getline(in, line))
    {
        parse_bool(line, "xrr_online", online);
        parse_bool(line, "xrr_steam", steam);
    }
    return online && steam;
}

void prepare_steam_overlay_env_for_child(const fs::path& root_dir)
{
    const bool want_xrrazom_steam = should_enable_steam_overlay_env(root_dir);
    const bool has_steam_env =
        !xrr::overlay_detail::is_empty_or_zero(xrr::wine_overlay::get_env_prefer_unix("SteamAppId")) ||
        !xrr::overlay_detail::is_empty_or_zero(xrr::wine_overlay::get_env_prefer_unix("SteamGameId")) ||
        !xrr::overlay_detail::is_empty_or_zero(xrr::wine_overlay::get_env_prefer_unix("SteamOverlayGameId"));
    if (!want_xrrazom_steam && !has_steam_env)
        return;

    const bool injected = xrr::wine_overlay::prepare_env_for_steam_overlay(
        41700u, want_xrrazom_steam, /*inject_ld_preload_for_child=*/true);
    if (xrr::wine_overlay::is_running_under_wine() &&
        (injected || xrr::wine_overlay::has_linux_overlay_preloaded()))
    {
        xrr::wine_overlay::set_env_win_and_unix("XRAY_STEAM_OVERLAY_BOOTSTRAPPED", "1");
    }
}

void on_play_clicked(LauncherApp& app)
{
    app.settings.avx_support = effective_avx_support(app.settings.avx_support, cpu_supports_x86_64_v3());
    if (!apply_and_save_settings(app, true))
        return;

    prepare_steam_overlay_env_for_child(app.root_dir);

    const std::wstring exe_name = utf8_to_wide(target_engine_exe_name(app.settings.renderer, app.settings.avx_support));
    const fs::path exe_path = app.root_dir / L"bin" / exe_name;
    std::error_code ec;
    if (!fs::exists(exe_path, ec))
    {
        std::wstring msg = L"Engine executable not found:\n" + exe_path.wstring();
        MessageBoxW(app.hwnd, msg.c_str(), L"Anomaly Launcher", MB_OK | MB_ICONERROR);
        return;
    }

    std::wstring cmdline = L"\"" + exe_path.wstring() + L"\"";
    if (app.settings.renderer == RendererMode::VulkanR5)
        cmdline += L" -r5";
    else if (app.settings.renderer == RendererMode::DirectX11R4)
        cmdline += L" -r4";
    if (!app.forwarded_args.empty())
    {
        cmdline += L" ";
        cmdline += app.forwarded_args;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmdline.begin(), cmdline.end());
    cmd_buf.push_back(L'\0');

    const std::wstring work_dir = app.root_dir.wstring();
    if (!CreateProcessW(
            exe_path.c_str(),
            cmd_buf.data(),
            nullptr,
            nullptr,
            FALSE,
            0,
            nullptr,
            work_dir.c_str(),
            &si,
            &pi))
    {
        const DWORD err = GetLastError();
        wchar_t msg[512] = {};
        std::swprintf(msg, 512, L"Failed to launch %ls (Win32 error %lu).", exe_path.c_str(), err);
        MessageBoxW(app.hwnd, msg, L"Anomaly Launcher", MB_OK | MB_ICONERROR);
        return;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    PostQuitMessage(0);
}

DWORD WINAPI verify_worker_proc(LPVOID param)
{
    auto* app = static_cast<LauncherApp*>(param);
    auto* payload = new VerifyDonePayload();
    payload->report = verify_checksums_md5(app->root_dir, [&](std::size_t cur, std::size_t total, const std::string&) {
        if (total > 0)
        {
            const int pct = static_cast<int>((cur * 100) / total);
            PostMessageW(app->hwnd, kMsgVerifyProgress, static_cast<WPARAM>(pct), static_cast<LPARAM>(cur));
        }
    });
    PostMessageW(app->hwnd, kMsgVerifyDone, 0, reinterpret_cast<LPARAM>(payload));
    return 0;
}

void on_verify_clicked(LauncherApp& app)
{
    if (app.verifying)
        return;

    std::error_code ec;
    const fs::path manifest = app.root_dir / L"tools" / L"checksums.md5";
    if (!fs::exists(manifest, ec))
    {
        set_status(app, L"tools\\checksums.md5 not found");
        MessageBoxW(app.hwnd, L"tools\\checksums.md5 was not found in the game directory.", L"Verify Installed Version", MB_OK | MB_ICONINFORMATION);
        return;
    }

    if (app.verify_thread)
    {
        CloseHandle(app.verify_thread);
        app.verify_thread = nullptr;
    }

    app.verifying = true;
    EnableWindow(app.btn_verify, FALSE);
    set_status(app, L"Verifying install... 0%");

    app.verify_thread = CreateThread(nullptr, 0, verify_worker_proc, &app, 0, nullptr);
    if (!app.verify_thread)
    {
        app.verifying = false;
        EnableWindow(app.btn_verify, TRUE);
        set_status(app, L"Failed to start verification");
    }
}

void create_fonts(LauncherApp& app)
{
    // Original WinForms font: Microsoft Sans Serif, 8.25pt
    const int height_825 = -MulDiv(825, app.dpi, 7200);
    app.ui_font = CreateFontW(
        height_825, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Microsoft Sans Serif");
    app.warn_font = CreateFontW(
        height_825, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Microsoft Sans Serif");

    if (!app.ui_font)
        app.ui_font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    if (!app.warn_font)
        app.warn_font = app.ui_font;
}

void paint_closed_combobox(LauncherApp& app, HWND hwnd, HDC hdc)
{
    RECT rc{};
    GetClientRect(hwnd, &rc);

    const bool dropped = (SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0);
    const bool enabled = (IsWindowEnabled(hwnd) != FALSE);
    const COLORREF bg_col = dropped ? kColorHoverBg : kColorDarkBg;

    HBRUSH bg_br = CreateSolidBrush(bg_col);
    FillRect(hdc, &rc, bg_br);
    DeleteObject(bg_br);

    HBRUSH border_br = CreateSolidBrush(kColorBorderGray);
    FrameRect(hdc, &rc, border_br);
    DeleteObject(border_br);

    const LRESULT sel = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
    if (sel != CB_ERR)
    {
        const LRESULT len = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
        if (len > 0 && len < 256)
        {
            std::wstring text(static_cast<std::size_t>(len) + 1, L'\0');
            SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(sel), reinterpret_cast<LPARAM>(text.data()));
            text.resize(static_cast<std::size_t>(len));

            HFONT old_font = static_cast<HFONT>(SelectObject(hdc, app.ui_font));
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, enabled ? kColorDarkGray : kColorDisabledText);
            RECT trc = {rc.left + sx(app, 6), rc.top, rc.right - sx(app, 20), rc.bottom};
            DrawTextW(hdc, text.c_str(), -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(hdc, old_font);
        }
    }

    // Small downward arrow on right
    const int cx = rc.right - sx(app, 10);
    const int cy = (rc.top + rc.bottom) / 2;
    const int aw = sx(app, 4);
    const int ah = sx(app, 4);
    POINT tri[3] = {
        {cx - aw, cy - ah / 2},
        {cx + aw, cy - ah / 2},
        {cx, cy + ah / 2 + 1},
    };
    HBRUSH arrow_br = CreateSolidBrush(enabled ? kColorDarkGray : kColorDisabledText);
    HPEN arrow_pen = CreatePen(PS_SOLID, 1, enabled ? kColorDarkGray : kColorDisabledText);
    HBRUSH old_br = static_cast<HBRUSH>(SelectObject(hdc, arrow_br));
    HPEN old_pen = static_cast<HPEN>(SelectObject(hdc, arrow_pen));
    Polygon(hdc, tri, 3);
    SelectObject(hdc, old_br);
    SelectObject(hdc, old_pen);
    DeleteObject(arrow_br);
    DeleteObject(arrow_pen);
}

LRESULT CALLBACK combo_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    auto* app = reinterpret_cast<LauncherApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const int id = GetDlgCtrlID(hwnd);
    WNDPROC orig = (id == kIdComboShadowMap) ? app->orig_combo_smap_proc : app->orig_combo_screen_proc;

    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        paint_closed_combobox(*app, hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return CallWindowProcW(orig, hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK owner_btn_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    auto* app = reinterpret_cast<LauncherApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const int id = GetDlgCtrlID(hwnd);

    if (msg == WM_MOUSEMOVE)
    {
        if (app->hovered_ctrl_id != id)
        {
            app->hovered_ctrl_id = id;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    else if (msg == WM_MOUSELEAVE)
    {
        if (app->hovered_ctrl_id == id)
        {
            app->hovered_ctrl_id = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    else if (msg == WM_ERASEBKGND)
    {
        return 1;
    }

    return CallWindowProcW(app->orig_btn_proc, hwnd, msg, wparam, lparam);
}

void create_controls(LauncherApp& app)
{
    auto make_ctrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) -> HWND {
        HWND child = CreateWindowExW(
            0, cls, text, WS_CHILD | WS_VISIBLE | style,
            sx(app, x), sx(app, y), sx(app, w), sx(app, h),
            app.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), app.hinst, nullptr);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(app.ui_font), TRUE);
        return child;
    };

    auto make_owner_btn = [&](const wchar_t* text, int x, int y, int w, int h, int id, DWORD extra = 0) -> HWND {
        HWND child = make_ctrl(L"BUTTON", text, WS_TABSTOP | BS_OWNERDRAW | extra, x, y, w, h, id);
        SetWindowLongPtrW(child, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));
        WNDPROC prev = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(child, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(owner_btn_subclass_proc)));
        if (!app.orig_btn_proc)
            app.orig_btn_proc = prev;
        return child;
    };

    // Renderer GroupBox (25, 92): 5 radio buttons (DX8..DX11 + Vulkan R5)
    app.radio_dx8 = make_owner_btn(L"DirectX 8 (R1)", 31, 108, 180, 22, kIdRadioDx8R1, WS_GROUP);
    app.radio_dx9 = make_owner_btn(L"DirectX 9 (R2)", 31, 132, 180, 22, kIdRadioDx9R2);
    app.radio_dx10 = make_owner_btn(L"DirectX 10 (R3)", 31, 156, 180, 22, kIdRadioDx10R3);
    app.radio_dx11 = make_owner_btn(L"DirectX 11 (R4)", 31, 180, 180, 22, kIdRadioDx11R4);
    app.radio_vk = make_owner_btn(L"Vulkan 1.4 (R5)", 31, 204, 180, 22, kIdRadioVkR5);

    // Support for AVX2 / x86-64-v3 CPU in original checkBoxAVX slot (16+15, 40+198)
    const bool v3_ok = cpu_supports_x86_64_v3();
    if (!v3_ok)
        app.settings.avx_support = false;
    app.chk_avx = make_owner_btn(
        v3_ok ? L"Support for AVX2 (x86-64-v3)" : L"AVX2 / x86-64-v3 (unsupported)",
        31, 238, 196, 24, kIdCheckAvx);
    if (!v3_ok)
        EnableWindow(app.chk_avx, FALSE);

    // Misc Settings GroupBox (25, 268)
    app.chk_debug = make_owner_btn(L"Debug Mode", 31, 287, 180, 24, kIdCheckDebugMode);

    app.combo_smap = make_ctrl(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                               31, 317, 180, 160, kIdComboShadowMap);
    SendMessageW(app.combo_smap, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shadow Map 1536"));
    SendMessageW(app.combo_smap, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shadow Map 2048"));
    SendMessageW(app.combo_smap, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shadow Map 2560"));
    SendMessageW(app.combo_smap, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shadow Map 3072"));
    SendMessageW(app.combo_smap, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Shadow Map 4096"));
    SendMessageW(app.combo_smap, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), sx(app, 17));
    SendMessageW(app.combo_smap, CB_SETITEMHEIGHT, 0, sx(app, 18));
    SetWindowLongPtrW(app.combo_smap, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));
    app.orig_combo_smap_proc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(app.combo_smap, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(combo_subclass_proc)));

    app.chk_fix_sound = make_owner_btn(L"Sound problem workaround", 31, 344, 180, 24, kIdCheckFixSound);
    app.chk_prefetch = make_owner_btn(L"Prefetch sounds", 31, 374, 180, 24, kIdCheckPrefetchSounds);

    // Graphics settings (right side of panel1)
    app.chk_reset_gfx = make_owner_btn(L"Reset graphics settings", 255, 97, 267, 24, kIdCheckResetGfx);

    app.edit_width = make_ctrl(L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 270, 170, 111, 16, kIdEditResWidth);
    app.edit_height = make_ctrl(L"EDIT", L"", WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 396, 170, 111, 16, kIdEditResHeight);

    app.combo_screen = make_ctrl(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                                 268, 201, 241, 120, kIdComboWindowMode);
    SendMessageW(app.combo_screen, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Borderless Windowed"));
    SendMessageW(app.combo_screen, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Fullscreen"));
    SendMessageW(app.combo_screen, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Windowed"));
    SendMessageW(app.combo_screen, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), sx(app, 17));
    SendMessageW(app.combo_screen, CB_SETITEMHEIGHT, 0, sx(app, 18));
    SetWindowLongPtrW(app.combo_screen, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));
    app.orig_combo_screen_proc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(app.combo_screen, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(combo_subclass_proc)));

    app.chk_r5_thread = make_owner_btn(L"R5 Render Thread", 268, 232, 241, 24, kIdCheckR5Thread);

    // Right column action buttons & checkboxes (exact WinForms coordinates)
    app.btn_play = make_owner_btn(L"Play S.T.A.L.K.E.R. Anomaly", 573, 210, 364, 79, kIdBtnPlay);
    app.chk_del_cache = make_owner_btn(L"Delete Shader Cache", 573, 295, 180, 24, kIdCheckDeleteCache);
    app.chk_restore_ltx = make_owner_btn(L"Restore default user.ltx", 757, 295, 180, 24, kIdCheckRestoreUser);
    app.btn_verify = make_owner_btn(L"Verify Installed Version", 573, 325, 364, 40, kIdBtnVerify);
    app.btn_save = make_owner_btn(L"Save Settings", 573, 371, 364, 40, kIdBtnSave);
    app.btn_quit = make_owner_btn(L"Quit", 573, 417, 364, 40, kIdBtnQuit);
}

void draw_owner_button(const LauncherApp& app, const DRAWITEMSTRUCT* dis)
{
    const int id = static_cast<int>(dis->CtlID);
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool hovered = (!disabled && !pressed && app.hovered_ctrl_id == id);

    COLORREF bg_col = kColorDarkBg;
    if (pressed)
        bg_col = kColorPressBg;
    else if (hovered)
        bg_col = kColorHoverBg;

    HBRUSH bg_br = CreateSolidBrush(bg_col);
    FillRect(dis->hDC, &dis->rcItem, bg_br);
    DeleteObject(bg_br);

    HBRUSH border_br = CreateSolidBrush(disabled ? kColorBorderGray : kColorDarkGray);
    FrameRect(dis->hDC, &dis->rcItem, border_br);
    DeleteObject(border_br);

    wchar_t text[128] = {};
    GetWindowTextW(dis->hwndItem, text, 128);

    HFONT old_font = static_cast<HFONT>(SelectObject(dis->hDC, app.ui_font));
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, disabled ? kColorDisabledText : kColorDarkGray);
    RECT trc = dis->rcItem;
    DrawTextW(dis->hDC, text, -1, &trc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dis->hDC, old_font);
}

bool is_toggle_checked(const LauncherApp& app, int id)
{
    switch (id)
    {
    case kIdRadioDx8R1: return app.settings.renderer == RendererMode::DirectX8R1;
    case kIdRadioDx9R2: return app.settings.renderer == RendererMode::DirectX9R2;
    case kIdRadioDx10R3: return app.settings.renderer == RendererMode::DirectX10R3;
    case kIdRadioDx11R4: return app.settings.renderer == RendererMode::DirectX11R4;
    case kIdRadioVkR5: return app.settings.renderer == RendererMode::VulkanR5;
    case kIdCheckAvx: return app.settings.avx_support;
    case kIdCheckR5Thread: return app.settings.r5_render_thread;
    case kIdCheckDebugMode: return app.settings.debug_mode;
    case kIdCheckFixSound: return app.settings.sound_fix;
    case kIdCheckPrefetchSounds: return app.settings.prefetch_sounds;
    case kIdCheckResetGfx: return app.settings.reset_gfx_settings;
    case kIdCheckDeleteCache: return app.settings.delete_shader_cache;
    case kIdCheckRestoreUser: return app.settings.restore_default_user_ltx;
    default: return false;
    }
}

void draw_owner_toggle(const LauncherApp& app, const DRAWITEMSTRUCT* dis, bool is_radio)
{
    const int id = static_cast<int>(dis->CtlID);
    const bool checked = is_toggle_checked(app, id);
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const bool hovered = (!disabled && app.hovered_ctrl_id == id);

    // Copy exact background texture slice so control is seamlessly transparent
    if (app.bg_bitmap)
    {
        RECT wrc{};
        GetWindowRect(dis->hwndItem, &wrc);
        POINT pt = {wrc.left, wrc.top};
        ScreenToClient(app.hwnd, &pt);

        HDC bg_dc = CreateCompatibleDC(dis->hDC);
        HBITMAP old_bmp = static_cast<HBITMAP>(SelectObject(bg_dc, app.bg_bitmap));
        BitBlt(dis->hDC, 0, 0,
               dis->rcItem.right - dis->rcItem.left,
               dis->rcItem.bottom - dis->rcItem.top,
               bg_dc, pt.x, pt.y, SRCCOPY);
        SelectObject(bg_dc, old_bmp);
        DeleteDC(bg_dc);
    }

    const int box_sz = sx(app, 12);
    const int box_x = sx(app, 2);
    const int box_y = ((dis->rcItem.bottom - dis->rcItem.top) - box_sz) / 2;

    if (is_radio)
    {
        Gdiplus::Graphics gfx(dis->hDC);
        gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::SolidBrush fill_br(Gdiplus::Color(255, 32, 32, 32));
        Gdiplus::Pen border_pen(hovered ? Gdiplus::Color(255, 220, 220, 220) : Gdiplus::Color(255, 169, 169, 169), 1.0f);
        gfx.FillEllipse(&fill_br, box_x, box_y, box_sz, box_sz);
        gfx.DrawEllipse(&border_pen, box_x, box_y, box_sz, box_sz);
        if (checked)
        {
            Gdiplus::SolidBrush dot_br(Gdiplus::Color(255, 220, 220, 220));
            const int inset = max(2, sx(app, 3));
            gfx.FillEllipse(&dot_br, box_x + inset, box_y + inset, box_sz - 2 * inset, box_sz - 2 * inset);
        }
    }
    else
    {
        RECT box_rc = {box_x, box_y, box_x + box_sz, box_y + box_sz};
        HBRUSH fill_br = CreateSolidBrush(kColorDarkBg);
        FillRect(dis->hDC, &box_rc, fill_br);
        DeleteObject(fill_br);

        HBRUSH border_br = CreateSolidBrush(hovered ? RGB(220, 220, 220) : kColorDarkGray);
        FrameRect(dis->hDC, &box_rc, border_br);
        DeleteObject(border_br);

        if (checked)
        {
            HPEN chk_pen = CreatePen(PS_SOLID, max(1, sx(app, 2)), RGB(220, 220, 220));
            HPEN old_pen = static_cast<HPEN>(SelectObject(dis->hDC, chk_pen));
            MoveToEx(dis->hDC, box_rc.left + sx(app, 2), box_rc.top + box_sz / 2, nullptr);
            LineTo(dis->hDC, box_rc.left + box_sz * 2 / 5, box_rc.bottom - sx(app, 3));
            LineTo(dis->hDC, box_rc.right - sx(app, 2), box_rc.top + sx(app, 3));
            SelectObject(dis->hDC, old_pen);
            DeleteObject(chk_pen);
        }
    }

    wchar_t text[128] = {};
    GetWindowTextW(dis->hwndItem, text, 128);

    HFONT old_font = static_cast<HFONT>(SelectObject(dis->hDC, app.ui_font));
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, disabled ? kColorDisabledText : (hovered ? RGB(215, 215, 215) : kColorDarkGray));
    RECT trc = {box_x + box_sz + sx(app, 6), dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom};
    DrawTextW(dis->hDC, text, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dis->hDC, old_font);
}

void draw_combo_list_item(const LauncherApp& app, const DRAWITEMSTRUCT* dis)
{
    if (dis->itemID == static_cast<UINT>(-1))
        return;

    const bool selected = (dis->itemState & ODS_SELECTED) != 0;
    HBRUSH bg_br = CreateSolidBrush(selected ? kColorListSelBg : kColorDarkBg);
    FillRect(dis->hDC, &dis->rcItem, bg_br);
    DeleteObject(bg_br);

    const LRESULT len = SendMessageW(dis->hwndItem, CB_GETLBTEXTLEN, dis->itemID, 0);
    if (len > 0 && len < 256)
    {
        std::wstring text(static_cast<std::size_t>(len) + 1, L'\0');
        SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID, reinterpret_cast<LPARAM>(text.data()));
        text.resize(static_cast<std::size_t>(len));

        HFONT old_font = static_cast<HFONT>(SelectObject(dis->hDC, app.ui_font));
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, selected ? RGB(240, 240, 240) : kColorDarkGray);
        RECT trc = {dis->rcItem.left + sx(app, 6), dis->rcItem.top, dis->rcItem.right - sx(app, 4), dis->rcItem.bottom};
        DrawTextW(dis->hDC, text.c_str(), -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dis->hDC, old_font);
    }
}

LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    auto* app = reinterpret_cast<LauncherApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        app = static_cast<LauncherApp*>(cs->lpCreateParams);
        app->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }
    case WM_CREATE:
    {
        HDC hdc = GetDC(hwnd);
        if (hdc)
        {
            app->dpi = GetDeviceCaps(hdc, LOGPIXELSY);
            if (app->dpi <= 0)
                app->dpi = 96;
            ReleaseDC(hwnd, hdc);
        }
        app->dark_brush = CreateSolidBrush(kColorDarkBg);
        create_fonts(*app);
        build_background_cache(*app);
        create_controls(*app);
        sync_ui_from_settings(*app);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (app->bg_bitmap)
        {
            HDC bg_dc = CreateCompatibleDC(hdc);
            HBITMAP old_bmp = static_cast<HBITMAP>(SelectObject(bg_dc, app->bg_bitmap));
            BitBlt(hdc,
                   ps.rcPaint.left, ps.rcPaint.top,
                   ps.rcPaint.right - ps.rcPaint.left,
                   ps.rcPaint.bottom - ps.rcPaint.top,
                   bg_dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            SelectObject(bg_dc, old_bmp);
            DeleteDC(bg_dc);
        }

        if (!app->status_text.empty())
        {
            HFONT old_font = static_cast<HFONT>(SelectObject(hdc, app->warn_font));
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, kColorOrangeRed);
            RECT status_rc = {sx(*app, 25), sx(*app, 460), sx(*app, 25 + 912), sx(*app, 460 + 23)};
            DrawTextW(hdc, app->status_text.c_str(), -1, &status_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SelectObject(hdc, old_font);
        }

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    {
        HDC hdc = reinterpret_cast<HDC>(wparam);
        SetBkColor(hdc, kColorDarkBg);
        SetTextColor(hdc, IsWindowEnabled(reinterpret_cast<HWND>(lparam)) ? kColorDarkGray : kColorDisabledText);
        return reinterpret_cast<LRESULT>(app->dark_brush);
    }
    case WM_CTLCOLORLISTBOX:
    {
        HDC hdc = reinterpret_cast<HDC>(wparam);
        SetBkColor(hdc, kColorDarkBg);
        SetTextColor(hdc, kColorDarkGray);
        return reinterpret_cast<LRESULT>(app->dark_brush);
    }
    case WM_DRAWITEM:
    {
        auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
        if (!dis)
            break;

        if (dis->CtlType == ODT_COMBOBOX)
        {
            draw_combo_list_item(*app, dis);
            return TRUE;
        }
        if (dis->CtlType == ODT_BUTTON)
        {
            const int id = static_cast<int>(dis->CtlID);
            if (id == kIdRadioDx8R1 || id == kIdRadioDx9R2 || id == kIdRadioDx10R3 ||
                id == kIdRadioDx11R4 || id == kIdRadioVkR5)
                draw_owner_toggle(*app, dis, true);
            else if (id == kIdCheckAvx || id == kIdCheckR5Thread || id == kIdCheckDebugMode ||
                     id == kIdCheckFixSound || id == kIdCheckPrefetchSounds || id == kIdCheckResetGfx ||
                     id == kIdCheckDeleteCache || id == kIdCheckRestoreUser)
                draw_owner_toggle(*app, dis, false);
            else
                draw_owner_button(*app, dis);
            return TRUE;
        }
        break;
    }
    case WM_COMMAND:
    {
        const int id = LOWORD(wparam);
        const int code = HIWORD(wparam);

        if (code == CBN_SELCHANGE || code == CBN_DROPDOWN || code == CBN_CLOSEUP)
        {
            if (id == kIdComboShadowMap)
                InvalidateRect(app->combo_smap, nullptr, FALSE);
            else if (id == kIdComboWindowMode)
                InvalidateRect(app->combo_screen, nullptr, FALSE);
            return 0;
        }

        if (code != BN_CLICKED)
            break;

        auto refresh_radios = [&]() {
            for (HWND r : {app->radio_dx8, app->radio_dx9, app->radio_dx10, app->radio_dx11, app->radio_vk})
                InvalidateRect(r, nullptr, FALSE);
        };

        switch (id)
        {
        case kIdRadioDx8R1:
            app->settings.renderer = RendererMode::DirectX8R1;
            refresh_radios();
            break;
        case kIdRadioDx9R2:
            app->settings.renderer = RendererMode::DirectX9R2;
            refresh_radios();
            break;
        case kIdRadioDx10R3:
            app->settings.renderer = RendererMode::DirectX10R3;
            refresh_radios();
            break;
        case kIdRadioDx11R4:
            app->settings.renderer = RendererMode::DirectX11R4;
            refresh_radios();
            break;
        case kIdRadioVkR5:
            app->settings.renderer = RendererMode::VulkanR5;
            refresh_radios();
            break;
        case kIdCheckAvx:
            if (cpu_supports_x86_64_v3())
            {
                app->settings.avx_support = !app->settings.avx_support;
                InvalidateRect(app->chk_avx, nullptr, FALSE);
            }
            break;
        case kIdCheckR5Thread:
            app->settings.r5_render_thread = !app->settings.r5_render_thread;
            InvalidateRect(app->chk_r5_thread, nullptr, FALSE);
            break;
        case kIdCheckDebugMode:
            app->settings.debug_mode = !app->settings.debug_mode;
            InvalidateRect(app->chk_debug, nullptr, FALSE);
            break;
        case kIdCheckFixSound:
            app->settings.sound_fix = !app->settings.sound_fix;
            InvalidateRect(app->chk_fix_sound, nullptr, FALSE);
            break;
        case kIdCheckPrefetchSounds:
            app->settings.prefetch_sounds = !app->settings.prefetch_sounds;
            InvalidateRect(app->chk_prefetch, nullptr, FALSE);
            break;
        case kIdCheckResetGfx:
            app->settings.reset_gfx_settings = !app->settings.reset_gfx_settings;
            InvalidateRect(app->chk_reset_gfx, nullptr, FALSE);
            break;
        case kIdCheckDeleteCache:
            app->settings.delete_shader_cache = !app->settings.delete_shader_cache;
            InvalidateRect(app->chk_del_cache, nullptr, FALSE);
            break;
        case kIdCheckRestoreUser:
            app->settings.restore_default_user_ltx = !app->settings.restore_default_user_ltx;
            InvalidateRect(app->chk_restore_ltx, nullptr, FALSE);
            break;
        case kIdBtnPlay:
            on_play_clicked(*app);
            break;
        case kIdBtnSave:
            if (apply_and_save_settings(*app, true))
                set_status(*app, L"Settings saved.");
            break;
        case kIdBtnVerify:
            on_verify_clicked(*app);
            break;
        case kIdBtnQuit:
            DestroyWindow(hwnd);
            break;
        default:
            break;
        }
        return 0;
    }
    case kMsgVerifyProgress:
    {
        wchar_t buf[96] = {};
        std::swprintf(buf, 96, L"Verifying install... %u%%", static_cast<unsigned>(wparam));
        set_status(*app, buf);
        return 0;
    }
    case kMsgVerifyDone:
    {
        std::unique_ptr<VerifyDonePayload> payload(reinterpret_cast<VerifyDonePayload*>(lparam));
        app->verifying = false;
        EnableWindow(app->btn_verify, TRUE);
        InvalidateRect(app->btn_verify, nullptr, FALSE);

        const auto& rep = payload->report;
        wchar_t summary[512] = {};
        std::swprintf(
            summary, 512,
            L"Checked %zu files: %zu OK, %zu Monolith-VK modified, %zu mismatched, %zu missing.",
            rep.total, rep.ok, rep.modified_monolith, rep.mismatch, rep.missing);
        set_status(*app, (rep.mismatch == 0 && rep.missing == 0) ? L"Verification complete (Monolith-VK)." : L"Verification complete (issues found).");

        const UINT icon = (rep.mismatch == 0 && rep.missing == 0) ? MB_ICONINFORMATION : MB_ICONWARNING;
        MessageBoxW(hwnd, summary, L"Verify Installed Version", MB_OK | icon);
        return 0;
    }
    case WM_DESTROY:
        if (app->verify_thread)
        {
            WaitForSingleObject(app->verify_thread, 2000);
            CloseHandle(app->verify_thread);
            app->verify_thread = nullptr;
        }
        if (app->bg_bitmap)
        {
            DeleteObject(app->bg_bitmap);
            app->bg_bitmap = nullptr;
        }
        if (app->dark_brush)
        {
            DeleteObject(app->dark_brush);
            app->dark_brush = nullptr;
        }
        if (app->warn_font && app->warn_font != app->ui_font)
            DeleteObject(app->warn_font);
        if (app->ui_font && app->ui_font != GetStockObject(DEFAULT_GUI_FONT))
            DeleteObject(app->ui_font);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int nCmdShow)
{
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gdi_input{};
    ULONG_PTR gdi_token = 0;
    const bool gdi_ok = (Gdiplus::GdiplusStartup(&gdi_token, &gdi_input, nullptr) == Gdiplus::Ok);

    LauncherApp app;
    app.hinst = hInstance;
    app.root_dir = get_executable_dir();
    if (lpCmdLine)
        app.forwarded_args = lpCmdLine;

    if (!load_launcher_cfg(app.root_dir, app.settings))
    {
        app.settings.renderer = RendererMode::VulkanR5;
        app.settings.screen_mode = ScreenMode::Fullscreen;
        app.settings.shadow_map_index = 4;
        app.settings.width = 2560;
        app.settings.height = 1440;
    }

    if (gdi_ok)
    {
        app.img_bg = load_png_from_rcdata(hInstance, kResBgPng);
        app.img_panel = load_png_from_rcdata(hInstance, kResPanelPng);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"AnomalyMonolithVKLauncher";
    if (!RegisterClassExW(&wc))
    {
        if (gdi_ok)
            Gdiplus::GdiplusShutdown(gdi_token);
        return 1;
    }

    HDC screen_dc = GetDC(nullptr);
    int init_dpi = 96;
    if (screen_dc)
    {
        init_dpi = GetDeviceCaps(screen_dc, LOGPIXELSY);
        if (init_dpi <= 0)
            init_dpi = 96;
        ReleaseDC(nullptr, screen_dc);
    }

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = {0, 0, MulDiv(kBaseClientW, init_dpi, 96), MulDiv(kBaseClientH, init_dpi, 96)};
    AdjustWindowRectEx(&wr, style, FALSE, 0);

    const int win_w = wr.right - wr.left;
    const int win_h = wr.bottom - wr.top;
    const int pos_x = max(0, (GetSystemMetrics(SM_CXSCREEN) - win_w) / 2);
    const int pos_y = max(0, (GetSystemMetrics(SM_CYSCREEN) - win_h) / 2);

    HWND hwnd = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"Anomaly Launcher v1.0.5 (Monolith-VK)",
        style,
        pos_x, pos_y, win_w, win_h,
        nullptr, nullptr, hInstance, &app);

    if (!hwnd)
    {
        if (gdi_ok)
            Gdiplus::GdiplusShutdown(gdi_token);
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (!IsDialogMessageW(hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    app.img_bg.reset();
    app.img_panel.reset();
    if (gdi_ok)
        Gdiplus::GdiplusShutdown(gdi_token);
    return static_cast<int>(msg.wParam);
}
