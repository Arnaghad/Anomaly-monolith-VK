#include "stdafx.h"
#ifdef XRAY_ENABLE_XRRAZOM
#include "../xrGame/xrRazom/xrr_engine_session.h"
#endif
#include "../xrCDB/Frustum.h"
#include "XR_IOConsole.h"
#include "xr_input.h"
#include "../xrCore/profiler.h"

#ifdef _WIN32
#pragma warning(disable:4995)
// mmsystem.h
#define MMNOSOUND
#define MMNOMIDI
#define MMNOAUX
#define MMNOMIXER
#define MMNOJOY
#include <mmsystem.h>
// d3dx9.h
#include <d3dx9.h>
#pragma warning(default:4995)
#endif

#include "x_ray.h"
#ifdef _WIN32
#include "discord/discord.h"
#else
#include <SDL3/SDL_video.h>
extern bool xr_poll_posix_quit_signal();
#endif
#include "IRender.h"
#include "MonitorList.h"
#if defined(XRAY_USE_SDL3)
#include "pal_window_sdl3.h"
#endif
#include <chrono>

// must be defined before include of FS_impl.h
#define INCLUDE_FROM_ENGINE
#include "../xrCore/FS_impl.h"

#ifdef INGAME_EDITOR
# include "../include/editor/ide.hpp"
# include "engine_impl.hpp"
#endif // #ifdef INGAME_EDITOR

#include "xrSASH.h"
#include "IGame_Persistent.h"
#include "shader_bus.h"
#include "../xrCore/pal/os.h"

#pragma comment( lib, "d3dx9.lib" )

ENGINE_API CRenderDevice Device;
ENGINE_API CLoadScreenRenderer load_screen_renderer;


ENGINE_API BOOL g_bRendering = FALSE;

BOOL g_bLoaded = FALSE;
ref_light precache_light = 0;

BOOL psLua_ParallelGC = TRUE;
BOOL psLua_ParallelGC_debug = FALSE;
int psLua_ParallelGC_CallAmount = 25;

#ifdef _WIN32
extern discord::Core* discord_core;
#endif
extern bool use_discord;

extern Fvector4 ps_ssfx_grass_interactive;

#ifdef ECO_RENDER
std::chrono::high_resolution_clock::time_point tlastf = std::chrono::high_resolution_clock::now(), tcurrentf = std::
	                                               chrono::high_resolution_clock::now();
std::chrono::duration<float> time_span;
ENGINE_API float refresh_rate = 0;
#endif // ECO_RENDER

BOOL CRenderDevice::Begin()
{
	PROF_EVENT();

#ifndef DEDICATED_SERVER
	switch (m_pRender->GetDeviceState())
	{
	case IRenderDeviceRender::dsOK:
		break;

	case IRenderDeviceRender::dsLost:
		// If the device was lost, do not render until we get it back
		Sleep(33);
		return FALSE;
		break;

	case IRenderDeviceRender::dsNeedReset:
		// Check if the device is ready to be reset
		Reset();
		break;

	default:
		R_ASSERT(0);
	}

	m_pRender->Begin();

	FPU::m24r();
	g_bRendering = TRUE;
#endif
	return TRUE;
}

void CRenderDevice::Clear()
{
	m_pRender->Clear();
}


void CRenderDevice::End(void)
{
	PROF_EVENT();

#ifndef DEDICATED_SERVER


#ifdef INGAME_EDITOR
    bool load_finished = false;
#endif // #ifdef INGAME_EDITOR
	if (dwPrecacheFrame)
	{
		::Sound->set_master_volume(0.f);
		dwPrecacheFrame--;

		if (!dwPrecacheFrame)
		{
#ifdef INGAME_EDITOR
            load_finished = true;
#endif // #ifdef INGAME_EDITOR

			m_pRender->updateGamma();

			if (precache_light)
			{
				precache_light->set_active(false);
				precache_light.destroy();
			}
			::Sound->set_master_volume(1.f);

			m_pRender->ResourcesDestroyNecessaryTextures();

			Msg("* [x-ray]: Handled Necessary Textures Destruction");
			Memory.mem_compact();
			Msg("* MEMORY USAGE: %lld K", Memory.mem_usage() / 1024);
			Msg("* End of synchronization A[%d] R[%d]", b_is_Active, b_is_Ready);

#ifdef FIND_CHUNK_BENCHMARK_ENABLE
            g_find_chunk_counter.flush();
#endif // FIND_CHUNK_BENCHMARK_ENABLE
		}
	}

	g_bRendering = FALSE;
	// end scene
	// Present goes here, so call OA Frame end.
	if (g_SASH.IsBenchmarkRunning())
		g_SASH.DisplayFrame(Device.fTimeGlobal);
	m_pRender->End();

# ifdef INGAME_EDITOR
    if (load_finished && m_editor)
        m_editor->on_load_finished();
# endif // #ifdef INGAME_EDITOR
#endif
}


volatile u32 mt_Thread_marker = 0x12345678;

ENGINE_API double g_r5_mt_par_ms = 0.0;
ENGINE_API double g_r5_mt_fmt_ms = 0.0;
ENGINE_API double g_r5_mt_gc_ms = 0.0;
ENGINE_API double g_r5_prev_mt_par_ms = 0.0;
ENGINE_API double g_r5_prev_mt_fmt_ms = 0.0;
ENGINE_API double g_r5_prev_mt_gc_ms = 0.0;
ENGINE_API u32 g_r5_mt_par_count = 0;

void mt_Thread(void* ptr)
{
	xray::pal::pin_current_thread_to_performance_cores(true);
	auto& device = *static_cast<CRenderDevice*>(ptr);
	u32 gc_skipped_frames = 0;
	while (true)
	{
		PROF_EVENT();

		START_PROFILE("Wait for device");
		// waiting for Device permission to execute
		device.mt_csEnter.Enter();

		if (device.mt_bMustExit)
		{
			PROF_EVENT("Must exit");

			device.mt_bMustExit = FALSE; // Important!!!
			device.mt_csEnter.Leave(); // Important!!!
			return;
		}
		// we has granted permission to execute
		mt_Thread_marker = device.dwFrame;
		STOP_PROFILE;

		static const bool s_probe = (Core.Params && strstr(Core.Params, "-parity-probe") != nullptr);
		auto const t0 = s_probe ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
		u32 const par_n = static_cast<u32>(device.seqParallel.size());

		START_PROFILE("Process seqParallel");
		for (u32 pit = 0; pit < device.seqParallel.size(); pit++)
			device.seqParallel[pit]();
		device.seqParallel.clear_not_free();
		STOP_PROFILE;

		auto const t1 = s_probe ? std::chrono::steady_clock::now() : t0;

		START_PROFILE("Process seqFrameMT");
		device.seqFrameMT.Process(rp_Frame);
		STOP_PROFILE;

		auto const t2 = s_probe ? std::chrono::steady_clock::now() : t0;

		// Only run parallel Lua GC while the main thread is actively rendering,
		// with a single small step every 8 frames if rendering finishes before GC starts.
		{
			PROF_EVENT("seqLuaGC");
			if (psLua_ParallelGC && Device.LuaGC)
			{
				bool const force_one = (++gc_skipped_frames >= 8u);
				auto const gc_start = std::chrono::steady_clock::now();
				while ((Device.isRendering.load(std::memory_order_acquire) || (force_one && Device.LuaGCCount == 0))
					&& Device.LuaGCCount < psLua_ParallelGC_CallAmount)
				{
					Device.LuaGCCount++;
					gc_skipped_frames = 0;
					if (Device.LuaGC() == 1) // 1 informs that GC cycle is complete
					{
						Device.LuaGCDone = true;
						break;
					}
					if (Device.LuaGCCount >= 1
						&& std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gc_start).count() >= 0.75)
						break;
				}
			}
		}

		if (s_probe)
		{
			auto const t3 = std::chrono::steady_clock::now();
			auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
			g_r5_mt_par_ms = ms(t0, t1);
			g_r5_mt_fmt_ms = ms(t1, t2);
			g_r5_mt_gc_ms = ms(t2, t3);
			g_r5_mt_par_count = par_n;
		}

		START_PROFILE("Synchronization");
		// now we give control to device - signals that we are ended our work
		device.mt_csEnter.Leave();
		// waits for device signal to continue - to start again
		device.mt_csLeave.Enter();
		// returns sync signal to device
		device.mt_csLeave.Leave();
		STOP_PROFILE;
	}
}

#include "IGame_Level.h"

void CRenderDevice::PreCache(u32 amount, bool b_draw_loadscreen, bool b_wait_user_input)
{
#ifdef DEDICATED_SERVER
    amount = 0;
#else
	if (m_pRender->GetForceGPU_REF())
		amount = 0;
#endif

	dwPrecacheFrame = dwPrecacheTotal = amount;
	if (amount && !precache_light && g_pGameLevel && g_loading_events.empty())
	{
		precache_light = ::Render->light_create();
		precache_light->set_shadow(false);
		precache_light->set_position(vCameraPosition);
		precache_light->set_color(255, 255, 255);
		precache_light->set_range(5.0f);
		precache_light->set_active(true);
	}

	if (amount && b_draw_loadscreen && !load_screen_renderer.b_registered)
	{
		load_screen_renderer.start(b_wait_user_input);
	}
}

int g_svDedicateServerUpdateReate = 100;

ENGINE_API xr_list<LOADING_EVENT> g_loading_events;

extern bool IsMainMenuActive(); //ECO_RENDER add

static HMONITOR g_StartupMonitor = NULL;

#include "MonitorList.h"

#ifdef _WIN32
static void InitMonitor()
{
	if (g_StartupMonitor)
		return;

	HMONITOR chosen = ResolveSelectedMonitor();
	if (chosen)
	{
		MONITORINFO mi;
		mi.cbSize = sizeof(mi);
		if (GetMonitorInfoA(chosen, &mi))
		{
			g_StartupMonitor = chosen;
			return;
		}
		Msg("! vid_monitor: resolved handle is invalid, using Auto");
	}

	POINT cursorPos;
	GetCursorPos(&cursorPos);
	g_StartupMonitor = MonitorFromPoint(cursorPos, MONITOR_DEFAULTTOPRIMARY);
}

ENGINE_API void ResetStartupMonitor()
{
	g_StartupMonitor = NULL;
}

ENGINE_API void SetStartupMonitor(HMONITOR h)
{
	g_StartupMonitor = h;
}

ENGINE_API HMONITOR GetStartupMonitor()
{
	InitMonitor();
	return g_StartupMonitor;
}

void GetMonitorResolution(u32& horizontal, u32& vertical)
{
	InitMonitor();

	MONITORINFO mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(g_StartupMonitor, &mi))
	{
		horizontal = mi.rcMonitor.right - mi.rcMonitor.left;
		vertical = mi.rcMonitor.bottom - mi.rcMonitor.top;
	}
	else
	{
		RECT desktop;
		const HWND hDesktop = GetDesktopWindow();
		GetWindowRect(hDesktop, &desktop);
		horizontal = desktop.right - desktop.left;
		vertical = desktop.bottom - desktop.top;
	}
}

void GetMonitorPosition(int& x, int& y)
{
	InitMonitor();

	MONITORINFO mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(g_StartupMonitor, &mi))
	{
		x = mi.rcMonitor.left;
		y = mi.rcMonitor.top;
	}
	else
	{
		x = 0;
		y = 0;
	}
}

float GetMonitorRefresh()
{
	DEVMODE lpDevMode;
	memset(&lpDevMode, 0, sizeof(DEVMODE));
	lpDevMode.dmSize = sizeof(DEVMODE);
	lpDevMode.dmDriverExtra = 0;

	if (EnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &lpDevMode) == 0)
	{
		return 1.f / 60.f;
	}
	else
		return 1.f / lpDevMode.dmDisplayFrequency;
}
#else
static SDL_DisplayID StartupDisplayId()
{
	return static_cast<SDL_DisplayID>(reinterpret_cast<std::uintptr_t>(g_StartupMonitor));
}

static void InitMonitor()
{
	if (g_StartupMonitor)
		return;

	HMONITOR chosen = ResolveSelectedMonitor();
	if (chosen)
	{
		SDL_DisplayID id = static_cast<SDL_DisplayID>(reinterpret_cast<std::uintptr_t>(chosen));
		if (SDL_GetCurrentDisplayMode(id) != nullptr || SDL_GetDesktopDisplayMode(id) != nullptr)
		{
			g_StartupMonitor = chosen;
			return;
		}
		Msg("! vid_monitor: resolved handle is invalid, using Auto");
	}

	g_StartupMonitor = reinterpret_cast<HMONITOR>(static_cast<std::uintptr_t>(SDL_GetPrimaryDisplay()));
}

ENGINE_API void ResetStartupMonitor()
{
	g_StartupMonitor = NULL;
}

ENGINE_API void SetStartupMonitor(HMONITOR h)
{
	g_StartupMonitor = h;
}

ENGINE_API HMONITOR GetStartupMonitor()
{
	InitMonitor();
	return g_StartupMonitor;
}

void GetMonitorResolution(u32& horizontal, u32& vertical)
{
	InitMonitor();
	SDL_DisplayID id = StartupDisplayId();
	const SDL_DisplayMode* mode = id ? SDL_GetCurrentDisplayMode(id) : nullptr;
	if (!mode && id)
		mode = SDL_GetDesktopDisplayMode(id);
	if (mode && mode->w > 0 && mode->h > 0)
	{
		horizontal = static_cast<u32>(mode->w);
		vertical = static_cast<u32>(mode->h);
	}
	else
	{
		horizontal = 1920u;
		vertical = 1080u;
	}
}

void GetMonitorPosition(int& x, int& y)
{
	InitMonitor();
	SDL_DisplayID id = StartupDisplayId();
	SDL_Rect rect{};
	if (id && SDL_GetDisplayBounds(id, &rect))
	{
		x = rect.x;
		y = rect.y;
	}
	else
	{
		x = 0;
		y = 0;
	}
}

float GetMonitorRefresh()
{
	InitMonitor();
	SDL_DisplayID id = StartupDisplayId();
	const SDL_DisplayMode* mode = id ? SDL_GetCurrentDisplayMode(id) : nullptr;
	if (!mode && id)
		mode = SDL_GetDesktopDisplayMode(id);
	if (mode && mode->refresh_rate > 0.f)
		return 1.f / mode->refresh_rate;
	return 1.f / 60.f;
}
#endif

extern int ps_framelimiter;
extern u32 g_screenmode;

CTimer FreezeTimer;
static std::atomic<bool> g_freeze_thread_exit{false};
static std::atomic<bool> g_freeze_thread_exited{true};
static std::atomic<bool> g_freeze_loading_active{false};
static std::atomic<uint64_t> g_freeze_heartbeat_ms{0};

static uint64_t freeze_steady_ms() noexcept
{
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count());
}

void mt_FreezeThread(void *ptr) {
	u32 freezetime_ms = 5000;
	u32 repeatcheck_ms = 500;

	while (!g_freeze_thread_exit.load(std::memory_order_acquire))
	{
		PROF_EVENT();

		freezetime_ms = g_freeze_loading_active.load(std::memory_order_acquire) ? 25000u : 5000u;
		repeatcheck_ms = 500u;

		START_PROFILE("Check timer");
		const uint64_t last_hb = g_freeze_heartbeat_ms.load(std::memory_order_acquire);
		const uint64_t now_ms = freeze_steady_ms();
		if (last_hb != 0 && now_ms > last_hb && (now_ms - last_hb) > freezetime_ms)
		{
			FlushLog();
			repeatcheck_ms = 5000u;
		}
		STOP_PROFILE;

		// Sleep in short slices so shutdown exits promptly without stalling or racing CloseLog.
		for (u32 slept = 0; slept < repeatcheck_ms && !g_freeze_thread_exit.load(std::memory_order_acquire); slept += 50)
		{
			Sleep(50);
		}
	}
	g_freeze_thread_exited.store(true, std::memory_order_release);
}

void CRenderDevice::on_idle()
{
	FreezeTimer.Start();
	g_freeze_heartbeat_ms.store(freeze_steady_ms(), std::memory_order_release);
	g_freeze_loading_active.store(!g_loading_events.empty(), std::memory_order_release);

	if (!b_is_Ready)
	{
		Sleep(100);
		return;
	}

	PROF_FRAME("X-RAY Primary thread");
	PROF_EVENT();

#ifdef DEDICATED_SERVER
    u32 FrameStartTime = TimerGlobal.GetElapsed_ms();
#endif

	static const bool s_parity_probe = (Core.Params && strstr(Core.Params, "-parity-probe") != nullptr);
	static auto s_prev_idle_end = std::chrono::steady_clock::now();
	auto const idle_start = std::chrono::steady_clock::now();
	std::chrono::steady_clock::time_point s_fm_end = idle_start;
	if (s_parity_probe)
		m_last_idle_gap_ms = std::chrono::duration<double, std::milli>(idle_start - s_prev_idle_end).count();

	START_PROFILE("Set stat gathering");
	if (psDeviceFlags.test(rsStatistic) || s_parity_probe)
		g_bEnableStatGather = TRUE;
	else g_bEnableStatGather = FALSE;
	STOP_PROFILE;

#ifdef XRAY_ENABLE_XRRAZOM
	// Transport only. Gameplay RPCs will dispatch after the level receives its game events.
	xrr::poll_lan();
#endif

	if (g_loading_events.size())
	{
		PROF_EVENT("Pop loading event");
		if (g_loading_events.front()())
			g_loading_events.pop_front();
		pApp->LoadDraw();
		return;
	}

	if (!Device.dwPrecacheFrame && !g_SASH.IsBenchmarkRunning() && g_bLoaded)
	{
		PROF_EVENT("Start xrSASH Benchmark");
		g_SASH.StartBenchmark();
	}

	auto const fm_t0 = s_parity_probe ? std::chrono::steady_clock::now() : idle_start;
	FrameMove();
	if (s_parity_probe)
	{
		auto const fm_t1 = std::chrono::steady_clock::now();
		m_last_pre_ms = std::chrono::duration<double, std::milli>(fm_t0 - idle_start).count();
		m_last_framemove_ms = std::chrono::duration<double, std::milli>(fm_t1 - fm_t0).count();
		s_fm_end = fm_t1;
		if (Statistic && !psDeviceFlags.test(rsStatistic))
		{
			Statistic->EngineTOTAL.FrameEnd();
			Statistic->Sheduler.FrameEnd();
			Statistic->UpdateClient.FrameEnd();
			Statistic->Physics.FrameEnd();
			Statistic->ph_collision.FrameEnd();
			Statistic->ph_core.FrameEnd();
			Statistic->Animation.FrameEnd();
			Statistic->AI_Think.FrameEnd();
			Statistic->AI_Vis.FrameEnd();
			Statistic->AI_Vis_RayTests.FrameEnd();
			Statistic->Sound.FrameEnd();
			Statistic->clRAY.FrameEnd();
			Statistic->netServer.FrameEnd();
		}
	}

	// Precache
	if (dwPrecacheFrame)
	{
		PROF_EVENT("Precache frame");
		float factor = float(dwPrecacheFrame) / float(dwPrecacheTotal);
		float angle = PI_MUL_2 * factor;
		vCameraDirection.set(_sin(angle), 0, _cos(angle));
		vCameraDirection.normalize();
		vCameraTop.set(0, 1, 0);
		vCameraRight.crossproduct(vCameraTop, vCameraDirection);

		mView.build_camera_dir(vCameraPosition, vCameraDirection, vCameraTop);
	}

	// Matrices
	START_PROFILE("Matrices");
	mFullTransform.mul(mProject, mView);
	mFullTransformHud.mul(mProjectHud, mView);
	mFullTransformCamAttached.mul(mProjectCamAttached, mView);
	mFullTransform3DIcons.mul(mProject3DIcons, mView);
	m_pRender->SetCacheXform(mView, mProject);

	// Previous frame data -- 
	mView_prev = mView_saved;
	mProject_prev = mProject_saved;
	//mFullTransform_prev = mFullTransform_saved; // Unused?

	m_pRender->SetCacheXform_prev(mView_prev, mProject_prev);

	// Save previous frame grass benders data
	IGame_Persistent::grass_data& GData = g_pGamePersistent->grass_shader_data;

	GData.prev_pos[0].set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, -1);
	GData.prev_dir[0].set(0.0f, -99.0f, 0.0f, 1.0f);

	for (int pBend = 1; pBend < _min(16, ps_ssfx_grass_interactive.y + 1); pBend++)
	{
		GData.prev_pos[pBend].set(GData.pos[pBend].x, GData.pos[pBend].y, GData.pos[pBend].z, GData.radius_curr[pBend]);
		GData.prev_dir[pBend].set(GData.dir[pBend].x, GData.dir[pBend].y, GData.dir[pBend].z, GData.str[pBend]);
	}

	// Save wind animation position
	wind_anim_prev = wind_anim_saved;
	wind_anim_saved = g_pGamePersistent->Environment().wind_anim;

	//RCache.set_xform_view ( mView );
	//RCache.set_xform_project ( mProject );
#if defined(_WIN32) && !defined(XRAY_NATIVE_R5)
	D3DXMatrixInverse((D3DXMATRIX*)&mInvFullTransform, 0, (D3DXMATRIX*)&mFullTransform);
#else
	{
		const float* m = &mFullTransform._11;
		float inv[16]{};
		inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
		inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
		inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
		inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
		inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
		inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
		inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
		inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
		inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
		inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
		inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
		inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
		inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
		inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
		inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
		inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
		float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
		if (_abs(det) > flt_zero)
		{
			float inv_det = 1.0f / det;
			float* dst = &mInvFullTransform._11;
			for (int i = 0; i < 16; ++i)
				dst[i] = inv[i] * inv_det;
		}
	}
#endif

	vCameraPosition_saved = vCameraPosition;
	mFullTransform_saved = mFullTransform;
	mView_saved = mView;
	mProject_saved = mProject;
	STOP_PROFILE;

	if (s_parity_probe)
		m_last_mid_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s_fm_end).count();
	auto const rnd_t0 = s_parity_probe ? std::chrono::steady_clock::now() : idle_start;
	Device.isRendering.store(true, std::memory_order_release);
	Device.LuaGCCount = 0;
	Device.LuaGCDone = false;

	// *** Resume threads
	// Capture end point - thread must run only ONE cycle
	// Release start point - allow thread to run
	START_PROFILE("Resume threads");
	mt_csLeave.Enter();
	mt_csEnter.Leave();
	STOP_PROFILE;

	const bool in_background = !m_window_focused;
	const bool minimized = IsWindowMinimized();
	int effective_fps_cap = ps_framelimiter;
	if (in_background && ps_background_framelimiter > 0)
		effective_fps_cap = (effective_fps_cap > 0) ? _min(effective_fps_cap, ps_background_framelimiter) : ps_background_framelimiter;

#ifdef ECO_RENDER // ECO_RENDER START
	float rr = 0.f;
	if (effective_fps_cap > 0)
	{
		rr = 1.f / static_cast<float>(effective_fps_cap);
	}
	else if (Device.Paused() || IsMainMenuActive())
	{
		if (refresh_rate == 0)
			refresh_rate = GetMonitorRefresh();
		rr = refresh_rate;
	}

	if (rr > 0.f)
	{
		PROF_EVENT("Eco Render");
		tcurrentf = std::chrono::high_resolution_clock::now();
		time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
		if (in_background || minimized || !b_is_Active)
		{
			while (time_span.count() < rr)
			{
				const float remaining = rr - time_span.count();
				if (remaining > 0.002f)
					Sleep(static_cast<u32>((remaining - 0.001f) * 1000.f));
				else
					Sleep(1);
				tcurrentf = std::chrono::high_resolution_clock::now();
				time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
			}
		}
		else
		{
			while (time_span.count() < rr)
			{
				tcurrentf = std::chrono::high_resolution_clock::now();
				time_span = std::chrono::duration_cast<std::chrono::duration<float>>(tcurrentf - tlastf);
			}
		}
	}
	tlastf = std::chrono::high_resolution_clock::now();
#endif // ECO_RENDER END

#ifndef DEDICATED_SERVER
	Statistic->RenderTOTAL_Real.FrameStart();
	Statistic->RenderTOTAL_Real.Begin();

	if (b_is_Active && !minimized && Begin())
	{
		START_PROFILE("Process seqRender");
		seqRender.Process(rp_Render);
		STOP_PROFILE;

		if (psDeviceFlags.test(rsCameraPos) || psDeviceFlags.test(rsStatistic) || Statistic->errors.size())
		{
			PROF_EVENT("Draw statistics");
			Statistic->Show();
		}

		End();
	}
	Statistic->RenderTOTAL_Real.End();
	Statistic->RenderTOTAL_Real.FrameEnd();
	Statistic->RenderTOTAL.accum = Statistic->RenderTOTAL_Real.accum;
#endif // #ifndef DEDICATED_SERVER
	Device.isRendering.store(false, std::memory_order_release);
	if (s_parity_probe)
		m_last_render_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - rnd_t0).count();

	// *** Suspend threads
	// Capture startup point
	// Release end point - allow thread to wait for startup point
	START_PROFILE("Suspend threads");
	auto const mt_t0 = s_parity_probe ? std::chrono::steady_clock::now() : idle_start;
	mt_csEnter.Enter();
	mt_csLeave.Leave();
	if (s_parity_probe)
	{
		m_last_mt_wait_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - mt_t0).count();
		g_r5_prev_mt_par_ms = g_r5_mt_par_ms;
		g_r5_prev_mt_fmt_ms = g_r5_mt_fmt_ms;
		g_r5_prev_mt_gc_ms = g_r5_mt_gc_ms;
		if (Statistic && !psDeviceFlags.test(rsStatistic))
		{
			Statistic->EngineTOTAL.FrameStart();
			Statistic->Sheduler.FrameStart();
			Statistic->UpdateClient.FrameStart();
			Statistic->Physics.FrameStart();
			Statistic->ph_collision.FrameStart();
			Statistic->ph_core.FrameStart();
			Statistic->Animation.FrameStart();
			Statistic->AI_Think.FrameStart();
			Statistic->AI_Vis.FrameStart();
			Statistic->AI_Vis_RayTests.FrameStart();
			Statistic->Sound.FrameStart();
			Statistic->clRAY.FrameStart();
			Statistic->netServer.FrameStart();
		}
		s_prev_idle_end = std::chrono::steady_clock::now();
	}
	STOP_PROFILE;

	// Ensure, that second thread gets chance to execute anyway
	if (dwFrame != mt_Thread_marker)
	{
		PROF_EVENT("Execute second thread");
		for (u32 pit = 0; pit < Device.seqParallel.size(); pit++)
			Device.seqParallel[pit]();
		Device.seqParallel.clear_not_free();
		seqFrameMT.Process(rp_Frame);
	}

	if (psLua_ParallelGC_debug && psLua_ParallelGC && Device.LuaGCDebug)
	{
		Device.LuaGCDebug();
	}
	if (s_parity_probe)
		m_last_tail_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s_prev_idle_end).count();

#ifdef DEDICATED_SERVER
    u32 FrameEndTime = TimerGlobal.GetElapsed_ms();
    u32 FrameTime = (FrameEndTime - FrameStartTime);
    u32 DSUpdateDelta = 1000 / g_svDedicateServerUpdateReate;
    if (FrameTime < DSUpdateDelta)
        Sleep(DSUpdateDelta - FrameTime);
#endif
	if (!b_is_Active && effective_fps_cap <= 0)
		Sleep(1);
}

#ifdef INGAME_EDITOR
void CRenderDevice::message_loop_editor()
{
    m_editor->run();
    m_editor_finalize(m_editor);
    xr_delete(m_engine);
}
#endif // #ifdef INGAME_EDITOR

void CRenderDevice::Screenshot()
{
	PROF_EVENT();
	Render->Screenshot();
}

void CRenderDevice::WarpMouseInWindow(int px, int py)
{
#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_sdl_window->warp_mouse_pixels(px, py);
		if (pInput)
			pInput->reset_mouse_deltas();
		return;
	}
#endif
#ifdef _WIN32
	POINT p = { px, py };
	ClientToScreen(m_hWnd, &p);
	SetCursorPos(p.x, p.y);
#else
	(void)px;
	(void)py;
#endif
}

void CRenderDevice::message_loop()
{
#ifdef INGAME_EDITOR
    if (editor())
    {
        message_loop_editor();
        return;
    }
#endif
#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_quit_requested = false;
		m_quit_deferred = false;
		xray::pal::SdlWindowEvents events;
		events.on_quit = [this]()
		{
			// SDL can report both window close and application quit in one event pump.
			if (m_quit_deferred)
				return;
			if (!b_is_Ready)
			{
				m_quit_requested = true;
				return;
			}
			m_quit_deferred = true;
			Engine.Event.Defer("KERNEL:disconnect");
			Engine.Event.Defer("KERNEL:quit");
		};
		events.on_focus_changed = [this](bool active)
		{
			ApplyActivationState(active);
		};
#ifndef _WIN32
		events.on_resized = [this](u32 width, u32 height)
		{
			if (!b_is_Ready || m_quit_deferred || m_quit_requested)
				return;
			clientWidth = width;
			clientHeight = height;
			if (width != dwWidth || height != dwHeight)
				Reset(false);
		};
#endif
		events.on_display_changed = []()
		{
			InterlockedExchange(&g_monitor_list_dirty, 1);
		};
		events.on_text_input = [](const char* utf8)
		{
			if (!utf8)
				return;
			for (const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8); *p; ++p)
			{
				if (*p < 0x80)
					Device.imgui().InputChar(*p);
			}
		};
		events.on_sdl_event = [](const SDL_Event& ev)
		{
			if (pInput)
				pInput->feed_sdl_event(ev);
		};

		while (!m_quit_requested)
		{
			m_sdl_window->pump_events(events);
			if (m_quit_requested)
				break;

#ifdef _WIN32
			// Also drain any Win32 thread-queued messages (e.g. from DXGI/Discord/mods) cleanly.
			MSG msg{};
			while (PeekMessage(&msg, NULL, 0U, 0U, PM_REMOVE))
			{
				if (msg.message == WM_QUIT)
				{
					events.on_quit();
					break;
				}
				TranslateMessage(&msg);
				DispatchMessage(&msg);
			}
			if (m_quit_requested)
				break;
#else
			if (xr_poll_posix_quit_signal() && !m_quit_deferred)
			{
				if (!b_is_Ready)
				{
					m_quit_requested = true;
					break;
				}
				m_quit_deferred = true;
				Engine.Event.Defer("KERNEL:disconnect");
				Engine.Event.Defer("KERNEL:quit");
			}
#endif

			on_idle();
		}
		return;
	}
#endif
#ifdef _WIN32
	MSG msg;
	PeekMessage(&msg, NULL, 0U, 0U, PM_NOREMOVE);
	while (msg.message != WM_QUIT)
	{
		if (PeekMessage(&msg, NULL, 0U, 0U, PM_REMOVE))
		{
			TranslateMessage(&msg);
			DispatchMessage(&msg);
			continue;
		}
		on_idle();
	}
#else
	while (!m_quit_requested)
	{
		if (xr_poll_posix_quit_signal() && !m_quit_deferred)
		{
			if (!b_is_Ready)
				break;
			m_quit_deferred = true;
			Engine.Event.Defer("KERNEL:disconnect");
			Engine.Event.Defer("KERNEL:quit");
		}
		on_idle();
	}
#endif
}

#ifdef _WIN32
void mt_DiscordThread(void*)
{
	while (true)
	{
		if (!pApp)
		{
			Msg("[Discord] pApp destroyed, killing thread");
			return;
		}

		//Discord
		if (use_discord && psDeviceFlags2.test(rsDiscord))
		{
			START_PROFILE("Discord");
			discord_core->RunCallbacks();
			updateDiscordPresence();
			STOP_PROFILE;
			Sleep(int(discord_update_rate * 1000));
		}
		else
		{
			Sleep(1000); // Sleep for 1 second if Discord is not used or disabled
		}
	}
}
#endif

void CRenderDevice::Run()
{
	// DUMP_PHASE;
	g_bLoaded = FALSE;
	Log("Starting engine...");
	thread_name("X-RAY Primary thread");
	// Startup timers and calculate timer delta
	dwTimeGlobal = 0;
	Timer_MM_Delta = 0;
	{
		u32 time_mm = timeGetTime();
		while (timeGetTime() == time_mm); // wait for next tick
		u32 time_system = timeGetTime();
		u32 time_local = TimerAsync();
		Timer_MM_Delta = time_system - time_local;
	}
	// Start all threads
	// InitializeCriticalSection (&mt_csEnter);
	// InitializeCriticalSection (&mt_csLeave);
	if (std::uint64_t const pmask = xray::pal::pin_current_thread_to_performance_cores(true); pmask != 0)
		Msg("* CPU: hybrid P-core affinity active (mask=0x%llx)", static_cast<unsigned long long>(pmask));
	mt_csEnter.Enter();
	mt_bMustExit = FALSE;
	g_freeze_thread_exit.store(false, std::memory_order_release);
	g_freeze_thread_exited.store(false, std::memory_order_release);
	g_freeze_heartbeat_ms.store(freeze_steady_ms(), std::memory_order_release);
	thread_spawn(mt_FreezeThread, "Freeze detecting thread", 0, 0);
	thread_spawn(mt_Thread, "X-RAY Secondary thread", 0, this);
#ifdef _WIN32
	thread_spawn(mt_DiscordThread, "X-RAY Discord thread", 0, 0);
#endif
	// Message cycle
	seqAppStart.Process(rp_AppStart);
	m_pRender->ClearTarget();
	if (m_sdl_window && m_sdl_window->valid())
	{
		m_sdl_window->raise_window();
#ifdef _WIN32
		if (m_sdl_window->has_input_focus() && !b_is_Active)
			ApplyActivationState(true);
#else
		ApplyActivationState(m_sdl_window->has_input_focus() && !m_sdl_window->is_minimized());
#endif
	}
#ifdef _WIN32
	else
		SetForegroundWindow(m_hWnd);
#endif
	message_loop();
	seqAppEnd.Process(rp_AppEnd);
	// Stop Balance-Thread and Freeze-Detector thread cleanly
	g_freeze_thread_exit.store(true, std::memory_order_release);
	mt_bMustExit = TRUE;
	mt_csEnter.Leave();
	while (mt_bMustExit) Sleep(0);
	for (int wait_it = 0; wait_it < 100 && !g_freeze_thread_exited.load(std::memory_order_acquire); ++wait_it)
		Sleep(10);
	// DeleteCriticalSection (&mt_csEnter);
	// DeleteCriticalSection (&mt_csLeave);
}

u32 app_inactive_time = 0;
u32 app_inactive_time_start = 0;

void CRenderDevice::FrameMove()
{
	PROF_EVENT();

	if (InterlockedExchange(&g_monitor_list_dirty, 0))
		refresh_vid_monitor_list();

	dwFrame++;
	Core.dwFrame = dwFrame;
	dwTimeContinual = TimerMM.GetElapsed_ms() - app_inactive_time;
	if (psDeviceFlags.test(rsConstantFPS))
	{
		PROF_EVENT("Constant FPS");

		// 20ms = 50fps
		//fTimeDelta = 0.020f;
		//fTimeGlobal += 0.020f;
		//dwTimeDelta = 20;
		//dwTimeGlobal += 20;
		// 33ms = 30fps
		fTimeDelta = 0.033f;
		fTimeGlobal += 0.033f;
		dwTimeDelta = 33;
		dwTimeGlobal += 33;
	}
	else
	{
		PROF_EVENT("Timer FPS");

		// Timer
		float fPreviousFrameTime = Timer.GetElapsed_sec();
		Timer.Start(); // previous frame
		fTimeDelta = 0.1f * fTimeDelta + 0.9f * fPreviousFrameTime;
		// smooth random system activity - worst case ~7% error
		//fTimeDelta = 0.7f * fTimeDelta + 0.3f*fPreviousFrameTime; // smooth random system activity
		if (fTimeDelta > .1f)
			fTimeDelta = .1f; // limit to 15fps minimum
		if (fTimeDelta <= 0.f)
			fTimeDelta = EPS_S + EPS_S; // limit to 15fps minimum
		if (Paused())
			fTimeDelta = 0.0f;
		// u64 qTime = TimerGlobal.GetElapsed_clk();
		fTimeGlobal = TimerGlobal.GetElapsed_sec(); //float(qTime)*CPU::cycles2seconds;
		u32 _old_global = dwTimeGlobal;
		dwTimeGlobal = TimerGlobal.GetElapsed_ms();
		dwTimeDelta = dwTimeGlobal - _old_global;
	}
	// Frame move
	Statistic->EngineTOTAL.Begin();

	ShaderBus::frame_latch();

	// TODO: HACK to test loading screen.
	//if(!g_bLoaded)
	START_PROFILE("Process seqFrame");
	Device.seqFrame.Process(rp_Frame);
	STOP_PROFILE;
	g_bLoaded = TRUE;
	//else
	// seqFrame.Process(rp_Frame);
	Statistic->EngineTOTAL.End();
}

ENGINE_API BOOL bShowPauseString = TRUE;
#include "IGame_Persistent.h"

void CRenderDevice::Pause(BOOL bOn, BOOL bTimer, BOOL bSound, LPCSTR reason)
{
	PROF_EVENT();

	static int snd_emitters_ = -1;

	if (g_bBenchmark)
		return;
#ifndef DEDICATED_SERVER
	if (bOn)
	{
		if (!Paused())
			bShowPauseString =
#ifdef INGAME_EDITOR
                editor() ? FALSE :
#endif // #ifdef INGAME_EDITOR
#ifdef DEBUG
                !xr_strcmp(reason, "li_pause_key_no_clip") ? FALSE :
#endif // DEBUG
				TRUE;

		if (bTimer && (!g_pGamePersistent || g_pGamePersistent->CanBePaused()))
		{
			g_pauseMngr().Pause(true);
#ifdef DEBUG
            if (!xr_strcmp(reason, "li_pause_key_no_clip"))
                TimerGlobal.Pause(FALSE);
#endif // DEBUG
		}

		if (bSound && ::Sound)
		{
			snd_emitters_ = ::Sound->pause_emitters(true);
#ifdef DEBUG
			// Log("snd_emitters_[true]",snd_emitters_);
#endif // DEBUG
		}
	}
	else
	{
		if (bTimer && g_pauseMngr().Paused())
		{
			fTimeDelta = EPS_S + EPS_S;
			g_pauseMngr().Pause(false);
		}

		if (bSound)
		{
			if (snd_emitters_ > 0) //avoid crash
			{
				snd_emitters_ = ::Sound->pause_emitters(false);
#ifdef DEBUG
				// Log("snd_emitters_[false]",snd_emitters_);
#endif
			}
			else
			{
#ifdef DEBUG
                Log("Sound->pause_emitters underflow");
#endif
			}
		}
	}

#endif
}

bool CRenderDevice::Paused()
{
	return g_pauseMngr().Paused();
}

void CRenderDevice::OnWM_Activate(WPARAM wParam, LPARAM lParam)
{
#ifdef _WIN32
	u16 fActive = LOWORD(wParam);
	BOOL fMinimized = (BOOL)HIWORD(wParam);
	bool bActive = ((fActive != WA_INACTIVE) && (!fMinimized));
	ApplyActivationState(bActive);
#else
	(void)wParam;
	(void)lParam;
#endif
}

bool CRenderDevice::IsWindowMinimized() const noexcept
{
#if defined(XRAY_USE_SDL3)
	if (m_sdl_window && m_sdl_window->valid() && m_sdl_window->is_minimized())
		return true;
#endif
#ifdef _WIN32
	if (m_hWnd && IsIconic(m_hWnd))
		return true;
#endif
	return false;
}

bool CRenderDevice::ShouldRunInBackground() const noexcept
{
	return psDeviceFlags2.test(rsAlwaysActive) || (ps_background_framelimiter > 0);
}

void CRenderDevice::ApplyActivationState(bool bActive)
{
	const BOOL bActiveFlag = bActive ? TRUE : FALSE;
	m_window_focused = bActive;

	const bool keep_bg_active = ShouldRunInBackground();
#ifdef _WIN32
	const bool dx_exclusive_fs = (g_screenmode == 2) && !Engine.External.IsVulkanR5Active();
#else
	const bool dx_exclusive_fs = false;
#endif

	if (keep_bg_active && !dx_exclusive_fs)
	{
		Device.b_is_Active = TRUE;

		if (!m_focus_initialized || Device.b_hide_cursor != bActiveFlag)
		{
			m_focus_initialized = true;
			Device.b_hide_cursor = bActiveFlag;

			if (Device.b_hide_cursor)
			{
#if defined(XRAY_USE_SDL3)
				if (m_sdl_window && m_sdl_window->valid())
				{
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
					if (m_hWnd)
					{
						RECT winRect;
						GetClientRect(m_hWnd, &winRect);
						MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
						ClipCursor(&winRect);
					}
				}
#endif
				if (pInput)
					pInput->OnAppActivate();
				m_imgui.OnAppActivate();
			}
			else
			{
#if defined(XRAY_USE_SDL3)
				if (m_sdl_window && m_sdl_window->valid())
				{
					m_sdl_window->set_cursor_visible(true);
					m_sdl_window->set_mouse_grab(false);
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
				if (pInput)
					pInput->OnAppDeactivate();
				m_imgui.OnAppDeactivate();
			}
		}

		return;
	}

	m_focus_initialized = true;
	Device.b_hide_cursor = bActiveFlag;

	if (bActiveFlag != Device.b_is_Active)
	{
		Device.b_is_Active = bActiveFlag;

		if (Device.b_is_Active)
		{
			Device.seqAppActivate.Process(rp_AppActivate);
			app_inactive_time += TimerMM.GetElapsed_ms() - app_inactive_time_start;

#ifndef DEDICATED_SERVER
# ifdef INGAME_EDITOR
            if (!editor())
# endif // #ifdef INGAME_EDITOR
			{
#if defined(XRAY_USE_SDL3)
				if (m_sdl_window && m_sdl_window->valid())
				{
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
					if (m_hWnd)
					{
						RECT winRect;
						GetClientRect(m_hWnd, &winRect);
						MapWindowPoints(m_hWnd, nullptr, reinterpret_cast<LPPOINT>(&winRect), 2);
						ClipCursor(&winRect);
					}
				}
#endif
			}
#endif // #ifndef DEDICATED_SERVER
		}
		else
		{
			app_inactive_time_start = TimerMM.GetElapsed_ms();
			Device.seqAppDeactivate.Process(rp_AppDeactivate);
#if defined(XRAY_USE_SDL3)
			if (m_sdl_window && m_sdl_window->valid())
			{
				m_sdl_window->set_cursor_visible(true);
				m_sdl_window->set_mouse_grab(false);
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
		}
	}
}

void CRenderDevice::AddSeqFrame(pureFrame* f, bool mt)
{
	PROF_EVENT();

	if (mt)
		seqFrameMT.Add(f, REG_PRIORITY_HIGH);
	else
		seqFrame.Add(f, REG_PRIORITY_LOW);
}

void CRenderDevice::RemoveSeqFrame(pureFrame* f)
{
	PROF_EVENT();

	seqFrameMT.Remove(f);
	seqFrame.Remove(f);
}

CLoadScreenRenderer::CLoadScreenRenderer()
	: b_registered(false)
{
}

void CLoadScreenRenderer::start(bool b_user_input)
{
	PROF_EVENT();

	Device.seqRender.Add(this, 0);
	b_registered = true;
	b_need_user_input = b_user_input;
}

void CLoadScreenRenderer::stop()
{
	PROF_EVENT();

	if (!b_registered)
		return;
	Device.seqRender.Remove(this);
	pApp->destroy_loading_shaders();
	b_registered = false;
	b_need_user_input = false;
}

void CLoadScreenRenderer::OnRender()
{
	PROF_EVENT();

	pApp->load_draw_internal();
}

void CRenderDevice::CSecondVPParams::SetSVPActive(bool bState) //--#SM+#-- +SecondVP+
{
	isActive = bState;
	if (g_pGamePersistent != NULL)
		g_pGamePersistent->m_pGShaderConstants->m_blender_mode.z = (isActive ? 1.0f : 0.0f);
}

bool CRenderDevice::CSecondVPParams::IsSVPFrame() //--#SM+#-- +SecondVP+
{
	return IsSVPActive() && Device.dwFrame % frameDelay == 0;
}
