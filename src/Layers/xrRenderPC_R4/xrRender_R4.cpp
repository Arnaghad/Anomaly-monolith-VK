// xrRender_R2.cpp : Defines the entry point for the DLL application.
//
#include "stdafx.h"
#include "../../Include/xrRender/RendererBackend.h"
#include "r4_backend_ops.h"
#include "../xrRender/dxRenderFactory.h"
#include "../xrRender/dxUIRender.h"
#include "../xrRender/dxDebugRender.h"

extern "C" {
bool /*_declspec(dllexport)*/ SupportsDX11Rendering();
};

namespace
{
const char* const kR4Tokens[] = {"renderer_r4", nullptr};

bool r4_probe_available()
{
	SetErrorMode(SEM_FAILCRITICALERRORS);
	const bool ok = SupportsDX11Rendering();
	SetErrorMode(0);
	return ok;
}

IRenderFactory* r4_get_factory()
{
	return &RenderFactoryImpl;
}

bool r4_connect(xray::render::BackendInterfaces& out)
{
	out.render = &RImplementation;
	out.factory = &RenderFactoryImpl;
	out.du = &DUImpl;
	out.ui_render = &UIRenderImpl;
	out.debug_render = &DebugRenderImpl;
	out.visual_ops = r4_get_backend_ops();
	xray::render::common::SetVisualBackendOps(out.visual_ops);
	return true;
}

void r4_register_console()
{
	xrRender_initconsole();
}

void r4_disconnect()
{
	xray::render::common::SetVisualBackendOps(nullptr);
}

const xray::render::BackendDescriptor kR4BackendDescriptor = {
	xray::render::BackendId::R4,
	"xrRender_R4",
	"Direct3D 11",
	kR4Tokens,
	&r4_probe_available,
	nullptr,
	&r4_get_factory,
	&r4_connect,
	&r4_register_console,
	&r4_disconnect,
	false,
};
} // namespace

const xray::render::BackendDescriptor& xrRender_R4_GetBackendDescriptor()
{
	return kR4BackendDescriptor;
}

//#pragma comment(lib,"xrEngine.lib")

//BOOL APIENTRY DllMain( HANDLE hModule,
BOOL DllMainXrRenderR4(HANDLE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		{
			xray::render::BackendInterfaces ifaces{};
			r4_connect(ifaces);
			xray::render::LockRendererFactory(ifaces.factory, xray::render::BackendId::R4);
			::Render = ifaces.render;
			::RenderFactory = ifaces.factory;
			::DU = ifaces.du;
			UIRender = ifaces.ui_render;
			DRender = ifaces.debug_render;
			r4_register_console();
		}
		break ;
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
		break;
	case DLL_PROCESS_DETACH:
		r4_disconnect();
		break;
	}
	return TRUE;
}

bool /*_declspec(dllexport)*/ SupportsDX11Rendering()
{
	return xrRender_test_hw() ? true : false;
	/*
	D3DCAPS9					caps;
	CHW							_HW;
	_HW.CreateD3D				();
	_HW.pD3D->GetDeviceCaps		(D3DADAPTER_DEFAULT,D3DDEVTYPE_HAL,&caps);
	_HW.DestroyD3D				();
	u16		ps_ver_major		= u16 ( u32(u32(caps.PixelShaderVersion)&u32(0xf << 8ul))>>8 );

	if (ps_ver_major<3)
		return false;
	else
		return true;
	*/
}
