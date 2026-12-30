#include "stdafx.h"

#include "../Include/xrRender/DrawUtils.h"
#include "IRender.h"
#include "IGame_Persistent.h"
#include "XR_IOConsole.h"
#include "MonitorList.h"
#if defined(XRAY_USE_SDL3)
#include "pal_window_sdl3.h"
#endif

void CRenderDevice::_Destroy(BOOL bKeepTextures)
{
	DU->OnDeviceDestroy();

	// before destroy
	b_is_Ready = FALSE;
	Statistic->OnDeviceDestroy();
	m_imgui.OnDeviceDestroy();
	::Render->destroy();
	m_pRender->OnDeviceDestroy(bKeepTextures);
	//Resources->OnDeviceDestroy (bKeepTextures);
	//RCache.OnDeviceDestroy ();

	Memory.mem_compact();
}

void CRenderDevice::Destroy(void)
{
	if (!b_is_Ready)
	{
		if (m_pRender)
		{
			IRenderFactory* factory = m_pRenderFactory ? m_pRenderFactory : ::RenderFactory;
			R_ASSERT2(factory != nullptr, "CRenderDevice::Destroy called without an owning render factory");
			factory->DestroyRenderDeviceRender(m_pRender);
			m_pRender = 0;
			m_pRenderFactory = 0;
		}
		xr_delete(Statistic);
		if (m_sdl_window)
		{
			m_sdl_window->destroy();
			xr_delete(m_sdl_window);
		}
		m_surface = {};
		m_hWnd = NULL;
		return;
	}

	Log("Destroying Direct3D...");

#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_sdl_window->set_mouse_grab(false);
		m_sdl_window->set_cursor_visible(true);
	}
#ifdef _WIN32
	else
#endif
#endif
#ifdef _WIN32
	{
		ShowCursor(TRUE);
		ClipCursor(NULL);
	}
#endif
	m_pRender->ValidateHW();

	_Destroy(FALSE);

	// real destroy
	m_pRender->DestroyHW();

	//xr_delete (Resources);
	//HW.DestroyDevice ();

	seqRender.R.clear();
	seqAppActivate.R.clear();
	seqAppDeactivate.R.clear();
	seqAppStart.R.clear();
	seqAppEnd.R.clear();
	seqFrame.R.clear();
	seqFrameMT.R.clear();
	seqDeviceReset.R.clear();
	seqParallel.clear();

	if (m_pRender)
	{
		IRenderFactory* factory = m_pRenderFactory ? m_pRenderFactory : ::RenderFactory;
		R_ASSERT2(factory != nullptr, "CRenderDevice::Destroy called without an owning render factory");
		factory->DestroyRenderDeviceRender(m_pRender);
		m_pRender = 0;
		m_pRenderFactory = 0;
	}
	xr_delete(Statistic);

	if (m_sdl_window)
	{
		m_sdl_window->destroy();
		xr_delete(m_sdl_window);
	}
	m_surface = {};
	m_hWnd = NULL;
}

#include "IGame_Level.h"
#include "CustomHUD.h"
extern bool use_reshade;
extern bool init_reshade();
extern void unregister_reshade();
extern u32 g_screenmode;
extern ENGINE_API u32 psCurrentVidMode[];

void CRenderDevice::Reset(bool precache)
{
	if (use_reshade)
		unregister_reshade();

	use_reshade = false;

	m_imgui.OnDeviceResetBegin();

	u32 dwWidth_before = dwWidth;
	u32 dwHeight_before = dwHeight;

#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
		m_sdl_window->set_cursor_visible(true);
#ifdef _WIN32
	else
#endif
#endif
#ifdef _WIN32
		ShowCursor(TRUE);
#endif
#ifdef _WIN32
	ApplyWindowMode();
#else
	if (m_sdl_window && m_sdl_window->valid())
	{
		const bool fullscreen = (SDL_GetWindowFlags(m_sdl_window->sdl_handle()) & SDL_WINDOW_FULLSCREEN) != 0;
		if (fullscreen != (g_screenmode != 0))
		{
			m_sdl_window->set_mode(g_screenmode ? xray::pal::WindowMode::Fullscreen : xray::pal::WindowMode::Windowed,
				psCurrentVidMode[0], psCurrentVidMode[1]);
		}
	}
#endif
	u32 tm_start = TimerAsync();

	m_pRender->Reset(m_surface, dwWidth, dwHeight, fWidth_2, fHeight_2);

	if (g_pGamePersistent)
		g_pGamePersistent->Environment().bNeed_re_create_env = TRUE;

	_SetupStates();
	if (precache)
		PreCache(20, true, false);
	u32 tm_end = TimerAsync();
	Msg("*** RESET [%d ms] %ux%u -> %ux%u", tm_end - tm_start, dwWidth_before, dwHeight_before, dwWidth, dwHeight);

	// TODO: Remove this! It may hide crash
	Memory.mem_compact();

#ifndef DEDICATED_SERVER
#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_sdl_window->get_client_size(clientWidth, clientHeight);
		const bool focused = m_sdl_window->has_input_focus();
		m_sdl_window->set_cursor_visible(!focused);
		m_sdl_window->set_mouse_grab(focused);
	}
#ifdef _WIN32
	else
#endif
#endif
#ifdef _WIN32
	{
		ShowCursor(FALSE);
		RECT winRect;
		GetClientRect(m_hWnd, &winRect);
		clientWidth = winRect.right;
		clientHeight = winRect.bottom;
		MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
		ClipCursor(&winRect);
	}
#endif
#endif

	seqDeviceReset.Process(rp_DeviceReset);

	if (dwWidth_before != dwWidth || dwHeight_before != dwHeight)
	{
		seqResolutionChanged.Process(rp_ScreenResolutionChanged);
	}

	m_imgui.OnDeviceResetEnd();
	use_reshade = init_reshade();
}

bool CRenderDevice::ChangeOutputMonitor(HMONITOR hTargetMon)
{
	static bool s_swap_in_progress = false;
	if (!b_is_Ready)
		return false;
	if (s_swap_in_progress)
		return false;
#if defined(XRAY_USE_SDL3)
	if ((m_sdl_window && m_sdl_window->is_minimized())
#ifdef _WIN32
		|| IsIconic(m_hWnd)
#endif
	)
#else
	if (IsIconic(m_hWnd))
#endif
	{
		Msg("* vid_monitor: window is minimised, deferring monitor switch to restart");
		return false;
	}

	if (hTargetMon == GetStartupMonitor())
	{
		Msg("* vid_monitor: already on target monitor, no-op");
		return true;
	}

	struct SwapGuard
	{
		bool& flag;
		SwapGuard(bool& f) : flag(f) { flag = true; }
		~SwapGuard() { flag = false; }
	} guard(s_swap_in_progress);

	if (use_reshade)
		unregister_reshade();
	use_reshade = false;

	m_imgui.OnDeviceResetBegin();
#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
		m_sdl_window->set_cursor_visible(true);
#ifdef _WIN32
	else
#endif
#endif
#ifdef _WIN32
		ShowCursor(TRUE);
#endif

	u32 dwWidth_before  = dwWidth;
	u32 dwHeight_before = dwHeight;

	bool switched = m_pRender->SwitchOutputMonitor(
		static_cast<u64>(reinterpret_cast<std::uintptr_t>(hTargetMon)),
		m_surface,
		g_screenmode,
		psCurrentVidMode[0],
		psCurrentVidMode[1]
	);

	if (!switched)
	{
		m_imgui.OnDeviceResetEnd();
#if defined(XRAY_USE_SDL3)
		if (m_sdl_window && m_sdl_window->valid())
			m_sdl_window->set_cursor_visible(false);
#ifdef _WIN32
		else
#endif
#endif
#ifdef _WIN32
			ShowCursor(FALSE);
#endif
		use_reshade = init_reshade();
		return false;
	}

	m_pRender->Reset(m_surface, dwWidth, dwHeight, fWidth_2, fHeight_2);

	if (g_pGamePersistent)
		g_pGamePersistent->Environment().bNeed_re_create_env = TRUE;

	_SetupStates();
	PreCache(20, true, false);

	seqDeviceReset.Process(rp_DeviceReset);

	if (dwWidth_before != dwWidth || dwHeight_before != dwHeight)
		seqResolutionChanged.Process(rp_ScreenResolutionChanged);

#ifndef DEDICATED_SERVER
#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_sdl_window->get_client_size(clientWidth, clientHeight);
		m_sdl_window->set_cursor_visible(false);
		m_sdl_window->set_mouse_grab(true);
	}
#ifdef _WIN32
	else
#endif
#endif
#ifdef _WIN32
	{
		ShowCursor(FALSE);
		RECT winRect;
		GetClientRect(m_hWnd, &winRect);
		clientWidth  = winRect.right;
		clientHeight = winRect.bottom;
		MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
		ClipCursor(&winRect);
	}
#endif
#endif

	m_imgui.OnDeviceResetEnd();
	use_reshade = init_reshade();

	Msg("* vid_monitor: live switch succeeded");
	return true;
}
