#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xray::render::vulkan
{

struct device_memory_statistics
{
    uint64_t live_bytes = 0;
    uint64_t peak_bytes = 0;
    uint64_t live_allocations = 0;
    uint64_t allocations = 0;
    uint64_t frees = 0;
    uint64_t live_suballocations = 0;
    uint64_t suballocations = 0;
};

struct host_memory_statistics
{
    uint64_t live_bytes = 0;
    uint64_t peak_bytes = 0;
    uint64_t live_allocations = 0;
    uint64_t allocations = 0;
    uint64_t frees = 0;
};

struct output_performance_statistics
{
    uintptr_t output_id = 0;
    uint64_t presented_frames = 0;
    uint64_t cpu_samples = 0;
    uint64_t cpu_serial = 0;
    uint64_t cpu_frame_ns = 0;
    uint64_t gpu_samples = 0;
    uint64_t gpu_serial = 0;
    double gpu_frame_ns = 0;
    uint64_t descriptor_sets_allocated = 0;
    uint64_t descriptors_written = 0;
    uint64_t descriptor_pools = 0;
    uint64_t descriptor_set_capacity = 0;
    uint64_t descriptor_capacity = 0;
    uint64_t uniform_chunks = 0;
    uint64_t uniform_bytes = 0;
    bool capture_enabled = false;
};

struct performance_snapshot
{
    device_memory_statistics device_memory;
    host_memory_statistics host_memory;
    std::array<size_t, 5> resources = {};
    std::array<size_t, 5> retired_resources = {};
    uint64_t pipelines = 0;
    uint64_t pipeline_creations = 0;
    uint64_t pipeline_creation_ns = 0;
    uint64_t device_idle_calls = 0;
    uint64_t mid_frame_sync_uploads = 0;
    uint64_t async_prepass_uploads = 0;
    uint64_t surface_caps_queries = 0;
    uint64_t pending_pass_objects = 0;
    uint64_t cached_pass_objects = 0;
    uint64_t pass_pair_creations = 0;
    bool timestamps_enabled = false;
    uint32_t timestamp_valid_bits = 0;
    float timestamp_period_ns = 0;
    std::vector<output_performance_statistics> outputs;
};

struct heap_memory_statistics
{
    uint64_t size = 0;
    uint64_t budget = 0;
    uint64_t usage = 0;
    bool device_local = false;
};

struct heap_budget_snapshot
{
    bool available = false;
    std::vector<heap_memory_statistics> heaps;
};

host_memory_statistics host_memory_usage();

inline uint64_t performance_clock_ns()
{
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

inline uint64_t timestamp_delta(uint64_t start, uint64_t end, uint32_t valid_bits)
{
    if (!valid_bits || valid_bits > 64)
        return 0;
    return (end - start) & (valid_bits == 64 ? UINT64_MAX : ((uint64_t(1) << valid_bits) - 1));
}

} // namespace xray::render::vulkan
