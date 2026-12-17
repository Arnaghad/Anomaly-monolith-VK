#pragma once

#include "rhi/rhi_enums.h"
#include "rhi/rhi_types.h"
#include "vulkan/handle_pool.h"

#include <vulkan/vulkan.h>

#include <string>
#include <vector>

namespace xray::render::vulkan
{

struct vulkan_buffer_entry
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize memory_offset = 0;
    VkDeviceSize memory_size = 0;
    u32 memory_slab = UINT32_MAX;
    VkDeviceSize size = 0;
    rhi::buffer_type type = rhi::buffer_type::vertex;
    void* mapped = nullptr;
    bool host_coherent = false;
    bool device_local = false;
    bool in_use = false;
    bool has_index_bounds = false;
    u32 max_index_u16 = 0;
    u32 max_index_u32 = 0;
    u64 content_version = 1;
    std::vector<unsigned char> index_data;
};

struct vulkan_texture_entry
{
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize memory_offset = 0;
    VkDeviceSize memory_size = 0;
    u32 memory_slab = UINT32_MAX;
    u32 width = 0;
    u32 height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool in_use = false;
    rhi::texture_desc description;
    VkImageView sample_view = VK_NULL_HANDLE;
    rhi::resource_state state = rhi::resource_state::undefined;
    bool contents_valid = false;
    bool depth_comparison_supported = false;
};

struct vulkan_sampler_entry
{
    VkSampler sampler = VK_NULL_HANDLE;
    rhi::sampler_desc description;
    bool in_use = false;
};

struct vulkan_shader_entry
{
    VkShaderModule module = VK_NULL_HANDLE;
    rhi::shader_stage stage = rhi::shader_stage::vertex;
    std::string entry_point;
    u64 descriptor_mask = 0;
    bool in_use = false;
};

} // namespace xray::render::vulkan
