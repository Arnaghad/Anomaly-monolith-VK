#include "stdafx.h"
#include "../Include/xrRender/RendererBackend.h"

extern const xray::render::BackendDescriptor& xrRender_R4_GetBackendDescriptor();
extern const xray::render::BackendDescriptor& xrRender_R5_GetBackendDescriptor();

namespace xray::render
{
const BackendDescriptor* const* GetCompiledRendererBackends(std::size_t& out_count)
{
    static const BackendDescriptor* const kBackends[] = {
        &xrRender_R4_GetBackendDescriptor(),
        &xrRender_R5_GetBackendDescriptor(),
    };
    out_count = 2;
    return kBackends;
}
} // namespace xray::render
