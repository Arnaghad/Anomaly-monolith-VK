#include "stdafx.h"
#include "../Include/xrRender/RendererBackend.h"

extern const xray::render::BackendDescriptor& xrRender_R1_GetBackendDescriptor();

namespace xray::render
{
const BackendDescriptor* const* GetCompiledRendererBackends(std::size_t& out_count)
{
    static const BackendDescriptor* const kBackends[] = {
        &xrRender_R1_GetBackendDescriptor(),
    };
    out_count = 1;
    return kBackends;
}
} // namespace xray::render
