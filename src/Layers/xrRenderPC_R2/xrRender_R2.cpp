// xrRender_R2.cpp : Defines the entry point for the DLL application.
//
#include "stdafx.h"
#include "../../Include/xrRender/RendererBackend.h"
#include "../xrRender/dxRenderFactory.h"
#include "../xrRender/dxUIRender.h"
#include "../xrRender/dxDebugRender.h"

extern BOOL xrRender_test_hw();

extern "C" {
bool /*_declspec(dllexport)*/ SupportsBaseR2Rendering();
bool /*_declspec(dllexport)*/ SupportsAdvancedRendering();
};

namespace
{
const char* const kR2Tokens[] = {"renderer_r2a", "renderer_r2", "renderer_r2.5", nullptr};

bool r2_probe_available()
{
	return SupportsBaseR2Rendering();
}

bool r2_probe_token(const char* token)
{
	if (token && xr_strcmp(token, "renderer_r2.5") == 0)
		return SupportsAdvancedRendering();
	return SupportsBaseR2Rendering();
}

IRenderFactory* r2_get_factory()
{
	return &RenderFactoryImpl;
}

bool r2_connect(xray::render::BackendInterfaces& out)
{
	out.render = &RImplementation;
	out.factory = &RenderFactoryImpl;
	out.du = &DUImpl;
	out.ui_render = &UIRenderImpl;
	out.debug_render = &DebugRenderImpl;
	out.visual_ops = nullptr;
	return true;
}

void r2_register_console()
{
	xrRender_initconsole();
}

void r2_disconnect()
{
}

const xray::render::BackendDescriptor kR2BackendDescriptor = {
	xray::render::BackendId::R2,
	"xrRender_R2",
	"Direct3D 9 (Deferred)",
	kR2Tokens,
	&r2_probe_available,
	&r2_probe_token,
	&r2_get_factory,
	&r2_connect,
	&r2_register_console,
	&r2_disconnect,
	true,
};
} // namespace

const xray::render::BackendDescriptor& xrRender_R2_GetBackendDescriptor()
{
	return kR2BackendDescriptor;
}

//#pragma comment(lib,"xrEngine.lib")

//BOOL APIENTRY DllMain( HANDLE hModule,
BOOL DllMainXrRenderR2(HANDLE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		{
			xray::render::BackendInterfaces ifaces{};
			r2_connect(ifaces);
			xray::render::LockRendererFactory(ifaces.factory, xray::render::BackendId::R2);
			::Render = ifaces.render;
			::RenderFactory = ifaces.factory;
			::DU = ifaces.du;
			UIRender = ifaces.ui_render;
			DRender = ifaces.debug_render;
			r2_register_console();
		}
		break ;
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
	case DLL_PROCESS_DETACH:
		r2_disconnect();
		break;
	}
	return TRUE;
}

bool /*_declspec(dllexport)*/ SupportsBaseR2Rendering()
{
	return xrRender_test_hw() ? true : false;
}

bool /*_declspec(dllexport)*/ SupportsAdvancedRendering()
{
	// Save DPI awareness context — Direct3DCreate9() can change the thread's
	// DPI context, which later causes SetWindowPos to use the wrong scale on
	// secondary monitors with different DPI.
	typedef HANDLE(WINAPI* pfnSetThreadDpiAwarenessContext)(HANDLE);
	pfnSetThreadDpiAwarenessContext fnSetCtx = NULL;
	HANDLE prevDpiContext = NULL;
	HMODULE user32 = GetModuleHandleA("user32.dll");
	if (user32)
	{
		fnSetCtx = (pfnSetThreadDpiAwarenessContext)GetProcAddress(user32, "SetThreadDpiAwarenessContext");
		if (fnSetCtx)
			prevDpiContext = fnSetCtx(/*DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2*/ (HANDLE)-4);
	}

	D3DCAPS9 caps{};
	CHW _HW;
	_HW.CreateD3D();
	HRESULT hr = E_FAIL;
	if (_HW.pD3D)
		hr = _HW.pD3D->GetDeviceCaps(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, &caps);
	_HW.DestroyD3D();

	// Restore DPI awareness context
	if (fnSetCtx && prevDpiContext)
		fnSetCtx(prevDpiContext);

	if (FAILED(hr))
		return false;

	u16 ps_ver_major = u16(u32(u32(caps.PixelShaderVersion) & u32(0xf << 8ul)) >> 8);
	u16 mrt_count = u16(caps.NumSimultaneousRTs);
	u16 ps_instructions = u16(caps.PS20Caps.NumInstructionSlots);

	if (ps_ver_major < 3 || mrt_count < 3 || ps_instructions < 256)
		return false;
	else
		return true;
}
