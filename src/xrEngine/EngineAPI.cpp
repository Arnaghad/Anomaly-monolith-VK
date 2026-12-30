// EngineAPI.cpp: implementation of the CEngineAPI class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "EngineAPI.h"
#include "renderer_selection.h"
#include "../Include/xrRender/RendererBackend.h"
#include "../xrCDB/xrXRC.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern xr_token* vid_quality_token;
extern u32 renderer_value; //con cmd
extern xray::render_select::RuntimeRendererState g_renderer_runtime_state;

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

void __cdecl dummy(void)
{
};

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "vfw32.lib")
#pragma comment(lib, "nvapi.lib")

CEngineAPI::CEngineAPI()
{
	hTuner = 0;
	m_selected_backend = nullptr;
	m_selected_token[0] = '\0';
	m_renderer_connected = false;
	pCreate = 0;
	pDestroy = 0;
	tune_pause = dummy;
	tune_resume = dummy;
}

CEngineAPI::~CEngineAPI()
{
	// destroy quality token here
	if (vid_quality_token)
	{
		xr_free(vid_quality_token);
		vid_quality_token = NULL;
	}
}

ENGINE_API int g_current_renderer = 0;

ENGINE_API bool is_enough_address_space_available()
{
	return true; // we are on 64 bit, so it's always true
}

namespace
{
const xray::render::BackendDescriptor* find_backend_for_token(std::string_view token)
{
	std::size_t count = 0;
	const auto* const* backends = xray::render::GetCompiledRendererBackends(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		const auto* desc = backends[i];
		if (!desc || !desc->tokens)
			continue;
		for (const char* const* t = desc->tokens; *t; ++t)
		{
			if (token == *t)
				return desc;
		}
	}
	return nullptr;
}

std::vector<std::string> collect_compiled_tokens()
{
	std::vector<std::string> out;
	std::size_t count = 0;
	const auto* const* backends = xray::render::GetCompiledRendererBackends(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		const auto* desc = backends[i];
		if (!desc || !desc->tokens)
			continue;
		for (const char* const* t = desc->tokens; *t; ++t)
			out.emplace_back(*t);
	}
	return out;
}
} // namespace

bool CEngineAPI::IsVulkanR5Active() const
{
	return xray::render::GetActiveRendererBackendId() == xray::render::BackendId::R5;
}

bool CEngineAPI::SelectStartupRenderer(const char* process_params,
                                       const char* cmdfile_params,
                                       const char* user_ltx_token,
                                       const char* exe_path,
                                       bool perfhud_hack)
{
	CreateRendererList();

	const std::vector<std::string> compiled_tokens = collect_compiled_tokens();
	const auto exe_kind = xray::render_select::classify_compiled_tokens(compiled_tokens);

	xray::pal::native_surface_handle probe_surface = Device.m_surface;
#ifdef _WIN32
	if (!probe_surface.valid() && Device.m_hWnd)
		probe_surface = xray::pal::native_surface_handle::from_win32_hwnd(Device.m_hWnd, GetModuleHandle(0));
#endif

	const auto sel = xray::render_select::resolve_startup_renderer_with_probes(
		exe_kind,
		compiled_tokens,
		process_params ? process_params : "",
		cmdfile_params ? cmdfile_params : "",
		user_ltx_token ? user_ltx_token : "",
		exe_path ? exe_path : "",
		[perfhud_hack, probe_surface](std::string_view token, std::string& out_reason) -> bool
		{
			if (perfhud_hack)
				return true;
			const auto* desc = find_backend_for_token(token);
			if (!desc)
			{
				out_reason = "backend not compiled";
				return false;
			}
			if (desc->probe_available_ex)
			{
				char reason_buf[512] = {};
				if (!desc->probe_available_ex(probe_surface, reason_buf, sizeof(reason_buf)))
				{
					out_reason = reason_buf[0]
						? std::string(reason_buf)
						: std::string(desc->api_label ? desc->api_label : desc->name) + " backend unavailable";
					return false;
				}
			}
			else if (desc->probe_available && !desc->probe_available())
			{
				out_reason = std::string(desc->api_label ? desc->api_label : desc->name) + " backend unavailable";
				return false;
			}
			const std::string token_str(token);
			if (desc->probe_token && !desc->probe_token(token_str.c_str()))
			{
				out_reason = std::string(desc->api_label ? desc->api_label : desc->name) + " token unsupported";
				return false;
			}
			return true;
		});

	for (const auto& msg : sel.ignored_messages)
		Msg("~ %s", msg.c_str());

	for (const auto& fail : sel.probe_failures)
		Msg("! Renderer probe failed: %s", fail.c_str());

	if (sel.token.empty())
	{
		std::string summary = "No valid renderer found, please use a render system that's supported by your PC.";
		for (const auto& fail : sel.probe_failures)
		{
			summary += "\n - ";
			summary += fail;
		}
		Msg("! %s", summary.c_str());
		FlushLog();
#ifdef _WIN32
		if (!std::getenv("XRAY_NO_DIALOGS"))
		{
			if (exe_kind == xray::render_select::ExecutableRendererKind::R3)
			{
				MessageBoxA(NULL,
				            "DirectX 10 hardware/driver is not supported on this system.\n"
				            "Please choose another renderer (DX9/DX11/Vulkan) in AnomalyLauncher.",
				            "Anomaly DX10 (R3)", MB_OK | MB_ICONERROR);
			}
			else
			{
				MessageBoxA(NULL,
				            summary.c_str(),
				            "S.T.A.L.K.E.R.: Anomaly", MB_OK | MB_ICONERROR);
			}
		}
#endif
		R_ASSERT2(false, summary.c_str());
		return false;
	}

	const auto* desc = find_backend_for_token(sel.token);
	R_ASSERT2(desc != nullptr && desc->get_factory != nullptr, "Selected renderer backend is missing factory provider");

	m_selected_backend = desc;
	xr_strcpy(m_selected_token, sizeof(m_selected_token), sel.token.c_str());

	// Lock the factory before any object creation or backend connect.
	xray::render::LockRendererFactory(desc->get_factory(), desc->id);

	g_renderer_runtime_state.cli_override = sel.from_cli_override;
	g_renderer_runtime_state.user_saved_token = sel.preserved_user_token;

	if (sel.fallback_used)
	{
		Msg("~ Renderer fallback: using '%s' (source: %s; preserving saved '%s')",
		    sel.token.c_str(),
		    sel.selection_source.c_str(),
		    sel.preserved_user_token.c_str());
	}
	else
	{
		Msg("* Renderer selected: '%s' (backend=%s, source=%s)",
		    sel.token.c_str(),
		    desc->name,
		    sel.selection_source.c_str());
	}

	return true;
}

#ifndef DEDICATED_SERVER
void CEngineAPI::InitializeNotDedicated()
{
	if (!m_selected_backend)
	{
		std::size_t count = 0;
		const auto* const* backends = xray::render::GetCompiledRendererBackends(count);
		R_ASSERT2(count > 0 && backends[0] != nullptr, "No renderer backends compiled into this executable");
		m_selected_backend = backends[0];
		const char* first_token = (m_selected_backend->tokens && m_selected_backend->tokens[0])
			? m_selected_backend->tokens[0]
			: "";
		xr_strcpy(m_selected_token, sizeof(m_selected_token), first_token);
		if (m_selected_backend->get_factory)
			xray::render::LockRendererFactory(m_selected_backend->get_factory(), m_selected_backend->id);
	}

	const auto flags = xray::render_select::compute_renderer_flags(m_selected_token);
	psDeviceFlags.set(rsR2, flags.rs_r2);
	psDeviceFlags.set(rsR3, flags.rs_r3);
	psDeviceFlags.set(rsR4, flags.rs_r4);
	g_current_renderer = flags.g_current_renderer;

	Log("Loading renderer:", m_selected_backend->name);
	Msg("* Renderer init: backend=%s token=%s api=%s",
	    m_selected_backend->name,
	    m_selected_token[0] ? m_selected_token : "unknown",
	    m_selected_backend->api_label ? m_selected_backend->api_label : "");

	if (!m_renderer_connected)
	{
		xray::render::BackendInterfaces ifaces{};
		R_ASSERT2(m_selected_backend->connect && m_selected_backend->connect(ifaces),
		          "Failed to connect selected renderer backend");
		::Render = ifaces.render;
		::RenderFactory = ifaces.factory;
		::DU = ifaces.du;
		UIRender = ifaces.ui_render;
		DRender = ifaces.debug_render;
		if (m_selected_backend->register_console)
			m_selected_backend->register_console();
		m_renderer_connected = true;
	}
}
#endif // DEDICATED_SERVER

extern BOOL DllMainXrGame(HANDLE hModule, u32 ul_reason_for_call, LPVOID lpReserved);

extern "C"
DLL_Pure* __cdecl xrFactory_Create(CLASS_ID clsid);
extern "C"
void __cdecl xrFactory_Destroy(DLL_Pure* O);

void CEngineAPI::Initialize(void)
{
#ifndef DEDICATED_SERVER
	InitializeNotDedicated();
#else
	if (!m_selected_backend)
	{
		std::size_t count = 0;
		const auto* const* backends = xray::render::GetCompiledRendererBackends(count);
		R_ASSERT2(count > 0 && backends[0] != nullptr, "No renderer backends compiled into this executable");
		m_selected_backend = backends[0];
		xr_strcpy(m_selected_token, sizeof(m_selected_token), "renderer_r1");
		if (m_selected_backend->get_factory)
			xray::render::LockRendererFactory(m_selected_backend->get_factory(), m_selected_backend->id);
	}
	psDeviceFlags.set(rsR4, FALSE);
	psDeviceFlags.set(rsR3, FALSE);
	psDeviceFlags.set(rsR2, FALSE);
	renderer_value = 0;
	g_current_renderer = 1;
	if (!m_renderer_connected && m_selected_backend->connect)
	{
		xray::render::BackendInterfaces ifaces{};
		m_selected_backend->connect(ifaces);
		::Render = ifaces.render;
		::RenderFactory = ifaces.factory;
		::DU = ifaces.du;
		UIRender = ifaces.ui_render;
		DRender = ifaces.debug_render;
		if (m_selected_backend->register_console)
			m_selected_backend->register_console();
		m_renderer_connected = true;
	}
#endif // DEDICATED_SERVER

	Device.ConnectToRender();

	// game
	{
		LPCSTR g_name = "xrGame.dll";
		Log("Loading DLL:", g_name);
		DllMainXrGame(NULL, DLL_PROCESS_ATTACH, NULL);
		pCreate = xrFactory_Create;
		R_ASSERT(pCreate);
		pDestroy = xrFactory_Destroy;
		R_ASSERT(pDestroy);
	}

	//////////////////////////////////////////////////////////////////////////
	// vTune
	tune_enabled = FALSE;
#ifdef _WIN32
	if (strstr(Core.Params, "-tune"))
	{
		LPCSTR g_name = "vTuneAPI.dll";
		Log("Loading DLL:", g_name);
		hTuner = LoadLibrary(g_name);
		if (0 == hTuner)
			R_CHK(GetLastError());
		R_ASSERT2(hTuner, "Intel vTune is not installed");
		tune_enabled = TRUE;
		tune_pause = (VTPause*)GetProcAddress(hTuner, "VTPause");
		R_ASSERT(tune_pause);
		tune_resume = (VTResume*)GetProcAddress(hTuner, "VTResume");
		R_ASSERT(tune_resume);
	}
#endif
}

void CEngineAPI::Destroy(void)
{
	DllMainXrGame(NULL, DLL_PROCESS_DETACH, NULL);
	if (m_renderer_connected && m_selected_backend)
	{
		if (m_selected_backend->disconnect)
			m_selected_backend->disconnect();
		m_renderer_connected = false;
	}
	::Render = nullptr;
	::DU = nullptr;
	UIRender = nullptr;
	DRender = nullptr;
	::RenderFactory = nullptr;
	xray::render::ResetRendererBackendLock();
	m_selected_backend = nullptr;
	m_selected_token[0] = '\0';
	pCreate = 0;
	pDestroy = 0;
	Engine.Event._destroy();
	XRC.r_clear_compact();
}

void CEngineAPI::CreateRendererList()
{
#ifdef DEDICATED_SERVER
	if (vid_quality_token != NULL) return;
	vid_quality_token = xr_alloc<xr_token>(2);
	vid_quality_token[0].id = 0;
	vid_quality_token[0].name = "renderer_r1";
	vid_quality_token[1].id = -1;
	vid_quality_token[1].name = NULL;
#else
	// Build stable list strictly from compiled backends without probing GPUs or loading DLLs.
	if (vid_quality_token != NULL) return;
	xr_vector<LPCSTR> _tmp;
	std::size_t count = 0;
	const auto* const* backends = xray::render::GetCompiledRendererBackends(count);
	for (std::size_t i = 0; i < count; ++i)
	{
		const auto* desc = backends[i];
		if (!desc || !desc->tokens)
			continue;
		for (const char* const* t = desc->tokens; *t; ++t)
			_tmp.push_back(*t);
	}

	R_ASSERT2(_tmp.size() != 0, "No renderer backends compiled into this executable");

	u32 _cnt = static_cast<u32>(_tmp.size()) + 1;
	vid_quality_token = xr_alloc<xr_token>(_cnt);

	vid_quality_token[_cnt - 1].id = -1;
	vid_quality_token[_cnt - 1].name = NULL;

	Msg("Available render modes[%d]:", _tmp.size());
	for (u32 i = 0; i < _tmp.size(); ++i)
	{
		vid_quality_token[i].id = static_cast<int>(i);
		vid_quality_token[i].name = _tmp[i];
		Msg("[%s]", _tmp[i]);
	}
#endif //#ifndef DEDICATED_SERVER
}
