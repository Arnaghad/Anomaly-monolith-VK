#include "vulkan/vulkan_backend.h"
#include "vulkan/material_contract.h"
#include "vulkan/spirv_entry.h"
#include "vulkan/vulkan_creation.h"
#include "vulkan/vulkan_diagnostics.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace xray::render::vulkan
{

namespace
{
void check_result(VkResult result, char const* name)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(name) + " (VkResult=" + std::to_string(result) + ")");
}
} // namespace

u64 vulkan_backend::retirement_serial() const
{
    return m_submitted_serial + (m_recording ? 1 : 0);
}

void vulkan_backend::collect_retired(bool force) noexcept
{
    for (auto it = m_retired_textures.begin(); it != m_retired_textures.end();)
    {
        if (!force && it->serial > m_completed_serial)
        {
            ++it;
            continue;
        }
        if (!force && it->bindless_slot > 0)
            (it->bindless_cube ? m_free_bindless_cube : m_free_bindless_2d).push_back(it->bindless_slot);
        free_texture(it->resource);
        it = m_retired_textures.erase(it);
    }
    for (auto it = m_retired_samplers.begin(); it != m_retired_samplers.end();)
    {
        if (!force && it->serial > m_completed_serial)
        {
            ++it;
            continue;
        }
        vkDestroySampler(m_device, it->sampler, allocation_callbacks());
        it = m_retired_samplers.erase(it);
    }
    for (auto it = m_retired_pipelines.begin(); it != m_retired_pipelines.end();)
    {
        if (!force && it->serial > m_completed_serial)
        {
            ++it;
            continue;
        }
        vkDestroyPipeline(m_device, it->pipeline, allocation_callbacks());
        it = m_retired_pipelines.erase(it);
    }
    for (auto it = m_retired_shaders.begin(); it != m_retired_shaders.end();)
    {
        if (!force && it->serial > m_completed_serial)
        {
            ++it;
            continue;
        }
        vkDestroyShaderModule(m_device, it->module, allocation_callbacks());
        it = m_retired_shaders.erase(it);
    }
    for (auto it = m_retired_buffers.begin(); it != m_retired_buffers.end();)
    {
        if (!force && it->serial > m_completed_serial)
        {
            ++it;
            continue;
        }
        free_buffer(it->resource);
        it = m_retired_buffers.erase(it);
    }
}

void vulkan_backend::upload_to_device_buffer(VkBuffer dst, void const* data, VkDeviceSize size, bool existing_buffer)
{
    vulkan_buffer_entry staging;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool submitted = false;
    auto cleanup_staging = [&]
    {
        if (submitted)
            vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (fence)
            vkDestroyFence(m_device, fence, allocation_callbacks());
        if (cmd)
            vkFreeCommandBuffers(m_device, m_frames->command_pool, 1, &cmd);
        free_buffer(staging);
    };
    try
    {
        bool coherent = false;
        bool const inline_upload = can_record_inline_upload();
        bool const prepass_upload = !inline_upload && !existing_buffer && can_record_prepass_upload();
        VkBuffer staging_buf = VK_NULL_HANDLE;
        VkDeviceSize staging_offset = 0;
        if (inline_upload || prepass_upload)
        {
            void* mapped = nullptr;
            VkDeviceMemory staging_mem = VK_NULL_HANDLE;
            if (allocate_frame_staging(size, 64, staging_buf, staging_offset, mapped, staging_mem, coherent))
            {
                std::memcpy(mapped, data, size);
                if (!coherent)
                {
                    VkMappedMemoryRange range = {};
                    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                    range.memory = staging_mem;
                    range.size = VK_WHOLE_SIZE;
                    check_result(vkFlushMappedMemoryRanges(m_device, 1, &range), "Flush frame staging buffer upload");
                }
            }
        }
        if (staging_buf == VK_NULL_HANDLE)
        {
            staging = allocate_host_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, coherent);
            std::memcpy(staging.mapped, data, size);
            if (!coherent)
            {
                VkMappedMemoryRange range = {};
                range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                range.memory = staging.memory;
                range.size = VK_WHOLE_SIZE;
                check_result(vkFlushMappedMemoryRanges(m_device, 1, &range), "Flush staging buffer upload");
            }
            staging_buf = staging.buffer;
            staging_offset = 0;
        }

        auto record_copy = [&](VkCommandBuffer target_cmd, bool emit_barriers)
        {
            if (emit_barriers && existing_buffer)
            {
                VkBufferMemoryBarrier2 pre = {};
                pre.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                pre.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                pre.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
                pre.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
                pre.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                pre.srcQueueFamilyIndex = pre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                pre.buffer = dst;
                pre.offset = 0;
                pre.size = size;
                VkDependencyInfo dep = {};
                dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dep.bufferMemoryBarrierCount = 1;
                dep.pBufferMemoryBarriers = &pre;
                vkCmdPipelineBarrier2(target_cmd, &dep);
            }

            VkBufferCopy region = {};
            region.srcOffset = staging_offset;
            region.dstOffset = 0;
            region.size = size;
            vkCmdCopyBuffer(target_cmd, staging_buf, dst, 1, &region);

            if (emit_barriers)
            {
                VkBufferMemoryBarrier2 post = {};
                post.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                post.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
                post.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                post.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT
                    | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT
                    | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
                    | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
                    | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                post.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT
                    | VK_ACCESS_2_INDEX_READ_BIT
                    | VK_ACCESS_2_SHADER_READ_BIT;
                post.srcQueueFamilyIndex = post.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                post.buffer = dst;
                post.offset = 0;
                post.size = size;
                VkDependencyInfo dep = {};
                dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dep.bufferMemoryBarrierCount = 1;
                dep.pBufferMemoryBarriers = &post;
                vkCmdPipelineBarrier2(target_cmd, &dep);
            }
        };

        if (inline_upload || prepass_upload)
        {
            VkCommandBuffer target_cmd = inline_upload
                ? m_frames->command_buffers[m_frames->current_frame]
                : ensure_frame_upload_cmd();
            if (prepass_upload)
                ++m_async_prepass_uploads;
            record_copy(target_cmd, true);
            if (staging.buffer != VK_NULL_HANDLE)
            {
                m_retired_buffers.push_back({retirement_serial(), staging});
                staging = {};
            }
            return;
        }

        if (m_upload_batch_active)
        {
            record_copy(ensure_upload_batch_cmd(), true);
            m_upload_batch_staging.push_back(staging);
            m_upload_batch_bytes += size;
            staging = {};
            if (m_upload_batch_bytes >= 64ull * 1024ull * 1024ull)
                flush_upload_batch();
            return;
        }

        if (m_recording)
            ++m_mid_frame_sync_uploads;

        VkCommandBufferAllocateInfo commands = {};
        commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        commands.commandPool = m_frames->command_pool;
        commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commands.commandBufferCount = 1;
        check_result(create_handle(cmd, vkAllocateCommandBuffers, m_device, &commands), "Allocate buffer upload commands");

        VkCommandBufferBeginInfo begin_info = {};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check_result(vkBeginCommandBuffer(cmd, &begin_info), "Begin buffer upload");

        record_copy(cmd, false);
        check_result(vkEndCommandBuffer(cmd), "End buffer upload");

        VkFenceCreateInfo fi = {};
        fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        check_result(create_handle(fence, vkCreateFence, m_device, &fi, allocation_callbacks()), "Create buffer upload fence");

        VkCommandBufferSubmitInfo cmd_info = {};
        cmd_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cmd_info.commandBuffer = cmd;
        VkSubmitInfo2 submit = {};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &cmd_info;
        check_result(vkQueueSubmit2(m_graphics_queue, 1, &submit, fence), "Submit buffer upload");
        submitted = true;
        check_result(vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX), "Wait buffer upload");
        cleanup_staging();
    }
    catch (...)
    {
        cleanup_staging();
        throw;
    }
}

rhi::rhi_buffer_handle vulkan_backend::create_buffer(rhi::buffer_type type, size_t size, void const* data)
{
    if (!m_initialized || !size || (type != rhi::buffer_type::vertex && type != rhi::buffer_type::index && type != rhi::buffer_type::constant && type != rhi::buffer_type::structured))
    {
        diagnostic("error", "Buffers require an initialized device, nonzero size and valid type");
        return RHI_INVALID_HANDLE;
    }

    vulkan_buffer_entry resource;
    resource.size = size;
    resource.type = type;
    try
    {
        if (type == rhi::buffer_type::constant)
        {
            if (size > 65536)
                throw std::runtime_error("Constant buffer exceeds 64 KiB");
            resource.index_data.resize(size);
            if (data)
                std::memcpy(resource.index_data.data(), data, size);
            return m_buffers.allocate(resource);
        }

        VkBufferUsageFlags const base_usage =
            type == rhi::buffer_type::vertex ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
          : type == rhi::buffer_type::index  ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                                             : (VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
                                                | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT
                                                | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        bool const device_empty_structured = (type == rhi::buffer_type::structured && data == nullptr);
        bool const device_staged = (!m_pass_active || can_record_prepass_upload()) && data != nullptr
            && (type == rhi::buffer_type::structured
                || ((type == rhi::buffer_type::vertex || type == rhi::buffer_type::index) && size >= 4096))
            && m_frames && m_frames->command_pool != VK_NULL_HANDLE;

#if !defined(NDEBUG)
        if (type == rhi::buffer_type::index)
        {
            if (data)
            {
                auto const* bytes = static_cast<unsigned char const*>(data);
                resource.index_data.assign(bytes, bytes + size);
                for (VkDeviceSize off = 0; off + 2 <= size; off += 2)
                {
                    u16 idx = 0;
                    std::memcpy(&idx, bytes + off, sizeof(idx));
                    if (idx > resource.max_index_u16)
                        resource.max_index_u16 = idx;
                }
                for (VkDeviceSize off = 0; off + 4 <= size; off += 4)
                {
                    u32 idx = 0;
                    std::memcpy(&idx, bytes + off, sizeof(idx));
                    if (idx > resource.max_index_u32)
                        resource.max_index_u32 = idx;
                }
            }
            else
            {
                resource.index_data.assign(size, 0);
            }
            resource.has_index_bounds = true;
        }
#endif

        if (device_empty_structured || device_staged)
        {
            VkBufferCreateInfo info = {};
            info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            info.size = size;
            info.usage = base_usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            check_result(create_handle(resource.buffer, vkCreateBuffer, m_device, &info, allocation_callbacks()), "Create buffer");

            VkMemoryRequirements requirements;
            vkGetBufferMemoryRequirements(m_device, resource.buffer, &requirements);

            uint32_t const mem_type = find_memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            void* unused_mapped = nullptr;
            check_result(allocate_submemory(requirements, mem_type, false, false,
                resource.memory, resource.memory_offset, resource.memory_size, resource.memory_slab, unused_mapped), "Allocate buffer memory");
            check_result(vkBindBufferMemory(m_device, resource.buffer, resource.memory, resource.memory_offset), "Bind buffer memory");

            if (device_staged)
                upload_to_device_buffer(resource.buffer, data, size);
            resource.device_local = true;
            return m_buffers.allocate(resource);
        }

        VkBufferCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = base_usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check_result(create_handle(resource.buffer, vkCreateBuffer, m_device, &info, allocation_callbacks()), "Create buffer");

        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(m_device, resource.buffer, &requirements);
        auto const& properties = m_memory_properties;

        uint32_t memory_type = UINT32_MAX;
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
        {
            if (!(requirements.memoryTypeBits & (1u << i)))
                continue;
            auto flags = properties.memoryTypes[i].propertyFlags;
            if (!(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
                continue;
            memory_type = i;
            if (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                break;
        }
        if (memory_type == UINT32_MAX)
            throw std::runtime_error("No host-visible buffer memory type");

        resource.host_coherent = (properties.memoryTypes[memory_type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;

        check_result(allocate_submemory(requirements, memory_type, false, true,
            resource.memory, resource.memory_offset, resource.memory_size, resource.memory_slab, resource.mapped), "Allocate buffer memory");
        check_result(vkBindBufferMemory(m_device, resource.buffer, resource.memory, resource.memory_offset), "Bind buffer memory");
        if (data)
            std::memcpy(resource.mapped, data, size);
        else
            std::memset(resource.mapped, 0, size);
        if (!resource.host_coherent)
        {
            VkMappedMemoryRange range = {};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = resource.memory;
            range.size = VK_WHOLE_SIZE;
            check_result(vkFlushMappedMemoryRanges(m_device, 1, &range), "Flush immutable buffer upload");
        }
        if (type != rhi::buffer_type::structured && resource.memory_slab == UINT32_MAX)
        {
            vkUnmapMemory(m_device, resource.memory);
            resource.mapped = nullptr;
        }
        return m_buffers.allocate(resource);
    }
    catch (std::exception const& error)
    {
        free_buffer(resource);
        diagnostic("error", "Buffer creation failed: %s", error.what());
        return RHI_INVALID_HANDLE;
    }
}

void vulkan_backend::destroy_buffer(rhi::rhi_buffer_handle handle)
{
    auto* resource = m_buffers.get(handle);
    if (!resource)
        return;
    m_retired_buffers.push_back({retirement_serial(), *resource});
    m_buffers.release(handle);
    *resource = {};
    if (m_bound_vb == handle)
    {
        m_bound_vb = RHI_INVALID_HANDLE;
        m_vb_emitted = false;
    }
    if (m_bound_ib == handle)
    {
        m_bound_ib = RHI_INVALID_HANDLE;
        m_ib_emitted = false;
    }
    for (auto& bound : m_bound_constants)
    {
        if (bound == handle)
        {
            bound = 0;
            m_material_dirty = true;
        }
    }
    collect_retired();
}

rhi::rhi_shader_handle vulkan_backend::create_shader(rhi::shader_stage stage, void const* bytecode, size_t size, char const* entry)
{
    if (!m_initialized || !bytecode || size < 20 || size % sizeof(u32))
    {
        diagnostic("error", "Shader requires an initialized device and aligned SPIR-V byte count");
        return RHI_INVALID_HANDLE;
    }
    vulkan_shader_entry resource;
    try
    {
        std::vector<u32> words(size / sizeof(u32));
        std::memcpy(words.data(), bytecode, size);
        resource.descriptor_mask = reflect_material_contract(words, stage, entry, m_shader_demote_enabled, m_sample_shading_enabled, m_bindless_enabled, m_tessellation_supported);
        resource.stage = stage;
        resource.entry_point = entry;
        VkShaderModuleCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = size;
        info.pCode = words.data();
        check_result(create_handle(resource.module, vkCreateShaderModule, m_device, &info, allocation_callbacks()), "Create shader module");
        return m_shaders.allocate(resource);
    }
    catch (std::exception const& error)
    {
        if (resource.module)
            vkDestroyShaderModule(m_device, resource.module, allocation_callbacks());
        diagnostic("error", "Shader creation failed: %s", error.what());
        return RHI_INVALID_HANDLE;
    }
}

void vulkan_backend::destroy_shader(rhi::rhi_shader_handle handle)
{
    auto* resource = m_shaders.get(handle);
    if (!resource)
        return;
    auto const serial = retirement_serial();
    for (auto it = m_pipeline_map.begin(); it != m_pipeline_map.end();)
    {
        auto const& key = it->first;
        if (key.vs_shader != handle && key.ps_shader != handle && key.gs_shader != handle && key.hs_shader != handle && key.ds_shader != handle)
        {
            ++it;
            continue;
        }
        m_retired_pipelines.push_back({serial, it->second});
        it = m_pipeline_map.erase(it);
    }
    if (auto it = m_compute_pipelines.find(handle); it != m_compute_pipelines.end())
    {
        m_retired_pipelines.push_back({serial, it->second});
        m_compute_pipelines.erase(it);
    }
    m_retired_shaders.push_back({serial, resource->module});
    m_shaders.release(handle);
    *resource = {};
    if (m_current_state.vs_shader == handle)
    {
        m_current_state.vs_shader = 0;
        m_pipeline_dirty = true;
        m_material_dirty = true;
    }
    if (m_current_state.ps_shader == handle)
    {
        m_current_state.ps_shader = 0;
        m_pipeline_dirty = true;
        m_material_dirty = true;
    }
    if (m_current_state.hs_shader == handle)
    {
        m_current_state.hs_shader = 0;
        m_pipeline_dirty = true;
        m_material_dirty = true;
    }
    if (m_current_state.ds_shader == handle)
    {
        m_current_state.ds_shader = 0;
        m_pipeline_dirty = true;
        m_material_dirty = true;
    }
    collect_retired();
}

void vulkan_backend::bind_vertex_buffer(rhi::rhi_buffer_handle handle, u32 offset)
{
    auto* buffer = m_buffers.get(handle);
    if (!m_recording || !buffer || (buffer->type != rhi::buffer_type::vertex && buffer->type != rhi::buffer_type::structured) || offset >= buffer->size || offset % 4)
        throw std::runtime_error("Invalid vertex buffer binding (state/handle/type/offset)");
    if (!m_pass_active || !m_vb_emitted || m_bound_vb != handle || m_bound_vb_offset != offset)
    {
        VkDeviceSize position = offset;
        vkCmdBindVertexBuffers(m_frames->command_buffers[m_frames->current_frame], 0, 1, &buffer->buffer, &position);
        m_bound_vb = handle;
        m_bound_vb_offset = offset;
        m_vb_emitted = m_pass_active;
    }
}

void vulkan_backend::bind_instance_vertex_buffer(rhi::rhi_buffer_handle handle, u32 offset)
{
    auto* buffer = m_buffers.get(handle);
    if (!m_recording || !buffer
        || (buffer->type != rhi::buffer_type::vertex && buffer->type != rhi::buffer_type::structured)
        || offset >= buffer->size || (offset % 4) != 0)
        throw std::runtime_error("Invalid instance vertex buffer binding (state/handle/type/offset)");
    VkDeviceSize position = offset;
    vkCmdBindVertexBuffers(m_frames->command_buffers[m_frames->current_frame], 1, 1, &buffer->buffer, &position);
}

void vulkan_backend::bind_index_buffer(rhi::rhi_buffer_handle handle, u32 offset, rhi::index_format type)
{
    if (type != rhi::index_format::uint16 && type != rhi::index_format::uint32)
        throw std::runtime_error("Unknown index format");
    auto* buffer = m_buffers.get(handle);
    u32 const size = type == rhi::index_format::uint16 ? 2 : 4;
    if (!m_recording || !buffer || buffer->type != rhi::buffer_type::index || offset >= buffer->size || offset % size)
        throw std::runtime_error("Invalid index buffer binding (state/handle/type/offset)");
    if (!m_pass_active || !m_ib_emitted || m_bound_ib != handle || m_bound_ib_offset != offset || m_index_format != type)
    {
        vkCmdBindIndexBuffer(m_frames->command_buffers[m_frames->current_frame], buffer->buffer, offset,
            type == rhi::index_format::uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        m_bound_ib = handle;
        m_bound_ib_offset = offset;
        m_index_format = type;
        m_ib_emitted = m_pass_active;
    }
}

void vulkan_backend::bind_shader(rhi::shader_stage stage, rhi::rhi_shader_handle handle)
{
    if ((stage == rhi::shader_stage::hull || stage == rhi::shader_stage::domain) && handle == RHI_INVALID_HANDLE)
    {
        auto& slot = (stage == rhi::shader_stage::hull) ? m_current_state.hs_shader : m_current_state.ds_shader;
        if (slot != RHI_INVALID_HANDLE)
        {
            slot = RHI_INVALID_HANDLE;
            m_pipeline_dirty = true;
            m_material_dirty = true;
        }
        return;
    }
    auto const* shader = m_shaders.get(handle);
    if (!shader || shader->stage != stage)
        throw std::runtime_error("Invalid/stale shader handle or stage mismatch");
    if (stage == rhi::shader_stage::vertex)
    {
        if (m_current_state.vs_shader != handle)
        {
            m_current_state.vs_shader = handle;
            m_pipeline_dirty = true;
            m_material_dirty = true;
        }
    }
    else if (stage == rhi::shader_stage::pixel)
    {
        if (m_current_state.ps_shader != handle)
        {
            m_current_state.ps_shader = handle;
            m_pipeline_dirty = true;
            m_material_dirty = true;
        }
    }
    else if (stage == rhi::shader_stage::hull)
    {
        if (m_current_state.hs_shader != handle)
        {
            m_current_state.hs_shader = handle;
            m_pipeline_dirty = true;
            m_material_dirty = true;
        }
    }
    else if (stage == rhi::shader_stage::domain)
    {
        if (m_current_state.ds_shader != handle)
        {
            m_current_state.ds_shader = handle;
            m_pipeline_dirty = true;
            m_material_dirty = true;
        }
    }
    else
        throw std::runtime_error("Graphics stage supports only vertex/hull/domain/pixel shaders");
}

void vulkan_backend::push_fragment_constants(u32 const (&values)[4])
{
    if (!m_recording || !m_bindless_enabled || !m_pipeline_layout)
        return;
    vkCmdPushConstants(m_frames->command_buffers[m_frames->current_frame],
        m_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, values);
}

void vulkan_backend::set_depth_bias(float constant, float slope)
{
    if (!std::isfinite(constant) || !std::isfinite(slope) || std::abs(constant) > 1e6f || std::abs(slope) > 16)
        throw std::runtime_error("Depth bias requires finite constant +/-1e6 and slope +/-16");
    m_depth_bias_constant = constant;
    m_depth_bias_slope = slope;
    bool const enable = (constant != 0 || slope != 0);
    if (m_current_state.depth_bias_enable != enable)
    {
        m_current_state.depth_bias_enable = enable;
        m_pipeline_dirty = true;
    }
}

void vulkan_backend::bind_depth_bias()
{
    if (m_current_state.depth_write && !m_presentation_pass && m_pass_description.depth.texture)
    {
        if (auto* depth = m_textures.get(m_pass_description.depth.texture); depth && depth->state == rhi::resource_state::depth_read)
            throw std::runtime_error("Cannot write to a read-only depth attachment");
    }
    if (m_current_state.depth_bias_enable && (!m_current_state.depth_enable || !m_pass_depth_format))
        throw std::runtime_error("Depth bias requires an active depth attachment and depth test");
    if (!m_depth_bias_emitted || m_bound_depth_bias_constant != m_depth_bias_constant || m_bound_depth_bias_slope != m_depth_bias_slope)
    {
        vkCmdSetDepthBias(m_frames->command_buffers[m_frames->current_frame], m_depth_bias_constant, 0, m_depth_bias_slope);
        m_bound_depth_bias_constant = m_depth_bias_constant;
        m_bound_depth_bias_slope = m_depth_bias_slope;
        m_depth_bias_emitted = true;
    }
}

void vulkan_backend::draw(u32 count, u32 first)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Draw outside render pass");
    if (!count)
        return;
    auto const& layout = m_current_state.vertex_layout;
    if (!layout.attributes.empty())
    {
        auto* vertex = m_buffers.get(m_bound_vb);
        u64 const required = (u64(first) + count) * layout.stride;
        if (!vertex || required > vertex->size - m_bound_vb_offset)
            throw std::runtime_error("Vertex draw exceeds bound buffer");
    }
    bind_material_descriptors();
    bind_depth_bias();
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(m_frames->command_buffers[m_frames->current_frame], VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }
    vkCmdDraw(m_frames->command_buffers[m_frames->current_frame], count, 1, first, 0);
}

void vulkan_backend::draw_indirect(rhi::rhi_buffer_handle indirect_buffer, u64 offset)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Indirect draw outside render pass");
    auto* ind = m_buffers.get(indirect_buffer);
    if (!ind || offset + sizeof(VkDrawIndirectCommand) > ind->size)
        throw std::runtime_error("Invalid indirect draw buffer");
    bind_material_descriptors();
    bind_depth_bias();
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(m_frames->command_buffers[m_frames->current_frame], VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }
    vkCmdDrawIndirect(m_frames->command_buffers[m_frames->current_frame], ind->buffer, offset, 1, sizeof(VkDrawIndirectCommand));
}

void vulkan_backend::allocate_transient_slice(void const* data, size_t byte_size, VkBuffer& out_buffer, VkDeviceSize& out_offset)
{
    VkDeviceSize const aligned = (byte_size + 15) & ~VkDeviceSize(15);
    auto& frame = m_frames->materials[m_frames->current_frame];
    for (;;)
    {
        if (frame.transient_vb_cursor == frame.transient_vbs.size())
        {
            VkDeviceSize const capacity = std::max<VkDeviceSize>(2ull * 1024ull * 1024ull, aligned);
            bool coherent = false;
            vulkan_buffer_entry res = allocate_host_buffer(
                capacity, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, coherent);
            frame.transient_vbs.push_back({res, 0, coherent});
        }
        auto& chunk = frame.transient_vbs[frame.transient_vb_cursor];
        if (chunk.cursor + aligned <= chunk.resource.size)
        {
            out_offset = chunk.cursor;
            std::memcpy(static_cast<u8*>(chunk.resource.mapped) + out_offset, data, byte_size);
            if (!chunk.coherent)
            {
                VkMappedMemoryRange range = {};
                range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
                range.memory = chunk.resource.memory;
                range.offset = 0;
                range.size = VK_WHOLE_SIZE;
                check_result(vkFlushMappedMemoryRanges(m_device, 1, &range), "Flush transient buffer slice");
            }
            chunk.cursor += aligned;
            out_buffer = chunk.resource.buffer;
            return;
        }
        ++frame.transient_vb_cursor;
    }
}

void vulkan_backend::draw_transient_vertices(void const* data, size_t byte_size, u32 vertex_count)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Transient vertex draw outside render pass");
    if (!vertex_count)
        return;
    if (!data || !byte_size)
        throw std::runtime_error("Transient vertex draw requires valid vertex data");
    auto const& layout = m_current_state.vertex_layout;
    if (!layout.attributes.empty() && u64(vertex_count) * layout.stride > byte_size)
        throw std::runtime_error("Transient vertex draw exceeds supplied byte size");

    VkBuffer vb = VK_NULL_HANDLE;
    VkDeviceSize vb_offset = 0;
    allocate_transient_slice(data, byte_size, vb, vb_offset);

    bind_material_descriptors();
    bind_depth_bias();
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(m_frames->command_buffers[m_frames->current_frame], VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }
    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &vb_offset);
    m_vb_emitted = false;
    vkCmdDraw(cmd, vertex_count, 1, 0, 0);
}

void vulkan_backend::bind_transient_buffers(void const* vertices, size_t vertex_bytes,
    void const* indices, size_t index_bytes, rhi::index_format index_fmt)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Transient buffer bind outside render pass");
    if (!vertices || !vertex_bytes || !indices || !index_bytes)
        throw std::runtime_error("Transient buffers require valid vertex and index data");

    VkBuffer vb = VK_NULL_HANDLE;
    VkDeviceSize vb_offset = 0;
    allocate_transient_slice(vertices, vertex_bytes, vb, vb_offset);

    VkBuffer ib = VK_NULL_HANDLE;
    VkDeviceSize ib_offset = 0;
    allocate_transient_slice(indices, index_bytes, ib, ib_offset);

    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &vb_offset);
    vkCmdBindIndexBuffer(cmd, ib, ib_offset,
        index_fmt == rhi::index_format::uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    m_vb_emitted = false;
    m_ib_emitted = false;
}

void vulkan_backend::draw_transient_indexed_cmd(u32 index_count, u32 first_index, int32_t vertex_offset)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Transient indexed draw outside render pass");
    if (!index_count)
        return;
    bind_material_descriptors();
    bind_depth_bias();
    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }
    vkCmdDrawIndexed(cmd, index_count, 1, first_index, vertex_offset, 0);
}

void vulkan_backend::draw_indexed(u32 count, u32 first, u32 base)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Indexed draw outside render pass");
    if (!count)
        return;
    auto* indices = m_buffers.get(m_bound_ib);
    auto* vertices = m_buffers.get(m_bound_vb);
    auto const& layout = m_current_state.vertex_layout;
    u32 const size = m_index_format == rhi::index_format::uint16 ? 2 : 4;
    u64 const begin = u64(m_bound_ib_offset) + u64(first) * size;
    if (!indices || !vertices || layout.attributes.empty() || !layout.stride || base > INT32_MAX
        || begin + u64(count) * size > indices->size)
        throw std::runtime_error("Invalid indexed draw range");
#if !defined(NDEBUG)
    u64 const avail_vb = (m_bound_vb_offset <= vertices->size) ? (vertices->size - m_bound_vb_offset) : 0;
    u64 const max_idx = (m_index_format == rhi::index_format::uint16) ? indices->max_index_u16 : indices->max_index_u32;
    u64 const max_vertex_slots = avail_vb / layout.stride;
    if (!(indices->has_index_bounds && (max_idx + base < max_vertex_slots)))
    {
        for (u32 i = 0; i < count; ++i)
        {
            u32 index = 0;
            std::memcpy(&index, indices->index_data.data() + begin + u64(i) * size, size);
            if ((u64(index) + base + 1) * layout.stride > avail_vb)
                throw std::runtime_error("Index references a vertex outside the bound buffer");
        }
    }
#endif
    bind_material_descriptors();
    bind_depth_bias();
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(m_frames->command_buffers[m_frames->current_frame], VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }
    vkCmdDrawIndexed(m_frames->command_buffers[m_frames->current_frame], count, 1, first, static_cast<int32_t>(base), 0);
}

void vulkan_backend::draw_indexed_batch(std::span<indexed_draw_item const> items)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Batched indexed draw outside render pass");
    if (items.empty())
        return;

    bind_material_descriptors();
    bind_depth_bias();
    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }

    rhi::rhi_buffer_handle cur_vb = m_vb_emitted && m_bound_vb_offset == 0 ? m_bound_vb : RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle cur_ib = (m_ib_emitted && m_bound_ib_offset == 0 && m_index_format == rhi::index_format::uint16)
        ? m_bound_ib : RHI_INVALID_HANDLE;

    size_t i = 0;
    size_t const n = items.size();
    while (i < n)
    {
        auto const& first = items[i];
        if (first.index_count == 0)
        {
            ++i;
            continue;
        }
        size_t j = i + 1;
        while (j < n && (items[j].index_count == 0 || (items[j].vb == first.vb && items[j].ib == first.ib)))
            ++j;

        if (first.vb != cur_vb)
        {
            auto* vb = m_buffers.get(first.vb);
            if (!vb)
            {
                i = j;
                continue;
            }
            VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vb->buffer, &zero);
            cur_vb = first.vb;
            m_bound_vb = first.vb;
            m_bound_vb_offset = 0;
            m_vb_emitted = true;
        }
        if (first.ib != cur_ib)
        {
            auto* ib = m_buffers.get(first.ib);
            if (!ib)
            {
                i = j;
                continue;
            }
            vkCmdBindIndexBuffer(cmd, ib->buffer, 0, VK_INDEX_TYPE_UINT16);
            cur_ib = first.ib;
            m_bound_ib = first.ib;
            m_bound_ib_offset = 0;
            m_index_format = rhi::index_format::uint16;
            m_ib_emitted = true;
        }

        if (m_multi_draw_indirect_enabled && (j - i) >= 4u)
        {
            m_indirect_scratch.clear();
            for (size_t k = i; k < j; ++k)
            {
                auto const& it = items[k];
                if (it.index_count == 0)
                    continue;
                m_indirect_scratch.push_back({it.index_count, 1u, it.first_index, it.vertex_offset, 0u});
            }
            if (m_indirect_scratch.size() >= 4u)
            {
                size_t emitted = 0;
                size_t const total_cmds = m_indirect_scratch.size();
                bool mdi_ok = true;
                while (emitted < total_cmds)
                {
                    u32 const chunk = static_cast<u32>(std::min<size_t>(total_cmds - emitted, m_max_draw_indirect_count));
                    VkBuffer ind_buf = VK_NULL_HANDLE;
                    VkDeviceSize ind_off = 0;
                    if (!push_indirect_commands(m_indirect_scratch.data() + emitted, chunk, ind_buf, ind_off))
                    {
                        mdi_ok = false;
                        break;
                    }
                    vkCmdDrawIndexedIndirect(cmd, ind_buf, ind_off, chunk, sizeof(VkDrawIndexedIndirectCommand));
                    emitted += chunk;
                }
                if (mdi_ok)
                {
                    i = j;
                    continue;
                }
            }
        }

        for (size_t k = i; k < j; ++k)
        {
            auto const& it = items[k];
            if (it.index_count != 0)
                vkCmdDrawIndexed(cmd, it.index_count, 1, it.first_index, it.vertex_offset, 0);
        }
        i = j;
    }
}

void vulkan_backend::draw_indexed_indirect_count(
    rhi::rhi_buffer_handle vb,
    rhi::rhi_buffer_handle ib,
    rhi::rhi_buffer_handle indirect_buf,
    u64 indirect_offset,
    rhi::rhi_buffer_handle count_buf,
    u64 count_offset,
    u32 max_draw_count,
    u32 stride)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("Indirect count draw outside render pass");
    if (!m_draw_indirect_count_enabled || !m_pfn_cmd_draw_indexed_indirect_count)
        throw std::runtime_error("vkCmdDrawIndexedIndirectCount is not supported on this device");
    if (max_draw_count == 0u)
        return;

    auto* vb_entry = m_buffers.get(vb);
    auto* ib_entry = m_buffers.get(ib);
    auto* ind_entry = m_buffers.get(indirect_buf);
    auto* cnt_entry = m_buffers.get(count_buf);
    if (!vb_entry || !ib_entry || !ind_entry || !cnt_entry)
        throw std::runtime_error("Indirect count draw requires valid vertex, index, indirect, and count buffers");

    bind_material_descriptors();
    bind_depth_bias();
    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    if (m_pipeline_dirty || m_bound_pipeline == VK_NULL_HANDLE)
    {
        m_bound_pipeline = get_or_create_pipeline(m_current_state);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_bound_pipeline);
        m_pipeline_dirty = false;
    }

    if (!m_vb_emitted || m_bound_vb != vb || m_bound_vb_offset != 0)
    {
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb_entry->buffer, &zero);
        m_bound_vb = vb;
        m_bound_vb_offset = 0;
        m_vb_emitted = true;
    }
    if (!m_ib_emitted || m_bound_ib != ib || m_bound_ib_offset != 0 || m_index_format != rhi::index_format::uint16)
    {
        vkCmdBindIndexBuffer(cmd, ib_entry->buffer, 0, VK_INDEX_TYPE_UINT16);
        m_bound_ib = ib;
        m_bound_ib_offset = 0;
        m_index_format = rhi::index_format::uint16;
        m_ib_emitted = true;
    }

    u32 const capped_draws = std::min(max_draw_count, m_max_draw_indirect_count);
    m_pfn_cmd_draw_indexed_indirect_count(cmd, ind_entry->buffer, indirect_offset,
        cnt_entry->buffer, count_offset, capped_draws, stride);
}

VkPipeline vulkan_backend::get_or_create_compute_pipeline(rhi::rhi_shader_handle shader_handle)
{
    if (auto it = m_compute_pipelines.find(shader_handle); it != m_compute_pipelines.end())
        return it->second;
    auto* cs = m_shaders.get(shader_handle);
    if (!cs || cs->stage != rhi::shader_stage::compute)
        throw std::runtime_error("Compute dispatch requires a live compute shader");
    VkComputePipelineCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = cs->module;
    info.stage.pName = cs->entry_point.c_str();
    info.layout = m_compute_pipeline_layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    check_result(vkCreateComputePipelines(m_device, m_pipeline_cache, 1, &info, allocation_callbacks(), &pipeline), "Create compute pipeline");
    m_compute_pipelines.emplace(shader_handle, pipeline);
    return pipeline;
}

void vulkan_backend::dispatch_compute_buffers(
    rhi::rhi_shader_handle shader_handle,
    rhi::rhi_buffer_handle const* storage_buffers,
    u32 storage_count,
    rhi::rhi_buffer_handle constant_buffer,
    u32 group_x,
    u32 group_y,
    u32 group_z)
{
    if (!m_recording || m_pass_active)
        throw std::runtime_error("Compute dispatch must occur outside render pass");
    if (!group_x || !group_y || !group_z)
        return;
    if (!storage_buffers || (storage_count != 2 && storage_count != 3) || !constant_buffer)
        throw std::runtime_error("Compute dispatch expects two or three storage buffers and one constant buffer");
    auto* b0 = m_buffers.get(storage_buffers[0]);
    auto* b1 = m_buffers.get(storage_buffers[1]);
    auto* b2 = (storage_count == 3) ? m_buffers.get(storage_buffers[2]) : nullptr;
    auto* cb = m_buffers.get(constant_buffer);
    if (!b0 || !b1 || !cb || b0->type != rhi::buffer_type::structured || b1->type != rhi::buffer_type::structured
        || (storage_count == 3 && (!b2 || b2->type != rhi::buffer_type::structured))
        || cb->type != rhi::buffer_type::constant)
        throw std::runtime_error("Compute dispatch buffer handles or types invalid");

    VkPipeline pipeline = get_or_create_compute_pipeline(shader_handle);
    auto& frame = m_frames->materials[m_frames->current_frame];
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (frame.compute_descriptor_cursor < frame.compute_descriptors.size())
    {
        set = frame.compute_descriptors[frame.compute_descriptor_cursor];
    }
    else
    {
        if (frame.compute_descriptors.size() == frame.compute_descriptors.capacity())
            frame.compute_descriptors.reserve(frame.compute_descriptors.size() + 32);
        for (;;)
        {
            bool fresh = frame.pool_cursor == frame.pools.size();
            if (fresh)
            {
                VkDescriptorPoolSize sizes[4] = {
                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 128},
                    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 512},
                    {VK_DESCRIPTOR_TYPE_SAMPLER, 128},
                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 384}
                };
                VkDescriptorPoolCreateInfo pool_info = {};
                pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                pool_info.maxSets = 192;
                pool_info.poolSizeCount = 4;
                pool_info.pPoolSizes = sizes;
                VkDescriptorPool pool = VK_NULL_HANDLE;
                check_result(create_handle(pool, vkCreateDescriptorPool, m_device, &pool_info, allocation_callbacks()), "Create compute descriptor pool");
                try
                {
                    frame.pools.push_back(pool);
                }
                catch (...)
                {
                    vkDestroyDescriptorPool(m_device, pool, allocation_callbacks());
                    throw;
                }
            }
            VkDescriptorSetAllocateInfo alloc_info = {};
            alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc_info.descriptorPool = frame.pools[frame.pool_cursor];
            alloc_info.descriptorSetCount = 1;
            alloc_info.pSetLayouts = &m_compute_descriptor_layout;
            VkResult alloc_res = vkAllocateDescriptorSets(m_device, &alloc_info, &set);
            if (alloc_res == VK_ERROR_OUT_OF_POOL_MEMORY || alloc_res == VK_ERROR_FRAGMENTED_POOL)
            {
                if (fresh)
                    throw std::runtime_error("Fresh compute descriptor pool cannot hold one dispatch");
                ++frame.pool_cursor;
                continue;
            }
            check_result(alloc_res, "Allocate compute descriptor set");
            frame.compute_descriptors.push_back(set);
            break;
        }
    }
    ++frame.compute_descriptor_cursor;
    VkDescriptorBufferInfo storage0_info = {b0->buffer, 0, b0->size};
    VkDescriptorBufferInfo storage1_info = {b1->buffer, 0, b1->size};
    VkDescriptorBufferInfo storage2_info = b2 ? VkDescriptorBufferInfo{b2->buffer, 0, b2->size} : storage0_info;
    VkDescriptorBufferInfo cb_info = {};
    if (frame.cached_compute_cb_valid
        && frame.cached_compute_cb_handle == constant_buffer
        && frame.cached_compute_cb_version == cb->content_version)
    {
        cb_info = frame.cached_compute_cb_info;
    }
    else
    {
        cb_info = uniform_slice(cb->index_data.data(), cb->size);
        frame.cached_compute_cb_handle = constant_buffer;
        frame.cached_compute_cb_version = cb->content_version;
        frame.cached_compute_cb_info = cb_info;
        frame.cached_compute_cb_valid = true;
    }
    VkWriteDescriptorSet writes[4] = {};
    for (u32 w = 0; w < 4; ++w)
    {
        writes[w].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[w].dstSet = set;
        writes[w].dstBinding = w;
        writes[w].descriptorCount = 1;
        writes[w].descriptorType = (w == 2) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    writes[0].pBufferInfo = &storage0_info;
    writes[1].pBufferInfo = &storage1_info;
    writes[2].pBufferInfo = &cb_info;
    writes[3].pBufferInfo = &storage2_info;
    vkUpdateDescriptorSets(m_device, 4, writes, 0, nullptr);
    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    if (frame.bound_compute_pipeline != pipeline)
    {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        frame.bound_compute_pipeline = pipeline;
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_compute_pipeline_layout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(cmd, group_x, group_y, group_z);
    m_pipeline_dirty = true;
    m_material_dirty = true;
}

void vulkan_backend::dispatch_compute_skinning(
    rhi::rhi_shader_handle shader_handle,
    rhi::rhi_buffer_handle source_ssbo,
    rhi::rhi_buffer_handle dest_ssbo,
    void const* header_data, size_t header_size,
    void const* bone_data, size_t bone_bytes,
    bool reuse_last_bones,
    u32 group_x, u32 group_y, u32 group_z)
{
    if (!m_recording || m_pass_active)
        throw std::runtime_error("Compute dispatch must occur outside render pass");
    if (!group_x || !group_y || !group_z)
        return;
    if (!header_data || header_size == 0 || header_size > 64u)
        throw std::runtime_error("Skinning compute header size invalid");
    auto* b0 = m_buffers.get(source_ssbo);
    auto* b1 = m_buffers.get(dest_ssbo);
    if (!b0 || !b1 || b0->type != rhi::buffer_type::structured || b1->type != rhi::buffer_type::structured)
        throw std::runtime_error("Skinning compute buffer handles or types invalid");

    VkPipeline pipeline = get_or_create_compute_pipeline(shader_handle);
    auto& frame = m_frames->materials[m_frames->current_frame];
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (frame.compute_descriptor_cursor < frame.compute_descriptors.size())
    {
        set = frame.compute_descriptors[frame.compute_descriptor_cursor];
    }
    else
    {
        if (frame.compute_descriptors.size() == frame.compute_descriptors.capacity())
            frame.compute_descriptors.reserve(frame.compute_descriptors.size() + 32);
        for (;;)
        {
            bool fresh = frame.pool_cursor == frame.pools.size();
            if (fresh)
            {
                VkDescriptorPoolSize sizes[4] = {
                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 128},
                    {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 512},
                    {VK_DESCRIPTOR_TYPE_SAMPLER, 128},
                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 384}
                };
                VkDescriptorPoolCreateInfo pool_info = {};
                pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                pool_info.maxSets = 192;
                pool_info.poolSizeCount = 4;
                pool_info.pPoolSizes = sizes;
                VkDescriptorPool pool = VK_NULL_HANDLE;
                check_result(create_handle(pool, vkCreateDescriptorPool, m_device, &pool_info, allocation_callbacks()), "Create compute descriptor pool");
                try
                {
                    frame.pools.push_back(pool);
                }
                catch (...)
                {
                    vkDestroyDescriptorPool(m_device, pool, allocation_callbacks());
                    throw;
                }
            }
            VkDescriptorSetAllocateInfo alloc_info = {};
            alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc_info.descriptorPool = frame.pools[frame.pool_cursor];
            alloc_info.descriptorSetCount = 1;
            alloc_info.pSetLayouts = &m_compute_descriptor_layout;
            VkResult alloc_res = vkAllocateDescriptorSets(m_device, &alloc_info, &set);
            if (alloc_res == VK_ERROR_OUT_OF_POOL_MEMORY || alloc_res == VK_ERROR_FRAGMENTED_POOL)
            {
                if (fresh)
                    throw std::runtime_error("Fresh compute descriptor pool cannot hold one dispatch");
                ++frame.pool_cursor;
                continue;
            }
            check_result(alloc_res, "Allocate compute descriptor set");
            frame.compute_descriptors.push_back(set);
            break;
        }
    }
    ++frame.compute_descriptor_cursor;

    VkDescriptorBufferInfo storage0_info = {b0->buffer, 0, b0->size};
    VkDescriptorBufferInfo storage1_info = {b1->buffer, 0, b1->size};
    VkDescriptorBufferInfo cb_info = {};
    if (frame.cached_compute_cb_valid
        && frame.cached_compute_cb_handle == 0
        && frame.cached_compute_header_size == header_size
        && std::memcmp(frame.cached_compute_header.data(), header_data, header_size) == 0)
    {
        cb_info = frame.cached_compute_cb_info;
    }
    else
    {
        cb_info = uniform_slice(header_data, header_size);
        frame.cached_compute_cb_handle = 0;
        frame.cached_compute_header_size = header_size;
        std::memcpy(frame.cached_compute_header.data(), header_data, header_size);
        frame.cached_compute_cb_info = cb_info;
        frame.cached_compute_cb_valid = true;
    }

    VkDescriptorBufferInfo bone_info = {};
    if (reuse_last_bones && frame.cached_compute_s3_valid)
    {
        bone_info = frame.cached_compute_s3_info;
    }
    else
    {
        static float const k_identity_bone[16] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f
        };
        if (bone_data && bone_bytes > 0)
            bone_info = push_compute_storage_slice(bone_data, bone_bytes);
        else
            bone_info = push_compute_storage_slice(k_identity_bone, sizeof(k_identity_bone));
        frame.cached_compute_s3_info = bone_info;
        frame.cached_compute_s3_valid = true;
    }

    VkWriteDescriptorSet writes[4] = {};
    for (u32 w = 0; w < 4; ++w)
    {
        writes[w].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[w].dstSet = set;
        writes[w].dstBinding = w;
        writes[w].descriptorCount = 1;
        writes[w].descriptorType = (w == 2) ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    writes[0].pBufferInfo = &storage0_info;
    writes[1].pBufferInfo = &storage1_info;
    writes[2].pBufferInfo = &cb_info;
    writes[3].pBufferInfo = &bone_info;
    vkUpdateDescriptorSets(m_device, 4, writes, 0, nullptr);

    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    if (frame.bound_compute_pipeline != pipeline)
    {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        frame.bound_compute_pipeline = pipeline;
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_compute_pipeline_layout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(cmd, group_x, group_y, group_z);
    m_pipeline_dirty = true;
    m_material_dirty = true;
}

void vulkan_backend::update_buffer_inline(rhi::rhi_buffer_handle handle, u64 offset, void const* data, u64 size)
{
    if (!m_recording || m_pass_active)
        throw std::runtime_error("Inline buffer update must occur outside render pass");
    if (!data || !size)
        return;
    auto* b = m_buffers.get(handle);
    if (!b || offset + size > b->size || (offset & 3u) != 0 || (size & 3u) != 0 || size > 65536u)
        throw std::runtime_error("Invalid inline buffer update range");
    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    VkBufferMemoryBarrier2 pre = {};
    pre.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    pre.srcStageMask = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
    pre.srcAccessMask = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    pre.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    pre.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    pre.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre.buffer = b->buffer;
    pre.offset = offset;
    pre.size = size;
    VkDependencyInfo pre_dep = {};
    pre_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    pre_dep.bufferMemoryBarrierCount = 1;
    pre_dep.pBufferMemoryBarriers = &pre;
    vkCmdPipelineBarrier2(cmd, &pre_dep);

    vkCmdUpdateBuffer(cmd, b->buffer, offset, size, data);

    VkBufferMemoryBarrier2 post = {};
    post.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    post.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    post.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    post.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    post.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    post.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post.buffer = b->buffer;
    post.offset = offset;
    post.size = size;
    VkDependencyInfo post_dep = {};
    post_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    post_dep.bufferMemoryBarrierCount = 1;
    post_dep.pBufferMemoryBarriers = &post;
    vkCmdPipelineBarrier2(cmd, &post_dep);
}

void vulkan_backend::compute_to_vertex_barrier(rhi::rhi_buffer_handle handle)
{
    compute_to_vertex_barriers(&handle, 1);
}

void vulkan_backend::compute_to_vertex_barriers(rhi::rhi_buffer_handle const* handles, u32 count)
{
    if (!m_recording || m_pass_active)
        throw std::runtime_error("Compute barrier must occur outside render pass");
    if (!handles || count == 0)
        return;

    std::vector<VkBufferMemoryBarrier2> barriers;
    barriers.reserve(count);
    for (u32 i = 0; i < count; ++i)
    {
        auto* b = m_buffers.get(handles[i]);
        if (!b)
            continue;
        VkBufferMemoryBarrier2 barrier = {};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = b->buffer;
        barrier.offset = 0;
        barrier.size = VK_WHOLE_SIZE;
        barriers.push_back(barrier);
    }
    if (barriers.empty())
        return;

    VkDependencyInfo dep = {};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.bufferMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
    dep.pBufferMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(m_frames->command_buffers[m_frames->current_frame], &dep);
}

} // namespace xray::render::vulkan
