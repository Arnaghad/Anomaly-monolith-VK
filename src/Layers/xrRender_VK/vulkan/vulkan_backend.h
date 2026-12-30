#pragma once

#include "rhi/rhi_backend.h"
#include "rhi/rhi_enums.h"
#include "vulkan/pipeline_key.h"
#include "vulkan/vulkan_memory.h"
#include "vulkan/vulkan_performance.h"
#include "vulkan/vulkan_presentation_output.h"
#include "vulkan/vulkan_resources.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace xray::render::vulkan
{

static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 3;

class XRAY_RENDER_VK_API vulkan_backend : public rhi::rhi_backend
{
public:
    vulkan_backend();
    ~vulkan_backend() override;

    vulkan_backend(vulkan_backend const&) = delete;
    vulkan_backend& operator=(vulkan_backend const&) = delete;

    std::shared_ptr<presentation_output> output() const { return m_output; }
    std::shared_ptr<presentation_output> create_output(pal::native_surface_handle);
    void adopt_output(std::shared_ptr<presentation_output> const&);
    std::vector<std::shared_ptr<presentation_output>> outputs() const;
    void select_output(std::shared_ptr<presentation_output> const&);
    void close_output(std::shared_ptr<presentation_output> const&);
    size_t output_count() const { return m_outputs.size(); }

    struct captured_frame
    {
        u32 width = 0;
        u32 height = 0;
        std::vector<unsigned char> bgra;
    };
    captured_frame capture_frame();

    void record_async_luminance_readback(rhi::rhi_texture_handle tex, float tag);
    bool try_read_async_luminance(std::vector<u8>& out_rgba, u32& out_w, u32& out_h, float& out_tag);
    void reset_async_luminance() noexcept;

    bool supports_samples(rhi::format, u32) const;
    u32 raster_subpixel_bits() const;

    void resolve_texture(rhi::rhi_texture_handle, rhi::rhi_texture_handle) override;
    void copy_depth_tile(
        rhi::rhi_texture_handle src, u32 src_x, u32 src_y,
        rhi::rhi_texture_handle dst, u32 dst_x, u32 dst_y,
        u32 width, u32 height);
    void copy_buffer_to_texture(rhi::rhi_buffer_handle src_buf, rhi::rhi_texture_handle dst_tex);
    void dispatch_compute_buffers(rhi::rhi_shader_handle, rhi::rhi_buffer_handle const*, u32, rhi::rhi_buffer_handle, u32, u32, u32) override;
    void dispatch_compute_skinning(
        rhi::rhi_shader_handle shader_handle,
        rhi::rhi_buffer_handle source_ssbo,
        rhi::rhi_buffer_handle dest_ssbo,
        void const* header_data, size_t header_size,
        void const* bone_data, size_t bone_bytes,
        bool reuse_last_bones,
        u32 group_x, u32 group_y, u32 group_z);
    void compute_to_vertex_barrier(rhi::rhi_buffer_handle) override;
    void compute_to_vertex_barriers(rhi::rhi_buffer_handle const* handles, u32 count) override;
    void update_buffer_inline(rhi::rhi_buffer_handle handle, u64 offset, void const* data, u64 size);
    void bind_instance_vertex_buffer(rhi::rhi_buffer_handle handle, u32 offset = 0);
    void draw_indirect(rhi::rhi_buffer_handle indirect_buffer, u64 offset = 0);
    void warm_streaming_pools() noexcept;
    u32 register_bindless_texture(rhi::rhi_texture_handle) override;
    bool supports_bindless() const override { return m_bindless_enabled; }
    bool supports_draw_indirect_count() const noexcept { return m_draw_indirect_count_enabled; }
    void set_owner_thread(std::uint64_t tid) noexcept { m_owner_thread.store(tid, std::memory_order_release); }
    std::uint64_t owner_thread() const noexcept { return m_owner_thread.load(std::memory_order_acquire); }
    bool synchronization2_enabled() const { return m_synchronization2_enabled; }
    bool dynamic_rendering_enabled() const { return m_dynamic_rendering_enabled; }
    bool bc_textures_enabled() const { return m_bc_textures_enabled; }
    u32 bindless_2d_capacity() const noexcept { return m_bindless_2d_capacity; }
    u32 bindless_cube_capacity() const noexcept { return m_bindless_cube_capacity; }
    u64 submitted_serial() const noexcept { return m_submitted_serial; }
    u64 completed_serial() const noexcept { return m_completed_serial; }
    std::array<size_t, 2> capture_storage() const;

    static constexpr u32 k_gpu_stage_count = 12;
    struct begin_frame_timings
    {
        double wait_flight_ms = 0.0;
        double acquire_ms = 0.0;
        double wait_image_ms = 0.0;
    };
    begin_frame_timings last_begin_frame_timings() const noexcept { return m_last_begin_timings; }
    double last_end_wait_image_ms() const noexcept { return m_last_end_wait_image_ms; }
    struct swapchain_info
    {
        u32 image_count = 0;
        u32 min_images = 0;
        u32 max_images = 0;
        int present_mode = -1;
    };
    swapchain_info last_swapchain_info() const noexcept { return m_swapchain_info; }
    void enable_performance_timestamps();
    void mark_gpu_stage(u32 stage_index);
    std::array<double, k_gpu_stage_count> gpu_stage_deltas_ms() const noexcept;
    performance_snapshot performance() const;
    heap_budget_snapshot memory_heaps() const;

    // --- rhi::rhi_backend interface ---
    bool initialize(pal::native_surface_handle surface = {}) override;
    void shutdown() noexcept override;

    rhi::rhi_buffer_handle create_buffer(rhi::buffer_type type, size_t size, const void* data) override;
    void destroy_buffer(rhi::rhi_buffer_handle handle) override;
    void update_buffer(rhi::rhi_buffer_handle, void const*, size_t) override;

    rhi::rhi_texture_handle create_texture(rhi::texture_type type, u32 width, u32 height, rhi::format fmt, bool mipmaps) override;
    void destroy_texture(rhi::rhi_texture_handle handle) override;
    rhi::rhi_texture_handle create_texture(rhi::texture_desc const&, std::vector<rhi::texture_subresource_data> const&) override;
    void update_texture(rhi::rhi_texture_handle, std::vector<rhi::texture_subresource_data> const&) override;
    rhi::rhi_sampler_handle create_sampler(rhi::sampler_desc const&) override;
    void destroy_sampler(rhi::rhi_sampler_handle) override;
    void bind_sampler(u32, rhi::rhi_sampler_handle) override;

    rhi::rhi_shader_handle create_shader(rhi::shader_stage stage, const void* bytecode, size_t size, char const* entry = "main") override;
    void destroy_shader(rhi::rhi_shader_handle handle) override;

    void bind_vertex_buffer(rhi::rhi_buffer_handle handle, u32 offset) override;
    void bind_index_buffer(rhi::rhi_buffer_handle handle, u32 offset, rhi::index_format type = rhi::index_format::uint16) override;
    void set_vertex_layout(rhi::vertex_input_layout const& layout) override;
    void bind_constant_buffer(u32 slot, rhi::rhi_buffer_handle handle) override;
    void bind_texture(u32 slot, rhi::rhi_texture_handle handle) override;
    void bind_shader(rhi::shader_stage stage, rhi::rhi_shader_handle handle) override;
    void push_fragment_constants(u32 const (&values)[4]);

    struct indexed_draw_item
    {
        rhi::rhi_buffer_handle vb = RHI_INVALID_HANDLE;
        rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
        u32 index_count = 0;
        u32 first_index = 0;
        int32_t vertex_offset = 0;
    };

    void draw(u32 vertex_count, u32 start_vertex) override;
    void draw_indexed(u32 index_count, u32 start_index, u32 start_vertex) override;
    void draw_indexed_batch(std::span<indexed_draw_item const> items);
    void draw_indexed_indirect_count(
        rhi::rhi_buffer_handle vb,
        rhi::rhi_buffer_handle ib,
        rhi::rhi_buffer_handle indirect_buf,
        u64 indirect_offset,
        rhi::rhi_buffer_handle count_buf,
        u64 count_offset,
        u32 max_draw_count,
        u32 stride = 20u);
    void draw_transient_vertices(void const* data, size_t byte_size, u32 vertex_count);
    void bind_transient_buffers(void const* vertices, size_t vertex_bytes, void const* indices, size_t index_bytes,
        rhi::index_format index_fmt = rhi::index_format::uint16);
    void draw_transient_indexed_cmd(u32 index_count, u32 first_index, int32_t vertex_offset);

    void set_viewport(float x, float y, float width, float height) override;
    void clear_render_target(rhi::format fmt, float r, float g, float b, float a) override;
    void clear_color(float r, float g, float b, float a);
    void clear_depth(float depth = 1.0f);
    void clear_depth_rect(u32 x, u32 y, u32 width, u32 height, float depth = 1.0f);

    bool begin_frame() override;
    bool end_frame() override;
    void begin_render_pass(rhi::render_pass_desc const&) override;
    void end_render_pass() override;
    void begin_presentation_pass(bool preserve_contents = false) override;
    void begin_render_pass_secondary(rhi::render_pass_desc const& desc);
    void begin_render_pass_secondary_inline(rhi::render_pass_desc const& desc);
    void begin_presentation_pass_secondary(bool preserve_contents = false);
    void execute_secondary_commands(std::span<VkCommandBuffer const> buffers);
    VkCommandBuffer active_command_buffer() const noexcept;
    void finish_external_inline_commands();
    bool supports_inline_secondary() const noexcept { return m_inline_secondary_supported; }

    void begin_upload_batch();
    void flush_upload_batch();
    void end_upload_batch();

    void load_pipeline_cache(std::filesystem::path const& path);
    void save_pipeline_cache() const;

    VkDevice vk_device() const noexcept { return m_device; }
    VkPhysicalDevice vk_physical_device() const noexcept { return m_physical_device; }
    uint32_t graphics_queue_family() const noexcept { return m_graphics_queue_family_index; }
    VkPipelineLayout pipeline_layout() const noexcept { return m_pipeline_layout; }
    VkDescriptorSetLayout descriptor_set_layout(u32 set) const noexcept { return set < 4 ? m_descriptor_layouts[set] : VK_NULL_HANDLE; }
    VkDescriptorSet bindless_descriptor_set() const noexcept { return m_bindless_enabled ? m_bindless_set : VK_NULL_HANDLE; }
    u32 current_frame_index() const noexcept { return m_frames ? m_frames->current_frame : 0; }
    VkExtent2D current_pass_extent() const noexcept { return m_pass_extent; }
    std::vector<VkFormat> current_pass_color_formats() const;
    VkFormat current_pass_depth_format() const noexcept { return static_cast<VkFormat>(m_pass_depth_format); }
    bool current_pass_has_stencil() const noexcept { return m_pass_has_stencil; }
    u32 current_pass_samples() const noexcept { return m_pass_samples; }
    VkDeviceSize uniform_alignment() const noexcept { return m_uniform_alignment; }
    VkPipeline resolve_pipeline_for_pass(pipeline_key const& key);
    bool get_buffer_vk(rhi::rhi_buffer_handle h, VkBuffer& buf, VkDeviceSize& size) const;
    bool get_texture_vk(rhi::rhi_texture_handle h, VkImageView& view, VkImageLayout& layout) const;
    bool get_sampler_vk(rhi::rhi_sampler_handle h, VkSampler& sampler) const;
    rhi::rhi_texture_handle fallback_texture_handle() const noexcept { return m_fallback_texture; }
    rhi::rhi_sampler_handle fallback_sampler_handle() const noexcept { return m_fallback_sampler; }
    void wait_idle() const;

    void transition_texture(rhi::rhi_texture_handle, rhi::resource_state) override;
    size_t pending_pass_objects() const { return 0; }
    size_t pipeline_count() const { return m_pipeline_map.size(); }
    bool present() override;
    void resize_swapchain(u32 width, u32 height) override;
    void set_vsync(bool enabled);
    bool vsync_enabled() const noexcept { return m_vsync_enabled; }
    void set_hdr10_enabled(bool enabled);
    bool hdr10_requested() const noexcept { return m_hdr10_requested; }
    bool hdr10_active() const noexcept { return m_output && m_output->hdr10_active; }
    u32 max_msaa_samples() const noexcept;
    u32 clamp_msaa_samples(u32 requested) const noexcept;
    u64 device_local_memory_bytes() const noexcept { return m_device_local_memory_bytes; }
    bool tessellation_supported() const noexcept { return m_tessellation_supported; }

    void set_topology(rhi::topology topo) override;
    void set_rasterizer_state(rhi::fill_mode fill, rhi::cull_mode cull) override;
    void set_depth_bias(float constant, float slope) override;
    void set_depth_stencil_state(bool depth_enable, bool depth_write, rhi::comparison_func func) override;
    void set_stencil_state(bool enable, u32 reference = 0, u32 read_mask = 255, u32 write_mask = 255,
        rhi::comparison_func compare = rhi::comparison_func::always, rhi::stencil_op pass = rhi::stencil_op::keep) override;
    void set_blend_state(bool enable, rhi::blend src, rhi::blend dst, rhi::blend_op op) override;
    void set_alpha_to_coverage(bool enable);
    void set_scissor(u32 x, u32 y, u32 width, u32 height) override;

    std::array<size_t, 4> material_capacity() const
    {
        return {m_frames->materials[0].pools.size(), m_frames->materials[0].uniforms.size(),
            m_frames->materials[1].pools.size(), m_frames->materials[1].uniforms.size()};
    }
    std::array<size_t, 5> resource_counts() const
    {
        return {m_buffers.active_count(), m_shaders.active_count(), m_textures.active_count(), m_samplers.active_count(), m_retired_buffers.size()};
    }
    std::array<size_t, 5> retired_resource_counts() const
    {
        return {m_retired_buffers.size(), m_retired_shaders.size(), m_retired_pipelines.size(), m_retired_textures.size(), m_retired_samplers.size()};
    }

    static constexpr u32 MAX_BINDLESS_2D = 8192;
    static constexpr u32 MAX_BINDLESS_CUBE = 256;

private:
    struct memory_slab
    {
        struct free_range { VkDeviceSize offset = 0; VkDeviceSize size = 0; };
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        uint32_t memory_type = 0;
        bool is_image = false;
        bool host_visible = false;
        void* mapped = nullptr;
        u32 live_count = 0;
        std::vector<free_range> free_ranges;
    };
    std::vector<memory_slab> m_memory_slabs;
    VkResult allocate_memory(VkMemoryAllocateInfo const&, VkDeviceMemory&);
    void free_memory(VkDeviceMemory) noexcept;
    VkResult allocate_submemory(VkMemoryRequirements const& req, uint32_t memory_type, bool is_image, bool host_visible,
        VkDeviceMemory& out_memory, VkDeviceSize& out_offset, VkDeviceSize& out_size, u32& out_slab, void*& out_mapped);
    VkResult allocate_device_submemory(VkMemoryRequirements const& req, bool is_image, bool allow_system_fallback,
        VkDeviceMemory& out_memory, VkDeviceSize& out_offset, VkDeviceSize& out_size, u32& out_slab, void*& out_mapped);
    void free_submemory(VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, u32 slab, void* mapped) noexcept;
    void release_empty_slabs() noexcept;
    void cleanup_memory_slabs() noexcept;
    void free_buffer(vulkan_buffer_entry const&) noexcept;
    void free_texture(vulkan_texture_entry const&) noexcept;
    std::map<VkDeviceMemory, VkDeviceSize> m_memory_allocations;
    device_memory_statistics m_memory_statistics;
    bool m_performance_enabled = false;
    uint32_t m_timestamp_valid_bits = 0;
    float m_timestamp_period = 0;
    uint64_t m_frame_started_ns = 0, m_pipeline_creations = 0, m_pipeline_creation_ns = 0, m_device_idle_calls = 0;
    uint64_t m_mid_frame_sync_uploads = 0, m_async_prepass_uploads = 0, m_surface_caps_queries = 0;
    begin_frame_timings m_last_begin_timings{};
    double m_last_end_wait_image_ms = 0.0;
    swapchain_info m_swapchain_info{};
    void read_frame_timestamp(u32 slot);
    void prepare_frame_timestamps();
    void begin_frame_timestamp(VkCommandBuffer);

    struct capture_slot
    {
        vulkan_buffer_entry buffer;
        bool coherent = false;
        u32 width = 0, height = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
    };
    void record_capture(VkCommandBuffer);
    void cleanup_capture() noexcept;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debug_messenger = VK_NULL_HANDLE;
    bool m_surface_maintenance_enabled = false;
    bool m_present_fences_enabled = false;
    bool m_bc_textures_enabled = false;
    float m_max_sampler_anisotropy = 1.0f;
    bool m_non_solid_enabled = false;
    bool m_shader_demote_enabled = false;
    bool m_bindless_enabled = false;
    bool m_synchronization2_enabled = false;
    bool m_dynamic_rendering_enabled = false;
    bool m_inline_secondary_supported = false;
    bool m_multi_draw_indirect_enabled = false;
    bool m_draw_indirect_count_enabled = false;
    u32 m_max_draw_indirect_count = 1;
    PFN_vkCmdDrawIndexedIndirectCount m_pfn_cmd_draw_indexed_indirect_count = nullptr;
    u32 m_bindless_2d_capacity = 0;
    u32 m_bindless_cube_capacity = 0;

    VkPhysicalDevice m_physical_device = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties m_physical_device_properties = {};
    VkPhysicalDeviceMemoryProperties m_memory_properties = {};
    bool m_is_discrete_gpu = false;
    u64 m_device_local_memory_bytes = 0;
    bool m_logged_system_ram_fallback = false;
    std::unordered_map<VkFormat, VkFormatProperties> m_format_properties_cache;
    VkFormatProperties cached_format_properties(VkFormat format);
    VkDeviceSize device_slab_size() const noexcept;
    VkDeviceSize host_slab_size() const noexcept;
    VkDeviceSize dedicated_alloc_threshold() const noexcept;
    VkDeviceSize frame_staging_slab_size() const noexcept;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphics_queue = VK_NULL_HANDLE;
    VkQueue m_present_queue = VK_NULL_HANDLE;
    uint32_t m_graphics_queue_family_index = UINT32_MAX;
    uint32_t m_present_queue_family_index = UINT32_MAX;

    bool m_recording = false;
    bool m_initialized = false;
    bool m_frame_submitted = false;

    std::shared_ptr<presentation_output> m_output = std::make_shared<presentation_output>();

    handle_pool<vulkan_buffer_entry> m_buffers;
    handle_pool<vulkan_texture_entry> m_textures;
    handle_pool<vulkan_sampler_entry> m_samplers;
    handle_pool<vulkan_shader_entry> m_shaders;

    using pipeline_state_desc = pipeline_key;
    pipeline_state_desc m_current_state;
    VkPipelineLayout m_pipeline_layout = VK_NULL_HANDLE;
    VkPipelineCache m_pipeline_cache = VK_NULL_HANDLE;
    std::filesystem::path m_pipeline_cache_path;
    mutable std::shared_mutex m_pipeline_mutex;
    std::unordered_map<pipeline_key, VkPipeline, pipeline_key_hash> m_pipeline_map;

    bool m_upload_batch_active = false;
    VkCommandBuffer m_upload_batch_cmd = VK_NULL_HANDLE;
    std::vector<vulkan_buffer_entry> m_upload_batch_staging;
    VkDeviceSize m_upload_batch_bytes = 0;
    bool can_record_inline_upload() const noexcept;
    bool can_record_prepass_upload() const noexcept;
    VkCommandBuffer ensure_upload_batch_cmd();
    VkCommandBuffer ensure_frame_upload_cmd();
    void flush_deferred_presentation_pass();
    bool m_deferred_presentation_pass = false;
    bool m_skipped_initial_presentation_pass = false;

    struct retired_buffer { u64 serial; vulkan_buffer_entry resource; };
    struct retired_shader { u64 serial; VkShaderModule module; };
    struct retired_pipeline { u64 serial; VkPipeline pipeline; };
    struct retired_texture { u64 serial; vulkan_texture_entry resource; u32 bindless_slot = 0; bool bindless_cube = false; };
    struct retired_sampler { u64 serial; VkSampler sampler; };
    std::list<retired_buffer> m_retired_buffers;
    std::list<retired_shader> m_retired_shaders;
    std::list<retired_pipeline> m_retired_pipelines;
    std::list<retired_texture> m_retired_textures;
    std::list<retired_sampler> m_retired_samplers;

    u64 m_pass_pair_creations = 0;
    bool m_pass_active = false, m_presentation_pass = false, m_pass_has_stencil = false, m_pass_secondary_only = false, m_pass_allows_secondary = false;
    void begin_presentation_pass_impl(bool preserve_contents, bool secondary_contents);
    void begin_render_pass_impl(rhi::render_pass_desc const& desc, bool secondary_contents, bool allow_inline = false);
    VkExtent2D m_pass_extent = {};
    rhi::render_pass_desc m_pass_description;
    std::vector<u32> m_pass_color_formats;
    u32 m_pass_depth_format = 0;
    u32 m_pass_samples = 1;
    bool m_sample_shading_enabled = false;
    bool m_presentation_contents = false;
    bool m_vsync_enabled = true;
    bool m_hdr10_requested = false;
    bool m_swapchain_colorspace_enabled = false;
    bool m_tessellation_supported = false;
    u32 m_supported_msaa_mask = 1u;
    void set_pass_viewport();
    vulkan_texture_entry allocate_attachment(rhi::texture_desc const&);
    u64 m_submitted_serial = 0, m_completed_serial = 0;
    u64 retirement_serial() const;
    void collect_retired(bool force = false) noexcept;

    rhi::rhi_buffer_handle m_bound_vb = RHI_INVALID_HANDLE;
    u32 m_bound_vb_offset = 0;
    rhi::rhi_buffer_handle m_bound_ib = RHI_INVALID_HANDLE;
    u32 m_bound_ib_offset = 0;
    rhi::index_format m_index_format = rhi::index_format::uint16;
    bool m_vb_emitted = false;
    bool m_ib_emitted = false;
    bool m_pipeline_dirty = true;
    VkPipeline m_bound_pipeline = VK_NULL_HANDLE;
    bool m_material_dirty = true;
    bool m_depth_bias_emitted = false;
    float m_bound_depth_bias_constant = 0.0f;
    float m_bound_depth_bias_slope = 0.0f;
    void invalidate_pass_bindings() noexcept
    {
        m_vb_emitted = false;
        m_ib_emitted = false;
        m_pipeline_dirty = true;
        m_bound_pipeline = VK_NULL_HANDLE;
        m_material_dirty = true;
        m_depth_bias_emitted = false;
    }

    struct uniform_chunk
    {
        vulkan_buffer_entry resource;
        VkDeviceSize cursor = 0;
        bool coherent = false;
    };
    struct material_frame
    {
        std::vector<VkDescriptorPool> pools;
        std::array<std::vector<VkDescriptorSet>, 3> descriptors_by_set;
        std::vector<VkDescriptorSet> compute_descriptors;
        std::vector<uniform_chunk> uniforms;
        std::vector<uniform_chunk> transient_vbs;
        std::vector<uniform_chunk> staging_chunks;
        std::vector<uniform_chunk> indirect_chunks;
        std::vector<uniform_chunk> compute_storage_chunks;
        size_t pool_cursor = 0, compute_descriptor_cursor = 0, uniform_cursor = 0, transient_vb_cursor = 0, staging_cursor = 0;
        size_t indirect_cursor = 0, compute_storage_cursor = 0;
        std::array<size_t, 3> descriptor_cursors = {};

        // Per-frame cached descriptor sets (avoid re-copying UBOs / re-writing unchanged sets).
        VkDescriptorSet cached_set0 = VK_NULL_HANDLE;
        rhi::rhi_buffer_handle cached_s0_handle = 0;
        u64 cached_s0_version = 0;
        bool cached_s0_valid = false;

        VkDescriptorSet cached_set1 = VK_NULL_HANDLE;
        std::array<VkImageView, 8> cached_s1_views = {};
        std::array<VkImageLayout, 8> cached_s1_layouts = {};
        VkSampler cached_s1_sampler = VK_NULL_HANDLE;
        VkSampler cached_s1_cmp = VK_NULL_HANDLE;
        u64 cached_s1_mask = 0;
        bool cached_s1_valid = false;

        VkDescriptorSet cached_set2 = VK_NULL_HANDLE;
        rhi::rhi_buffer_handle cached_s2_handle = 0;
        u64 cached_s2_version = 0;
        size_t cached_s2_size = 0;
        bool cached_s2_valid = false;

        rhi::rhi_buffer_handle cached_compute_cb_handle = 0;
        u64 cached_compute_cb_version = 0;
        VkDescriptorBufferInfo cached_compute_cb_info = {};
        bool cached_compute_cb_valid = false;
        std::array<u8, 64> cached_compute_header = {};
        size_t cached_compute_header_size = 0;
        VkDescriptorBufferInfo cached_compute_s3_info = {};
        bool cached_compute_s3_valid = false;
        VkPipeline bound_compute_pipeline = VK_NULL_HANDLE;
    };
    struct output_frames
    {
        VkCommandPool command_pool = VK_NULL_HANDLE;
        VkCommandBuffer command_buffers[MAX_FRAMES_IN_FLIGHT] = {};
        VkCommandBuffer upload_command_buffers[MAX_FRAMES_IN_FLIGHT] = {};
        bool upload_recorded[MAX_FRAMES_IN_FLIGHT] = {};
        VkSemaphore image_available[MAX_FRAMES_IN_FLIGHT] = {};
        VkFence in_flight[MAX_FRAMES_IN_FLIGHT] = {};
        u32 current_frame = 0;
        u64 serials[MAX_FRAMES_IN_FLIGHT] = {};
        material_frame materials[MAX_FRAMES_IN_FLIGHT];
        std::array<capture_slot, MAX_FRAMES_IN_FLIGHT> captures;
        struct async_readback_slot
        {
            vulkan_buffer_entry buffer;
            u32 width = 0;
            u32 height = 0;
            float tag = 0.0f;
            bool coherent = false;
            bool valid = false;
        };
        std::array<async_readback_slot, MAX_FRAMES_IN_FLIGHT> lum_readbacks;
        bool capture_enabled = false, capture_valid = false;
        u32 capture_frame = 0;
        VkQueryPool timestamps = VK_NULL_HANDLE;
        bool timestamp_pending[MAX_FRAMES_IN_FLIGHT] = {};
        u32 timestamp_stage_mask[MAX_FRAMES_IN_FLIGHT] = {};
        std::array<double, k_gpu_stage_count> last_stage_deltas_ms = {};
        output_performance_statistics performance;
    };
    struct owned_output
    {
        std::shared_ptr<presentation_output> presentation;
        std::unique_ptr<output_frames> frames;
    };
    std::vector<owned_output> m_outputs;
    output_frames m_idle_frames;
    output_frames* m_frames = &m_idle_frames;
    std::atomic<std::uint64_t> m_owner_thread{0};
    void require_output_owner() const;
    void destroy_output_objects() noexcept;
    void create_command_objects();
    std::shared_ptr<presentation_output> create_output_for(pal::native_surface_handle, std::shared_ptr<presentation_output>);

    VkDescriptorSetLayout m_descriptor_layouts[4] = {};
    VkDescriptorPool m_bindless_pool = VK_NULL_HANDLE;
    VkDescriptorSet m_bindless_set = VK_NULL_HANDLE;
    rhi::rhi_texture_handle m_fallback_cubemap = 0;
    std::unordered_map<rhi::rhi_texture_handle, u32> m_bindless_2d_slots;
    std::unordered_map<rhi::rhi_texture_handle, u32> m_bindless_cube_slots;
    std::vector<u32> m_free_bindless_2d;
    std::vector<u32> m_free_bindless_cube;
    u32 m_next_bindless_2d = 1, m_next_bindless_cube = 1;
    void write_bindless_descriptor(u32 binding, u32 slot, vulkan_texture_entry const& texture);

    VkDescriptorSetLayout m_compute_descriptor_layout = VK_NULL_HANDLE;
    VkPipelineLayout m_compute_pipeline_layout = VK_NULL_HANDLE;
    std::unordered_map<rhi::rhi_shader_handle, VkPipeline> m_compute_pipelines;
    VkPipeline get_or_create_compute_pipeline(rhi::rhi_shader_handle);

    rhi::rhi_buffer_handle m_bound_constants[2] = {};
    std::array<rhi::rhi_texture_handle, 8> m_bound_textures = {};
    rhi::rhi_texture_handle m_fallback_texture = 0;
    rhi::rhi_sampler_handle m_bound_sampler = 0, m_fallback_sampler = 0;
    rhi::rhi_sampler_handle m_bound_comparison_sampler = 0;
    float m_depth_bias_constant = 0, m_depth_bias_slope = 0;
    void bind_depth_bias();
    VkDeviceSize m_uniform_alignment = 1;
    u32 m_cached_max_vertex_stride = 0;
    u32 m_cached_max_vertex_attributes = 0;
    u32 m_cached_max_vertex_attribute_offset = 0;
    u32 m_cached_max_color_attachments = 0;
    float m_cached_max_sampler_lod_bias = 0.0f;
    void initialize_material_resources();
    void reset_material_frame();
    void cleanup_material_frames() noexcept;
    void allocate_transient_slice(void const* data, size_t byte_size, VkBuffer& out_buffer, VkDeviceSize& out_offset);
    bool allocate_frame_staging(VkDeviceSize size, VkDeviceSize alignment,
        VkBuffer& out_buffer, VkDeviceSize& out_offset, void*& out_mapped, VkDeviceMemory& out_memory, bool& out_coherent);
    void bind_material_descriptors();
    vulkan_buffer_entry allocate_host_buffer(VkDeviceSize, VkBufferUsageFlags, bool& coherent);
    void upload_to_device_buffer(VkBuffer dst, void const* data, VkDeviceSize size, bool existing_buffer = false);
    vulkan_texture_entry upload_texture(rhi::texture_desc const&, std::vector<rhi::texture_subresource_data> const&);
    VkDescriptorBufferInfo uniform_slice(void const*, size_t);
    std::vector<VkDrawIndexedIndirectCommand> m_indirect_scratch;
    bool push_indirect_commands(VkDrawIndexedIndirectCommand const* cmds, u32 count, VkBuffer& out_buf, VkDeviceSize& out_offset);
    VkDescriptorBufferInfo push_compute_storage_slice(void const* data, size_t size);

    void create_instance();
    void pick_physical_device();
    void find_queue_families();
    void create_logical_device();
    void create_window_surface();
    void create_swapchain();
    void create_depth_resource();
    void create_sync_objects();
    void cleanup_swapchain();
    bool refresh_swapchain();
    void wait_for_presentations();

    void create_pipeline_layout();
    VkPipeline get_or_create_pipeline(pipeline_state_desc const& desc);
    void destroy_all_resources();

    VkSurfaceFormatKHR choose_surface_format(const std::vector<VkSurfaceFormatKHR>& formats);
    VkPresentModeKHR choose_present_mode(const std::vector<VkPresentModeKHR>& modes);
    VkExtent2D choose_swap_extent(const VkSurfaceCapabilitiesKHR& caps);

    VkFormat find_depth_format();
    uint32_t find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags properties);
};

} // namespace xray::render::vulkan
