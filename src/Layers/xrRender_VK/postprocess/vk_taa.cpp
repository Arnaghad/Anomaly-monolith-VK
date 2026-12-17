#include "postprocess/vk_taa.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_taa_vs_hlsl = R"(
struct VSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(uint vertex_id : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((vertex_id << 1) & 2u, vertex_id & 2u);
    o.uv = uv;
    o.pos = float4(uv.x * 2.0f - 1.0f, uv.y * 2.0f - 1.0f, 0.0f, 1.0f);
    return o;
}
)";

char const* k_taa_ps_hlsl = R"(
[[vk::binding(0, 2)]] cbuffer TemporalConstants : register(b0, space2)
{
    row_major float4x4 inverse_view_projection;
    row_major float4x4 previous_view_projection;
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 temporal;
};

[[vk::binding(0, 1)]] Texture2D<float4> scene_texture   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      history_sampler : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> history_texture : register(t1, space1);
[[vk::binding(3, 1)]] Texture2D<float>  history_depth   : register(t2, space1);
[[vk::binding(4, 1)]] Texture2D<float>  scene_depth     : register(t3, space1);

struct PSIn
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

struct TemporalOut
{
    float4 color : SV_Target0;
    float  depth : SV_Target1;
};

bool accepts_history(float alpha)
{
    return abs(alpha - 1.0f) < 0.005f;
}

TemporalOut main(PSIn input)
{
    int2 loc = int2(input.pos.xy);
    float2 uv = input.pos.xy * filter.xy;
    float depth = scene_depth.Load(int3(loc, 0));

    float4 sample_color = scene_texture.Load(int3(loc, 0));
    float3 current = sample_color.rgb;
    bool const eligible = filter.w < 0.5f || accepts_history(sample_color.a);
    TemporalOut o;
    o.color = float4(clamp(current, 0.0f, 65504.0f), eligible ? 1.0f : 0.0f);
    o.depth = depth;
    if (!eligible || temporal.y < 0.5f || depth >= 0.99999f)
        return o;

    float2 local_uv = (uv - viewport.xy) / max(viewport.zw, float2(1e-4f, 1e-4f));
    float4 world_h = mul(inverse_view_projection, float4(local_uv * 2.0f - 1.0f, depth, 1.0f));
    float4 world_p = float4(world_h.xyz / (abs(world_h.w) > 1e-6f ? world_h.w : 1.0f), 1.0f);
    float4 prev_h = mul(previous_view_projection, world_p);
    float3 prev_clip = prev_h.xyz / (abs(prev_h.w) > 1e-6f ? prev_h.w : 1.0f);
    float2 history_uv = viewport.xy + (prev_clip.xy * 0.5f + 0.5f) * viewport.zw;

    if (prev_h.w <= 0.0f || prev_clip.z < 0.0f || prev_clip.z > 1.0f
        || any(history_uv < source_bounds.xy) || any(history_uv > source_bounds.zw))
        return o;

    int2 prev_px = int2(history_uv / filter.xy);
    float old_depth = history_depth.Load(int3(prev_px, 0));
    float depth_error = abs(old_depth - prev_clip.z);
    // Perspective depth is reciprocal. Compare relative view-space distance.
    if (filter.z > 0.0f)
        depth_error /= max(abs(filter.z - old_depth), 1e-6f);
    if (depth_error >= temporal.z)
        return o;

    if (filter.w > 0.5f)
    {
        float4 old_mask = history_texture.GatherAlpha(history_sampler, history_uv);
        if (any(abs(old_mask - 1.0f) >= 0.005f))
            return o;
    }

    float3 low = current;
    float3 high = current;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            int2 p = int2(clamp((float2(loc + int2(x, y)) + 0.5f) * filter.xy, source_bounds.xy, source_bounds.zw) / filter.xy);
            float3 n = scene_texture.Load(int3(p, 0)).rgb;
            low = min(low, n);
            high = max(high, n);
        }
    }

    float3 old_color = history_texture.SampleLevel(history_sampler, history_uv, 0).rgb;
    o.color.rgb = clamp(lerp(current, clamp(old_color, low, high), temporal.x), 0.0f, 65504.0f);
    return o;
}
)";

char const* k_taa_blit_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_resolved : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler  : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float3 srgb_to_linear_exact(float3 c)
{
    c = saturate(c);
    float3 lo = c / 12.92f;
    float3 hi = pow((c + 0.055f) / 1.055f, 2.4f);
    return lerp(lo, hi, step(0.04045f, c));
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float2 sample_uv = clamp(uv, source_bounds.xy, source_bounds.zw);
    float3 rgb = g_resolved.SampleLevel(g_sampler, sample_uv, 0).rgb;
    if (filter.x > 0.5f)
        rgb = srgb_to_linear_exact(rgb);
    return float4(rgb, 1.0f);
}
)";

} // namespace

vk_taa_renderer::~vk_taa_renderer()
{
    shutdown();
}

float vk_taa_renderer::halton(u32 index, u32 base) noexcept
{
    float value = 0.0f;
    float fraction = 1.0f;
    while (index > 0)
    {
        fraction /= static_cast<float>(base);
        value += fraction * static_cast<float>(index % base);
        index /= base;
    }
    return value - 0.5f;
}

void vk_taa_renderer::apply_jitter(float const base_proj[16], float jitter_x, float jitter_y, float out_proj[16]) noexcept
{
    std::memcpy(out_proj, base_proj, sizeof(float) * 16);
    for (int c = 0; c < 4; ++c)
    {
        out_proj[0 + c] += jitter_x * out_proj[12 + c];
        out_proj[4 + c] += jitter_y * out_proj[12 + c];
    }
}

void vk_taa_renderer::mul_mat4(float const a[16], float const b[16], float out[16]) noexcept
{
    float tmp[16] = {};
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += a[r * 4 + k] * b[k * 4 + c];
            tmp[r * 4 + c] = sum;
        }
    }
    std::memcpy(out, tmp, sizeof(tmp));
}

bool vk_taa_renderer::invert_mat4(float const m[16], float out[16]) noexcept
{
    double aug[4][8] = {};
    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
            aug[r][c] = static_cast<double>(m[r * 4 + c]);
        aug[r][4 + r] = 1.0;
    }

    for (int col = 0; col < 4; ++col)
    {
        int pivot = col;
        double best = std::abs(aug[col][col]);
        for (int r = col + 1; r < 4; ++r)
        {
            double cand = std::abs(aug[r][col]);
            if (cand > best)
            {
                best = cand;
                pivot = r;
            }
        }
        if (best < 1e-12)
            return false;
        if (pivot != col)
        {
            for (int k = 0; k < 8; ++k)
                std::swap(aug[col][k], aug[pivot][k]);
        }
        double inv_diag = 1.0 / aug[col][col];
        for (int k = 0; k < 8; ++k)
            aug[col][k] *= inv_diag;
        for (int r = 0; r < 4; ++r)
        {
            if (r == col)
                continue;
            double factor = aug[r][col];
            if (factor == 0.0)
                continue;
            for (int k = 0; k < 8; ++k)
                aug[r][k] -= factor * aug[col][k];
        }
    }

    for (int r = 0; r < 4; ++r)
    {
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = static_cast<float>(aug[r][4 + c]);
    }
    return true;
}

bool vk_taa_renderer::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";
    auto vs = compiler.compile(k_taa_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto tps = compiler.compile(k_taa_ps_hlsl, rhi::shader_stage::pixel, opts);
    auto bps = compiler.compile(k_taa_blit_ps_hlsl, rhi::shader_stage::pixel, opts);
    if (!vs.success || !tps.success || !bps.success)
        throw std::runtime_error("TAA HLSL compile failed: " + vs.error_log + tps.error_log + bps.error_log);

    m_fs_vs = backend.create_shader(rhi::shader_stage::vertex, vs.bytecode.data(), vs.bytecode.size() * sizeof(u32), "main");
    m_taa_ps = backend.create_shader(rhi::shader_stage::pixel, tps.bytecode.data(), tps.bytecode.size() * sizeof(u32), "main");
    m_blit_ps = backend.create_shader(rhi::shader_stage::pixel, bps.bytecode.data(), bps.bytecode.size() * sizeof(u32), "main");
    m_temporal_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(temporal_constants), nullptr);
    m_blit_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(postprocess_constants), nullptr);

    identity(m_prev_view.data());
    identity(m_prev_proj.data());
    identity(m_prev_vp.data());
    m_initialized = (m_fs_vs != RHI_INVALID_HANDLE && m_taa_ps != RHI_INVALID_HANDLE && m_blit_ps != RHI_INVALID_HANDLE
        && m_temporal_cb != RHI_INVALID_HANDLE && m_blit_cb != RHI_INVALID_HANDLE);
    return m_initialized;
}

void vk_taa_renderer::release_history_targets() noexcept
{
    if (!m_backend)
        return;
    for (auto& h : m_history_color)
    {
        if (h != RHI_INVALID_HANDLE)
        {
            m_backend->destroy_texture(h);
            h = RHI_INVALID_HANDLE;
        }
    }
    for (auto& h : m_history_depth)
    {
        if (h != RHI_INVALID_HANDLE)
        {
            m_backend->destroy_texture(h);
            h = RHI_INVALID_HANDLE;
        }
    }
    m_targets_initialized = false;
    m_history_valid = false;
}

void vk_taa_renderer::shutdown() noexcept
{
    if (!m_backend)
        return;
    release_history_targets();
    if (m_blit_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_blit_cb);
    if (m_temporal_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_temporal_cb);
    if (m_blit_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_blit_ps);
    if (m_taa_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_taa_ps);
    if (m_fs_vs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_fs_vs);
    m_fs_vs = m_taa_ps = m_blit_ps = RHI_INVALID_HANDLE;
    m_temporal_cb = m_blit_cb = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_textures = nullptr;
    m_width = m_height = 0;
    m_initialized = false;
}

bool vk_taa_renderer::ensure_history_targets(u32 width, u32 height)
{
    if (width == 0 || height == 0)
        return false;
    if (m_width == width && m_height == height && m_history_color[0] != RHI_INVALID_HANDLE)
        return true;

    release_history_targets();
    rhi::texture_desc color_desc;
    color_desc.width = width;
    color_desc.height = height;
    color_desc.pixel_format = rhi::format::r16g16b16a16_float;
    color_desc.usage = rhi::texture_usage::render_target;

    rhi::texture_desc depth_desc;
    depth_desc.width = width;
    depth_desc.height = height;
    depth_desc.pixel_format = rhi::format::r32_float;
    depth_desc.usage = rhi::texture_usage::render_target;

    for (size_t i = 0; i < 2; ++i)
    {
        m_history_color[i] = m_backend->create_texture(color_desc, {});
        m_history_depth[i] = m_backend->create_texture(depth_desc, {});
        if (m_history_color[i] == RHI_INVALID_HANDLE || m_history_depth[i] == RHI_INVALID_HANDLE)
        {
            release_history_targets();
            return false;
        }
    }
    m_width = width;
    m_height = height;
    m_ping_pong = 0;
    m_targets_initialized = false;
    m_history_valid = false;
    return true;
}

vk_taa_frame_context vk_taa_renderer::begin_frame(
    u32 width,
    u32 height,
    u32 frame_index,
    float const view[16],
    float const projection[16],
    vk_taa_settings const& settings)
{
    if (!m_initialized || !ensure_history_targets(width, height))
        throw std::runtime_error("vk_taa_renderer is not initialized or failed to allocate history targets");

    bool camera_cut = false;
    bool proj_change = false;
    auto cam_pos_from_view = [](float const v[16], float out[3])
    {
        out[0] = -(v[0] * v[3] + v[4] * v[7] + v[8]  * v[11]);
        out[1] = -(v[1] * v[3] + v[5] * v[7] + v[9]  * v[11]);
        out[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
    };
    float prev_pos[3] = {}, curr_pos[3] = {};
    cam_pos_from_view(m_prev_view.data(), prev_pos);
    cam_pos_from_view(view, curr_pos);
    float const dx = curr_pos[0] - prev_pos[0];
    float const dy = curr_pos[1] - prev_pos[1];
    float const dz = curr_pos[2] - prev_pos[2];
    if (dx * dx + dy * dy + dz * dz > 1.5f * 1.5f)
        camera_cut = true;
    for (int r = 0; r < 3 && !camera_cut; ++r)
    {
        for (int c = 0; c < 3; ++c)
        {
            if (std::abs(m_prev_view[r * 4 + c] - view[r * 4 + c]) > 0.45f)
                camera_cut = true;
        }
    }
    for (int i = 0; i < 16; ++i)
    {
        if (std::abs(m_prev_proj[i] - projection[i]) > 1e-4f)
            proj_change = true;
    }

    bool const reset = !m_history_valid || m_width != width || m_height != height
        || (m_last_frame + 1 != frame_index && m_last_frame != frame_index)
        || m_reset_serial != settings.reset_serial || camera_cut || proj_change;

    if (reset)
    {
        m_sequence = 0;
        m_history_valid = false;
    }

    std::memcpy(m_prev_view.data(), view, sizeof(m_prev_view));
    std::memcpy(m_prev_proj.data(), projection, sizeof(m_prev_proj));
    m_last_frame = frame_index;
    m_reset_serial = settings.reset_serial;

    vk_taa_frame_context ctx = {};
    std::memcpy(ctx.base_view, view, sizeof(ctx.base_view));
    std::memcpy(ctx.base_projection, projection, sizeof(ctx.base_projection));
    ctx.history_reset = reset;
    ctx.sequence_index = m_sequence;

    if (settings.enabled)
    {
        u32 const sample_id = (m_sequence % 8u) + 1u;
        ctx.jitter_x = (2.0f * halton(sample_id, 2)) / static_cast<float>(width);
        ctx.jitter_y = (-2.0f * halton(sample_id, 3)) / static_cast<float>(height);
    }
    apply_jitter(projection, ctx.jitter_x, ctx.jitter_y, ctx.jittered_projection);

    float vp[16] = {};
    mul_mat4(ctx.jittered_projection, view, vp);
    if (!invert_mat4(vp, ctx.constants.inverse_view_projection))
        throw std::runtime_error("vk_taa_renderer requires an invertible view-projection matrix");

    std::memcpy(ctx.constants.previous_view_projection, m_prev_vp.data(), sizeof(ctx.constants.previous_view_projection));
    ctx.constants.viewport[0] = 0.0f;
    ctx.constants.viewport[1] = 0.0f;
    ctx.constants.viewport[2] = 1.0f;
    ctx.constants.viewport[3] = 1.0f;
    ctx.constants.source_bounds[0] = 0.5f / static_cast<float>(width);
    ctx.constants.source_bounds[1] = 0.5f / static_cast<float>(height);
    ctx.constants.source_bounds[2] = (static_cast<float>(width) - 0.5f) / static_cast<float>(width);
    ctx.constants.source_bounds[3] = (static_cast<float>(height) - 0.5f) / static_cast<float>(height);
    ctx.constants.filter[0] = 1.0f / static_cast<float>(width);
    ctx.constants.filter[1] = 1.0f / static_cast<float>(height);
    ctx.constants.filter[2] = projection[14] == 1.0f && projection[15] == 0.0f ? projection[10] : 0.0f;
    ctx.constants.filter[3] = settings.use_history_mask ? 1.0f : 0.0f;
    ctx.constants.temporal[0] = settings.enabled ? std::clamp(settings.history_weight, 0.0f, 0.96f) : 0.0f;
    ctx.constants.temporal[1] = (!reset && m_history_valid && settings.enabled) ? 1.0f : 0.0f;
    ctx.constants.temporal[2] = std::max(settings.depth_tolerance, 1e-4f);
    ctx.constants.temporal[3] = static_cast<float>(m_sequence % 8u);

    std::memcpy(m_prev_vp.data(), vp, sizeof(m_prev_vp));
    ++m_sequence;
    return ctx;
}

rhi::rhi_texture_handle vk_taa_renderer::resolve(
    vk_taa_frame_context const& ctx,
    rhi::rhi_texture_handle scene_color,
    rhi::rhi_texture_handle scene_depth)
{
    if (!m_initialized || !m_backend || !m_textures)
        throw std::runtime_error("vk_taa_renderer::resolve requires initialized renderer");

    auto& b = *m_backend;
    if (!m_targets_initialized)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            b.transition_texture(m_history_color[i], rhi::resource_state::render_target);
            b.transition_texture(m_history_depth[i], rhi::resource_state::render_target);
            rhi::render_pass_desc clear_pass;
            rhi::color_attachment ca;
            ca.texture = m_history_color[i];
            ca.load = rhi::attachment_load::clear;
            ca.store = rhi::attachment_store::store;
            clear_pass.colors.push_back(ca);
            rhi::color_attachment da;
            da.texture = m_history_depth[i];
            da.load = rhi::attachment_load::clear;
            da.store = rhi::attachment_store::store;
            da.clear[0] = 1.0f;
            clear_pass.colors.push_back(da);
            b.begin_render_pass(clear_pass);
            b.end_render_pass();
            b.transition_texture(m_history_color[i], rhi::resource_state::shader_resource);
            b.transition_texture(m_history_depth[i], rhi::resource_state::shader_resource);
        }
        m_targets_initialized = true;
    }

    u32 const curr = m_ping_pong;
    u32 const prev = 1u - m_ping_pong;

    b.transition_texture(m_history_color[curr], rhi::resource_state::render_target);
    b.transition_texture(m_history_depth[curr], rhi::resource_state::render_target);

    rhi::render_pass_desc pass;
    rhi::color_attachment out_color;
    out_color.texture = m_history_color[curr];
    out_color.load = rhi::attachment_load::clear;
    out_color.store = rhi::attachment_store::store;
    pass.colors.push_back(out_color);

    rhi::color_attachment out_depth;
    out_depth.texture = m_history_depth[curr];
    out_depth.load = rhi::attachment_load::clear;
    out_depth.store = rhi::attachment_store::store;
    out_depth.clear[0] = 1.0f;
    pass.colors.push_back(out_depth);

    b.begin_render_pass(pass);
    try
    {
        b.set_vertex_layout({});
        b.set_topology(rhi::topology::triangle_list);
        b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
        b.set_depth_bias(0.0f, 0.0f);
        b.set_depth_stencil_state(false, false, rhi::comparison_func::always);
        b.set_stencil_state(false);
        b.set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
        b.set_viewport(0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height));
        b.set_scissor(0, 0, m_width, m_height);

        b.bind_shader(rhi::shader_stage::vertex, m_fs_vs);
        b.bind_shader(rhi::shader_stage::pixel, m_taa_ps);
        b.update_buffer(m_temporal_cb, &ctx.constants, sizeof(ctx.constants));
        b.bind_constant_buffer(1, m_temporal_cb);
        b.bind_sampler(0, m_textures->linear_clamp_sampler());
        b.bind_texture(0, scene_color);
        b.bind_texture(1, m_history_color[prev]);
        b.bind_texture(2, m_history_depth[prev]);
        b.bind_texture(3, scene_depth);
        b.draw(3, 0);
    }
    catch (...)
    {
        b.end_render_pass();
        throw;
    }
    b.end_render_pass();
    b.transition_texture(m_history_color[curr], rhi::resource_state::shader_resource);
    b.transition_texture(m_history_depth[curr], rhi::resource_state::shader_resource);

    m_history_valid = true;
    m_ping_pong = 1u - m_ping_pong;
    return m_history_color[curr];
}

void vk_taa_renderer::blit_to_current_pass(
    rhi::rhi_texture_handle resolved_color,
    u32 viewport_w,
    u32 viewport_h,
    bool srgb_output)
{
    if (!m_initialized || !m_backend || !m_textures || resolved_color == RHI_INVALID_HANDLE)
        return;

    postprocess_constants cb = {};
    cb.viewport[0] = 0.0f;
    cb.viewport[1] = 0.0f;
    cb.viewport[2] = static_cast<float>(viewport_w);
    cb.viewport[3] = static_cast<float>(viewport_h);
    cb.source_bounds[0] = 0.0f;
    cb.source_bounds[1] = 0.0f;
    cb.source_bounds[2] = 1.0f;
    cb.source_bounds[3] = 1.0f;
    cb.filter[0] = srgb_output ? 1.0f : 0.0f;

    auto& b = *m_backend;
    b.update_buffer(m_blit_cb, &cb, sizeof(cb));
    b.set_vertex_layout({});
    b.set_topology(rhi::topology::triangle_list);
    b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    b.set_depth_bias(0.0f, 0.0f);
    b.set_depth_stencil_state(false, false, rhi::comparison_func::always);
    b.set_stencil_state(false);
    b.set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    b.set_viewport(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    b.set_scissor(0, 0, viewport_w, viewport_h);

    b.bind_shader(rhi::shader_stage::vertex, m_fs_vs);
    b.bind_shader(rhi::shader_stage::pixel, m_blit_ps);
    b.bind_constant_buffer(1, m_blit_cb);
    b.bind_sampler(0, m_textures->linear_clamp_sampler());
    b.bind_texture(0, resolved_color);
    b.draw(3, 0);
}

} // namespace xray::render::vulkan
