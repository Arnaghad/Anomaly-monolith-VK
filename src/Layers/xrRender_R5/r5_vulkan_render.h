#pragma once

#include "../../Include/xrRender/RendererBackend.h"

const xray::render::BackendDescriptor& xrRender_R5_GetBackendDescriptor();
void xrRender_R5_Connect();
extern "C" bool SupportsVulkanRendering();
