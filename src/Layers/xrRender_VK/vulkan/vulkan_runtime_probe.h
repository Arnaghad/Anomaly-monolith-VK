#pragma once

#include "pal/platform.h"
#include "pal/platform_surface.h"
#include "rhi/rhi_base.h"

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <string>

namespace xray::render::vulkan
{

struct vulkan_selection_dispatch
{
    PFN_vkEnumeratePhysicalDevices enumerate_physical_devices = nullptr;
    PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
    PFN_vkGetPhysicalDeviceFeatures2 get_physical_device_features2 = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties enumerate_device_extension_properties = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties get_physical_device_queue_family_properties = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR get_physical_device_surface_support = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR get_physical_device_surface_formats = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR get_physical_device_surface_present_modes = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR get_physical_device_surface_capabilities = nullptr;
};

struct physical_device_candidate
{
    VkPhysicalDevice device = VK_NULL_HANDLE;
    uint32_t graphics_queue_family = UINT32_MAX;
    uint32_t present_queue_family = UINT32_MAX;
    VkPhysicalDeviceProperties properties = {};
    std::string failure_reason;
};

bool load_selection_dispatch(
    PFN_vkGetInstanceProcAddr gipa,
    VkInstance instance,
    bool is_offscreen,
    vulkan_selection_dispatch& out,
    std::string& out_error);

bool select_eligible_physical_device(
    vulkan_selection_dispatch const& vk,
    VkInstance instance,
    VkSurfaceKHR surface,
    bool is_offscreen,
    bool surface_maintenance_enabled,
    physical_device_candidate& out);

XRAY_RENDER_VK_API bool acquire_vulkan_loader(std::string& out_reason);
XRAY_RENDER_VK_API void release_vulkan_loader() noexcept;
XRAY_RENDER_VK_API bool probe_vulkan_availability(pal::native_surface_handle surface, std::string& out_reason);

} // namespace xray::render::vulkan
