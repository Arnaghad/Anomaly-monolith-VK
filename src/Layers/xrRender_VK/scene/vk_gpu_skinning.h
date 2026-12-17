#pragma once

#include "materials/vk_advanced_shading.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_ogf_loader.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace xray::render::vulkan
{

struct vk_gpu_skinning_constants
{
    float bones[k_max_ogf_bones][16] = {};
    u32 counts[4] = {};   // x = vertex_count, y = active_bone_count
    u32 visimask[4] = {}; // 128-bit bone visibility bitset (4 x u32)
};
static_assert(sizeof(vk_gpu_skinning_constants) == 8224 && sizeof(vk_gpu_skinning_constants) <= 16384);

struct vk_gpu_skinned_mesh
{
    rhi::rhi_buffer_handle source_ssbo = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle skinned_vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle ib = RHI_INVALID_HANDLE;
    u32 vertex_count = 0;
    u32 index_count = 0;

    bool valid() const noexcept
    {
        return source_ssbo != RHI_INVALID_HANDLE && skinned_vb != RHI_INVALID_HANDLE && ib != RHI_INVALID_HANDLE && index_count > 0;
    }

    vk_advanced_mesh as_advanced_mesh() const noexcept
    {
        return {skinned_vb, ib, index_count};
    }
};

struct vk_skinning_stats
{
    u64 dispatches = 0;
    u64 vertices_skinned = 0;
    u64 hidden_bone_dispatches = 0;
    u64 barrier_flushes = 0;
    u64 batched_barriers = 0;
};

class XRAY_RENDER_VK_API vk_gpu_skinning
{
public:
    vk_gpu_skinning() = default;
    ~vk_gpu_skinning();

    vk_gpu_skinning(vk_gpu_skinning const&) = delete;
    vk_gpu_skinning& operator=(vk_gpu_skinning const&) = delete;

    bool initialize(vulkan_backend& backend, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    vk_gpu_skinned_mesh upload_mesh(
        std::vector<ogf_skeletal_vertex> const& vertices,
        std::vector<u16> const& indices);
    void destroy_mesh(vk_gpu_skinned_mesh& mesh) noexcept;

    // Must be called OUTSIDE any active render pass.
    // When insert_barrier is true, inserts compute_to_vertex_barrier immediately;
    // when false, queues the buffer for a single batched flush_skinning_barriers() call.
    void dispatch_skinning(
        vk_gpu_skinned_mesh const& mesh,
        float const* bone_matrices_16,
        u32 bone_count,
        u64 visimask_lo = ~0ull,
        u64 visimask_hi = ~0ull,
        bool insert_barrier = true);
    void dispatch_skinning(
        rhi::rhi_buffer_handle source, rhi::rhi_buffer_handle destination, u32 vertex_count,
        float const* bone_matrices_16, u32 bone_count, u64 visimask_lo, u64 visimask_hi,
        bool insert_barrier = true, bool bones_unchanged = false);
    void flush_skinning_barriers();

    vk_skinning_stats const& stats() const noexcept { return m_stats; }
    void reset_stats() noexcept { m_stats = {}; }

private:
    vulkan_backend* m_backend = nullptr;
    rhi::rhi_shader_handle m_skin_cs = RHI_INVALID_HANDLE;
    std::vector<rhi::rhi_buffer_handle> m_pending_barriers;
    vk_skinning_stats m_stats = {};
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
