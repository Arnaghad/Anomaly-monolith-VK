#include "materials/vk_advanced_shading.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_adv_vs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

[[vk::binding(0, 2)]] cbuffer ExtendedGBufferConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
    float4 surface;
    float4 map_parameters;
    float4 detail_normal_parameters;
    float4 sequence_uv;
    float4 extra_parameters;
    float4 reflection_parameters;
    float4 bindless_indices;
    float4 sss_parameters;
};

struct VSIn
{
    [[vk::location(0)]] float3 pos     : POSITION0;
    [[vk::location(1)]] float3 normal  : NORMAL0;
    [[vk::location(2)]] float4 tangent : TANGENT0;
    [[vk::location(3)]] float2 uv      : TEXCOORD0;
};

struct VSOut
{
    float4 pos       : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 world_n   : TEXCOORD1;
    float3 world_t   : TEXCOORD2;
    float3 world_b   : TEXCOORD3;
    float2 uv        : TEXCOORD4;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.world_pos = wp.xyz;

    float3x3 wm = (float3x3)world;
    float3 n = normalize(mul(wm, input.normal));
    float3 t = normalize(mul(wm, input.tangent.xyz));
    float3 b = cross(n, t) * (input.tangent.w < 0.0f ? -1.0f : 1.0f);

    o.world_n = n;
    o.world_t = t;
    o.world_b = b;
    o.uv = input.uv;
    return o;
}
)";

char const* k_adv_ps_hlsl = R"(
[[vk::binding(0, 2)]] cbuffer ExtendedGBufferConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;                 // x = pom_enabled, y = pom_height_scale, z = pom_steps, w = pom_binary_steps
    float4 surface;                    // x = roughness_x, y = roughness_y, z = f0, w = spec_strength
    float4 map_parameters;             // xy = uv_scale, z = normal_strength, w = anomaly_bump_packing
    float4 detail_normal_parameters;   // xyz = light_dir, w = ambient
    float4 sequence_uv;                // xyz = light_color, w = light_intensity
    float4 extra_parameters;           // xyz = camera_pos, w = shading_profile (0=pom, 1=skin, 2=mutant, 3=aniso)
    float4 reflection_parameters;      // x = aniso_angle_rad, y = aniso_strength, zw = reserved
    float4 bindless_indices;           // reserved
    float4 sss_parameters;             // x = sss_strength, y = sss_curvature, z = sss_wrap_width, w = sss_radius
};

[[vk::binding(0, 1)]] Texture2D<float4> albedo_tex     : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      mat_sampler    : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> bump_tex       : register(t1, space1);
[[vk::binding(3, 1)]] Texture2D<float4> bump_sharp_tex : register(t2, space1);

struct PSIn
{
    float4 pos       : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 world_n   : TEXCOORD1;
    float3 world_t   : TEXCOORD2;
    float3 world_b   : TEXCOORD3;
    float2 uv        : TEXCOORD4;
};

float sample_height(float2 uv, float2 dx, float2 dy, bool anomaly_pack)
{
    float4 s = bump_sharp_tex.SampleGrad(mat_sampler, uv, dx, dy);
    float h = anomaly_pack ? s.a : s.r;
    return saturate(1.0f - h);
}

float2 raymarch_pom_binary(float2 base_uv, float3 v_ts, float2 dx, float2 dy, bool anomaly_pack)
{
    float height_scale = max(parameters.y, 0.0f);
    int linear_steps = clamp(int(round(parameters.z)), 4, 32);
    int binary_steps = clamp(int(round(parameters.w)), 0, 8);

    float2 p_dir = (v_ts.xy / max(abs(v_ts.z), 0.25f)) * height_scale;
    float layer_depth = 1.0f / float(linear_steps);
    float2 delta_uv = p_dir * layer_depth;

    float2 cur_uv = base_uv;
    float cur_layer = 0.0f;
    float cur_h = sample_height(cur_uv, dx, dy, anomaly_pack);

    [loop]
    for (int i = 0; i < linear_steps; ++i)
    {
        if (cur_layer >= cur_h)
            break;
        cur_uv -= delta_uv;
        cur_h = sample_height(cur_uv, dx, dy, anomaly_pack);
        cur_layer += layer_depth;
    }

    // 4-step (or configured) binary search refinement between prev_uv and cur_uv
    float2 prev_uv = cur_uv + delta_uv;
    float prev_layer = max(cur_layer - layer_depth, 0.0f);
    float2 lo_uv = prev_uv;
    float2 hi_uv = cur_uv;
    float lo_layer = prev_layer;
    float hi_layer = cur_layer;

    [loop]
    for (int j = 0; j < binary_steps; ++j)
    {
        float2 mid_uv = 0.5f * (lo_uv + hi_uv);
        float mid_layer = 0.5f * (lo_layer + hi_layer);
        float mid_h = sample_height(mid_uv, dx, dy, anomaly_pack);
        if (mid_layer < mid_h)
        {
            lo_uv = mid_uv;
            lo_layer = mid_layer;
        }
        else
        {
            hi_uv = mid_uv;
            hi_layer = mid_layer;
        }
    }

    float2 final_uv = 0.5f * (lo_uv + hi_uv);
    float after_h = cur_h - cur_layer;
    float before_h = sample_height(prev_uv, dx, dy, anomaly_pack) - prev_layer;
    float secant_w = saturate(after_h / min(after_h - before_h, -1e-5f));
    return binary_steps > 0 ? final_uv : lerp(cur_uv, prev_uv, secant_w);
}

float smith_g1_aniso(float ndotv, float tdotv, float bdotv, float ax, float ay)
{
    float inv_a = sqrt(ax * ax * tdotv * tdotv + ay * ay * bdotv * bdotv + ndotv * ndotv);
    return (2.0f * max(ndotv, 1e-4f)) / max(ndotv + inv_a, 1e-4f);
}

float4 main(PSIn input) : SV_Target0
{
    float2 uv = input.uv * map_parameters.xy;
    float2 dx = ddx(uv);
    float2 dy = ddy(uv);

    float3 n_geom = normalize(input.world_n);
    float3 t_vec = input.world_t - n_geom * dot(input.world_t, n_geom);
    if (dot(t_vec, t_vec) < 1e-10f)
        t_vec = cross(n_geom, abs(n_geom.z) < 0.9f ? float3(0, 0, 1) : float3(0, 1, 0));
    t_vec = normalize(t_vec);
    float3 b_vec = normalize(cross(n_geom, t_vec)) * (dot(cross(n_geom, t_vec), input.world_b) < 0.0f ? -1.0f : 1.0f);

    float3 V = normalize(extra_parameters.xyz - input.world_pos);
    float3 L = normalize(detail_normal_parameters.xyz);
    bool anomaly_pack = (map_parameters.w > 0.5f);

    if (parameters.x > 0.5f)
    {
        float3 v_ts = normalize(float3(dot(V, t_vec), dot(V, b_vec), dot(V, n_geom)));
        uv = raymarch_pom_binary(uv, v_ts, dx, dy, anomaly_pack);
    }

    float4 albedo = albedo_tex.SampleGrad(mat_sampler, uv, dx, dy) * tint;
    float4 bump = bump_tex.SampleGrad(mat_sampler, uv, dx, dy);
    float4 bump_sharp = bump_sharp_tex.SampleGrad(mat_sampler, uv, dx, dy);

    float3 n_ts;
    float gloss_spec = 0.0f;
    if (anomaly_pack)
    {
        // X-Ray Anomaly bump packing: A=Nx, B=Ny, G=Nz, R=gloss; bump# RGB=error correction
        float3 err = (bump_sharp.rgb - 0.5f) * 2.0f * 0.35f;
        n_ts = float3(bump.a, bump.b, bump.g) * 2.0f - 1.0f + err;
        gloss_spec = bump.r;
    }
    else
    {
        n_ts = bump.xyz * 2.0f - 1.0f;
        gloss_spec = bump.a;
    }
    n_ts.xy *= map_parameters.z;
    n_ts = normalize(float3(n_ts.xy, max(n_ts.z, 0.1f)));

    float3 N = normalize(t_vec * n_ts.x + b_vec * n_ts.y + n_geom * n_ts.z);
    float ndotl = dot(N, L);
    float ndotv = max(dot(N, V), 1e-4f);

    int profile = int(round(extra_parameters.w));
    float3 light_rgb = sequence_uv.rgb * sequence_uv.w;
    float3 diffuse_term = albedo.rgb * saturate(ndotl);

    // Pre-Integrated Skin / Organic Mutant SSS
    if (profile == 1 || profile == 2)
    {
        float wrap_w = saturate(sss_parameters.z * (0.5f + 0.5f * sss_parameters.y));
        float wrap_ndotl = saturate((ndotl + wrap_w) / (1.0f + wrap_w));
        float sigma = max(0.32f + 0.28f * sss_parameters.y, 0.12f);
        float terminator = exp(-pow((ndotl + 0.08f) / sigma, 2.0f)) * wrap_ndotl;
        float back_scatter = pow(saturate(dot(-L, V)), 2.0f) * 0.35f;

        float3 sss_tint = (profile == 1)
            ? float3(0.95f, 0.28f, 0.12f)  // dermal hemoglobin warm scatter (NPC faces)
            : float3(0.30f, 0.80f, 0.16f); // translucent organic mutant scatter

        float sss_amt = sss_parameters.x;
        diffuse_term = albedo.rgb * lerp(saturate(ndotl), wrap_ndotl, sss_amt)
            + sss_tint * (terminator * 0.65f + back_scatter) * sss_amt;
    }

    // Anisotropic / Standard GGX Specular BRDF
    float3 spec_term = float3(0.0f, 0.0f, 0.0f);
    float3 H_sum = L + V;
    if (dot(H_sum, H_sum) > 1e-10f)
    {
        float3 H = normalize(H_sum);
        float ndoth = max(dot(N, H), 1e-4f);
        float vdoth = saturate(dot(V, H));

        float angle = reflection_parameters.x;
        float ca = cos(angle);
        float sa = sin(angle);
        float3 T_a = normalize(t_vec * ca + b_vec * sa);
        float3 B_a = normalize(-t_vec * sa + b_vec * ca);

        float ax = max(surface.x, 0.02f);
        float ay = max(surface.y, 0.02f);
        if (profile != 3)
        {
            float iso_r = max(0.5f * (ax + ay) * (1.15f - 0.35f * gloss_spec), 0.04f);
            ax = iso_r;
            ay = iso_r;
        }

        float th = dot(T_a, H) / ax;
        float bh = dot(B_a, H) / ay;
        float denom = th * th + bh * bh + ndoth * ndoth;
        float D = 1.0f / max(3.14159265f * ax * ay * denom * denom, 1e-5f);

        float F = surface.z + (1.0f - surface.z) * pow(1.0f - vdoth, 5.0f);
        float G = smith_g1_aniso(ndotv, dot(T_a, V), dot(B_a, V), ax, ay)
                * smith_g1_aniso(max(ndotl, 1e-4f), dot(T_a, L), dot(B_a, L), ax, ay);

        float spec = clamp(D * F * G / max(4.0f * ndotv, 1e-4f), 0.0f, 8.0f);
        spec_term = float3(spec, spec, spec) * surface.w * saturate(ndotl * 2.5f);
    }

    float3 color = albedo.rgb * detail_normal_parameters.w + (diffuse_term + spec_term) * light_rgb;
    return float4(clamp(color, 0.0f, 65504.0f), albedo.a);
}
)";

rhi::vertex_input_layout advanced_vertex_layout()
{
    rhi::vertex_input_layout layout;
    layout.stride = sizeof(vk_advanced_vertex);
    layout.attributes = {
        {0, rhi::format::r32g32b32_float, static_cast<u32>(offsetof(vk_advanced_vertex, pos))},
        {1, rhi::format::r32g32b32_float, static_cast<u32>(offsetof(vk_advanced_vertex, normal))},
        {2, rhi::format::r32g32b32a32_float, static_cast<u32>(offsetof(vk_advanced_vertex, tangent))},
        {3, rhi::format::r32g32_float, static_cast<u32>(offsetof(vk_advanced_vertex, uv))}
    };
    return layout;
}

} // namespace

vk_advanced_shading::~vk_advanced_shading()
{
    shutdown();
}

bool vk_advanced_shading::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";
    auto vs = compiler.compile(k_adv_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps = compiler.compile(k_adv_ps_hlsl, rhi::shader_stage::pixel, opts);
    if (!vs.success || !ps.success)
        throw std::runtime_error("Advanced shading HLSL compile failed: " + vs.error_log + ps.error_log);

    m_vs = backend.create_shader(rhi::shader_stage::vertex, vs.bytecode.data(), vs.bytecode.size() * sizeof(u32), "main");
    m_ps = backend.create_shader(rhi::shader_stage::pixel, ps.bytecode.data(), ps.bytecode.size() * sizeof(u32), "main");
    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(frame_constants), nullptr);
    m_obj_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(extended_gbuffer_object_constants), nullptr);

    // Anomaly flat *_bump: A=128, B=128, G=255, R=128 -> RGBA8 = {128, 255, 128, 128}
    std::array<u8, 4> flat_bump = {128, 255, 128, 128};
    m_default_flat_bump = m_textures->create_rgba8_2d("__vk_adv_flat_bump", 1, 1, flat_bump.data()).handle;
    // Flat height / zero error correction: RGBA8 = {128, 128, 128, 255}
    std::array<u8, 4> flat_height = {128, 128, 128, 255};
    m_default_flat_height = m_textures->create_rgba8_2d("__vk_adv_flat_height", 1, 1, flat_height.data()).handle;

    m_initialized = (m_vs != RHI_INVALID_HANDLE && m_ps != RHI_INVALID_HANDLE
        && m_frame_cb != RHI_INVALID_HANDLE && m_obj_cb != RHI_INVALID_HANDLE
        && m_default_flat_bump != RHI_INVALID_HANDLE && m_default_flat_height != RHI_INVALID_HANDLE);
    return m_initialized;
}

void vk_advanced_shading::shutdown() noexcept
{
    if (!m_backend)
        return;
    if (m_textures)
    {
        if (m_default_flat_height != RHI_INVALID_HANDLE)
            m_textures->destroy_texture(m_default_flat_height);
        if (m_default_flat_bump != RHI_INVALID_HANDLE)
            m_textures->destroy_texture(m_default_flat_bump);
    }
    if (m_obj_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_obj_cb);
    if (m_frame_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_frame_cb);
    if (m_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_ps);
    if (m_vs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_vs);

    m_vs = m_ps = RHI_INVALID_HANDLE;
    m_frame_cb = m_obj_cb = RHI_INVALID_HANDLE;
    m_default_flat_bump = m_default_flat_height = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_textures = nullptr;
    m_initialized = false;
}

vk_advanced_mesh vk_advanced_shading::upload_mesh(
    std::vector<vk_advanced_vertex> const& vertices,
    std::vector<u16> const& indices)
{
    vk_advanced_mesh mesh;
    if (!m_initialized || vertices.empty() || indices.empty())
        return mesh;

    mesh.vb = m_backend->create_buffer(rhi::buffer_type::vertex, vertices.size() * sizeof(vk_advanced_vertex), vertices.data());
    mesh.ib = m_backend->create_buffer(rhi::buffer_type::index, indices.size() * sizeof(u16), indices.data());
    mesh.index_count = static_cast<u32>(indices.size());
    return mesh;
}

void vk_advanced_shading::destroy_mesh(vk_advanced_mesh& mesh) noexcept
{
    if (!m_backend)
        return;
    if (mesh.ib != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(mesh.ib);
    if (mesh.vb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(mesh.vb);
    mesh = {};
}

void vk_advanced_shading::draw(
    vk_advanced_mesh const& mesh,
    float const view[16],
    float const projection[16],
    vk_advanced_material_params const& params,
    u32 viewport_w,
    u32 viewport_h,
    u32 first_index,
    u32 index_count_override)
{
    u32 const draw_count = index_count_override > 0 ? index_count_override : mesh.index_count;
    if (!m_initialized || mesh.vb == RHI_INVALID_HANDLE || mesh.ib == RHI_INVALID_HANDLE || draw_count == 0)
        return;

    frame_constants fc = {};
    std::memcpy(fc.view, view, sizeof(fc.view));
    std::memcpy(fc.projection, projection, sizeof(fc.projection));
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));

    extended_gbuffer_object_constants oc = {};
    std::memcpy(oc.detailed.mapped.scalar.object.world, params.world, sizeof(params.world));
    std::memcpy(oc.detailed.mapped.scalar.object.tint, params.tint, sizeof(params.tint));
    oc.detailed.mapped.scalar.object.parameters[0] = params.pom_enabled ? 1.0f : 0.0f;
    oc.detailed.mapped.scalar.object.parameters[1] = params.pom_height_scale;
    oc.detailed.mapped.scalar.object.parameters[2] = static_cast<float>(params.pom_steps);
    oc.detailed.mapped.scalar.object.parameters[3] = static_cast<float>(params.pom_binary_steps);

    oc.detailed.mapped.scalar.surface[0] = params.roughness_x;
    oc.detailed.mapped.scalar.surface[1] = params.roughness_y;
    oc.detailed.mapped.scalar.surface[2] = params.f0;
    oc.detailed.mapped.scalar.surface[3] = params.spec_strength;

    oc.detailed.mapped.map_parameters[0] = params.uv_scale[0];
    oc.detailed.mapped.map_parameters[1] = params.uv_scale[1];
    oc.detailed.mapped.map_parameters[2] = params.normal_strength;
    oc.detailed.mapped.map_parameters[3] = params.anomaly_bump_packing ? 1.0f : 0.0f;

    oc.detailed.detail_normal_parameters[0] = params.light_dir[0];
    oc.detailed.detail_normal_parameters[1] = params.light_dir[1];
    oc.detailed.detail_normal_parameters[2] = params.light_dir[2];
    oc.detailed.detail_normal_parameters[3] = params.ambient;

    oc.sequence_uv[0] = params.light_color[0];
    oc.sequence_uv[1] = params.light_color[1];
    oc.sequence_uv[2] = params.light_color[2];
    oc.sequence_uv[3] = params.light_intensity;

    oc.extra_parameters[0] = params.camera_pos[0];
    oc.extra_parameters[1] = params.camera_pos[1];
    oc.extra_parameters[2] = params.camera_pos[2];
    oc.extra_parameters[3] = static_cast<float>(static_cast<u32>(params.profile));

    oc.reflection_parameters[0] = params.aniso_angle_rad;
    oc.reflection_parameters[1] = params.aniso_strength;

    oc.sss_parameters[0] = params.sss_strength;
    oc.sss_parameters[1] = params.sss_curvature;
    oc.sss_parameters[2] = params.sss_wrap_width;
    oc.sss_parameters[3] = params.sss_radius;

    m_backend->update_buffer(m_obj_cb, &oc, sizeof(oc));

    auto& b = *m_backend;
    b.set_vertex_layout(advanced_vertex_layout());
    b.set_topology(rhi::topology::triangle_list);
    b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    b.set_depth_bias(0.0f, 0.0f);
    b.set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    b.set_stencil_state(false);
    b.set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    b.set_viewport(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    b.set_scissor(0, 0, viewport_w, viewport_h);

    b.bind_shader(rhi::shader_stage::vertex, m_vs);
    b.bind_shader(rhi::shader_stage::pixel, m_ps);
    b.bind_constant_buffer(0, m_frame_cb);
    b.bind_constant_buffer(1, m_obj_cb);
    b.bind_sampler(0, m_textures->linear_repeat_sampler());
    b.bind_texture(0, params.albedo_tex != RHI_INVALID_HANDLE ? params.albedo_tex : m_textures->white_texture());
    b.bind_texture(1, params.bump_tex != RHI_INVALID_HANDLE ? params.bump_tex : m_default_flat_bump);
    b.bind_texture(2, params.bump_sharp_tex != RHI_INVALID_HANDLE ? params.bump_sharp_tex : m_default_flat_height);

    b.bind_vertex_buffer(mesh.vb, 0);
    b.bind_index_buffer(mesh.ib, 0, rhi::index_format::uint16);
    b.draw_indexed(draw_count, first_index, 0);
}

} // namespace xray::render::vulkan
