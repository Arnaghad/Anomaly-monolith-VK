#pragma once

#include "rhi/rhi_types.h"
#include "vulkan/vulkan_backend.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace xray::render::vulkan
{

enum class render_bucket : u32
{
    static_geom = 0,
    dynamic_ogf = 1,
    grass       = 2,
    shadows     = 3,
    particles   = 4,
    count       = 5
};

struct secondary_pass_inheritance
{
    std::vector<VkFormat> color_formats;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    bool has_stencil = false;
    u32 samples = 1;
    VkExtent2D extent = {};

    static secondary_pass_inheritance from_backend(vulkan_backend const& backend)
    {
        secondary_pass_inheritance info;
        info.color_formats = backend.current_pass_color_formats();
        info.depth_format = backend.current_pass_depth_format();
        info.has_stencil = backend.current_pass_has_stencil();
        info.samples = backend.current_pass_samples();
        info.extent = backend.current_pass_extent();
        return info;
    }
};

struct secondary_draw_cmd
{
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkBuffer vb = VK_NULL_HANDLE;
    VkDeviceSize vb_offset = 0;
    VkBuffer ib = VK_NULL_HANDLE;
    VkDeviceSize ib_offset = 0;
    VkIndexType index_type = VK_INDEX_TYPE_UINT16;
    u32 index_count = 0;
    u32 vertex_count = 0;
    u32 first_index = 0;
    int32_t vertex_offset = 0;
    u32 first_vertex = 0;

    VkRect2D scissor = {};
    bool has_scissor = false;
    bool depth_bias_enable = false;
    float depth_bias_constant = 0.0f;
    float depth_bias_slope = 0.0f;

    std::vector<u8> set0_ubo;
    std::vector<u8> set2_ubo;
    void const* set0_ptr = nullptr;
    size_t set0_size = 0;
    void const* set2_ptr = nullptr;
    size_t set2_size = 0;
    std::array<VkImageView, 8> image_views = {};
    std::array<VkImageLayout, 8> image_layouts = {};
    VkSampler sampler = VK_NULL_HANDLE;
    VkSampler comparison_sampler = VK_NULL_HANDLE;
    std::array<u32, 4> push_constants = {};
    bool has_push_constants = false;
    u8 sort_tier = 0;
    u8 depth_band = 0;
};

class XRAY_RENDER_VK_API vk_secondary_recorder
{
public:
    static constexpr size_t BUCKET_COUNT = static_cast<size_t>(render_bucket::count);

    vk_secondary_recorder() = default;
    ~vk_secondary_recorder();

    vk_secondary_recorder(vk_secondary_recorder const&) = delete;
    vk_secondary_recorder& operator=(vk_secondary_recorder const&) = delete;

    bool initialize(vulkan_backend& backend);
    void shutdown() noexcept;

    bool is_initialized() const noexcept { return m_initialized; }
    u32 worker_count() const noexcept { return static_cast<u32>(m_pool_threads.size() + 1u); }

    // Runs `fn(item_idx, worker_idx)` across the persistent worker thread pool + calling thread.
    // `worker_idx` is in `[0, worker_count())` (0 for calling thread, 1..N for pool workers).
    void dispatch_parallel_tasks(
        size_t item_count,
        std::function<void(size_t item_idx, u32 worker_idx)> const& fn,
        size_t grain_size = 1);

    void record_buckets_parallel(
        vulkan_backend& backend,
        secondary_pass_inheritance const& inheritance,
        std::array<std::vector<secondary_draw_cmd>, BUCKET_COUNT> const& buckets,
        std::vector<VkCommandBuffer>& out_ordered_cmds);

    void record_buckets_inline(
        vulkan_backend& backend,
        std::array<std::vector<secondary_draw_cmd>, BUCKET_COUNT> const& buckets);

    struct stats
    {
        u32 last_workers_dispatched = 0;
        u32 last_total_draws = 0;
        u32 last_command_buffers_recorded = 0;
    };
    stats last_stats() const noexcept { return m_last_stats; }

private:
    struct uniform_block
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
        VkDeviceSize cursor = 0;
        bool coherent = false;
    };

    struct pending_desc_write
    {
        VkWriteDescriptorSet write = {};
        u32 info_index = 0;
        bool is_buffer = false;
    };

    struct worker_frame
    {
        VkCommandPool cmd_pool = VK_NULL_HANDLE;
        VkCommandBuffer secondary_cmd = VK_NULL_HANDLE;
        std::vector<VkDescriptorPool> desc_pools;
        size_t desc_pool_cursor = 0;
        std::vector<uniform_block> ubo_blocks;
        size_t ubo_block_cursor = 0;
        std::array<std::vector<VkDescriptorSet>, 3> free_sets;
        std::vector<VkDescriptorBufferInfo> pending_bufs;
        std::vector<VkDescriptorImageInfo> pending_imgs;
        std::vector<pending_desc_write> pending_writes;
        std::vector<VkWriteDescriptorSet> flush_writes;
        std::vector<std::array<VkDescriptorSet, 3>> resolved_sets;
    };

    struct bucket_worker
    {
        std::array<worker_frame, MAX_FRAMES_IN_FLIGHT> frames;
    };

    struct emit_state
    {
        VkPipeline bound_pipeline = VK_NULL_HANDLE;
        VkRect2D bound_scissor = {};
        float bound_bias_const = 0.0f;
        float bound_bias_slope = 0.0f;
        VkBuffer bound_vb = VK_NULL_HANDLE;
        VkDeviceSize bound_vb_offset = 0;
        VkBuffer bound_ib = VK_NULL_HANDLE;
        VkDeviceSize bound_ib_offset = 0;
        VkIndexType bound_index_type = VK_INDEX_TYPE_MAX_ENUM;
        VkDescriptorSet bound_sets[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
        std::array<u32, 4> bound_pc = {};
        bool pc_bound = false;
    };

    void destroy_worker_frame(worker_frame& wf) noexcept;
    void reset_worker_frame(worker_frame& wf, bool reset_cmd_pool = true);
    VkDescriptorBufferInfo push_uniform(worker_frame& wf, void const* data, size_t size);
    VkDescriptorSet allocate_single_set(worker_frame& wf, VkDescriptorSetLayout layout);
    VkDescriptorSet take_pooled_set(worker_frame& wf, u32 set_index);
    void allocate_set_batch(worker_frame& wf, VkDescriptorSetLayout const* layouts, u32 count, VkDescriptorSet* out_sets);
    void prepare_bucket_descriptors(
        worker_frame& wf,
        std::span<secondary_draw_cmd const> cmds,
        bool reset_cmd_pool);
    void emit_bucket_commands(
        VkRect2D full_scissor,
        worker_frame const& wf,
        std::span<secondary_draw_cmd const> cmds,
        VkCommandBuffer cmd,
        emit_state& state) const;
    void record_single_bucket(
        vulkan_backend const& backend,
        secondary_pass_inheritance const& inheritance,
        worker_frame& wf,
        std::span<secondary_draw_cmd const> cmds);
    void worker_thread_main(u32 worker_idx);

    enum class dispatch_mode : u8
    {
        buckets = 0,
        generic_tasks = 1,
        prepare_inline = 2
    };

    static constexpr size_t MAX_WORKERS = 8;

    struct bucket_slice
    {
        secondary_draw_cmd const* data = nullptr;
        size_t count = 0;
    };

    struct dispatch_state
    {
        dispatch_mode mode = dispatch_mode::buckets;
        vulkan_backend const* backend = nullptr;
        secondary_pass_inheritance const* inheritance = nullptr;
        std::array<bucket_slice, MAX_WORKERS> slices = {};
        size_t slice_count = 0;
        u32 frame_idx = 0;
        std::array<std::exception_ptr, MAX_WORKERS> errors = {};
        std::atomic<size_t> next_slice{0};
        std::atomic<size_t> remaining{0};

        // Generic parallel CPU task dispatch
        std::function<void(size_t, u32)> const* task_fn = nullptr;
        size_t task_count = 0;
        size_t task_grain = 1;
        std::atomic<size_t> next_task{0};
        std::mutex task_err_mutex;
        std::exception_ptr task_error;
    };

    VkDevice m_device = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical_device = VK_NULL_HANDLE;
    uint32_t m_queue_family = UINT32_MAX;
    VkPipelineLayout m_pipeline_layout = VK_NULL_HANDLE;
    std::array<VkDescriptorSetLayout, 3> m_set_layouts = {};
    VkDeviceSize m_uniform_alignment = 256;
    VkImageView m_fallback_view = VK_NULL_HANDLE;
    VkImageLayout m_fallback_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkSampler m_fallback_sampler = VK_NULL_HANDLE;
    std::array<bucket_worker, MAX_WORKERS> m_workers;
    std::vector<std::thread> m_pool_threads;
    std::mutex m_caller_mutex;
    std::mutex m_pool_mutex;
    std::condition_variable m_pool_cv;
    std::condition_variable m_done_cv;
    dispatch_state m_dispatch;
    u64 m_dispatch_gen = 0;
    size_t m_workers_busy = 0;
    bool m_stop_workers = false;
    stats m_last_stats;
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
