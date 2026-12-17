#pragma once

#include "rhi/rhi_base.h"

#include <cstdint>

namespace xray::render::vulkan
{

struct static_culling_statistics
{
    uint64_t models_tested = 0;
    uint64_t models_culled = 0;
    uint64_t surfaces_tested = 0;
    uint64_t surfaces_culled = 0;
    uint64_t surfaces_hidden = 0;
    uint64_t surfaces_submitted = 0;
};

struct texture_reload_statistics
{
    uint64_t requested = 0;
    uint64_t reloaded = 0;
    uint64_t unchanged = 0;
    uint64_t failed = 0;
    uint64_t cancelled = 0;
    uint64_t pending = 0;
};

struct diagnostics_snapshot
{
    char gpu_name[256] = {};
    char last_error[512] = {};
    uint32_t api_version = 0;
    uint32_t loader_api_version = 0;
    uint32_t instance_api_version = 0;
    uint32_t validation_errors = 0;
    uint32_t validation_warnings = 0;
    uint32_t swapchain_recreations = 0;
    bool validation_enabled = false;
    bool present_fences_enabled = false;
    static_culling_statistics static_culling;
    texture_reload_statistics texture_reload;
};

XRAY_RENDER_VK_API diagnostics_snapshot diagnostics();

void reset_diagnostics();
void diagnostic(char const* level, char const* format, ...);
void record_validation(bool error, char const* message);
void record_device(char const* name, uint32_t api_version, bool present_fences);
void record_instance(uint32_t loader_version, uint32_t instance_version);
void record_validation_enabled(bool enabled);
void record_swapchain_recreation();
void record_static_culling(static_culling_statistics const&);
void record_texture_reload(texture_reload_statistics const&);

} // namespace xray::render::vulkan
