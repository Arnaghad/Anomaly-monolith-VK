// xrAPI.cpp : Defines the entry point for the DLL application.
//

#include "stdafx.h"
#include "../../xrCore/xrCore.h"
#include "../../Include/xrAPI/xrAPI.h"
#include "../../Include/xrRender/RendererBackend.h"

XRAPI_API IRender_interface* Render = NULL;
XRAPI_API IRenderFactory* RenderFactory = NULL;
XRAPI_API CDUInterface* DU = NULL;
XRAPI_API xr_token* vid_mode_token = NULL;
XRAPI_API IUIRender* UIRender = NULL;
#ifndef	_EDITOR
//XRAPI_API CSound_manager_interface*	Sound = NULL;
XRAPI_API CGameMtlLibrary* PGMLib = NULL;
#endif
XRAPI_API IDebugRender*	DRender = NULL;

namespace
{
IRenderFactory* s_locked_factory = nullptr;
xray::render::BackendId s_active_backend_id = xray::render::BackendId::None;
} // namespace

namespace xray::render
{

void LockRendererFactory(IRenderFactory* factory, BackendId id)
{
    R_ASSERT(!s_locked_factory || s_locked_factory == factory);
    s_locked_factory = factory;
    s_active_backend_id = id;
    ::RenderFactory = factory;
}

void ResetRendererBackendLock()
{
    s_locked_factory = nullptr;
    s_active_backend_id = BackendId::None;
}

BackendId GetActiveRendererBackendId()
{
    return s_active_backend_id;
}

IRenderFactory* GetLockedRendererFactory()
{
    return s_locked_factory;
}

} // namespace xray::render

IRenderFactory* xrRender_DefaultFactory()
{
    return s_locked_factory;
}
