#include "stdafx.h"

//#include "resourcemanager.h"
#include "../Include/xrRender/DrawUtils.h"
//#include "xr_effgamma.h"
#include "IRender.h"
#include "dedicated_server_only.h"
#include "../xrCDB/xrXRC.h"
#if defined(XRAY_USE_SDL3)
#include "pal_window_sdl3.h"
#ifndef _WIN32
#include "MonitorList.h"
#include "stalker_icon_ico.h"
#include <SDL3/SDL_video.h>
#endif
#endif

//#include "securom_api.h"

extern XRCDB_API BOOL* cdb_bDebug;

void SetupGPU(IRenderDeviceRender* pRender)
{
	// Command line
	char* lpCmdLine = Core.Params;

	BOOL bForceGPU_SW;
	BOOL bForceGPU_NonPure;
	BOOL bForceGPU_REF;

	if (strstr(lpCmdLine, "-gpu_sw") != NULL) bForceGPU_SW = TRUE;
	else bForceGPU_SW = FALSE;
	if (strstr(lpCmdLine, "-gpu_nopure") != NULL) bForceGPU_NonPure = TRUE;
	else bForceGPU_NonPure = FALSE;
	if (strstr(lpCmdLine, "-gpu_ref") != NULL) bForceGPU_REF = TRUE;
	else bForceGPU_REF = FALSE;

	pRender->SetupGPU(bForceGPU_SW, bForceGPU_NonPure, bForceGPU_REF);
}

void CRenderDevice::_SetupStates()
{
	// General Render States
	mView.identity();
	mProject.identity();
	mFullTransform.identity();
	vCameraPosition.set(0, 0, 0);
	vCameraDirection.set(0, 0, 1);
	vCameraTop.set(0, 1, 0);
	vCameraRight.set(1, 0, 0);

	m_pRender->SetupStates();

	/*
	HW.Caps.Update ();
	for (u32 i=0; i<HW.Caps.raster.dwStages; i++) {
	float fBias = -.5f ;
	CHK_DX(HW.pDevice->SetSamplerState ( i, D3DSAMP_MAXANISOTROPY, 4 ));
	CHK_DX(HW.pDevice->SetSamplerState ( i, D3DSAMP_MIPMAPLODBIAS, *((LPDWORD) (&fBias))));
	CHK_DX(HW.pDevice->SetSamplerState ( i, D3DSAMP_MINFILTER, D3DTEXF_LINEAR ));
	CHK_DX(HW.pDevice->SetSamplerState ( i, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR ));
	CHK_DX(HW.pDevice->SetSamplerState ( i, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR ));
	}
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_DITHERENABLE, TRUE ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_COLORVERTEX, TRUE ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_ZENABLE, TRUE ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_SHADEMODE, D3DSHADE_GOURAUD ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_CULLMODE, D3DCULL_CCW ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_ALPHAFUNC, D3DCMP_GREATER ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_LOCALVIEWER, TRUE ));

	CHK_DX(HW.pDevice->SetRenderState( D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_MATERIAL ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_SPECULARMATERIALSOURCE,D3DMCS_MATERIAL ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_AMBIENTMATERIALSOURCE, D3DMCS_MATERIAL ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_EMISSIVEMATERIALSOURCE,D3DMCS_COLOR1 ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_MULTISAMPLEANTIALIAS, FALSE ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_NORMALIZENORMALS, TRUE ));

	if (psDeviceFlags.test(rsWireframe)) { CHK_DX(HW.pDevice->SetRenderState( D3DRS_FILLMODE, D3DFILL_WIREFRAME )); }
	else { CHK_DX(HW.pDevice->SetRenderState( D3DRS_FILLMODE, D3DFILL_SOLID )); }

	// ******************** Fog parameters
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_FOGCOLOR, 0 ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_RANGEFOGENABLE, FALSE ));
	if (HW.Caps.bTableFog) {
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_FOGTABLEMODE, D3DFOG_LINEAR ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_FOGVERTEXMODE, D3DFOG_NONE ));
	} else {
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_FOGTABLEMODE, D3DFOG_NONE ));
	CHK_DX(HW.pDevice->SetRenderState( D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR ));
	}
	*/
}

/*
void CRenderDevice::_Create (LPCSTR shName)
{
Memory.mem_compact ();

// after creation
b_is_Ready = TRUE;
_SetupStates ();

// Signal everyone - device created
RCache.OnDeviceCreate ();
Gamma.Update ();
Resources->OnDeviceCreate (shName);
::Render->create ();
Statistic->OnDeviceCreate ();

#ifndef DEDICATED_SERVER
m_WireShader.create ("editor\\wire");
m_SelectionShader.create ("editor\\selection");

DU.OnDeviceCreate ();
#endif

dwFrame = 0;
}
*/

void CRenderDevice::_Create(LPCSTR shName)
{
	Memory.mem_compact();

	// after creation
	b_is_Ready = TRUE;
	_SetupStates();

	m_pRender->OnDeviceCreate(shName);
	m_imgui.OnDeviceCreate();
	dwFrame = 0;
}

/*
void CRenderDevice::Create ()
{
if (b_is_Ready) return; // prevent double call
Statistic = xr_new<CStats>();
Log ("Starting RENDER device...");

#ifdef _EDITOR
psCurrentVidMode[0] = dwWidth;
psCurrentVidMode[1] = dwHeight;
#endif

HW.CreateDevice (m_hWnd);
dwWidth = HW.DevPP.BackBufferWidth ;
dwHeight = HW.DevPP.BackBufferHeight ;
fWidth_2 = float(dwWidth/2) ;
fHeight_2 = float(dwHeight/2) ;
fFOV = 90.f;
fASPECT = 1.f;

string_path fname;
FS.update_path (fname,"$game_data$","shaders.xr");

//////////////////////////////////////////////////////////////////////////
Resources = xr_new<CResourceManager> ();
_Create (fname);

PreCache (0);
}
*/

void CRenderDevice::ConnectToRender()
{
	if (!m_pRender)
	{
		IRenderFactory* factory = ::RenderFactory ? ::RenderFactory : xrRender_DefaultFactory();
		R_ASSERT2(factory != nullptr, "CRenderDevice::ConnectToRender called before renderer backend selection");
		m_pRenderFactory = factory;
		m_pRender = factory->CreateRenderDeviceRender();
	}
}

extern u32 g_screenmode;
extern void GetMonitorResolution(u32& horizontal, u32& vertical);
extern void GetMonitorPosition(int& x, int& y);

#ifdef _WIN32
void CRenderDevice::ApplyWindowMode()
{
	u32 w, h;
	int x, y;
	GetMonitorResolution(w, h);
	GetMonitorPosition(x, y);
	const bool windowed = g_screenmode == 0;
	if (windowed)
	{
		w = psCurrentVidMode[0];
		h = psCurrentVidMode[1];
	}

#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		using xray::pal::WindowMode;
		const auto mode = windowed ? WindowMode::Windowed :
			g_screenmode == 1 ? WindowMode::Borderless : WindowMode::Fullscreen;
		if (mode == WindowMode::Fullscreen)
			m_sdl_window->set_position(x, y);
		m_sdl_window->set_mode(mode, w, h);
		if (mode == WindowMode::Borderless || (windowed && !b_is_Ready))
			m_sdl_window->set_position(x, y);
		m_surface = m_sdl_window->surface_handle();
		m_hWnd = static_cast<HWND>(m_sdl_window->win32_hwnd());
		return;
	}
#endif

	const DWORD style = (windowed ? WS_OVERLAPPEDWINDOW : WS_POPUP) | WS_VISIBLE;
	RECT bounds{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
	AdjustWindowRectEx(&bounds, style, FALSE, GetWindowLongPtr(m_hWnd, GWL_EXSTYLE));
	SetWindowLongPtr(m_hWnd, GWL_STYLE, style);
	SetWindowPos(m_hWnd, HWND_TOP, x, y, bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_FRAMECHANGED);
}
#endif

PROTECT_API void CRenderDevice::Create()
{
	//SECUROM_MARKER_SECURITY_ON(4)

	if (b_is_Ready) return; // prevent double call
	m_last_create_error[0] = '\0';

	u32 w, h;
	GetMonitorResolution(w, h);
	if (psCurrentVidMode[0] == 0 || psCurrentVidMode[1] == 0)
	{
		psCurrentVidMode[0] = w;
		psCurrentVidMode[1] = h;
	}

#ifndef _WIN32
	if (m_sdl_window)
	{
		xray::pal::SdlWindowConfig cfg;
		cfg.display = static_cast<SDL_DisplayID>(reinterpret_cast<std::uintptr_t>(GetStartupMonitor()));
		cfg.vulkan = true;
		// Both non-windowed modes cover the desktop without changing its video mode.
		cfg.mode = g_screenmode == 0 ? xray::pal::WindowMode::Windowed : xray::pal::WindowMode::Fullscreen;
		cfg.width = g_screenmode == 0 ? psCurrentVidMode[0] : w;
		cfg.height = g_screenmode == 0 ? psCurrentVidMode[1] : h;
		R_ASSERT2(m_sdl_window->create(cfg), "Failed to create SDL3 render window");
		m_sdl_window->set_icon_from_ico(kStalkerIconIco, sizeof(kStalkerIconIco));
		m_surface = m_sdl_window->surface_handle();
		m_sdl_window->get_client_size(clientWidth, clientHeight);
		Msg("* vid_monitor: requested %u, SDL output %u, drawable %ux%u",
			cfg.display, SDL_GetDisplayForWindow(m_sdl_window->sdl_handle()), clientWidth, clientHeight);
	}
#else
	ApplyWindowMode();
#endif

	Statistic = xr_new<CStats>();
#ifdef DEBUG
    cdb_clRAY = &Statistic->clRAY; // total: ray-testing
    cdb_clBOX = &Statistic->clBOX; // total: box query
    cdb_clFRUSTUM = &Statistic->clFRUSTUM; // total: frustum query
    cdb_bDebug = &bDebug;
#endif

	if (!m_pRender)
	{
		IRenderFactory* factory = ::RenderFactory ? ::RenderFactory : xrRender_DefaultFactory();
		R_ASSERT2(factory != nullptr, "CRenderDevice::Create called before renderer backend selection");
		m_pRenderFactory = factory;
		m_pRender = factory->CreateRenderDeviceRender();
	}
	SetupGPU(m_pRender);
	Log("Starting RENDER device...");

#ifdef _EDITOR
    psCurrentVidMode[0] = dwWidth;
    psCurrentVidMode[1] = dwHeight;
#endif // #ifdef _EDITOR

	fFOV = 90.f;
	fASPECT = 1.f;
#ifdef _WIN32
	m_pRender->Create(
		m_surface.valid() ? m_surface : xray::pal::native_surface_handle::from_win32_hwnd(m_hWnd, GetModuleHandle(0)),
		dwWidth,
		dwHeight,
		fWidth_2,
		fHeight_2,
#ifdef INGAME_EDITOR
        editor() ? false :
#endif // #ifdef INGAME_EDITOR
		true
	);

	DisableProcessWindowsGhosting();
#else
	m_pRender->Create(
		m_surface,
		dwWidth,
		dwHeight,
		fWidth_2,
		fHeight_2,
		true
	);
#endif
	if (const char* err = m_pRender->GetLastCreateError())
	{
		xr_strcpy(m_last_create_error, sizeof(m_last_create_error), err);
		Msg("! Render device creation failed: %s", m_last_create_error);
		FlushLog();
		b_is_Ready = FALSE;
		return;
	}

#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_sdl_window->get_client_size(clientWidth, clientHeight);
#ifdef _WIN32
		m_sdl_window->set_cursor_visible(false);
		m_sdl_window->set_mouse_grab(true);
		m_sdl_window->raise_window();
#endif
	}
#ifdef _WIN32
	else
#endif
#endif
#ifdef _WIN32
	{
		RECT winRect;
		GetClientRect(m_hWnd, &winRect);
		clientWidth = winRect.right;
		clientHeight = winRect.bottom;
		MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
		ClipCursor(&winRect);
		SetActiveWindow(m_hWnd);
	}
#endif

	string_path fname;
	FS.update_path(fname, "$game_data$", "shaders.xr");

	//////////////////////////////////////////////////////////////////////////
	_Create(fname);

	PreCache(0, false, false);

	//SECUROM_MARKER_SECURITY_OFF(4)
}
