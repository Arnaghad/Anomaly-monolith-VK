#include "vulkan/vulkan_backend.h"
#include "vulkan/attachment_contract.h"
#include "vulkan/texture_format.h"
#include "vulkan/vulkan_creation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace xray::render::vulkan
{

namespace
{

void check(VkResult result, char const* operation)
{
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " (VkResult=" + std::to_string(result) + ")");
}

VkImageAspectFlags aspects(rhi::format f)
{
    return depth_format(f)
        ? VK_IMAGE_ASPECT_DEPTH_BIT | ((f == rhi::format::d24_s8_unorm || f == rhi::format::depth_stencil) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)
        : VK_IMAGE_ASPECT_COLOR_BIT;
}

bool has_stencil_aspect(VkFormat f)
{
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

struct access_scope
{
    VkImageLayout layout;
    VkPipelineStageFlags2 stages;
    VkAccessFlags2 access;
};

access_scope scope(rhi::resource_state s, bool depth)
{
    switch (s)
    {
        case rhi::resource_state::undefined:
            return {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE};
        case rhi::resource_state::render_target:
            if (!depth)
                return {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
            break;
        case rhi::resource_state::depth_write:
            if (depth)
                return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
            break;
        case rhi::resource_state::depth_read:
            if (!depth)
                break;
            return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
        case rhi::resource_state::shader_resource:
            return {depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
        case rhi::resource_state::copy_src:
            return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT};
        case rhi::resource_state::copy_dst:
            return {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
        default:
            break;
    }
    throw std::runtime_error("Unsupported attachment transition state");
}

VkAttachmentLoadOp load_op(rhi::attachment_load load)
{
    return load == rhi::attachment_load::load ? VK_ATTACHMENT_LOAD_OP_LOAD : load == rhi::attachment_load::clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}

VkAttachmentStoreOp store_op(rhi::attachment_store store)
{
    return store == rhi::attachment_store::store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
}

} // namespace

bool vulkan_backend::supports_samples(rhi::format format, u32 samples) const
{
    if (!m_initialized || (samples != 1 && samples != 2 && samples != 4 && samples != 8) || (samples > 1 && !m_sample_shading_enabled))
        return false;
    bool depth = depth_format(format);
    VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
        : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (depth && samples == 1)
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageFormatProperties properties = {};
    return vkGetPhysicalDeviceImageFormatProperties(m_physical_device, rhi::to_vk_format(format), VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties) == VK_SUCCESS
        && (properties.sampleCounts & samples);
}

vulkan_texture_entry vulkan_backend::allocate_attachment(rhi::texture_desc const& desc)
{
    validate_attachment(desc);
    if (!supports_samples(desc.pixel_format, desc.samples))
        throw std::runtime_error("Unsupported attachment sample count/format or sample-rate shading");
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(m_physical_device, &properties);
    if (desc.width > properties.limits.maxImageDimension2D || desc.height > properties.limits.maxImageDimension2D
        || desc.width > properties.limits.maxFramebufferWidth || desc.height > properties.limits.maxFramebufferHeight)
        throw std::runtime_error("Attachment exceeds device limits");

    bool depth = depth_format(desc.pixel_format);
    vulkan_texture_entry t;
    t.description = desc;
    t.width = desc.width;
    t.height = desc.height;
    t.format = rhi::to_vk_format(desc.pixel_format);
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(m_physical_device, t.format, &fp);
    bool const is_32f = (desc.pixel_format == rhi::format::r32_float || desc.pixel_format == rhi::format::r32g32b32a32_float);
    VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | (depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
    if (!depth && !is_32f)
        required |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((fp.optimalTilingFeatures & required) != required)
        throw std::runtime_error("Attachment format unsupported by device");

    if (depth)
    {
        VkFormatProperties3 features = {};
        features.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3;
        VkFormatProperties2 properties2 = {};
        properties2.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
        properties2.pNext = &features;
        vkGetPhysicalDeviceFormatProperties2(m_physical_device, t.format, &properties2);
        t.depth_comparison_supported = (features.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT) != 0;
    }

    try
    {
        VkImageCreateInfo image = {};
        image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = t.format;
        image.extent = {desc.width, desc.height, 1};
        image.mipLevels = image.arrayLayers = 1;
        image.samples = static_cast<VkSampleCountFlagBits>(desc.samples);
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        if (!depth || desc.samples == 1)
            image.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(create_handle(t.image, vkCreateImage, m_device, &image, allocation_callbacks()), "Create attachment image");

        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(m_device, t.image, &req);
        uint32_t const mem_type = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        void* unused_mapped = nullptr;
        check(allocate_submemory(req, mem_type, true, false, t.memory, t.memory_offset, t.memory_size, t.memory_slab, unused_mapped), "Allocate attachment memory");
        check(vkBindImageMemory(m_device, t.image, t.memory, t.memory_offset), "Bind attachment memory");

        VkImageViewCreateInfo view = {};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = t.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = t.format;
        view.subresourceRange = {aspects(desc.pixel_format), 0, 1, 0, 1};
        check(create_handle(t.view, vkCreateImageView, m_device, &view, allocation_callbacks()), "Create attachment view");
        if (depth)
        {
            view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            check(create_handle(t.sample_view, vkCreateImageView, m_device, &view, allocation_callbacks()), "Create depth sampling view");
        }
        return t;
    }
    catch (...)
    {
        free_texture(t);
        throw;
    }
}

void vulkan_backend::transition_texture(rhi::rhi_texture_handle handle, rhi::resource_state next)
{
    auto* t = m_textures.get(handle);
    if (!m_recording || m_pass_active || m_deferred_presentation_pass || !t || (t->description.usage != rhi::texture_usage::render_target && t->description.usage != rhi::texture_usage::depth_stencil)
        || next == rhi::resource_state::undefined)
        throw std::runtime_error("Transitions require a live attachment outside a render pass");

    bool depth = depth_format(t->description.pixel_format);
    if (depth && t->description.samples > 1 && (next == rhi::resource_state::copy_src || next == rhi::resource_state::copy_dst))
        throw std::runtime_error("Multisample depth attachments do not support transfer transitions");
    auto before = scope(t->state, depth), after = scope(next, depth);
    if ((next == rhi::resource_state::shader_resource || next == rhi::resource_state::depth_read || next == rhi::resource_state::copy_src) && !t->contents_valid)
        throw std::runtime_error("Cannot sample undefined/discarded attachment contents");

    VkImageMemoryBarrier2 barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = before.stages;
    barrier.srcAccessMask = before.access;
    barrier.dstStageMask = after.stages;
    barrier.dstAccessMask = after.access;
    barrier.oldLayout = before.layout;
    barrier.newLayout = after.layout;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = t->image;
    barrier.subresourceRange = {aspects(t->description.pixel_format), 0, 1, 0, 1};
    VkDependencyInfo dep = {};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(m_frames->command_buffers[m_frames->current_frame], &dep);
    t->state = next;
    m_material_dirty = true;
}

void vulkan_backend::set_pass_viewport()
{
    VkViewport viewport = {0, 0, float(m_pass_extent.width), float(m_pass_extent.height), 0, 1};
    VkRect2D scissor = {{0, 0}, m_pass_extent};
    vkCmdSetViewport(m_frames->command_buffers[m_frames->current_frame], 0, 1, &viewport);
    vkCmdSetScissor(m_frames->command_buffers[m_frames->current_frame], 0, 1, &scissor);
}

void vulkan_backend::begin_presentation_pass(bool preserve_contents)
{
    begin_presentation_pass_impl(preserve_contents, false);
}

void vulkan_backend::begin_presentation_pass_secondary(bool preserve_contents)
{
    begin_presentation_pass_impl(preserve_contents, true);
}

void vulkan_backend::begin_presentation_pass_impl(bool preserve_contents, bool secondary_contents)
{
    if (!m_recording || m_pass_active || m_deferred_presentation_pass)
        throw std::runtime_error("Presentation pass requires an idle recording frame");
    if (preserve_contents && !m_presentation_contents)
    {
        if (m_skipped_initial_presentation_pass)
            preserve_contents = false;
        else
            throw std::runtime_error("No presentation contents to preserve in this frame");
    }
    m_skipped_initial_presentation_pass = false;

    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];
    VkImage color_img = m_output->swapchain_images[m_output->current_image_index];
    VkImageView color_view = m_output->swapchain_image_views[m_output->current_image_index];
    auto const& depth_att = m_output->depth_attachments[m_output->current_image_index];
    bool const depth_has_stencil = has_stencil_aspect(m_output->depth_format);
    VkImageAspectFlags const depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT | (depth_has_stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);

    if (!preserve_contents)
    {
        VkImageMemoryBarrier2 barriers[2] = {};
        barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[0].srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barriers[0].srcAccessMask = VK_ACCESS_2_NONE;
        barriers[0].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[0].srcQueueFamilyIndex = barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[0].image = color_img;
        barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[1].srcStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        barriers[1].srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barriers[1].dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        barriers[1].dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barriers[1].srcQueueFamilyIndex = barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[1].image = depth_att.image;
        barriers[1].subresourceRange = {depth_aspect, 0, 1, 0, 1};

        VkDependencyInfo dep = {};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = 2;
        dep.pImageMemoryBarriers = barriers;
        vkCmdPipelineBarrier2(cmd, &dep);
    }
    else
    {
        VkMemoryBarrier2 mem = {};
        mem.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mem.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        mem.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        mem.dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        mem.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkDependencyInfo dep = {};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &mem;
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    m_pass_color_formats.resize(1);
    m_pass_color_formats[0] = u32(m_output->swapchain_format);

    VkRenderingAttachmentInfo color_info = {};
    color_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color_info.imageView = color_view;
    color_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color_info.loadOp = preserve_contents ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    std::memcpy(color_info.clearValue.color.float32, m_output->clear_color, sizeof(float) * 4);

    VkRenderingAttachmentInfo depth_info = {};
    depth_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth_info.imageView = depth_att.view;
    depth_info.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_info.loadOp = preserve_contents ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth_info.clearValue.depthStencil = {1.0f, 0};

    VkRenderingInfo rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.flags = secondary_contents ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0;
    rendering.renderArea = {{0, 0}, m_output->swapchain_extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color_info;
    rendering.pDepthAttachment = &depth_info;
    rendering.pStencilAttachment = depth_has_stencil ? &depth_info : nullptr;
    vkCmdBeginRendering(cmd, &rendering);

    m_pass_active = m_presentation_pass = true;
    m_pass_secondary_only = secondary_contents;
    m_pass_allows_secondary = secondary_contents;
    m_pass_has_stencil = depth_has_stencil;
    m_pass_extent = m_output->swapchain_extent;
    m_pass_depth_format = m_output->depth_format;
    m_pass_samples = 1;
    invalidate_pass_bindings();
    if (!secondary_contents)
        set_pass_viewport();
}

void vulkan_backend::begin_render_pass(rhi::render_pass_desc const& desc)
{
    begin_render_pass_impl(desc, false, false);
}

void vulkan_backend::begin_render_pass_secondary(rhi::render_pass_desc const& desc)
{
    begin_render_pass_impl(desc, true, false);
}

void vulkan_backend::begin_render_pass_secondary_inline(rhi::render_pass_desc const& desc)
{
    if (!m_inline_secondary_supported)
        throw std::runtime_error("Inline + secondary dynamic rendering requires VK_KHR_maintenance7");
    begin_render_pass_impl(desc, true, true);
}

void vulkan_backend::begin_render_pass_impl(rhi::render_pass_desc const& desc, bool secondary_contents, bool allow_inline)
{
    if (!m_recording || m_pass_active || m_deferred_presentation_pass || desc.colors.size() > 4 || (desc.colors.empty() && !desc.depth.texture))
        throw std::runtime_error("Invalid render pass boundary/attachment count");
    if (m_cached_max_color_attachments == 0)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(m_physical_device, &properties);
        m_cached_max_color_attachments = properties.limits.maxColorAttachments;
    }
    if (desc.colors.size() > m_cached_max_color_attachments)
        throw std::runtime_error("MRT exceeds device limits");

    std::array<rhi::rhi_texture_handle, 10> unique{};
    u32 unique_count = 0;
    VkExtent2D extent = {};
    u32 samples = 0;
    std::array<VkRenderingAttachmentInfo, 4> color_infos{};
    std::array<u32, 4> color_formats{};
    u32 color_count = 0;
    VkRenderingAttachmentInfo depth_info = {};
    VkFormat depth_vk_format = VK_FORMAT_UNDEFINED;
    bool depth_has_stencil = false;

    auto build_attachment = [&](rhi::rhi_texture_handle handle, rhi::rhi_texture_handle resolve_handle, rhi::attachment_load load, rhi::attachment_store store, bool is_depth, VkClearValue clear, VkFormat& fmt_out)
    {
        auto* t = m_textures.get(handle);
        bool const duplicate = std::find(unique.begin(), unique.begin() + unique_count, handle) != unique.begin() + unique_count;
        if (!duplicate && unique_count < unique.size())
            unique[unique_count++] = handle;
        bool const read_only_depth = is_depth && t && t->state == rhi::resource_state::depth_read && load == rhi::attachment_load::load && store == rhi::attachment_store::store;
        if (!t || duplicate || t->description.usage != (is_depth ? rhi::texture_usage::depth_stencil : rhi::texture_usage::render_target)
            || (!read_only_depth && t->state != (is_depth ? rhi::resource_state::depth_write : rhi::resource_state::render_target)))
            throw std::runtime_error("Invalid/aliased/untransitioned render pass attachment");
        validate_attachment_ops(load, store, t->contents_valid);
        if (!extent.width)
            extent = {t->width, t->height};
        if (extent.width != t->width || extent.height != t->height)
            throw std::runtime_error("Mismatched attachment dimensions");
        if (samples && samples != t->description.samples)
            throw std::runtime_error("Mismatched attachment sample counts");
        samples = t->description.samples;
        fmt_out = t->format;
        VkRenderingAttachmentInfo att = {};
        att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        att.imageView = t->view;
        att.imageLayout = scope(t->state, is_depth).layout;
        att.resolveMode = VK_RESOLVE_MODE_NONE;
        if (resolve_handle != RHI_INVALID_HANDLE)
        {
            auto* rt = m_textures.get(resolve_handle);
            bool const res_dup = std::find(unique.begin(), unique.begin() + unique_count, resolve_handle) != unique.begin() + unique_count;
            if (!res_dup && unique_count < unique.size())
                unique[unique_count++] = resolve_handle;
            if (!rt || res_dup || t->description.samples <= 1 || rt->description.samples != 1
                || rt->description.usage != t->description.usage || rt->format != t->format
                || rt->width != t->width || rt->height != t->height
                || rt->state != (is_depth ? rhi::resource_state::depth_write : rhi::resource_state::render_target))
                throw std::runtime_error("Invalid/untransitioned MSAA resolve attachment");
            att.resolveMode = is_depth ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_AVERAGE_BIT;
            att.resolveImageView = rt->view;
            att.resolveImageLayout = scope(rt->state, is_depth).layout;
        }
        att.loadOp = load_op(load);
        att.storeOp = read_only_depth ? VK_ATTACHMENT_STORE_OP_NONE : store_op(store);
        att.clearValue = clear;
        return att;
    };

    for (auto const& color : desc.colors)
    {
        VkClearValue clear = {};
        for (unsigned i = 0; i < 4; ++i)
        {
            if (!std::isfinite(color.clear[i]))
                throw std::runtime_error("Non-finite color clear");
            clear.color.float32[i] = color.clear[i];
        }
        VkFormat fmt = VK_FORMAT_UNDEFINED;
        color_infos[color_count] = build_attachment(color.texture, color.resolve_texture, color.load, color.store, false, clear, fmt);
        color_formats[color_count] = u32(fmt);
        ++color_count;
    }
    if (desc.depth.texture)
    {
        if (!std::isfinite(desc.depth.clear_depth) || desc.depth.clear_depth < 0 || desc.depth.clear_depth > 1 || desc.depth.clear_stencil > 255)
            throw std::runtime_error("Invalid depth/stencil clear");
        VkClearValue clear = {};
        clear.depthStencil = {desc.depth.clear_depth, desc.depth.clear_stencil};
        depth_info = build_attachment(desc.depth.texture, desc.depth.resolve_texture, desc.depth.load, desc.depth.store, true, clear, depth_vk_format);
        depth_has_stencil = has_stencil_aspect(depth_vk_format);
    }

    auto retained = desc;
    VkRenderingInfo rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.flags = secondary_contents
        ? (VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT | (allow_inline ? VK_RENDERING_CONTENTS_INLINE_BIT_KHR : 0u))
        : 0u;
    rendering.renderArea = {{0, 0}, extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = color_count;
    rendering.pColorAttachments = color_count ? color_infos.data() : nullptr;
    rendering.pDepthAttachment = desc.depth.texture ? &depth_info : nullptr;
    rendering.pStencilAttachment = depth_has_stencil ? &depth_info : nullptr;
    vkCmdBeginRendering(m_frames->command_buffers[m_frames->current_frame], &rendering);

    m_pass_active = true;
    m_presentation_pass = false;
    m_pass_secondary_only = secondary_contents && !allow_inline;
    m_pass_allows_secondary = secondary_contents;
    m_pass_has_stencil = depth_has_stencil;
    m_pass_extent = extent;
    m_pass_color_formats.assign(color_formats.begin(), color_formats.begin() + color_count);
    m_pass_description = std::move(retained);
    m_pass_depth_format = desc.depth.texture ? u32(depth_vk_format) : 0;
    m_pass_samples = samples;
    invalidate_pass_bindings();
    if (!m_pass_secondary_only)
        set_pass_viewport();
}

void vulkan_backend::execute_secondary_commands(std::span<VkCommandBuffer const> buffers)
{
    if (!m_recording || !m_pass_active || !m_pass_allows_secondary)
        throw std::runtime_error("Secondary command buffers require an active secondary render pass");
    if (buffers.empty())
        return;
    vkCmdExecuteCommands(
        m_frames->command_buffers[m_frames->current_frame],
        static_cast<uint32_t>(buffers.size()),
        buffers.data());
    invalidate_pass_bindings();
    if (!m_pass_secondary_only)
        set_pass_viewport();
}

VkCommandBuffer vulkan_backend::active_command_buffer() const noexcept
{
    return (m_recording && m_frames) ? m_frames->command_buffers[m_frames->current_frame] : VK_NULL_HANDLE;
}

void vulkan_backend::finish_external_inline_commands()
{
    if (!m_recording)
        return;
    invalidate_pass_bindings();
    if (m_pass_active && !m_pass_secondary_only)
        set_pass_viewport();
}

void vulkan_backend::clear_color(float r, float g, float b, float a)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active || m_pass_secondary_only || m_pass_color_formats.empty())
        return;

    VkClearAttachment attachment = {};
    attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    attachment.clearValue.color = {{r, g, b, a}};

    VkClearRect rect = {};
    rect.rect = {{0, 0}, m_pass_extent};
    rect.layerCount = 1;
    vkCmdClearAttachments(m_frames->command_buffers[m_frames->current_frame], 1, &attachment, 1, &rect);
}

void vulkan_backend::clear_depth(float depth)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active || m_pass_depth_format == 0
        || m_pass_extent.width == 0 || m_pass_extent.height == 0)
        return;

    VkClearAttachment attachment = {};
    attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    attachment.clearValue.depthStencil = {depth, 0};

    VkClearRect rect = {};
    rect.rect = {{0, 0}, m_pass_extent};
    rect.baseArrayLayer = 0;
    rect.layerCount = 1;

    vkCmdClearAttachments(m_frames->command_buffers[m_frames->current_frame], 1, &attachment, 1, &rect);
}

void vulkan_backend::clear_depth_rect(u32 x, u32 y, u32 width, u32 height, float depth)
{
    flush_deferred_presentation_pass();
    if (!m_recording || !m_pass_active || m_pass_depth_format == 0
        || width == 0 || height == 0 || x >= m_pass_extent.width || y >= m_pass_extent.height)
        return;

    u32 const w = std::min(width, m_pass_extent.width - x);
    u32 const h = std::min(height, m_pass_extent.height - y);
    if (w == 0 || h == 0)
        return;

    VkClearAttachment attachment = {};
    attachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    attachment.clearValue.depthStencil = {depth, 0};

    VkClearRect rect = {};
    rect.rect = {{static_cast<int32_t>(x), static_cast<int32_t>(y)}, {w, h}};
    rect.baseArrayLayer = 0;
    rect.layerCount = 1;

    vkCmdClearAttachments(m_frames->command_buffers[m_frames->current_frame], 1, &attachment, 1, &rect);
}

void vulkan_backend::end_render_pass()
{
    if (m_recording && m_deferred_presentation_pass && !m_pass_active)
    {
        m_deferred_presentation_pass = false;
        m_skipped_initial_presentation_pass = true;
        invalidate_pass_bindings();
        return;
    }
    if (!m_recording || !m_pass_active)
        throw std::runtime_error("No active render pass");
    vkCmdEndRendering(m_frames->command_buffers[m_frames->current_frame]);
    if (!m_presentation_pass)
    {
        for (auto const& a : m_pass_description.colors)
        {
            m_textures.get(a.texture)->contents_valid = a.store == rhi::attachment_store::store && a.load != rhi::attachment_load::discard;
            if (auto* rt = m_textures.get(a.resolve_texture))
                rt->contents_valid = true;
        }
        if (auto* t = m_textures.get(m_pass_description.depth.texture))
            t->contents_valid = m_pass_description.depth.store == rhi::attachment_store::store && m_pass_description.depth.load != rhi::attachment_load::discard;
        if (auto* rt = m_textures.get(m_pass_description.depth.resolve_texture))
            rt->contents_valid = true;
    }
    else
    {
        m_presentation_contents = true;
    }
    m_pass_active = m_presentation_pass = m_pass_has_stencil = m_pass_secondary_only = m_pass_allows_secondary = false;
    m_pass_description = {};
    invalidate_pass_bindings();
}

void vulkan_backend::resolve_texture(rhi::rhi_texture_handle source, rhi::rhi_texture_handle destination)
{
    auto* src = m_textures.get(source);
    auto* dst = m_textures.get(destination);
    if (!m_recording || m_pass_active || m_deferred_presentation_pass || !src || !dst || source == destination || !src->contents_valid
        || src->description.usage != rhi::texture_usage::render_target || dst->description.usage != rhi::texture_usage::render_target
        || src->description.samples <= 1 || dst->description.samples != 1 || src->format != dst->format
        || src->width != dst->width || src->height != dst->height)
        throw std::runtime_error("Resolve requires matching multisample/single-sample color targets outside a pass");

    transition_texture(source, rhi::resource_state::copy_src);
    transition_texture(destination, rhi::resource_state::copy_dst);
    VkImageResolve region = {};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {src->width, src->height, 1};
    vkCmdResolveImage(m_frames->command_buffers[m_frames->current_frame], src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    dst->contents_valid = true;
    transition_texture(source, rhi::resource_state::shader_resource);
    transition_texture(destination, rhi::resource_state::shader_resource);
}

void vulkan_backend::copy_depth_tile(
    rhi::rhi_texture_handle source, u32 src_x, u32 src_y,
    rhi::rhi_texture_handle destination, u32 dst_x, u32 dst_y,
    u32 width, u32 height)
{
    if (!width || !height)
        return;
    auto* src = m_textures.get(source);
    auto* dst = m_textures.get(destination);
    if (!m_recording || m_pass_active || m_deferred_presentation_pass || !src || !dst || !src->contents_valid
        || src->description.usage != rhi::texture_usage::depth_stencil
        || dst->description.usage != rhi::texture_usage::depth_stencil
        || src->description.samples != 1 || dst->description.samples != 1
        || src->format != dst->format
        || src_x + width > src->width || src_y + height > src->height
        || dst_x + width > dst->width || dst_y + height > dst->height)
        throw std::runtime_error("Depth tile copy requires matching single-sample depth targets with valid bounds outside a pass");

    transition_texture(source, rhi::resource_state::copy_src);
    transition_texture(destination, rhi::resource_state::copy_dst);
    VkImageCopy region = {};
    region.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    region.srcOffset = {static_cast<int32_t>(src_x), static_cast<int32_t>(src_y), 0};
    region.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    region.dstOffset = {static_cast<int32_t>(dst_x), static_cast<int32_t>(dst_y), 0};
    region.extent = {width, height, 1};
    vkCmdCopyImage(
        m_frames->command_buffers[m_frames->current_frame],
        src->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &region);
    dst->contents_valid = true;
}

void vulkan_backend::copy_buffer_to_texture(rhi::rhi_buffer_handle src_buf, rhi::rhi_texture_handle dst_tex)
{
    auto* src = m_buffers.get(src_buf);
    auto* dst = m_textures.get(dst_tex);
    if (!m_recording || m_pass_active || m_deferred_presentation_pass || !src || !dst
        || src->type != rhi::buffer_type::structured
        || dst->description.usage != rhi::texture_usage::sampled
        || dst->description.samples != 1
        || dst->description.mip_levels != 1
        || dst->description.array_layers != 1)
        throw std::runtime_error("Buffer-to-texture copy requires structured buffer and single-mip sampled 2D texture outside a pass");

    size_t const required_bytes = size_t(dst->width) * dst->height
        * sampled_texture_block(dst->description.pixel_format).bytes;
    if (src->size < required_bytes)
        throw std::runtime_error("Buffer-to-texture source buffer is smaller than destination texture");

    VkCommandBuffer cmd = m_frames->command_buffers[m_frames->current_frame];

    VkBufferMemoryBarrier2 buf_barrier = {};
    buf_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
    buf_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    buf_barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    buf_barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    buf_barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    buf_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    buf_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    buf_barrier.buffer = src->buffer;
    buf_barrier.offset = 0;
    buf_barrier.size = required_bytes;

    VkImageMemoryBarrier2 pre_img = {};
    pre_img.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    if (dst->state == rhi::resource_state::shader_resource)
    {
        pre_img.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        pre_img.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        pre_img.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    else
    {
        pre_img.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        pre_img.srcAccessMask = VK_ACCESS_2_NONE;
        pre_img.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    pre_img.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    pre_img.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    pre_img.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    pre_img.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre_img.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre_img.image = dst->image;
    pre_img.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    VkDependencyInfo pre_dep = {};
    pre_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    pre_dep.bufferMemoryBarrierCount = 1;
    pre_dep.pBufferMemoryBarriers = &buf_barrier;
    pre_dep.imageMemoryBarrierCount = 1;
    pre_dep.pImageMemoryBarriers = &pre_img;
    vkCmdPipelineBarrier2(cmd, &pre_dep);

    VkBufferImageCopy region = {};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {dst->width, dst->height, 1};
    vkCmdCopyBufferToImage(cmd, src->buffer, dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier2 post_img = {};
    post_img.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    post_img.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    post_img.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    post_img.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    post_img.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    post_img.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    post_img.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    post_img.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post_img.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post_img.image = dst->image;
    post_img.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    VkDependencyInfo post_dep = {};
    post_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    post_dep.imageMemoryBarrierCount = 1;
    post_dep.pImageMemoryBarriers = &post_img;
    vkCmdPipelineBarrier2(cmd, &post_dep);

    dst->state = rhi::resource_state::shader_resource;
    dst->contents_valid = true;
    m_material_dirty = true;
}

} // namespace xray::render::vulkan
