// xrRender_R2.cpp : Defines the entry point for the DLL application.
//
#include "stdafx.h"
#include "../../Include/xrRender/RendererBackend.h"
#include "../xrRender/dxRenderFactory.h"
#include "../xrRender/dxUIRender.h"
#include "../xrRender/dxDebugRender.h"

extern "C" {
bool /*_declspec(dllexport)*/ SupportsDX10Rendering();
};

namespace
{
const char* const kR3Tokens[] = {"renderer_r3", nullptr};

bool r3_probe_available()
{
	SetErrorMode(SEM_FAILCRITICALERRORS);
	const bool ok = SupportsDX10Rendering();
	SetErrorMode(0);
	return ok;
}

IRenderFactory* r3_get_factory()
{
	return &RenderFactoryImpl;
}

bool r3_connect(xray::render::BackendInterfaces& out)
{
	out.render = &RImplementation;
	out.factory = &RenderFactoryImpl;
	out.du = &DUImpl;
	out.ui_render = &UIRenderImpl;
	out.debug_render = &DebugRenderImpl;
	out.visual_ops = nullptr;
	return true;
}

void r3_register_console()
{
	xrRender_initconsole();
}

void r3_disconnect()
{
}

const xray::render::BackendDescriptor kR3BackendDescriptor = {
	xray::render::BackendId::R3,
	"xrRender_R3",
	"Direct3D 10",
	kR3Tokens,
	&r3_probe_available,
	nullptr,
	&r3_get_factory,
	&r3_connect,
	&r3_register_console,
	&r3_disconnect,
	false,
};
} // namespace

const xray::render::BackendDescriptor& xrRender_R3_GetBackendDescriptor()
{
	return kR3BackendDescriptor;
}

//#pragma comment(lib,"xrEngine.lib")

//BOOL APIENTRY DllMain( HANDLE hModule,
BOOL DllMainXrRenderR3(HANDLE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		{
			xray::render::BackendInterfaces ifaces{};
			r3_connect(ifaces);
			xray::render::LockRendererFactory(ifaces.factory, xray::render::BackendId::R3);
			::Render = ifaces.render;
			::RenderFactory = ifaces.factory;
			::DU = ifaces.du;
			UIRender = ifaces.ui_render;
			DRender = ifaces.debug_render;
			r3_register_console();
		}
		break ;
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
	case DLL_PROCESS_DETACH:
		r3_disconnect();
		break;
	}
	return TRUE;
}

bool /*_declspec(dllexport)*/ SupportsDX10Rendering()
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
