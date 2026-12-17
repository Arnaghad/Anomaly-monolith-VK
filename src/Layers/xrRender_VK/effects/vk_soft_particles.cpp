#include "effects/vk_soft_particles.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_soft_particle_vs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

[[vk::binding(0, 2)]] cbuffer ExtendedForwardConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
    float4 forward_params;
    float4 light_direction;
    float4 light_color;
    float4 ambient_color;
    float4 projection_params;
    float4 volume_params;
    float4 viewport_params;
    float4 extra_forward;
    float4 reflection_parameters;
    float4 bindless_indices;
};

struct VSIn
{
    [[vk::location(0)]] float3 pos   : POSITION0;
    [[vk::location(1)]] float4 color : COLOR0;
    [[vk::location(2)]] float2 uv    : TEXCOORD0;
};

struct VSOut
{
    float4 pos   : SV_Position;
    float4 color : COLOR0;
    float2 uv    : TEXCOORD0;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.color = input.color;
    o.uv = input.uv;
    return o;
}
)";

char const* k_soft_particle_ps_hlsl = R"(
[[vk::binding(0, 2)]] cbuffer ExtendedForwardConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
    float4 forward_params;
    float4 light_direction;
    float4 light_color;
    float4 ambient_color;
    float4 projection_params;
    float4 volume_params;
    float4 viewport_params;
    float4 extra_forward;
    float4 reflection_parameters;
    float4 bindless_indices;
};

[[vk::binding(0, 1)]] Texture2D<float4> particle_tex   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      particle_smp   : register(s0, space1);
[[vk::binding(3, 1)]] Texture2D<float>  scene_depth    : register(t2, space1);

struct PSIn
{
    float4 pos   : SV_Position;
    float4 color : COLOR0;
    float2 uv    : TEXCOORD0;
};

float linearize_depth(float d, float near_p, float far_p, float is_persp)
{
    if (is_persp > 0.5f)
        return (near_p * far_p) / max(far_p - d * (far_p - near_p), 1e-5f);
    return near_p + d * (far_p - near_p);
}

float4 main(PSIn input) : SV_Target0
{
    int2 px = int2(input.pos.xy);
    float scene_d = scene_depth.Load(int3(px, 0));
    float part_d = saturate(input.pos.z);

    if (part_d >= scene_d)
        discard;

    float near_p = max(projection_params.x, 1e-4f);
    float far_p = max(projection_params.y, near_p + 0.1f);
    float softness = max(projection_params.z, 1e-4f);
    float is_persp = projection_params.w;

    float scene_z = linearize_depth(scene_d, near_p, far_p, is_persp);
    float part_z = linearize_depth(part_d, near_p, far_p, is_persp);
    float delta = max(scene_z - part_z, 0.0f);
    float soft_fade = smoothstep(0.0f, softness, delta);

    float4 tex = particle_tex.SampleLevel(particle_smp, input.uv, 0);
    float4 col = tex * input.color * tint;
    col.a *= soft_fade;
    return col;
}
)";

rhi::vertex_input_layout soft_particle_layout()
{
    rhi::vertex_input_layout layout;
    layout.stride = sizeof(vk_soft_particle_vertex);
    layout.attributes = {
        {0, rhi::format::r32g32b32_float, static_cast<u32>(offsetof(vk_soft_particle_vertex, pos))},
        {1, rhi::format::r32g32b32a32_float, static_cast<u32>(offsetof(vk_soft_particle_vertex, color))},
        {2, rhi::format::r32g32_float, static_cast<u32>(offsetof(vk_soft_particle_vertex, uv))}
    };
    return layout;
}

} // namespace

vk_soft_particles::~vk_soft_particles()
{
    shutdown();
}

bool vk_soft_particles::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";
    auto vs = compiler.compile(k_soft_particle_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps = compiler.compile(k_soft_particle_ps_hlsl, rhi::shader_stage::pixel, opts);
    if (!vs.success || !ps.success)
        throw std::runtime_error("Soft particle HLSL compile failed: " + vs.error_log + ps.error_log);

    m_vs = backend.create_shader(rhi::shader_stage::vertex, vs.bytecode.data(), vs.bytecode.size() * sizeof(u32), "main");
    m_ps = backend.create_shader(rhi::shader_stage::pixel, ps.bytecode.data(), ps.bytecode.size() * sizeof(u32), "main");
    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(frame_constants), nullptr);
    m_forward_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(extended_forward_object_constants), nullptr);

    m_initialized = (m_vs != RHI_INVALID_HANDLE && m_ps != RHI_INVALID_HANDLE
        && m_frame_cb != RHI_INVALID_HANDLE && m_forward_cb != RHI_INVALID_HANDLE);
    return m_initialized;
}

void vk_soft_particles::shutdown() noexcept
{
    if (!m_backend)
        return;
    if (m_forward_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_forward_cb);
    if (m_frame_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_frame_cb);
    if (m_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_ps);
    if (m_vs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_vs);

    m_vs = m_ps = RHI_INVALID_HANDLE;
    m_frame_cb = m_forward_cb = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_textures = nullptr;
    m_initialized = false;
}

void vk_soft_particles::draw(
    std::vector<vk_soft_particle_vertex> const& vertices,
    std::vector<u16> const& indices,
    float const view[16],
    float const projection[16],
    rhi::rhi_texture_handle sprite_tex,
    rhi::rhi_texture_handle scene_depth_tex,
    vk_soft_particle_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || vertices.empty() || indices.empty() || scene_depth_tex == RHI_INVALID_HANDLE)
        return;

    m_scratch_verts.clear();
    m_scratch_verts.reserve(indices.size());
    size_t const vcount = vertices.size();
    for (u16 idx : indices)
    {
        if (idx < vcount)
            m_scratch_verts.push_back(vertices[idx]);
    }
    if (m_scratch_verts.empty())
        return;

    frame_constants fc = {};
    std::memcpy(fc.view, view, sizeof(fc.view));
    std::memcpy(fc.projection, projection, sizeof(fc.projection));
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));

    extended_forward_object_constants fwd = {};
    std::memcpy(fwd.world, params.world, sizeof(fwd.world));
    std::memcpy(fwd.tint, params.tint, sizeof(fwd.tint));
    fwd.projection_params[0] = params.near_plane;
    fwd.projection_params[1] = params.far_plane;
    fwd.projection_params[2] = params.softness_distance;
    fwd.projection_params[3] = params.perspective ? 1.0f : 0.0f;
    m_backend->update_buffer(m_forward_cb, &fwd, sizeof(fwd));

    auto& b = *m_backend;
    b.set_vertex_layout(soft_particle_layout());
    b.set_topology(rhi::topology::triangle_list);
    b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    b.set_depth_bias(0.0f, 0.0f);
    b.set_depth_stencil_state(false, false, rhi::comparison_func::always);
    b.set_stencil_state(false);
    if (params.blend == vk_soft_particle_blend::additive)
        b.set_blend_state(true, rhi::blend::src_alpha, rhi::blend::one, rhi::blend_op::add);
    else
        b.set_blend_state(true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add);

    b.set_viewport(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    b.set_scissor(0, 0, viewport_w, viewport_h);

    b.bind_shader(rhi::shader_stage::vertex, m_vs);
    b.bind_shader(rhi::shader_stage::pixel, m_ps);
    b.bind_constant_buffer(0, m_frame_cb);
    b.bind_constant_buffer(1, m_forward_cb);
    b.bind_sampler(0, m_textures->linear_clamp_sampler());
    b.bind_texture(0, sprite_tex != RHI_INVALID_HANDLE ? sprite_tex : m_textures->white_texture());
    b.bind_texture(2, scene_depth_tex);

    b.draw_transient_vertices(
        m_scratch_verts.data(),
        m_scratch_verts.size() * sizeof(vk_soft_particle_vertex),
        static_cast<u32>(m_scratch_verts.size()));
}

} // namespace xray::render::vulkan
