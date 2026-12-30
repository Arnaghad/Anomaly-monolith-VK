#pragma once

#include <cstddef>

#include "../xrAPI/xrAPI.h"
#include "../../xrCore/pal/platform_surface.h"

namespace xray::render::common
{
struct VisualBackendOps;
}

namespace xray::render
{

enum class BackendId : unsigned int
{
    None = 0,
    R1 = 1,
    R2 = 2,
    R3 = 3,
    R4 = 4,
    R5 = 5,
};

struct BackendInterfaces
{
    IRender_interface* render = nullptr;
    IRenderFactory* factory = nullptr;
    CDUInterface* du = nullptr;
    IUIRender* ui_render = nullptr;
    IDebugRender* debug_render = nullptr;
    const xray::render::common::VisualBackendOps* visual_ops = nullptr;
};

struct BackendDescriptor
{
    BackendId id = BackendId::None;
    const char* name = "";
    const char* api_label = "";
    const char* const* tokens = nullptr;
    bool (*probe_available)() = nullptr;
    bool (*probe_token)(const char* token) = nullptr;
    IRenderFactory* (*get_factory)() = nullptr;
    bool (*connect)(BackendInterfaces& out) = nullptr;
    void (*register_console)() = nullptr;
    void (*disconnect)() = nullptr;
    bool gif_bgra_layout = false;
    bool (*probe_available_ex)(const xray::pal::native_surface_handle& surface,
                               char* out_reason,
                               std::size_t out_reason_cap) = nullptr;
};

const BackendDescriptor* const* GetCompiledRendererBackends(std::size_t& out_count);

void LockRendererFactory(IRenderFactory* factory, BackendId id);
void ResetRendererBackendLock();
BackendId GetActiveRendererBackendId();
IRenderFactory* GetLockedRendererFactory();

} // namespace xray::render

extern IRenderFactory* xrRender_DefaultFactory();
