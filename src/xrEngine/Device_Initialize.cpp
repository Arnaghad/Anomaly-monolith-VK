#include "stdafx.h"
#include "resource.h"
#include "dedicated_server_only.h"
#if defined(XRAY_USE_SDL3)
#include "pal_window_sdl3.h"
#ifdef _WIN32
#include "stalker_icon_ico.h"
#endif
#endif

#ifdef INGAME_EDITOR
# include "../include/editor/ide.hpp"
# include "engine_impl.hpp"
#endif // #ifdef INGAME_EDITOR

extern LRESULT CALLBACK WndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

#ifdef INGAME_EDITOR
void CRenderDevice::initialize_editor()
{
    m_editor_module = LoadLibrary("editor.dll");
    if (!m_editor_module)
    {
        Msg("! cannot load library \"editor.dll\"");
        return;
    }

    m_editor_initialize = (initialize_function_ptr)GetProcAddress(m_editor_module, "initialize");
    VERIFY(m_editor_initialize);

    m_editor_finalize = (finalize_function_ptr)GetProcAddress(m_editor_module, "finalize");
    VERIFY(m_editor_finalize);

    m_engine = xr_new<engine_impl>();
    m_editor_initialize(m_editor, m_engine);
    VERIFY(m_editor);

    m_hWnd = m_editor->view_handle();
    VERIFY(m_hWnd != INVALID_HANDLE_VALUE);
}
#endif // #ifdef INGAME_EDITOR

PROTECT_API void CRenderDevice::Initialize()
{
	Log("Initializing Engine...");
	TimerGlobal.Start();
	TimerMM.Start();

#ifdef INGAME_EDITOR
    if (strstr(Core.Params, "-editor"))
        initialize_editor();
#endif // #ifdef INGAME_EDITOR

	// Unless a substitute hWnd has been specified, create a window to render into
	if (m_hWnd == NULL && !m_surface.valid())
	{
#if defined(XRAY_USE_SDL3)
		m_sdl_window = xr_new<xray::pal::SdlWindow>();
#ifndef _WIN32
		// Input and monitor enumeration need SDL now. The output is known only after user.ltx.
		R_ASSERT2(m_sdl_window->initialize_video(), "Failed to initialize SDL3 video");
#else
		xray::pal::SdlWindowConfig cfg;
		cfg.title = "S.T.A.L.K.E.R.: Anomaly";
		cfg.width = 640;
		cfg.height = 480;
		cfg.mode = xray::pal::WindowMode::Windowed;
		cfg.resizable = false;
		cfg.hidden = false;
		R_ASSERT2(m_sdl_window->create(cfg), "Failed to create SDL3 render window");
		m_sdl_window->set_icon_from_ico(kStalkerIconIco, sizeof(kStalkerIconIco));
		m_surface = m_sdl_window->surface_handle();
		m_hWnd = static_cast<HWND>(m_sdl_window->win32_hwnd());
#endif
#else
		const char* wndclass = "_XRAY_1.5";

		// Register the windows class
		HINSTANCE hInstance = (HINSTANCE)GetModuleHandle(0);
		WNDCLASS wndClass = {
			0, WndProc, 0, 0, hInstance,
			LoadIcon(hInstance, MAKEINTRESOURCE(IDI_ICON1)),
			LoadCursor(NULL, IDC_ARROW),
			(HBRUSH)GetStockObject(BLACK_BRUSH),
			NULL, wndclass
		};
		RegisterClass(&wndClass);

		// Set the window's initial style
		m_dwWindowStyle = WS_BORDER | WS_DLGFRAME;

		// Set the window's initial width
		RECT rc;
		SetRect(&rc, 0, 0, 640, 480);
		AdjustWindowRect(&rc, m_dwWindowStyle, FALSE);

		// Create the render window
		m_hWnd = CreateWindowEx(WS_EX_TOPMOST,
		                        wndclass, "S.T.A.L.K.E.R.: Anomaly", m_dwWindowStyle,
		                        /*rc.left, rc.top, */CW_USEDEFAULT, CW_USEDEFAULT,
		                        (rc.right - rc.left), (rc.bottom - rc.top), 0L,
		                        0, hInstance, 0L);
		m_surface = xray::pal::native_surface_handle::from_win32_hwnd(m_hWnd, hInstance);
#endif
	}
#ifdef _WIN32
	else if (m_hWnd != NULL && !m_surface.valid())
	{
		m_surface = xray::pal::native_surface_handle::from_win32_hwnd(m_hWnd, GetModuleHandle(0));
	}
#endif

	// Save window properties
#ifdef _WIN32
	if (m_hWnd)
	{
		m_dwWindowStyle = GetWindowLong(m_hWnd, GWL_STYLE);
		GetWindowRect(m_hWnd, &m_rcWindowBounds);
		GetClientRect(m_hWnd, &m_rcWindowClient);
	}
	else
#endif
	if (m_sdl_window)
	{
		m_sdl_window->get_client_size(clientWidth, clientHeight);
	}

	/*
	if (strstr(lpCmdLine,"-gpu_sw")!=NULL) HW.Caps.bForceGPU_SW = TRUE;
	else HW.Caps.bForceGPU_SW = FALSE;
	if (strstr(lpCmdLine,"-gpu_nopure")!=NULL) HW.Caps.bForceGPU_NonPure = TRUE;
	else HW.Caps.bForceGPU_NonPure = FALSE;
	if (strstr(lpCmdLine,"-gpu_ref")!=NULL) HW.Caps.bForceGPU_REF = TRUE;
	else HW.Caps.bForceGPU_REF = FALSE;
	*/

	Device.seqAppStart.Add(&m_imgui);
	Device.seqAppEnd.Add(&m_imgui);
}
