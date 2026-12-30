// xrRender_R1.cpp : Defines the entry point for the DLL application.
//

#include "stdafx.h"
#include "../../Include/xrRender/RendererBackend.h"
#include "../xrRender/dxRenderFactory.h"
#include "../xrRender/dxUIRender.h"
#include "../xrRender/dxDebugRender.h"

namespace
{
const char* const kR1Tokens[] = {"renderer_r1", nullptr};

IRenderFactory* r1_get_factory()
{
	return &RenderFactoryImpl;
}

bool r1_connect(xray::render::BackendInterfaces& out)
{
	out.render = &RImplementation;
	out.factory = &RenderFactoryImpl;
	out.du = &DUImpl;
	out.ui_render = &UIRenderImpl;
	out.debug_render = &DebugRenderImpl;
	out.visual_ops = nullptr;
	return true;
}

void r1_register_console()
{
	xrRender_initconsole();
}

void r1_disconnect()
{
}

const xray::render::BackendDescriptor kR1BackendDescriptor = {
	xray::render::BackendId::R1,
	"xrRender_R1",
	"Direct3D 9 (Static)",
	kR1Tokens,
	nullptr,
	nullptr,
	&r1_get_factory,
	&r1_connect,
	&r1_register_console,
	&r1_disconnect,
	true,
};
} // namespace

const xray::render::BackendDescriptor& xrRender_R1_GetBackendDescriptor()
{
	return kR1BackendDescriptor;
}

//#pragma comment(lib,"xrEngine.lib")

//BOOL APIENTRY DllMain( HANDLE hModule, 
BOOL DllMainXrRenderR1(HANDLE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		{
			xray::render::BackendInterfaces ifaces{};
			r1_connect(ifaces);
			xray::render::LockRendererFactory(ifaces.factory, xray::render::BackendId::R1);
			::Render = ifaces.render;
			::RenderFactory = ifaces.factory;
			::DU = ifaces.du;
			UIRender = ifaces.ui_render;
			DRender = ifaces.debug_render;
			r1_register_console();
		}
		break;
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
	case DLL_PROCESS_DETACH:
		r1_disconnect();
		break;
	}
	return TRUE;
}
