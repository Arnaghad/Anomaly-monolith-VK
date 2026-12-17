#include "vulkan/vulkan_memory.h"
#include "vulkan/aligned_allocation.h"
#include "vulkan/vulkan_performance.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>

namespace xray::render::vulkan
{

namespace
{

std::mutex s_host_memory_mutex;
host_memory_statistics s_host_memory;

void record_host_memory(size_t allocated, size_t freed, bool did_allocate, bool did_free)
{
    std::lock_guard<std::mutex> lock(s_host_memory_mutex);
    s_host_memory.live_bytes += allocated;
    s_host_memory.live_bytes -= freed;
    s_host_memory.allocations += did_allocate ? 1u : 0u;
    s_host_memory.frees += did_free ? 1u : 0u;
    s_host_memory.live_allocations += did_allocate ? 1u : 0u;
    s_host_memory.live_allocations -= did_free ? 1u : 0u;
    s_host_memory.peak_bytes = std::max(s_host_memory.peak_bytes, s_host_memory.live_bytes);
}

void* allocate_raw(void*, size_t size)
{
    return std::malloc(size);
}

void free_raw(void*, void* pointer)
{
    std::free(pointer);
}

void* VKAPI_CALL vk_allocation_function(
    void*,
    size_t size,
    size_t alignment,
    VkSystemAllocationScope)
{
    auto* result = allocate_aligned({nullptr, &allocate_raw, &free_raw}, size, alignment);
    if (result)
        record_host_memory(size, 0, true, false);
    return result;
}

void* VKAPI_CALL vk_reallocation_function(
    void*,
    void* pOriginal,
    size_t size,
    size_t alignment,
    VkSystemAllocationScope)
{
    auto previous = pOriginal ? (static_cast<allocation_header*>(pOriginal) - 1)->size : 0;
    auto* result = reallocate_aligned({nullptr, &allocate_raw, &free_raw}, pOriginal, size, alignment);
    bool released = pOriginal && (!size || result);
    if (result || released)
        record_host_memory(result ? size : 0, released ? previous : 0, result != nullptr, released);
    return result;
}

void VKAPI_CALL vk_free_function(
    void*,
    void* pMemory)
{
    if (!pMemory)
        return;
    auto size = (static_cast<allocation_header*>(pMemory) - 1)->size;
    free_aligned({nullptr, &allocate_raw, &free_raw}, pMemory);
    record_host_memory(0, size, false, true);
}

void VKAPI_CALL vk_internal_allocation_notification(
    void*, size_t, VkInternalAllocationType, VkSystemAllocationScope)
{
}

void VKAPI_CALL vk_internal_free_notification(
    void*, size_t, VkInternalAllocationType, VkSystemAllocationScope)
{
}

} // namespace

host_memory_statistics host_memory_usage()
{
    std::lock_guard<std::mutex> lock(s_host_memory_mutex);
    return s_host_memory;
}

VkAllocationCallbacks const* allocation_callbacks()
{
    static VkAllocationCallbacks const s_callbacks = {
        nullptr,
        &vk_allocation_function,
        &vk_reallocation_function,
        &vk_free_function,
        &vk_internal_allocation_notification,
        &vk_internal_free_notification
    };
    return &s_callbacks;
}

} // namespace xray::render::vulkan
