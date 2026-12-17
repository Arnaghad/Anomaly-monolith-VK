#include "scene/vk_gpu_skinning.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_skin_cs_hlsl = R"(
struct SkeletalVertex
{
    float px, py, pz;
    float nx, ny, nz;
    float tx, ty, tz;
    float bx, by, bz;
    float u, v;
    uint b0, b1, b2, b3;
    float w0, w1, w2, w3;
};

struct SkinnedVertex
{
    float px, py, pz;
    float nx, ny, nz;
    float tx, ty, tz, tw;
    float u, v;
};

[[vk::binding(0, 0)]] StructuredBuffer<SkeletalVertex> source_vertices : register(t0);
[[vk::binding(1, 0)]] RWStructuredBuffer<SkinnedVertex> output_vertices : register(u1);
[[vk::binding(2, 0)]] cbuffer SkinningConstants : register(b2)
{
    uint4 counts;
    uint4 visimask;
};
[[vk::binding(3, 0)]] StructuredBuffer<row_major float4x4> bones : register(t3);

float3 safe_normalize(float3 v, float3 fallback)
{
    float l2 = dot(v, v);
    return l2 > 1e-12f ? v * rsqrt(l2) : fallback;
}

[numthreads(64, 1, 1)]
void skin_cs(uint3 tid : SV_DispatchThreadID)
{
    uint idx = tid.x;
    uint num_verts = 0u;
    uint stride = 0u;
    source_vertices.GetDimensions(num_verts, stride);
    if (idx >= num_verts)
        return;

    SkeletalVertex src = source_vertices[idx];
    float3 pos = float3(src.px, src.py, src.pz);
    float3 norm = float3(src.nx, src.ny, src.nz);
    float3 tang = float3(src.tx, src.ty, src.tz);
    float3 bino = float3(src.bx, src.by, src.bz);
    uint4 bi = uint4(src.b0, src.b1, src.b2, src.b3);
    float4 bw = float4(src.w0, src.w1, src.w2, src.w3);

    float3 p = float3(0.0f, 0.0f, 0.0f);
    float3 n = float3(0.0f, 0.0f, 0.0f);
    float3 t = float3(0.0f, 0.0f, 0.0f);
    float3 b = float3(0.0f, 0.0f, 0.0f);
    float visible_weight = 0.0f;

    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        float w = bw[i];
        if (w <= 0.0f)
            continue;
        uint bone_id = min(bi[i], 127u);
        uint word = visimask[bone_id >> 5u];
        bool visible = (word & (1u << (bone_id & 31u))) != 0u;
        if (!visible)
            continue;
        visible_weight += w;

        row_major float4x4 m = (bone_id < counts.y)
            ? bones[bone_id]
            : float4x4(
                1.0f, 0.0f, 0.0f, 0.0f,
                0.0f, 1.0f, 0.0f, 0.0f,
                0.0f, 0.0f, 1.0f, 0.0f,
                0.0f, 0.0f, 0.0f, 1.0f);
        float3x3 m3 = (float3x3)m;
        p += mul(m, float4(pos, 1.0f)).xyz * w;
        n += mul(m3, norm) * w;
        t += mul(m3, tang) * w;
        b += mul(m3, bino) * w;
    }

    SkinnedVertex dst;
    if (visible_weight <= 1e-4f)
    {
        dst.px = 0.0f;
        dst.py = 0.0f;
        dst.pz = 0.0f;
        dst.nx = 0.0f;
        dst.ny = 1.0f;
        dst.nz = 0.0f;
        dst.tx = 1.0f;
        dst.ty = 0.0f;
        dst.tz = 0.0f;
        dst.tw = 1.0f;
        dst.u = src.u;
        dst.v = src.v;
        output_vertices[idx] = dst;
        return;
    }

    float inv_vw = 1.0f / visible_weight;
    p *= inv_vw;
    float3 nn = safe_normalize(n, float3(0.0f, 1.0f, 0.0f));
    float3 tt = safe_normalize(t - nn * dot(t, nn), float3(1.0f, 0.0f, 0.0f));
    float3 bb = safe_normalize(b, cross(nn, tt));
    float handedness = dot(cross(nn, tt), bb) < 0.0f ? -1.0f : 1.0f;

    dst.px = p.x;
    dst.py = p.y;
    dst.pz = p.z;
    dst.nx = nn.x;
    dst.ny = nn.y;
    dst.nz = nn.z;
    dst.tx = tt.x;
    dst.ty = tt.y;
    dst.tz = tt.z;
    dst.tw = handedness;
    dst.u = src.u;
    dst.v = src.v;
    output_vertices[idx] = dst;
}
)";

} // namespace

vk_gpu_skinning::~vk_gpu_skinning()
{
    shutdown();
}

bool vk_gpu_skinning::initialize(vulkan_backend& backend, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;

    rhi::shader_compile_options opts;
    opts.entry = "skin_cs";
    auto cs = compiler.compile(k_skin_cs_hlsl, rhi::shader_stage::compute, opts);
    if (!cs.success)
        throw std::runtime_error("GPU skinning HLSL compile failed: " + cs.error_log);

    m_skin_cs = backend.create_shader(rhi::shader_stage::compute, cs.bytecode.data(), cs.bytecode.size() * sizeof(u32), "skin_cs");

    m_stats = {};
    m_initialized = (m_skin_cs != RHI_INVALID_HANDLE);
    return m_initialized;
}

void vk_gpu_skinning::shutdown() noexcept
{
    if (!m_backend)
        return;
    if (m_skin_cs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_skin_cs);
    m_skin_cs = RHI_INVALID_HANDLE;
    m_pending_barriers.clear();
    m_backend = nullptr;
    m_initialized = false;
}

vk_gpu_skinned_mesh vk_gpu_skinning::upload_mesh(
    std::vector<ogf_skeletal_vertex> const& vertices,
    std::vector<u16> const& indices)
{
    vk_gpu_skinned_mesh mesh;
    if (!m_initialized || vertices.empty() || indices.empty())
        return mesh;

    std::vector<vk_advanced_vertex> init_out(vertices.size());
    for (size_t i = 0; i < vertices.size(); ++i)
    {
        std::memcpy(init_out[i].pos, vertices[i].pos, 12);
        std::memcpy(init_out[i].normal, vertices[i].normal, 12);
        std::memcpy(init_out[i].tangent, vertices[i].tangent, 12);
        init_out[i].tangent[3] = 1.0f;
        std::memcpy(init_out[i].uv, vertices[i].uv, 8);
    }

    mesh.source_ssbo = m_backend->create_buffer(
        rhi::buffer_type::structured, vertices.size() * sizeof(ogf_skeletal_vertex), vertices.data());
    mesh.skinned_vb = m_backend->create_buffer(
        rhi::buffer_type::structured, init_out.size() * sizeof(vk_advanced_vertex), init_out.data());
    mesh.ib = m_backend->create_buffer(
        rhi::buffer_type::index, indices.size() * sizeof(u16), indices.data());
    mesh.vertex_count = static_cast<u32>(vertices.size());
    mesh.index_count = static_cast<u32>(indices.size());

    if (!mesh.valid())
        destroy_mesh(mesh);
    return mesh;
}

void vk_gpu_skinning::destroy_mesh(vk_gpu_skinned_mesh& mesh) noexcept
{
    if (!m_backend)
        return;
    if (mesh.ib != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(mesh.ib);
    if (mesh.skinned_vb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(mesh.skinned_vb);
    if (mesh.source_ssbo != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(mesh.source_ssbo);
    mesh = {};
}

void vk_gpu_skinning::dispatch_skinning(
    vk_gpu_skinned_mesh const& mesh,
    float const* bone_matrices_16,
    u32 bone_count,
    u64 visimask_lo,
    u64 visimask_hi,
    bool insert_barrier)
{
    if (!mesh.valid())
        return;
    dispatch_skinning(mesh.source_ssbo, mesh.skinned_vb, mesh.vertex_count,
        bone_matrices_16, bone_count, visimask_lo, visimask_hi, insert_barrier);
}

void vk_gpu_skinning::dispatch_skinning(
    rhi::rhi_buffer_handle source, rhi::rhi_buffer_handle destination, u32 vertex_count,
    float const* bone_matrices_16, u32 bone_count, u64 visimask_lo, u64 visimask_hi,
    bool insert_barrier, bool bones_unchanged)
{
    if (!m_initialized || source == RHI_INVALID_HANDLE || destination == RHI_INVALID_HANDLE || vertex_count == 0)
        return;

    struct skinning_header
    {
        u32 counts[4] = {};
        u32 visimask[4] = {};
    } hdr;
    u32 const active_bones = bone_matrices_16 ? std::min<u32>(bone_count, k_max_ogf_bones) : 0u;
    hdr.counts[0] = vertex_count;
    hdr.counts[1] = active_bones;
    hdr.visimask[0] = static_cast<u32>(visimask_lo & 0xFFFFFFFFull);
    hdr.visimask[1] = static_cast<u32>((visimask_lo >> 32u) & 0xFFFFFFFFull);
    hdr.visimask[2] = static_cast<u32>(visimask_hi & 0xFFFFFFFFull);
    hdr.visimask[3] = static_cast<u32>((visimask_hi >> 32u) & 0xFFFFFFFFull);

    if (visimask_lo != ~0ull || visimask_hi != ~0ull)
        ++m_stats.hidden_bone_dispatches;

    u32 const groups = (vertex_count + 63u) / 64u;
    m_backend->dispatch_compute_skinning(
        m_skin_cs, source, destination,
        &hdr, sizeof(hdr),
        bone_matrices_16, size_t(active_bones) * sizeof(float) * 16u,
        bones_unchanged,
        groups, 1, 1);
    if (insert_barrier)
    {
        m_backend->compute_to_vertex_barrier(destination);
        ++m_stats.barrier_flushes;
        ++m_stats.batched_barriers;
    }
    else
    {
        m_pending_barriers.push_back(destination);
    }

    ++m_stats.dispatches;
    m_stats.vertices_skinned += vertex_count;
}

void vk_gpu_skinning::flush_skinning_barriers()
{
    if (!m_initialized || m_pending_barriers.empty())
        return;
    u32 const count = static_cast<u32>(m_pending_barriers.size());
    m_backend->compute_to_vertex_barriers(m_pending_barriers.data(), count);
    m_pending_barriers.clear();
    ++m_stats.barrier_flushes;
    m_stats.batched_barriers += count;
}

} // namespace xray::render::vulkan
