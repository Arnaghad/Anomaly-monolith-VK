#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_creation.h"
#include "vulkan/vulkan_diagnostics.h"

#include <algorithm>

namespace xray::render::vulkan
{

namespace
{
VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) noexcept
{
    VkDeviceSize const a = alignment > 0 ? alignment : 1;
    return (value + a - 1) & ~(a - 1);
}
} // namespace

VkDeviceSize vulkan_backend::device_slab_size() const noexcept
{
    bool const tight_vram = m_is_discrete_gpu && m_device_local_memory_bytes > 0
        && m_device_local_memory_bytes <= 6ull * 1024ull * 1024ull * 1024ull;
    if (tight_vram)
        return 64ull * 1024ull * 1024ull;
    return m_is_discrete_gpu ? (128ull * 1024ull * 1024ull) : (32ull * 1024ull * 1024ull);
}

VkDeviceSize vulkan_backend::host_slab_size() const noexcept
{
    return m_is_discrete_gpu ? (32ull * 1024ull * 1024ull) : (16ull * 1024ull * 1024ull);
}

VkDeviceSize vulkan_backend::dedicated_alloc_threshold() const noexcept
{
    bool const tight_vram = m_is_discrete_gpu && m_device_local_memory_bytes > 0
        && m_device_local_memory_bytes <= 6ull * 1024ull * 1024ull * 1024ull;
    if (tight_vram)
        return 16ull * 1024ull * 1024ull;
    return m_is_discrete_gpu ? (32ull * 1024ull * 1024ull) : (16ull * 1024ull * 1024ull);
}

VkDeviceSize vulkan_backend::frame_staging_slab_size() const noexcept
{
    return m_is_discrete_gpu ? (32ull * 1024ull * 1024ull) : (16ull * 1024ull * 1024ull);
}

VkResult vulkan_backend::allocate_memory(VkMemoryAllocateInfo const& info, VkDeviceMemory& memory)
{
    VkDeviceMemory candidate = VK_NULL_HANDLE;
    auto result = create_handle(candidate, vkAllocateMemory, m_device, &info, allocation_callbacks());
    if (result != VK_SUCCESS)
        return result;
    ++m_memory_statistics.allocations;
    ++m_memory_statistics.live_allocations;
    m_memory_statistics.live_bytes += info.allocationSize;
    m_memory_statistics.peak_bytes = std::max(m_memory_statistics.peak_bytes, m_memory_statistics.live_bytes);
    try
    {
        m_memory_allocations.emplace(candidate, info.allocationSize);
    }
    catch (...)
    {
        vkFreeMemory(m_device, candidate, allocation_callbacks());
        ++m_memory_statistics.frees;
        --m_memory_statistics.live_allocations;
        m_memory_statistics.live_bytes -= info.allocationSize;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    memory = candidate;
    return VK_SUCCESS;
}

void vulkan_backend::free_memory(VkDeviceMemory memory) noexcept
{
    if (!memory)
        return;
    auto found = m_memory_allocations.find(memory);
    if (found == m_memory_allocations.end())
    {
        diagnostic("error", "Untracked Vulkan device-memory release");
    }
    else
    {
        m_memory_statistics.live_bytes -= found->second;
        --m_memory_statistics.live_allocations;
        ++m_memory_statistics.frees;
        m_memory_allocations.erase(found);
    }
    vkFreeMemory(m_device, memory, allocation_callbacks());
}

VkResult vulkan_backend::allocate_submemory(
    VkMemoryRequirements const& req, uint32_t memory_type, bool is_image, bool host_visible,
    VkDeviceMemory& out_memory, VkDeviceSize& out_offset, VkDeviceSize& out_size, u32& out_slab, void*& out_mapped)
{
    out_memory = VK_NULL_HANDLE;
    out_offset = 0;
    out_size = req.size;
    out_slab = UINT32_MAX;
    out_mapped = nullptr;

    VkDeviceSize const slab_capacity = host_visible ? host_slab_size() : device_slab_size();
    VkDeviceSize const align = std::max<VkDeviceSize>(req.alignment, 16);

    if (req.size >= dedicated_alloc_threshold() || req.size > slab_capacity / 2)
    {
        VkMemoryAllocateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        info.allocationSize = req.size;
        info.memoryTypeIndex = memory_type;
        VkResult const r = allocate_memory(info, out_memory);
        if (r != VK_SUCCESS)
            return r;
        if (host_visible)
        {
            VkResult const mr = vkMapMemory(m_device, out_memory, 0, VK_WHOLE_SIZE, 0, &out_mapped);
            if (mr != VK_SUCCESS)
            {
                free_memory(out_memory);
                out_memory = VK_NULL_HANDLE;
                return mr;
            }
        }
        ++m_memory_statistics.suballocations;
        ++m_memory_statistics.live_suballocations;
        return VK_SUCCESS;
    }

    auto try_take_from_slab = [&](u32 slab_idx) -> bool
    {
        auto& slab = m_memory_slabs[slab_idx];
        if (slab.memory == VK_NULL_HANDLE || slab.memory_type != memory_type
            || slab.is_image != is_image || slab.host_visible != host_visible)
            return false;
        for (size_t i = 0; i < slab.free_ranges.size(); ++i)
        {
            auto const range = slab.free_ranges[i];
            VkDeviceSize const aligned_off = align_up(range.offset, align);
            VkDeviceSize const end = aligned_off + req.size;
            if (end <= range.offset + range.size)
            {
                VkDeviceSize const head = aligned_off - range.offset;
                VkDeviceSize const tail = (range.offset + range.size) - end;
                if (head > 0 && tail > 0)
                {
                    slab.free_ranges[i] = {range.offset, head};
                    slab.free_ranges.insert(slab.free_ranges.begin() + static_cast<ptrdiff_t>(i + 1), {end, tail});
                }
                else if (head > 0)
                {
                    slab.free_ranges[i] = {range.offset, head};
                }
                else if (tail > 0)
                {
                    slab.free_ranges[i] = {end, tail};
                }
                else
                {
                    slab.free_ranges.erase(slab.free_ranges.begin() + static_cast<ptrdiff_t>(i));
                }
                ++slab.live_count;
                out_memory = slab.memory;
                out_offset = aligned_off;
                out_size = req.size;
                out_slab = slab_idx;
                out_mapped = slab.mapped ? (static_cast<u8*>(slab.mapped) + aligned_off) : nullptr;
                ++m_memory_statistics.suballocations;
                ++m_memory_statistics.live_suballocations;
                return true;
            }
        }
        return false;
    };

    for (u32 i = 0; i < static_cast<u32>(m_memory_slabs.size()); ++i)
    {
        if (try_take_from_slab(i))
            return VK_SUCCESS;
    }

    // Create a new slab (reuse an empty slot in m_memory_slabs if one was previously released).
    u32 new_idx = UINT32_MAX;
    for (u32 i = 0; i < static_cast<u32>(m_memory_slabs.size()); ++i)
    {
        if (m_memory_slabs[i].memory == VK_NULL_HANDLE)
        {
            new_idx = i;
            break;
        }
    }
    VkMemoryAllocateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    info.allocationSize = slab_capacity;
    info.memoryTypeIndex = memory_type;
    VkDeviceMemory slab_mem = VK_NULL_HANDLE;
    VkResult const ar = allocate_memory(info, slab_mem);
    if (ar != VK_SUCCESS)
    {
        // Fallback to exact-size dedicated allocation if VRAM is tight.
        info.allocationSize = req.size;
        VkResult const dr = allocate_memory(info, out_memory);
        if (dr != VK_SUCCESS)
            return dr;
        if (host_visible)
        {
            VkResult const mr = vkMapMemory(m_device, out_memory, 0, VK_WHOLE_SIZE, 0, &out_mapped);
            if (mr != VK_SUCCESS)
            {
                free_memory(out_memory);
                out_memory = VK_NULL_HANDLE;
                return mr;
            }
        }
        ++m_memory_statistics.suballocations;
        ++m_memory_statistics.live_suballocations;
        return VK_SUCCESS;
    }

    void* mapped = nullptr;
    if (host_visible)
    {
        VkResult const mr = vkMapMemory(m_device, slab_mem, 0, VK_WHOLE_SIZE, 0, &mapped);
        if (mr != VK_SUCCESS)
        {
            free_memory(slab_mem);
            return mr;
        }
    }

    memory_slab slab;
    slab.memory = slab_mem;
    slab.size = slab_capacity;
    slab.memory_type = memory_type;
    slab.is_image = is_image;
    slab.host_visible = host_visible;
    slab.mapped = mapped;
    slab.live_count = 0;
    slab.free_ranges.push_back({0, slab_capacity});

    if (new_idx == UINT32_MAX)
    {
        new_idx = static_cast<u32>(m_memory_slabs.size());
        m_memory_slabs.push_back(std::move(slab));
    }
    else
    {
        m_memory_slabs[new_idx] = std::move(slab);
    }

    if (!try_take_from_slab(new_idx))
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    return VK_SUCCESS;
}

void vulkan_backend::free_submemory(VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, u32 slab_idx, void* mapped) noexcept
{
    if (!memory)
        return;
    if (m_memory_statistics.live_suballocations > 0)
        --m_memory_statistics.live_suballocations;

    if (slab_idx == UINT32_MAX)
    {
        if (mapped)
            vkUnmapMemory(m_device, memory);
        free_memory(memory);
        return;
    }

    if (slab_idx >= m_memory_slabs.size() || m_memory_slabs[slab_idx].memory != memory)
    {
        diagnostic("error", "Invalid Vulkan slab sub-allocation release");
        return;
    }

    auto& slab = m_memory_slabs[slab_idx];
    if (slab.live_count > 0)
        --slab.live_count;

    // Insert [offset, offset + size) into sorted free_ranges and coalesce neighbors.
    auto it = std::lower_bound(slab.free_ranges.begin(), slab.free_ranges.end(), offset,
        [](memory_slab::free_range const& r, VkDeviceSize off) { return r.offset < off; });
    it = slab.free_ranges.insert(it, {offset, size});
    if (it != slab.free_ranges.begin())
    {
        auto prev = std::prev(it);
        if (prev->offset + prev->size == it->offset)
        {
            prev->size += it->size;
            it = slab.free_ranges.erase(it);
            it = prev;
        }
    }
    auto next = std::next(it);
    if (next != slab.free_ranges.end() && it->offset + it->size == next->offset)
    {
        it->size += next->size;
        slab.free_ranges.erase(next);
    }

    // Release completely empty slab if another slab exists for the same bucket (keep 1 warm slab).
    if (slab.live_count == 0)
    {
        bool has_peer = false;
        for (u32 i = 0; i < static_cast<u32>(m_memory_slabs.size()); ++i)
        {
            if (i != slab_idx && m_memory_slabs[i].memory != VK_NULL_HANDLE
                && m_memory_slabs[i].memory_type == slab.memory_type
                && m_memory_slabs[i].is_image == slab.is_image
                && m_memory_slabs[i].host_visible == slab.host_visible)
            {
                has_peer = true;
                break;
            }
        }
        if (has_peer)
        {
            if (slab.mapped)
                vkUnmapMemory(m_device, slab.memory);
            free_memory(slab.memory);
            slab = {};
        }
    }
}

void vulkan_backend::release_empty_slabs() noexcept
{
    for (auto& slab : m_memory_slabs)
    {
        if (slab.memory == VK_NULL_HANDLE || slab.live_count != 0)
            continue;
        if (slab.mapped)
            vkUnmapMemory(m_device, slab.memory);
        free_memory(slab.memory);
        slab = {};
    }
}

VkResult vulkan_backend::allocate_device_submemory(
    VkMemoryRequirements const& req, bool is_image, bool allow_system_fallback,
    VkDeviceMemory& out_memory, VkDeviceSize& out_offset, VkDeviceSize& out_size, u32& out_slab, void*& out_mapped)
{
    uint32_t const dev_type = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkResult r = allocate_submemory(req, dev_type, is_image, false, out_memory, out_offset, out_size, out_slab, out_mapped);
    if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY)
    {
        collect_retired(false);
        release_empty_slabs();
        VkMemoryAllocateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        info.allocationSize = req.size;
        info.memoryTypeIndex = dev_type;
        r = allocate_memory(info, out_memory);
        if (r == VK_SUCCESS)
        {
            out_offset = 0;
            out_size = req.size;
            out_slab = UINT32_MAX;
            out_mapped = nullptr;
            ++m_memory_statistics.suballocations;
            ++m_memory_statistics.live_suballocations;
        }
    }
    if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY && allow_system_fallback)
    {
        uint32_t fallback_type = UINT32_MAX;
        for (uint32_t i = 0; i < m_memory_properties.memoryTypeCount; ++i)
        {
            if (!(req.memoryTypeBits & (1u << i)) || i == dev_type)
                continue;
            fallback_type = i;
            if (!(m_memory_properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                break;
        }
        if (fallback_type != UINT32_MAX)
        {
            VkMemoryAllocateInfo info = {};
            info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            info.allocationSize = req.size;
            info.memoryTypeIndex = fallback_type;
            r = allocate_memory(info, out_memory);
            if (r == VK_SUCCESS)
            {
                out_offset = 0;
                out_size = req.size;
                out_slab = UINT32_MAX;
                out_mapped = nullptr;
                ++m_memory_statistics.suballocations;
                ++m_memory_statistics.live_suballocations;
                if (!m_logged_system_ram_fallback)
                {
                    m_logged_system_ram_fallback = true;
                    diagnostic("warning", "DEVICE_LOCAL VRAM exhausted; spilling resource allocation (%llu KiB) to system RAM",
                        static_cast<unsigned long long>(req.size / 1024ull));
                }
            }
        }
    }
    return r;
}

void vulkan_backend::cleanup_memory_slabs() noexcept
{
    for (auto& slab : m_memory_slabs)
    {
        if (slab.memory == VK_NULL_HANDLE)
            continue;
        if (slab.mapped)
            vkUnmapMemory(m_device, slab.memory);
        free_memory(slab.memory);
        slab = {};
    }
    m_memory_slabs.clear();
}

void vulkan_backend::warm_streaming_pools() noexcept
{
    if (!m_initialized || !m_frames || m_recording)
        return;
    try
    {
        VkDeviceSize const staging_cap = frame_staging_slab_size();
        for (u32 s = 0; s < MAX_FRAMES_IN_FLIGHT; ++s)
        {
            auto& mat = m_frames->materials[s];
            if (!mat.staging_chunks.empty())
                continue;
            uniform_chunk chunk;
            chunk.resource = allocate_host_buffer(staging_cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, chunk.coherent);
            if (auto* p = static_cast<unsigned char*>(chunk.resource.mapped))
            {
                for (VkDeviceSize off = 0; off < staging_cap; off += 4096u)
                    p[off] = 0;
            }
            try
            {
                mat.staging_chunks.push_back(chunk);
            }
            catch (...)
            {
                free_buffer(chunk.resource);
                throw;
            }
        }

        bool const tight_vram = m_is_discrete_gpu && m_device_local_memory_bytes > 0
            && m_device_local_memory_bytes <= 6ull * 1024ull * 1024ull * 1024ull;
        if (m_is_discrete_gpu && !tight_vram)
        {
            auto warm_device_slab = [&](bool is_image, VkDeviceSize min_free_headroom, VkDeviceSize alloc_cap)
            {
                uint32_t mem_type = UINT32_MAX;
                VkDeviceSize total_free = 0;
                for (auto const& slab : m_memory_slabs)
                {
                    if (slab.memory == VK_NULL_HANDLE || slab.is_image != is_image || slab.host_visible)
                        continue;
                    if (mem_type == UINT32_MAX)
                        mem_type = slab.memory_type;
                    if (slab.memory_type == mem_type)
                    {
                        for (auto const& r : slab.free_ranges)
                            total_free += r.size;
                    }
                }
                if (mem_type == UINT32_MAX || total_free >= min_free_headroom)
                    return;

                VkMemoryAllocateInfo info = {};
                info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                info.allocationSize = alloc_cap;
                info.memoryTypeIndex = mem_type;
                VkDeviceMemory slab_mem = VK_NULL_HANDLE;
                if (allocate_memory(info, slab_mem) == VK_SUCCESS)
                {
                    memory_slab slab;
                    slab.memory = slab_mem;
                    slab.size = alloc_cap;
                    slab.memory_type = mem_type;
                    slab.is_image = is_image;
                    slab.host_visible = false;
                    slab.mapped = nullptr;
                    slab.live_count = 0;
                    slab.free_ranges.push_back({0, alloc_cap});
                    auto empty_it = std::find_if(m_memory_slabs.begin(), m_memory_slabs.end(),
                        [](memory_slab const& ms) { return ms.memory == VK_NULL_HANDLE; });
                    if (empty_it != m_memory_slabs.end())
                        *empty_it = std::move(slab);
                    else
                        m_memory_slabs.push_back(std::move(slab));
                }
            };
            VkDeviceSize const slab_cap = device_slab_size();
            warm_device_slab(true, (slab_cap * 3) / 4, slab_cap);
            warm_device_slab(false, 32ull * 1024ull * 1024ull, 64ull * 1024ull * 1024ull);
        }
    }
    catch (...)
    {
    }
}

void vulkan_backend::free_buffer(vulkan_buffer_entry const& buffer) noexcept
{
    if (buffer.buffer)
        vkDestroyBuffer(m_device, buffer.buffer, allocation_callbacks());
    free_submemory(buffer.memory, buffer.memory_offset, buffer.memory_size, buffer.memory_slab, buffer.mapped);
}

void vulkan_backend::free_texture(vulkan_texture_entry const& texture) noexcept
{
    if (texture.sample_view)
        vkDestroyImageView(m_device, texture.sample_view, allocation_callbacks());
    if (texture.view)
        vkDestroyImageView(m_device, texture.view, allocation_callbacks());
    if (texture.image)
        vkDestroyImage(m_device, texture.image, allocation_callbacks());
    free_submemory(texture.memory, texture.memory_offset, texture.memory_size, texture.memory_slab, nullptr);
}

} // namespace xray::render::vulkan
