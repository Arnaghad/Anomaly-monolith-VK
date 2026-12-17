#include "vulkan/vk_secondary_recorder.h"
#include "vulkan/vulkan_creation.h"
#include "vulkan/vulkan_memory.h"
#include "pal/os.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <thread>

namespace xray::render::vulkan
{

namespace
{

constexpr VkDeviceSize k_ubo_chunk_size = 2ull * 1024ull * 1024ull;

void vk_chk(VkResult r, char const* op)
{
    if (r != VK_SUCCESS)
        throw std::runtime_error(std::string(op) + " (VkResult=" + std::to_string(r) + ")");
}

u32 find_host_visible_type(VkPhysicalDevice phys, u32 type_bits, bool& coherent)
{
    VkPhysicalDeviceMemoryProperties props = {};
    vkGetPhysicalDeviceMemoryProperties(phys, &props);
    u32 best = UINT32_MAX;
    for (u32 i = 0; i < props.memoryTypeCount; ++i)
    {
        if (!(type_bits & (1u << i)))
            continue;
        auto flags = props.memoryTypes[i].propertyFlags;
        if (!(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            continue;
        best = i;
        if (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
        {
            coherent = true;
            return i;
        }
    }
    if (best == UINT32_MAX)
        throw std::runtime_error("No host-visible memory type for secondary recorder UBO");
    coherent = false;
    return best;
}

} // namespace

vk_secondary_recorder::~vk_secondary_recorder()
{
    shutdown();
}

bool vk_secondary_recorder::initialize(vulkan_backend& backend)
{
    shutdown();

    m_device = backend.vk_device();
    m_physical_device = backend.vk_physical_device();
    m_queue_family = backend.graphics_queue_family();
    m_pipeline_layout = backend.pipeline_layout();
    for (u32 s = 0; s < 3; ++s)
        m_set_layouts[s] = backend.descriptor_set_layout(s);
    m_uniform_alignment = std::max<VkDeviceSize>(backend.uniform_alignment(), 16);

    if (m_device == VK_NULL_HANDLE || m_physical_device == VK_NULL_HANDLE || m_queue_family == UINT32_MAX)
        return false;

    if (!backend.get_texture_vk(backend.fallback_texture_handle(), m_fallback_view, m_fallback_layout))
        return false;
    if (!backend.get_sampler_vk(backend.fallback_sampler_handle(), m_fallback_sampler))
        return false;

    try
    {
        for (size_t b = 0; b < MAX_WORKERS; ++b)
        {
            for (u32 f = 0; f < MAX_FRAMES_IN_FLIGHT; ++f)
            {
                auto& wf = m_workers[b].frames[f];
                VkCommandPoolCreateInfo pool_info = {};
                pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
                pool_info.queueFamilyIndex = m_queue_family;
                vk_chk(create_handle(wf.cmd_pool, vkCreateCommandPool, m_device, &pool_info, allocation_callbacks()),
                    "Create secondary worker command pool");

                VkCommandBufferAllocateInfo alloc_info = {};
                alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                alloc_info.commandPool = wf.cmd_pool;
                alloc_info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
                alloc_info.commandBufferCount = 1;
                vk_chk(vkAllocateCommandBuffers(m_device, &alloc_info, &wf.secondary_cmd),
                    "Allocate secondary command buffer");
            }
        }

        m_stop_workers = false;
        m_workers_busy = 0;
        size_t const hw = std::thread::hardware_concurrency();
        size_t const pool_n = std::min<size_t>(MAX_WORKERS - 1, std::max<size_t>(1u, hw > 1 ? hw - 1 : 1));
        m_pool_threads.reserve(pool_n);
        for (size_t i = 0; i < pool_n; ++i)
            m_pool_threads.emplace_back(&vk_secondary_recorder::worker_thread_main, this, static_cast<u32>(i + 1));

        m_initialized = true;
        return true;
    }
    catch (...)
    {
        shutdown();
        throw;
    }
}

void vk_secondary_recorder::destroy_worker_frame(worker_frame& wf) noexcept
{
    if (m_device == VK_NULL_HANDLE)
        return;

    for (auto pool : wf.desc_pools)
    {
        if (pool != VK_NULL_HANDLE)
            vkDestroyDescriptorPool(m_device, pool, allocation_callbacks());
    }
    wf.desc_pools.clear();
    wf.desc_pool_cursor = 0;

    for (auto& ub : wf.ubo_blocks)
    {
        if (ub.mapped && ub.memory != VK_NULL_HANDLE)
            vkUnmapMemory(m_device, ub.memory);
        if (ub.buffer != VK_NULL_HANDLE)
            vkDestroyBuffer(m_device, ub.buffer, allocation_callbacks());
        if (ub.memory != VK_NULL_HANDLE)
            vkFreeMemory(m_device, ub.memory, allocation_callbacks());
    }
    wf.ubo_blocks.clear();
    wf.ubo_block_cursor = 0;

    if (wf.cmd_pool != VK_NULL_HANDLE)
    {
        vkDestroyCommandPool(m_device, wf.cmd_pool, allocation_callbacks());
        wf.cmd_pool = VK_NULL_HANDLE;
    }
    wf.secondary_cmd = VK_NULL_HANDLE;
}

void vk_secondary_recorder::shutdown() noexcept
{
    if (!m_pool_threads.empty())
    {
        {
            std::lock_guard<std::mutex> lock(m_pool_mutex);
            m_stop_workers = true;
            ++m_dispatch_gen;
        }
        m_pool_cv.notify_all();
        for (auto& t : m_pool_threads)
        {
            if (t.joinable())
                t.join();
        }
        m_pool_threads.clear();
    }
    m_stop_workers = false;
    m_workers_busy = 0;

    if (m_device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(m_device);
        for (auto& worker : m_workers)
        {
            for (auto& wf : worker.frames)
                destroy_worker_frame(wf);
        }
    }
    m_device = VK_NULL_HANDLE;
    m_physical_device = VK_NULL_HANDLE;
    m_pipeline_layout = VK_NULL_HANDLE;
    m_set_layouts = {};
    m_fallback_view = VK_NULL_HANDLE;
    m_fallback_sampler = VK_NULL_HANDLE;
    m_initialized = false;
}

void vk_secondary_recorder::reset_worker_frame(worker_frame& wf, bool reset_cmd_pool)
{
    if (reset_cmd_pool)
        vk_chk(vkResetCommandPool(m_device, wf.cmd_pool, 0), "Reset secondary command pool");
    for (auto pool : wf.desc_pools)
        vk_chk(vkResetDescriptorPool(m_device, pool, 0), "Reset secondary descriptor pool");
    wf.desc_pool_cursor = 0;
    for (auto& fs : wf.free_sets)
        fs.clear();
    for (auto& ub : wf.ubo_blocks)
        ub.cursor = 0;
    wf.ubo_block_cursor = 0;
}

VkDescriptorBufferInfo vk_secondary_recorder::push_uniform(worker_frame& wf, void const* data, size_t size)
{
    VkDeviceSize const effective_size = std::max<VkDeviceSize>(size, m_uniform_alignment);
    VkDeviceSize aligned = ((effective_size + m_uniform_alignment - 1) / m_uniform_alignment) * m_uniform_alignment;
    VkDeviceSize block_capacity = std::max(k_ubo_chunk_size, aligned);

    for (;;)
    {
        if (wf.ubo_block_cursor == wf.ubo_blocks.size())
        {
            uniform_block nb;
            nb.size = block_capacity;
            VkBufferCreateInfo binfo = {};
            binfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            binfo.size = block_capacity;
            binfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
            binfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            vk_chk(create_handle(nb.buffer, vkCreateBuffer, m_device, &binfo, allocation_callbacks()),
                "Create secondary UBO block");

            VkMemoryRequirements req = {};
            vkGetBufferMemoryRequirements(m_device, nb.buffer, &req);
            VkMemoryAllocateInfo ainfo = {};
            ainfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            ainfo.allocationSize = req.size;
            ainfo.memoryTypeIndex = find_host_visible_type(m_physical_device, req.memoryTypeBits, nb.coherent);
            vk_chk(create_handle(nb.memory, vkAllocateMemory, m_device, &ainfo, allocation_callbacks()),
                "Allocate secondary UBO memory");
            vk_chk(vkBindBufferMemory(m_device, nb.buffer, nb.memory, 0), "Bind secondary UBO memory");
            vk_chk(vkMapMemory(m_device, nb.memory, 0, VK_WHOLE_SIZE, 0, &nb.mapped), "Map secondary UBO memory");
            wf.ubo_blocks.push_back(nb);
        }

        auto& block = wf.ubo_blocks[wf.ubo_block_cursor];
        if (block.cursor + aligned <= block.size)
        {
            VkDeviceSize offset = block.cursor;
            if (data && size > 0)
                std::memcpy(static_cast<u8*>(block.mapped) + offset, data, size);
            else
                std::memset(static_cast<u8*>(block.mapped) + offset, 0, effective_size);
            if (!block.coherent)
            {
                VkMappedMemoryRange range = {};
                range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                range.memory = block.memory;
                range.offset = offset;
                range.size = aligned;
                vk_chk(vkFlushMappedMemoryRanges(m_device, 1, &range), "Flush secondary UBO slice");
            }
            block.cursor += aligned;
            return {block.buffer, offset, effective_size};
        }
        ++wf.ubo_block_cursor;
    }
}

void vk_secondary_recorder::allocate_set_batch(
    worker_frame& wf,
    VkDescriptorSetLayout const* layouts,
    u32 count,
    VkDescriptorSet* out_sets)
{
    for (;;)
    {
        bool fresh = (wf.desc_pool_cursor == wf.desc_pools.size());
        if (fresh)
        {
            VkDescriptorPoolSize sizes[3] = {
                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4096},
                {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 16384},
                {VK_DESCRIPTOR_TYPE_SAMPLER, 4096}
            };
            VkDescriptorPoolCreateInfo pinfo = {};
            pinfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pinfo.maxSets = 4096;
            pinfo.poolSizeCount = 3;
            pinfo.pPoolSizes = sizes;
            VkDescriptorPool pool = VK_NULL_HANDLE;
            vk_chk(create_handle(pool, vkCreateDescriptorPool, m_device, &pinfo, allocation_callbacks()),
                "Create secondary descriptor pool");
            wf.desc_pools.push_back(pool);
        }

        VkDescriptorSetAllocateInfo ainfo = {};
        ainfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ainfo.descriptorPool = wf.desc_pools[wf.desc_pool_cursor];
        ainfo.descriptorSetCount = count;
        ainfo.pSetLayouts = layouts;
        VkResult res = vkAllocateDescriptorSets(m_device, &ainfo, out_sets);
        if (res == VK_ERROR_OUT_OF_POOL_MEMORY || res == VK_ERROR_FRAGMENTED_POOL)
        {
            if (fresh)
                throw std::runtime_error("Fresh secondary descriptor pool cannot satisfy allocation");
            ++wf.desc_pool_cursor;
            continue;
        }
        vk_chk(res, "Allocate secondary descriptor sets");
        return;
    }
}

VkDescriptorSet vk_secondary_recorder::allocate_single_set(worker_frame& wf, VkDescriptorSetLayout layout)
{
    VkDescriptorSet set = VK_NULL_HANDLE;
    allocate_set_batch(wf, &layout, 1, &set);
    return set;
}

VkDescriptorSet vk_secondary_recorder::take_pooled_set(worker_frame& wf, u32 set_index)
{
    auto& pool = wf.free_sets[set_index];
    if (pool.empty())
    {
        u32 const chunk = (set_index == 0u) ? 4u : 64u;
        VkDescriptorSetLayout layouts[64];
        VkDescriptorSet allocated[64];
        VkDescriptorSetLayout const layout = m_set_layouts[set_index];
        for (u32 i = 0; i < chunk; ++i)
            layouts[i] = layout;
        allocate_set_batch(wf, layouts, chunk, allocated);
        pool.assign(allocated, allocated + chunk);
    }
    VkDescriptorSet const s = pool.back();
    pool.pop_back();
    return s;
}

void vk_secondary_recorder::prepare_bucket_descriptors(
    worker_frame& wf,
    std::span<secondary_draw_cmd const> cmds,
    bool reset_cmd_pool)
{
    reset_worker_frame(wf, reset_cmd_pool);

    // Pass 1: resolve, allocate, and batch-update all descriptor sets BEFORE any
    // vkCmdBindDescriptorSets call (required by Vulkan when UPDATE_AFTER_BIND is off;
    // NVIDIA drivers snapshot non-UAB descriptor contents at bind time).
    VkDescriptorSet cur_sets[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    void const* cached_s0_ptr = nullptr;
    size_t cached_s0_size = 0;
    std::vector<u8> cached_s0_bytes;
    void const* cached_s2_ptr = nullptr;
    size_t cached_s2_size = 0;
    std::vector<u8> cached_s2_bytes;

    struct set1_state
    {
        std::array<VkImageView, 8> views = {};
        std::array<VkImageLayout, 8> layouts = {};
        VkSampler sampler = VK_NULL_HANDLE;
        VkSampler cmp = VK_NULL_HANDLE;
        bool valid = false;
        bool operator==(set1_state const& rhs) const noexcept
        {
            return valid && rhs.valid && views == rhs.views && layouts == rhs.layouts
                && sampler == rhs.sampler && cmp == rhs.cmp;
        }
    } cached_s1;

    struct s2_cache_entry
    {
        void const* ptr = nullptr;
        size_t size = 0;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    constexpr u32 k_s2_cache_slots = 512u;
    std::array<s2_cache_entry, k_s2_cache_slots> s2_cache = {};
    struct s1_cache_entry
    {
        u64 hash = 0;
        set1_state state;
        VkDescriptorSet set = VK_NULL_HANDLE;
    };
    constexpr u32 k_s1_cache_slots = 1024u;
    std::array<s1_cache_entry, k_s1_cache_slots> s1_cache = {};

    wf.pending_bufs.clear();
    wf.pending_imgs.clear();
    wf.pending_writes.clear();
    wf.flush_writes.clear();
    wf.resolved_sets.resize(cmds.size());

    auto hash_set1 = [](set1_state const& s) noexcept -> u64
    {
        u64 h = 0xcbf29ce484222325ull;
        auto mix = [&](u64 v) noexcept
        {
            h ^= v;
            h *= 0x100000001b3ull;
        };
        for (size_t i = 0; i < 8; ++i)
        {
            mix(reinterpret_cast<uintptr_t>(s.views[i]));
            mix(static_cast<u64>(s.layouts[i]));
        }
        mix(reinterpret_cast<uintptr_t>(s.sampler));
        mix(reinterpret_cast<uintptr_t>(s.cmp));
        return h ? h : 1ull;
    };

    for (size_t di = 0; di < cmds.size(); ++di)
    {
        auto const& draw = cmds[di];
        if (draw.pipeline == VK_NULL_HANDLE)
        {
            wf.resolved_sets[di] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
            continue;
        }

        void const* const s0_data = draw.set0_ptr ? draw.set0_ptr : (draw.set0_ubo.empty() ? nullptr : draw.set0_ubo.data());
        size_t const s0_size = draw.set0_ptr ? draw.set0_size : draw.set0_ubo.size();
        void const* const s2_data = draw.set2_ptr ? draw.set2_ptr : (draw.set2_ubo.empty() ? nullptr : draw.set2_ubo.data());
        size_t const s2_size = draw.set2_ptr ? draw.set2_size : draw.set2_ubo.size();

        bool alloc_set[3] = {false, false, false};

        if (cur_sets[0] == VK_NULL_HANDLE)
        {
            alloc_set[0] = true;
        }
        else if (!(s0_data == cached_s0_ptr && s0_size == cached_s0_size)
            && !(s0_size == cached_s0_bytes.size() && (s0_size == 0 || std::memcmp(s0_data, cached_s0_bytes.data(), s0_size) == 0)))
        {
            alloc_set[0] = true;
        }

        u32 s2_insert_slot = k_s2_cache_slots;
        if (draw.set2_ptr != nullptr && s2_size > 0)
        {
            if (!(s2_data == cached_s2_ptr && s2_size == cached_s2_size && cur_sets[2] != VK_NULL_HANDLE))
            {
                u64 const ph = (reinterpret_cast<uintptr_t>(draw.set2_ptr) >> 4) * 11400714819323198485ull;
                u32 const base_slot = static_cast<u32>(ph >> 55) & (k_s2_cache_slots - 1u);
                VkDescriptorSet found = VK_NULL_HANDLE;
                for (u32 probe = 0; probe < 8u; ++probe)
                {
                    u32 const idx = (base_slot + probe) & (k_s2_cache_slots - 1u);
                    auto const& e = s2_cache[idx];
                    if (e.set == VK_NULL_HANDLE)
                    {
                        s2_insert_slot = idx;
                        break;
                    }
                    if (e.ptr == draw.set2_ptr && e.size == s2_size)
                    {
                        found = e.set;
                        break;
                    }
                }
                if (found != VK_NULL_HANDLE)
                {
                    cur_sets[2] = found;
                    cached_s2_ptr = s2_data;
                    cached_s2_size = s2_size;
                }
                else
                {
                    alloc_set[2] = true;
                }
            }
        }
        else
        {
            bool need_s2 = (cur_sets[2] == VK_NULL_HANDLE);
            if (!need_s2)
            {
                if (s2_data == cached_s2_ptr && s2_size == cached_s2_size)
                    need_s2 = false;
                else if (s2_size == cached_s2_bytes.size() && (s2_size == 0 || std::memcmp(s2_data, cached_s2_bytes.data(), s2_size) == 0))
                    need_s2 = false;
                else
                    need_s2 = true;
            }
            alloc_set[2] = need_s2;
        }

        set1_state cur_s1;
        cur_s1.valid = true;
        for (size_t s = 0; s < 8; ++s)
        {
            cur_s1.views[s] = draw.image_views[s] ? draw.image_views[s] : m_fallback_view;
            cur_s1.layouts[s] = draw.image_views[s] ? draw.image_layouts[s] : m_fallback_layout;
        }
        cur_s1.sampler = draw.sampler ? draw.sampler : m_fallback_sampler;
        cur_s1.cmp = draw.comparison_sampler ? draw.comparison_sampler : m_fallback_sampler;

        u32 s1_insert_slot = k_s1_cache_slots;
        u64 s1_hash = 0;
        if (cur_sets[1] == VK_NULL_HANDLE || !(cur_s1 == cached_s1))
        {
            s1_hash = hash_set1(cur_s1);
            u32 const base_slot = static_cast<u32>(s1_hash ^ (s1_hash >> 17)) & (k_s1_cache_slots - 1u);
            VkDescriptorSet found = VK_NULL_HANDLE;
            for (u32 probe = 0; probe < 8u; ++probe)
            {
                u32 const idx = (base_slot + probe) & (k_s1_cache_slots - 1u);
                auto const& e = s1_cache[idx];
                if (e.set == VK_NULL_HANDLE)
                {
                    s1_insert_slot = idx;
                    break;
                }
                if (e.hash == s1_hash && e.state == cur_s1)
                {
                    found = e.set;
                    break;
                }
            }
            if (found != VK_NULL_HANDLE)
            {
                cur_sets[1] = found;
                cached_s1 = cur_s1;
            }
            else
            {
                alloc_set[1] = true;
            }
        }

        if (alloc_set[0] || alloc_set[1] || alloc_set[2])
        {
            for (u32 s = 0; s < 3; ++s)
            {
                if (alloc_set[s])
                    cur_sets[s] = take_pooled_set(wf, s);
            }

            if (alloc_set[0])
            {
                u32 const buf_idx = static_cast<u32>(wf.pending_bufs.size());
                wf.pending_bufs.push_back(push_uniform(wf, s0_data, s0_size));
                cached_s0_ptr = s0_data;
                cached_s0_size = s0_size;
                cached_s0_bytes.resize(s0_size);
                if (s0_size > 0 && s0_data)
                    std::memcpy(cached_s0_bytes.data(), s0_data, s0_size);

                pending_desc_write pw = {};
                pw.write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                pw.write.dstSet = cur_sets[0];
                pw.write.dstBinding = 0;
                pw.write.descriptorCount = 1;
                pw.write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                pw.info_index = buf_idx;
                pw.is_buffer = true;
                wf.pending_writes.push_back(pw);
            }

            if (alloc_set[2])
            {
                u32 const buf_idx = static_cast<u32>(wf.pending_bufs.size());
                wf.pending_bufs.push_back(push_uniform(wf, s2_data, s2_size));
                cached_s2_ptr = s2_data;
                cached_s2_size = s2_size;
                if (draw.set2_ptr == nullptr)
                {
                    cached_s2_bytes.resize(s2_size);
                    if (s2_size > 0 && s2_data)
                        std::memcpy(cached_s2_bytes.data(), s2_data, s2_size);
                }
                else if (s2_insert_slot < k_s2_cache_slots)
                {
                    s2_cache[s2_insert_slot] = {draw.set2_ptr, s2_size, cur_sets[2]};
                }

                pending_desc_write pw = {};
                pw.write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                pw.write.dstSet = cur_sets[2];
                pw.write.dstBinding = 0;
                pw.write.descriptorCount = 1;
                pw.write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                pw.info_index = buf_idx;
                pw.is_buffer = true;
                wf.pending_writes.push_back(pw);
            }

            if (alloc_set[1])
            {
                cached_s1 = cur_s1;
                if (s1_insert_slot < k_s1_cache_slots)
                    s1_cache[s1_insert_slot] = {s1_hash, cur_s1, cur_sets[1]};
                u32 const img_base = static_cast<u32>(wf.pending_imgs.size());
                for (size_t s = 0; s < 8; ++s)
                    wf.pending_imgs.push_back({VK_NULL_HANDLE, cur_s1.views[s], cur_s1.layouts[s]});
                wf.pending_imgs.push_back({cur_s1.sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
                wf.pending_imgs.push_back({cur_s1.cmp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});

                auto add_img_write = [&](u32 binding, VkDescriptorType type, u32 img_offset)
                {
                    pending_desc_write pw = {};
                    pw.write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    pw.write.dstSet = cur_sets[1];
                    pw.write.dstBinding = binding;
                    pw.write.descriptorCount = 1;
                    pw.write.descriptorType = type;
                    pw.info_index = img_base + img_offset;
                    pw.is_buffer = false;
                    wf.pending_writes.push_back(pw);
                };
                add_img_write(0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 0);
                add_img_write(1, VK_DESCRIPTOR_TYPE_SAMPLER, 8);
                for (u32 i = 0; i < 4; ++i)
                    add_img_write(2 + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 + i);
                add_img_write(6, VK_DESCRIPTOR_TYPE_SAMPLER, 9);
                add_img_write(7, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 5);
                add_img_write(8, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 6);
                add_img_write(9, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 7);
            }
        }

        wf.resolved_sets[di] = {cur_sets[0], cur_sets[1], cur_sets[2]};
    }

    if (!wf.pending_writes.empty())
    {
        wf.flush_writes.resize(wf.pending_writes.size());
        VkDescriptorBufferInfo const* const bufs = wf.pending_bufs.data();
        VkDescriptorImageInfo const* const imgs = wf.pending_imgs.data();
        for (size_t i = 0; i < wf.pending_writes.size(); ++i)
        {
            auto const& pw = wf.pending_writes[i];
            VkWriteDescriptorSet w = pw.write;
            if (pw.is_buffer)
                w.pBufferInfo = &bufs[pw.info_index];
            else
                w.pImageInfo = &imgs[pw.info_index];
            wf.flush_writes[i] = w;
        }
        vkUpdateDescriptorSets(m_device, static_cast<u32>(wf.flush_writes.size()), wf.flush_writes.data(), 0, nullptr);
    }
}

void vk_secondary_recorder::emit_bucket_commands(
    VkRect2D full_scissor,
    worker_frame const& wf,
    std::span<secondary_draw_cmd const> cmds,
    VkCommandBuffer cmd,
    emit_state& state) const
{
    for (size_t di = 0; di < cmds.size(); ++di)
    {
        auto const& draw = cmds[di];
        if (draw.pipeline == VK_NULL_HANDLE)
            continue;

        if (draw.pipeline != state.bound_pipeline)
        {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.pipeline);
            state.bound_pipeline = draw.pipeline;
        }

        if (draw.has_push_constants && (!state.pc_bound || draw.push_constants != state.bound_pc))
        {
            vkCmdPushConstants(cmd, m_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, draw.push_constants.data());
            state.bound_pc = draw.push_constants;
            state.pc_bound = true;
        }

        VkRect2D const scissor = draw.has_scissor ? draw.scissor : full_scissor;
        if (scissor.offset.x != state.bound_scissor.offset.x || scissor.offset.y != state.bound_scissor.offset.y
            || scissor.extent.width != state.bound_scissor.extent.width || scissor.extent.height != state.bound_scissor.extent.height)
        {
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            state.bound_scissor = scissor;
        }

        float const bias_const = draw.depth_bias_enable ? draw.depth_bias_constant : 0.0f;
        float const bias_slope = draw.depth_bias_enable ? draw.depth_bias_slope : 0.0f;
        if (bias_const != state.bound_bias_const || bias_slope != state.bound_bias_slope)
        {
            vkCmdSetDepthBias(cmd, bias_const, 0.0f, bias_slope);
            state.bound_bias_const = bias_const;
            state.bound_bias_slope = bias_slope;
        }

        auto const& want = wf.resolved_sets[di];
        bool bind_set[3] = {
            want[0] != state.bound_sets[0],
            want[1] != state.bound_sets[1],
            want[2] != state.bound_sets[2]
        };
        if (bind_set[0] || bind_set[1] || bind_set[2])
        {
            for (u32 s = 0; s < 3; ++s)
                state.bound_sets[s] = want[s];
            for (u32 start = 0; start < 3;)
            {
                if (!bind_set[start])
                {
                    ++start;
                    continue;
                }
                u32 end = start + 1;
                while (end < 3 && bind_set[end])
                    ++end;
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline_layout,
                    start, end - start, &state.bound_sets[start], 0, nullptr);
                start = end;
            }
        }

        if (draw.vb != VK_NULL_HANDLE && (draw.vb != state.bound_vb || draw.vb_offset != state.bound_vb_offset))
        {
            vkCmdBindVertexBuffers(cmd, 0, 1, &draw.vb, &draw.vb_offset);
            state.bound_vb = draw.vb;
            state.bound_vb_offset = draw.vb_offset;
        }

        if (draw.ib != VK_NULL_HANDLE && draw.index_count > 0)
        {
            if (draw.ib != state.bound_ib || draw.ib_offset != state.bound_ib_offset || draw.index_type != state.bound_index_type)
            {
                vkCmdBindIndexBuffer(cmd, draw.ib, draw.ib_offset, draw.index_type);
                state.bound_ib = draw.ib;
                state.bound_ib_offset = draw.ib_offset;
                state.bound_index_type = draw.index_type;
            }
            vkCmdDrawIndexed(cmd, draw.index_count, 1, draw.first_index, draw.vertex_offset, 0);
        }
        else if (draw.vertex_count > 0)
        {
            vkCmdDraw(cmd, draw.vertex_count, 1, draw.first_vertex, 0);
        }
    }
}

void vk_secondary_recorder::record_single_bucket(
    vulkan_backend const& backend,
    secondary_pass_inheritance const& inheritance,
    worker_frame& wf,
    std::span<secondary_draw_cmd const> cmds)
{
    prepare_bucket_descriptors(wf, cmds, true);

    // Pass 2: record secondary command buffer against fully-updated descriptor sets.
    VkCommandBufferInheritanceRenderingInfo rendering_inh = {};
    rendering_inh.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
    rendering_inh.colorAttachmentCount = static_cast<uint32_t>(inheritance.color_formats.size());
    rendering_inh.pColorAttachmentFormats = inheritance.color_formats.empty() ? nullptr : inheritance.color_formats.data();
    rendering_inh.depthAttachmentFormat = inheritance.depth_format;
    rendering_inh.stencilAttachmentFormat = inheritance.has_stencil ? inheritance.depth_format : VK_FORMAT_UNDEFINED;
    rendering_inh.rasterizationSamples = static_cast<VkSampleCountFlagBits>(std::max(1u, inheritance.samples));

    VkCommandBufferInheritanceInfo inh = {};
    inh.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
    inh.pNext = &rendering_inh;

    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    begin.pInheritanceInfo = &inh;

    VkCommandBuffer cmd = wf.secondary_cmd;
    vk_chk(vkBeginCommandBuffer(cmd, &begin), "Begin secondary command buffer");

    VkViewport viewport = {0.0f, 0.0f, static_cast<float>(inheritance.extent.width), static_cast<float>(inheritance.extent.height), 0.0f, 1.0f};
    VkRect2D full_scissor = {{0, 0}, inheritance.extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &full_scissor);
    vkCmdSetDepthBias(cmd, 0.0f, 0.0f, 0.0f);

    VkDescriptorSet bindless_set = backend.bindless_descriptor_set();
    if (bindless_set != VK_NULL_HANDLE)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline_layout, 3, 1, &bindless_set, 0, nullptr);

    emit_state state;
    state.bound_scissor = full_scissor;
    emit_bucket_commands(full_scissor, wf, cmds, cmd, state);

    vk_chk(vkEndCommandBuffer(cmd), "End secondary command buffer");
}

void vk_secondary_recorder::worker_thread_main(u32 worker_idx)
{
    xray::pal::pin_current_thread_to_performance_cores(true);
    u64 seen_gen = 0;
    for (;;)
    {
        {
            std::unique_lock<std::mutex> lock(m_pool_mutex);
            m_pool_cv.wait(lock, [&] { return m_stop_workers || m_dispatch_gen != seen_gen; });
            if (m_stop_workers)
                return;
            seen_gen = m_dispatch_gen;
        }

        if (m_dispatch.mode == dispatch_mode::buckets || m_dispatch.mode == dispatch_mode::prepare_inline)
        {
            bool const inline_mode = (m_dispatch.mode == dispatch_mode::prepare_inline);
            for (;;)
            {
                size_t const s = m_dispatch.next_slice.fetch_add(1, std::memory_order_relaxed);
                if (s >= m_dispatch.slice_count)
                    break;
                auto const& sl = m_dispatch.slices[s];
                try
                {
                    if (inline_mode)
                    {
                        prepare_bucket_descriptors(m_workers[s].frames[m_dispatch.frame_idx],
                            std::span<secondary_draw_cmd const>(sl.data, sl.count), false);
                    }
                    else
                    {
                        record_single_bucket(*m_dispatch.backend, *m_dispatch.inheritance,
                            m_workers[s].frames[m_dispatch.frame_idx],
                            std::span<secondary_draw_cmd const>(sl.data, sl.count));
                    }
                }
                catch (...)
                {
                    m_dispatch.errors[s] = std::current_exception();
                }
            }
        }
        else
        {
            auto const& fn = *m_dispatch.task_fn;
            size_t const count = m_dispatch.task_count;
            size_t const grain = m_dispatch.task_grain;
            for (;;)
            {
                size_t const start = m_dispatch.next_task.fetch_add(grain, std::memory_order_relaxed);
                if (start >= count)
                    break;
                size_t const end = std::min(start + grain, count);
                try
                {
                    for (size_t i = start; i < end; ++i)
                        fn(i, worker_idx);
                }
                catch (...)
                {
                    std::lock_guard<std::mutex> lk(m_dispatch.task_err_mutex);
                    if (!m_dispatch.task_error)
                        m_dispatch.task_error = std::current_exception();
                }
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_pool_mutex);
            if (--m_workers_busy == 0)
                m_done_cv.notify_one();
        }
    }
}

void vk_secondary_recorder::dispatch_parallel_tasks(
    size_t item_count,
    std::function<void(size_t item_idx, u32 worker_idx)> const& fn,
    size_t grain_size)
{
    if (item_count == 0)
        return;

    std::lock_guard<std::mutex> caller_lock(m_caller_mutex);
    size_t const grain = std::max<size_t>(1, grain_size);
    if (!m_initialized || m_pool_threads.empty() || item_count <= grain)
    {
        for (size_t i = 0; i < item_count; ++i)
            fn(i, 0u);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_pool_mutex);
        m_dispatch.mode = dispatch_mode::generic_tasks;
        m_dispatch.task_fn = &fn;
        m_dispatch.task_count = item_count;
        m_dispatch.task_grain = grain;
        m_dispatch.task_error = nullptr;
        m_dispatch.next_task.store(0, std::memory_order_relaxed);
        m_workers_busy = m_pool_threads.size();
        ++m_dispatch_gen;
    }
    m_pool_cv.notify_all();

    for (;;)
    {
        size_t const start = m_dispatch.next_task.fetch_add(grain, std::memory_order_relaxed);
        if (start >= item_count)
            break;
        size_t const end = std::min(start + grain, item_count);
        try
        {
            for (size_t i = start; i < end; ++i)
                fn(i, 0u);
        }
        catch (...)
        {
            std::lock_guard<std::mutex> lk(m_dispatch.task_err_mutex);
            if (!m_dispatch.task_error)
                m_dispatch.task_error = std::current_exception();
        }
    }

    {
        std::unique_lock<std::mutex> lock(m_pool_mutex);
        m_done_cv.wait(lock, [&] { return m_workers_busy == 0; });
    }

    if (m_dispatch.task_error)
    {
        auto err = m_dispatch.task_error;
        m_dispatch.task_error = nullptr;
        std::rethrow_exception(err);
    }
}

void vk_secondary_recorder::record_buckets_parallel(
    vulkan_backend& backend,
    secondary_pass_inheritance const& inheritance,
    std::array<std::vector<secondary_draw_cmd>, BUCKET_COUNT> const& buckets,
    std::vector<VkCommandBuffer>& out_ordered_cmds)
{
    if (!m_initialized)
        throw std::runtime_error("Secondary command buffer recorder is not initialized");

    std::lock_guard<std::mutex> caller_lock(m_caller_mutex);
    out_ordered_cmds.clear();
    u32 const frame_idx = backend.current_frame_index() % MAX_FRAMES_IN_FLIGHT;

    m_dispatch.mode = dispatch_mode::buckets;
    m_dispatch.backend = &backend;
    m_dispatch.inheritance = &inheritance;
    m_dispatch.frame_idx = frame_idx;
    m_dispatch.slices = {};
    m_dispatch.slice_count = 0;
    m_dispatch.errors = {};

    u32 total_draws = 0;
    for (size_t b = 0; b < BUCKET_COUNT; ++b)
    {
        if (buckets[b].empty())
            continue;
        m_dispatch.slices[m_dispatch.slice_count++] = {buckets[b].data(), buckets[b].size()};
        total_draws += static_cast<u32>(buckets[b].size());
    }

    // Split large buckets across available workers (up to MAX_WORKERS) while preserving exact draw order.
    size_t const target_slices = std::min<size_t>(MAX_WORKERS, std::max<size_t>(1u, worker_count()));
    while (m_dispatch.slice_count > 0 && m_dispatch.slice_count < target_slices)
    {
        size_t max_idx = 0;
        size_t max_len = 0;
        for (size_t s = 0; s < m_dispatch.slice_count; ++s)
        {
            if (m_dispatch.slices[s].count > max_len)
            {
                max_len = m_dispatch.slices[s].count;
                max_idx = s;
            }
        }
        if (max_len < 64u)
            break;
        size_t const left_len = max_len / 2u;
        size_t const right_len = max_len - left_len;
        for (size_t s = m_dispatch.slice_count; s > max_idx + 1; --s)
            m_dispatch.slices[s] = m_dispatch.slices[s - 1];
        auto const orig = m_dispatch.slices[max_idx];
        m_dispatch.slices[max_idx] = {orig.data, left_len};
        m_dispatch.slices[max_idx + 1] = {orig.data + left_len, right_len};
        ++m_dispatch.slice_count;
    }

    u32 const dispatched = static_cast<u32>(m_dispatch.slice_count);
    if (m_dispatch.slice_count == 1)
    {
        auto const& sl = m_dispatch.slices[0];
        record_single_bucket(backend, inheritance, m_workers[0].frames[frame_idx],
            std::span<secondary_draw_cmd const>(sl.data, sl.count));
    }
    else if (m_dispatch.slice_count > 1)
    {
        {
            std::lock_guard<std::mutex> lock(m_pool_mutex);
            m_dispatch.next_slice.store(0, std::memory_order_relaxed);
            m_workers_busy = m_pool_threads.size();
            ++m_dispatch_gen;
        }
        m_pool_cv.notify_all();

        for (;;)
        {
            size_t const s = m_dispatch.next_slice.fetch_add(1, std::memory_order_relaxed);
            if (s >= m_dispatch.slice_count)
                break;
            auto const& sl = m_dispatch.slices[s];
            try
            {
                record_single_bucket(backend, inheritance, m_workers[s].frames[frame_idx],
                    std::span<secondary_draw_cmd const>(sl.data, sl.count));
            }
            catch (...)
            {
                m_dispatch.errors[s] = std::current_exception();
            }
        }

        std::unique_lock<std::mutex> lock(m_pool_mutex);
        m_done_cv.wait(lock, [&] { return m_workers_busy == 0; });
    }

    for (size_t s = 0; s < m_dispatch.slice_count; ++s)
    {
        if (m_dispatch.errors[s])
            std::rethrow_exception(m_dispatch.errors[s]);
        out_ordered_cmds.push_back(m_workers[s].frames[frame_idx].secondary_cmd);
    }

    m_last_stats.last_workers_dispatched = dispatched;
    m_last_stats.last_total_draws = total_draws;
    m_last_stats.last_command_buffers_recorded = static_cast<u32>(out_ordered_cmds.size());
}

void vk_secondary_recorder::record_buckets_inline(
    vulkan_backend& backend,
    std::array<std::vector<secondary_draw_cmd>, BUCKET_COUNT> const& buckets)
{
    if (!m_initialized)
        throw std::runtime_error("Secondary command buffer recorder is not initialized");

    std::lock_guard<std::mutex> caller_lock(m_caller_mutex);
    VkCommandBuffer cmd = backend.active_command_buffer();
    if (cmd == VK_NULL_HANDLE)
        return;

    u32 const frame_idx = backend.current_frame_index() % MAX_FRAMES_IN_FLIGHT;
    m_dispatch.mode = dispatch_mode::prepare_inline;
    m_dispatch.backend = &backend;
    m_dispatch.inheritance = nullptr;
    m_dispatch.frame_idx = frame_idx;
    m_dispatch.slices = {};
    m_dispatch.slice_count = 0;
    m_dispatch.errors = {};

    u32 total_draws = 0;
    for (size_t b = 0; b < BUCKET_COUNT; ++b)
    {
        if (buckets[b].empty())
            continue;
        m_dispatch.slices[m_dispatch.slice_count++] = {buckets[b].data(), buckets[b].size()};
        total_draws += static_cast<u32>(buckets[b].size());
    }

    if (m_dispatch.slice_count == 0)
    {
        m_last_stats = {};
        return;
    }

    size_t const target_slices = std::min<size_t>(MAX_WORKERS, std::max<size_t>(1u, worker_count()));
    while (m_dispatch.slice_count < target_slices)
    {
        size_t max_idx = 0;
        size_t max_len = 0;
        for (size_t s = 0; s < m_dispatch.slice_count; ++s)
        {
            if (m_dispatch.slices[s].count > max_len)
            {
                max_len = m_dispatch.slices[s].count;
                max_idx = s;
            }
        }
        if (max_len < 64u)
            break;
        size_t const left_len = max_len / 2u;
        size_t const right_len = max_len - left_len;
        for (size_t s = m_dispatch.slice_count; s > max_idx + 1; --s)
            m_dispatch.slices[s] = m_dispatch.slices[s - 1];
        auto const orig = m_dispatch.slices[max_idx];
        m_dispatch.slices[max_idx] = {orig.data, left_len};
        m_dispatch.slices[max_idx + 1] = {orig.data + left_len, right_len};
        ++m_dispatch.slice_count;
    }

    u32 const dispatched = static_cast<u32>(m_dispatch.slice_count);
    if (m_dispatch.slice_count == 1)
    {
        auto const& sl = m_dispatch.slices[0];
        prepare_bucket_descriptors(m_workers[0].frames[frame_idx],
            std::span<secondary_draw_cmd const>(sl.data, sl.count), false);
    }
    else
    {
        {
            std::lock_guard<std::mutex> lock(m_pool_mutex);
            m_dispatch.next_slice.store(0, std::memory_order_relaxed);
            m_workers_busy = m_pool_threads.size();
            ++m_dispatch_gen;
        }
        m_pool_cv.notify_all();

        for (;;)
        {
            size_t const s = m_dispatch.next_slice.fetch_add(1, std::memory_order_relaxed);
            if (s >= m_dispatch.slice_count)
                break;
            auto const& sl = m_dispatch.slices[s];
            try
            {
                prepare_bucket_descriptors(m_workers[s].frames[frame_idx],
                    std::span<secondary_draw_cmd const>(sl.data, sl.count), false);
            }
            catch (...)
            {
                m_dispatch.errors[s] = std::current_exception();
            }
        }

        std::unique_lock<std::mutex> lock(m_pool_mutex);
        m_done_cv.wait(lock, [&] { return m_workers_busy == 0; });
    }

    for (size_t s = 0; s < m_dispatch.slice_count; ++s)
    {
        if (m_dispatch.errors[s])
            std::rethrow_exception(m_dispatch.errors[s]);
    }

    VkExtent2D const extent = backend.current_pass_extent();
    VkViewport viewport = {0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D full_scissor = {{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &full_scissor);
    vkCmdSetDepthBias(cmd, 0.0f, 0.0f, 0.0f);

    VkDescriptorSet bindless_set = backend.bindless_descriptor_set();
    if (bindless_set != VK_NULL_HANDLE)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline_layout, 3, 1, &bindless_set, 0, nullptr);

    emit_state state;
    state.bound_scissor = full_scissor;
    for (size_t s = 0; s < m_dispatch.slice_count; ++s)
    {
        auto const& sl = m_dispatch.slices[s];
        emit_bucket_commands(full_scissor, m_workers[s].frames[frame_idx],
            std::span<secondary_draw_cmd const>(sl.data, sl.count), cmd, state);
    }

    backend.finish_external_inline_commands();

    m_last_stats.last_workers_dispatched = dispatched;
    m_last_stats.last_total_draws = total_draws;
    m_last_stats.last_command_buffers_recorded = 1u;
}

} // namespace xray::render::vulkan
