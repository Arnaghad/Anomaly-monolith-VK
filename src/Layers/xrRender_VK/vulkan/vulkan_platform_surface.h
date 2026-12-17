#pragma once

#include "pal/platform_surface.h"
#include "rhi/rhi_base.h"

#include <vulkan/vulkan.h>

#include <vector>

struct SDL_Window;

namespace xray::render::vulkan::surface_adapter
{

XRAY_RENDER_VK_API void register_sdl_window(pal::native_surface_handle const& surface, SDL_Window* sdl_window);
XRAY_RENDER_VK_API void unregister_sdl_window(pal::native_surface_handle const& surface);
XRAY_RENDER_VK_API SDL_Window* lookup_sdl_window(pal::native_surface_handle const& surface);

XRAY_RENDER_VK_API std::vector<char const*> required_instance_extensions();
XRAY_RENDER_VK_API bool create_surface(
    VkInstance instance,
    pal::native_surface_handle const& surface,
    VkAllocationCallbacks const* allocator,
    VkSurfaceKHR* out_surface,
    bool* out_used_sdl = nullptr
);

XRAY_RENDER_VK_API bool query_surface_extent(pal::native_surface_handle const& surface, u32& out_width, u32& out_height);
XRAY_RENDER_VK_API void set_surface_extent(pal::native_surface_handle const& surface, u32 width, u32 height);
XRAY_RENDER_VK_API bool is_surface_alive(pal::native_surface_handle const& surface);
XRAY_RENDER_VK_API bool is_surface_minimized(pal::native_surface_handle const& surface);

XRAY_RENDER_VK_API bool set_surface_property(pal::native_surface_handle const& surface, char const* key, u64 value);
XRAY_RENDER_VK_API u64 get_surface_property(pal::native_surface_handle const& surface, char const* key);
XRAY_RENDER_VK_API bool set_surface_handle_property(pal::native_surface_handle const& surface, char const* key, pal::native_surface_handle const& value);
XRAY_RENDER_VK_API pal::native_surface_handle get_surface_handle_property(pal::native_surface_handle const& surface, char const* key);
XRAY_RENDER_VK_API void remove_surface_property(pal::native_surface_handle const& surface, char const* key);
XRAY_RENDER_VK_API void clear_surface_properties(pal::native_surface_handle const& surface);
XRAY_RENDER_VK_API void publish_offscreen_frame(pal::native_surface_handle const& surface, void const* bgra_pixels, u32 width, u32 height);

} // namespace xray::render::vulkan::surface_adapter

extern "C"
{
XRAY_RENDER_VK_API void xray_vulkan_offscreen_set_extent(std::uint64_t handle, std::uint32_t width, std::uint32_t height);
XRAY_RENDER_VK_API int xray_vulkan_offscreen_poll_frame(std::uint64_t handle, std::uint64_t* in_out_serial, std::uint32_t* out_width, std::uint32_t* out_height, std::uint8_t* out_bgra, std::uint32_t capacity_bytes);
XRAY_RENDER_VK_API void xray_vulkan_offscreen_release(std::uint64_t handle);
}
