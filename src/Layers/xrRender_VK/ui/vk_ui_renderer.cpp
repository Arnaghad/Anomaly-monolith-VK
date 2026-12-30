#include "ui/vk_ui_renderer.h"
#include "vulkan/material_contract.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_ui_vs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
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
    o.color = input.color * tint;
    o.uv = input.uv;
    return o;
}
)";

char const* k_imgui_vs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
};

struct VSIn
{
    [[vk::location(0)]] float2 pos   : POSITION0;
    [[vk::location(1)]] float2 uv    : TEXCOORD0;
    [[vk::location(2)]] float4 color : COLOR0;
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
    float4 wp = mul(world, float4(input.pos.x, input.pos.y, 0.0f, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.color = input.color * tint;
    o.uv = input.uv;
    return o;
}
)";

char const* k_ui_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_tex : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
};

struct PSIn
{
    float4 pos   : SV_Position;
    float4 color : COLOR0;
    float2 uv    : TEXCOORD0;
};

float4 main(PSIn input) : SV_Target0
{
    // Narrow the bilinear transition for enlarged UI artwork. Stay within
    // the same four texels so adjacent icons on a sheet cannot bleed in.
    float2 uv = input.uv;
    float2 dx = ddx(uv), dy = ddy(uv);
    if (parameters.y > 0.0f && parameters.z == 0.0f)
    {
        uint width, height;
        g_tex.GetDimensions(width, height);
        float2 size = float2(width, height);
        float2 footprint = (abs(dx) + abs(dy)) * size;
        float2 strength = saturate((1.0f - footprint) * 1.25f);
        float2 f = frac(uv * size - 0.5f);
        uv += (smoothstep(0.0f, 1.0f, f) - f) * strength / size;
    }
    float4 sampled = g_tex.SampleGrad(g_sampler, uv, dx, dy);
    sampled.rgb = lerp(sampled.rgb, float3(1.0f, 1.0f, 1.0f), parameters.z);
    float4 tex_color = lerp(float4(1.0f, 1.0f, 1.0f, 1.0f), sampled, parameters.y);
    float4 out_col = tex_color * input.color;
    if (parameters.x > 0.0f && out_col.a < parameters.x)
        discard;
    if (parameters.w > 0.0f)
    {
        float3 rgb = saturate(out_col.rgb);
        out_col.rgb = lerp(rgb / 12.92f, pow((rgb + 0.055f) / 1.055f, 2.4f), step(0.04045f, rgb));
    }
    return out_col;
}
)";

void set_identity(float (&m)[16]) noexcept
{
    std::memset(m, 0, sizeof(m));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void set_ortho_vk(float (&m)[16], float left, float right, float top, float bottom) noexcept
{
    std::memset(m, 0, sizeof(m));
    float const rw = (right - left) != 0.0f ? (right - left) : 1.0f;
    float const rh = (bottom - top) != 0.0f ? (bottom - top) : 1.0f;
    m[0] = 2.0f / rw;
    m[3] = -(right + left) / rw;
    m[5] = 2.0f / rh;
    m[7] = -(bottom + top) / rh;
    m[10] = 1.0f;
    m[15] = 1.0f;
}

u8 clamp_u8(int v) noexcept
{
    return static_cast<u8>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

} // namespace

vk_ui_renderer::~vk_ui_renderer()
{
    shutdown();
}

void vk_ui_renderer::unpack_abgr(u32 abgr, float& r, float& g, float& b, float& a) noexcept
{
    r = static_cast<float>(abgr & 0xffu) / 255.0f;
    g = static_cast<float>((abgr >> 8) & 0xffu) / 255.0f;
    b = static_cast<float>((abgr >> 16) & 0xffu) / 255.0f;
    a = static_cast<float>((abgr >> 24) & 0xffu) / 255.0f;
}

bool vk_ui_renderer::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";

    auto vs_res = compiler.compile(k_ui_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps_res = compiler.compile(k_ui_ps_hlsl, rhi::shader_stage::pixel, opts);
    auto ivs_res = compiler.compile(k_imgui_vs_hlsl, rhi::shader_stage::vertex, opts);
    if (!vs_res.success || !ps_res.success || !ivs_res.success)
        throw std::runtime_error("UI HLSL shader compilation failed: " + vs_res.error_log + ps_res.error_log + ivs_res.error_log);

    m_ui_vs = backend.create_shader(rhi::shader_stage::vertex, vs_res.bytecode.data(), vs_res.bytecode.size() * sizeof(u32), "main");
    m_ui_ps = backend.create_shader(rhi::shader_stage::pixel, ps_res.bytecode.data(), ps_res.bytecode.size() * sizeof(u32), "main");
    m_imgui_vs = backend.create_shader(rhi::shader_stage::vertex, ivs_res.bytecode.data(), ivs_res.bytecode.size() * sizeof(u32), "main");
    m_imgui_ps = m_ui_ps;

    if (m_ui_vs == RHI_INVALID_HANDLE || m_ui_ps == RHI_INVALID_HANDLE || m_imgui_vs == RHI_INVALID_HANDLE)
    {
        shutdown();
        return false;
    }

    frame_constants fc = {};
    set_identity(fc.view);
    set_ortho_vk(fc.projection, 0.0f, float(m_viewport_width), 0.0f, float(m_viewport_height));
    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(fc), &fc);

    object_constants oc = {};
    set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;
    oc.parameters[1] = 1.0f;
    m_object_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(oc), &oc);

    m_ui_layout.stride = sizeof(ui_vertex);
    m_ui_layout.attributes = {
        {0, rhi::format::r32g32b32_float,    0},
        {1, rhi::format::r32g32b32a32_float, 12},
        {2, rhi::format::r32g32_float,       28}
    };

    m_imgui_layout.stride = sizeof(vk_imgui_vertex);
    m_imgui_layout.attributes = {
        {0, rhi::format::r32g32_float,  0},
        {1, rhi::format::r32g32_float,  8},
        {2, rhi::format::r8g8b8a8_unorm, 16}
    };

    if (m_frame_cb == RHI_INVALID_HANDLE || m_object_cb == RHI_INVALID_HANDLE)
    {
        shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void vk_ui_renderer::shutdown() noexcept
{
    if (m_backend)
    {
        if (m_frame_cb != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_frame_cb);
        if (m_object_cb != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_object_cb);
        if (m_ui_vs != RHI_INVALID_HANDLE)
            m_backend->destroy_shader(m_ui_vs);
        if (m_ui_ps != RHI_INVALID_HANDLE)
            m_backend->destroy_shader(m_ui_ps);
        if (m_imgui_vs != RHI_INVALID_HANDLE)
            m_backend->destroy_shader(m_imgui_vs);
    }
    m_frame_cb = RHI_INVALID_HANDLE;
    m_object_cb = RHI_INVALID_HANDLE;
    m_ui_vs = RHI_INVALID_HANDLE;
    m_ui_ps = RHI_INVALID_HANDLE;
    m_imgui_vs = RHI_INVALID_HANDLE;
    m_imgui_ps = RHI_INVALID_HANDLE;
    m_scissor_stack.clear();
    m_record_target = nullptr;
    m_record_scissor_stack.clear();
    m_backend = nullptr;
    m_textures = nullptr;
    m_linearize_colors = false;
    m_record_linearize = false;
    m_initialized = false;
}

void vk_ui_renderer::set_viewport_size(u32 width, u32 height)
{
    u32 const w = std::max(1u, width);
    u32 const h = std::max(1u, height);
    if (m_record_target)
    {
        m_record_viewport_w = w;
        m_record_viewport_h = h;
    }
    else
    {
        m_viewport_width = w;
        m_viewport_height = h;
    }
}

u32 vk_ui_renderer::viewport_width() const noexcept
{
    return m_record_target ? m_record_viewport_w : m_viewport_width;
}

u32 vk_ui_renderer::viewport_height() const noexcept
{
    return m_record_target ? m_record_viewport_h : m_viewport_height;
}

void vk_ui_renderer::set_linearize_colors(bool enabled) noexcept
{
    if (m_record_target)
        m_record_linearize = enabled;
    else
        m_linearize_colors = enabled;
}

bool vk_ui_renderer::linearize_colors() const noexcept
{
    return m_record_target ? m_record_linearize : m_linearize_colors;
}

void vk_ui_renderer::begin_recording(vk_ui_command_list* target, u32 viewport_w, u32 viewport_h, bool linearize_colors)
{
    m_record_target = target;
    m_record_viewport_w = std::max(1u, viewport_w);
    m_record_viewport_h = std::max(1u, viewport_h);
    m_record_linearize = linearize_colors;
    m_record_scissor_stack.clear();
    if (m_record_target)
        m_record_target->clear();
}

void vk_ui_renderer::end_recording() noexcept
{
    m_record_target = nullptr;
    m_record_scissor_stack.clear();
}

void vk_ui_renderer::record_ui3d_marker(u32 batch_index)
{
    if (!m_record_target)
        return;
    vk_ui_recorded_draw draw;
    draw.draw_kind = vk_ui_recorded_draw::kind::ui3d_marker;
    draw.batch_index = batch_index;
    draw.viewport_w = m_record_viewport_w;
    draw.viewport_h = m_record_viewport_h;
    draw.linearize_colors = m_record_linearize;
    m_record_target->draws.push_back(draw);
}

void vk_ui_renderer::push_scissor(u32 x, u32 y, u32 width, u32 height)
{
    if (m_record_target)
        m_record_scissor_stack.push_back({x, y, width, height});
    else
        m_scissor_stack.push_back({x, y, width, height});
}

void vk_ui_renderer::pop_scissor()
{
    if (m_record_target)
    {
        if (!m_record_scissor_stack.empty())
            m_record_scissor_stack.pop_back();
    }
    else if (!m_scissor_stack.empty())
    {
        m_scissor_stack.pop_back();
    }
}

void vk_ui_renderer::update_frame_ortho(float left, float top, float right, float bottom)
{
    frame_constants fc = {};
    set_identity(fc.view);
    set_ortho_vk(fc.projection, left, right, top, bottom);
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));
    m_backend->bind_constant_buffer(0, m_frame_cb);
}

void vk_ui_renderer::update_object_params_explicit(
    rhi::rhi_texture_handle tex,
    float alpha_ref,
    bool alpha_mask,
    bool linearize_colors)
{
    object_constants oc = {};
    set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;
    oc.parameters[0] = alpha_ref;
    oc.parameters[1] = (tex != RHI_INVALID_HANDLE) ? 1.0f : 0.0f;
    oc.parameters[2] = alpha_mask ? 1.0f : 0.0f;
    oc.parameters[3] = linearize_colors ? 1.0f : 0.0f;
    m_backend->update_buffer(m_object_cb, &oc, sizeof(oc));
    m_backend->bind_constant_buffer(1, m_object_cb);

    rhi::rhi_texture_handle bound_tex = (tex != RHI_INVALID_HANDLE) ? tex : m_textures->white_texture();
    m_backend->bind_texture(0, bound_tex);
    m_backend->bind_sampler(0, m_textures->linear_clamp_sampler());
}

void vk_ui_renderer::apply_2d_states_explicit(
    ui_blend_mode blend,
    rhi::topology topo,
    bool use_imgui_layout,
    u32 viewport_w,
    u32 viewport_h)
{
    m_backend->set_viewport(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    m_backend->set_topology(topo);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    m_backend->set_depth_stencil_state(false, false, rhi::comparison_func::always);
    m_backend->set_stencil_state(false);
    m_backend->set_vertex_layout(use_imgui_layout ? m_imgui_layout : m_ui_layout);
    m_backend->bind_shader(rhi::shader_stage::vertex, use_imgui_layout ? m_imgui_vs : m_ui_vs);
    m_backend->bind_shader(rhi::shader_stage::pixel, use_imgui_layout ? m_imgui_ps : m_ui_ps);

    switch (blend)
    {
        case ui_blend_mode::alpha:
            m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add);
            break;
        case ui_blend_mode::additive:
            m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::one, rhi::blend_op::add);
            break;
        case ui_blend_mode::opaque:
        default:
            m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
            break;
    }
}

void vk_ui_renderer::draw_vertices_explicit(
    rhi::rhi_texture_handle texture,
    rhi::topology topo,
    ui_vertex const* verts,
    size_t vertex_count,
    ui_blend_mode blend,
    float alpha_ref,
    bool alpha_mask,
    u32 viewport_w,
    u32 viewport_h,
    bool linearize_colors,
    scissor_rect const& scissor)
{
    if (!m_initialized || !verts || !vertex_count)
        return;

    update_frame_ortho(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    update_object_params_explicit(texture, alpha_ref, alpha_mask, linearize_colors);
    apply_2d_states_explicit(blend, topo, false, viewport_w, viewport_h);
    m_backend->set_scissor(scissor.x, scissor.y, scissor.w, scissor.h);

    m_backend->draw_transient_vertices(verts, vertex_count * sizeof(ui_vertex), static_cast<u32>(vertex_count));

    m_stats_draw_calls.fetch_add(1u, std::memory_order_relaxed);
    m_stats_vertices.fetch_add(static_cast<u32>(vertex_count), std::memory_order_relaxed);
}

void vk_ui_renderer::draw_vertices(
    rhi::rhi_texture_handle texture,
    rhi::topology topo,
    ui_vertex const* verts,
    size_t vertex_count,
    ui_blend_mode blend,
    float alpha_ref,
    bool alpha_mask)
{
    if (!m_initialized || !verts || !vertex_count)
        return;

    if (m_record_target)
    {
        vk_ui_recorded_draw draw;
        draw.draw_kind = vk_ui_recorded_draw::kind::vertices;
        draw.texture = texture;
        draw.topo = topo;
        draw.first_vertex = static_cast<u32>(m_record_target->vertices.size());
        draw.vertex_count = static_cast<u32>(vertex_count);
        draw.blend = blend;
        draw.alpha_ref = alpha_ref;
        draw.alpha_mask = alpha_mask;
        draw.linearize_colors = m_record_linearize;
        draw.viewport_w = m_record_viewport_w;
        draw.viewport_h = m_record_viewport_h;
        draw.scissor = m_record_scissor_stack.empty()
            ? scissor_rect{0u, 0u, m_record_viewport_w, m_record_viewport_h}
            : m_record_scissor_stack.back();
        m_record_target->vertices.insert(m_record_target->vertices.end(), verts, verts + vertex_count);
        m_record_target->draws.push_back(draw);
        return;
    }

    scissor_rect const scissor = m_scissor_stack.empty()
        ? scissor_rect{0u, 0u, m_viewport_width, m_viewport_height}
        : m_scissor_stack.back();
    draw_vertices_explicit(texture, topo, verts, vertex_count, blend, alpha_ref, alpha_mask,
        m_viewport_width, m_viewport_height, m_linearize_colors, scissor);
}

void vk_ui_renderer::draw_quad(
    rhi::rhi_texture_handle texture,
    float x0, float y0, float x1, float y1,
    float u0, float v0, float u1, float v1,
    u32 abgr,
    ui_blend_mode blend,
    float alpha_ref)
{
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    unpack_abgr(abgr, r, g, b, a);
    std::array<ui_vertex, 6> const quad = {{
        {x0, y0, 0.0f, r, g, b, a, u0, v0},
        {x1, y0, 0.0f, r, g, b, a, u1, v0},
        {x1, y1, 0.0f, r, g, b, a, u1, v1},
        {x0, y0, 0.0f, r, g, b, a, u0, v0},
        {x1, y1, 0.0f, r, g, b, a, u1, v1},
        {x0, y1, 0.0f, r, g, b, a, u0, v1}
    }};
    draw_vertices(texture, rhi::topology::triangle_list, quad.data(), quad.size(), blend, alpha_ref);
}

void vk_ui_renderer::draw_glyph_quads(
    rhi::rhi_texture_handle font_atlas,
    ui_glyph_quad const* quads,
    size_t quad_count,
    ui_blend_mode blend)
{
    if (!m_initialized || !quads || !quad_count)
        return;

    std::vector<ui_vertex> verts;
    verts.reserve(quad_count * 6);
    for (size_t i = 0; i < quad_count; ++i)
    {
        auto const& q = quads[i];
        float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
        unpack_abgr(q.abgr, r, g, b, a);
        verts.push_back({q.x0, q.y0, 0.0f, r, g, b, a, q.u0, q.v0});
        verts.push_back({q.x1, q.y0, 0.0f, r, g, b, a, q.u1, q.v0});
        verts.push_back({q.x1, q.y1, 0.0f, r, g, b, a, q.u1, q.v1});
        verts.push_back({q.x0, q.y0, 0.0f, r, g, b, a, q.u0, q.v0});
        verts.push_back({q.x1, q.y1, 0.0f, r, g, b, a, q.u1, q.v1});
        verts.push_back({q.x0, q.y1, 0.0f, r, g, b, a, q.u0, q.v1});
    }
    draw_vertices(font_atlas, rhi::topology::triangle_list, verts.data(), verts.size(), blend, 0.0f);
}

void vk_ui_renderer::render_imgui_lists_explicit(
    std::vector<vk_imgui_draw_list> const& lists,
    float display_pos_x,
    float display_pos_y,
    float display_width,
    float display_height,
    u32 viewport_w,
    u32 viewport_h,
    bool linearize_colors)
{
    if (!m_initialized || lists.empty())
        return;

    float const w = (display_width > 0.0f) ? display_width : static_cast<float>(viewport_w);
    float const h = (display_height > 0.0f) ? display_height : static_cast<float>(viewport_h);
    update_frame_ortho(display_pos_x, display_pos_y, display_pos_x + w, display_pos_y + h);
    apply_2d_states_explicit(ui_blend_mode::alpha, rhi::topology::triangle_list, true, viewport_w, viewport_h);

    for (auto const& dl : lists)
    {
        if (dl.vertices.empty() || dl.indices.empty() || dl.commands.empty())
            continue;

        m_backend->bind_transient_buffers(
            dl.vertices.data(), dl.vertices.size() * sizeof(vk_imgui_vertex),
            dl.indices.data(), dl.indices.size() * sizeof(u16),
            rhi::index_format::uint16);

        for (auto const& cmd : dl.commands)
        {
            if (cmd.elem_count == 0)
                continue;

            int x0 = std::max(0, static_cast<int>(cmd.clip_rect[0] - display_pos_x));
            int y0 = std::max(0, static_cast<int>(cmd.clip_rect[1] - display_pos_y));
            int x1 = std::min(static_cast<int>(viewport_w), static_cast<int>(cmd.clip_rect[2] - display_pos_x));
            int y1 = std::min(static_cast<int>(viewport_h), static_cast<int>(cmd.clip_rect[3] - display_pos_y));
            if (x1 <= x0 || y1 <= y0)
                continue;

            update_object_params_explicit(cmd.texture, 0.0f, false, linearize_colors);
            m_backend->set_scissor(static_cast<u32>(x0), static_cast<u32>(y0), static_cast<u32>(x1 - x0), static_cast<u32>(y1 - y0));
            m_backend->draw_transient_indexed_cmd(cmd.elem_count, cmd.idx_offset, cmd.vtx_offset);
            m_stats_draw_calls.fetch_add(1u, std::memory_order_relaxed);
            m_stats_vertices.fetch_add(cmd.elem_count, std::memory_order_relaxed);
        }
    }

    m_backend->set_scissor(0, 0, viewport_w, viewport_h);
}

void vk_ui_renderer::render_imgui_lists(
    std::vector<vk_imgui_draw_list> const& lists,
    float display_pos_x,
    float display_pos_y,
    float display_width,
    float display_height)
{
    if (!m_initialized || lists.empty())
        return;

    if (m_record_target)
    {
        vk_ui_recorded_draw draw;
        draw.draw_kind = vk_ui_recorded_draw::kind::imgui;
        draw.batch_index = static_cast<u32>(m_record_target->imgui_batches.size());
        draw.linearize_colors = m_record_linearize;
        draw.viewport_w = m_record_viewport_w;
        draw.viewport_h = m_record_viewport_h;
        vk_ui_recorded_imgui_batch batch;
        batch.lists = lists;
        batch.display_pos_x = display_pos_x;
        batch.display_pos_y = display_pos_y;
        batch.display_width = display_width;
        batch.display_height = display_height;
        m_record_target->imgui_batches.push_back(std::move(batch));
        m_record_target->draws.push_back(draw);
        return;
    }

    render_imgui_lists_explicit(lists, display_pos_x, display_pos_y, display_width, display_height,
        m_viewport_width, m_viewport_height, m_linearize_colors);
}

void vk_ui_renderer::replay(vk_ui_command_list const& list, std::function<void(u32)> const& on_ui3d_marker)
{
    if (!m_initialized)
        return;

    for (auto const& d : list.draws)
    {
        switch (d.draw_kind)
        {
            case vk_ui_recorded_draw::kind::vertices:
            {
                if (d.vertex_count == 0
                    || size_t(d.first_vertex) + size_t(d.vertex_count) > list.vertices.size())
                    break;
                draw_vertices_explicit(
                    d.texture,
                    d.topo,
                    list.vertices.data() + d.first_vertex,
                    d.vertex_count,
                    d.blend,
                    d.alpha_ref,
                    d.alpha_mask,
                    d.viewport_w,
                    d.viewport_h,
                    d.linearize_colors,
                    d.scissor);
                break;
            }
            case vk_ui_recorded_draw::kind::imgui:
            {
                if (d.batch_index >= list.imgui_batches.size())
                    break;
                auto const& b = list.imgui_batches[d.batch_index];
                render_imgui_lists_explicit(
                    b.lists,
                    b.display_pos_x,
                    b.display_pos_y,
                    b.display_width,
                    b.display_height,
                    d.viewport_w,
                    d.viewport_h,
                    d.linearize_colors);
                break;
            }
            case vk_ui_recorded_draw::kind::ui3d_marker:
            {
                if (on_ui3d_marker)
                    on_ui3d_marker(d.batch_index);
                break;
            }
        }
    }
}

vk_video_surface::~vk_video_surface()
{
    destroy();
}

void vk_video_surface::create(vk_texture_manager& textures, u32 width, u32 height)
{
    destroy();
    m_textures = &textures;
    m_width = std::max(1u, width);
    m_height = std::max(1u, height);
    m_rgba_scratch.assign(size_t(m_width) * m_height * 4u, 0xffu);
    m_texture = m_textures->create_rgba8_2d({}, m_width, m_height, m_rgba_scratch.data(), false);
}

void vk_video_surface::destroy() noexcept
{
    if (m_textures && m_texture.handle != RHI_INVALID_HANDLE)
        m_textures->destroy_texture(m_texture.handle);
    m_texture = {};
    m_textures = nullptr;
    m_width = 0;
    m_height = 0;
    m_rgba_scratch.clear();
}

void vk_video_surface::upload_rgba8(void const* rgba_pixels)
{
    if (!m_textures || m_texture.handle == RHI_INVALID_HANDLE || !rgba_pixels)
        return;
    m_textures->update_rgba8_2d(m_texture.handle, m_width, m_height, rgba_pixels);
}

void vk_video_surface::upload_yuv420(
    u8 const* y_plane, u8 const* u_plane, u8 const* v_plane,
    u32 y_stride, u32 uv_stride)
{
    if (!m_textures || m_texture.handle == RHI_INVALID_HANDLE || !y_plane || !u_plane || !v_plane)
        return;

    m_rgba_scratch.resize(size_t(m_width) * m_height * 4u);
    for (u32 y = 0; y < m_height; ++y)
    {
        u8 const* y_row = y_plane + size_t(y) * y_stride;
        u8 const* u_row = u_plane + size_t(y >> 1) * uv_stride;
        u8 const* v_row = v_plane + size_t(y >> 1) * uv_stride;
        u8* dst = m_rgba_scratch.data() + size_t(y) * m_width * 4u;

        for (u32 x = 0; x < m_width; ++x)
        {
            int const c = int(y_row[x]) - 16;
            int const d = int(u_row[x >> 1]) - 128;
            int const e = int(v_row[x >> 1]) - 128;

            int const r = (298 * c + 409 * e + 128) >> 8;
            int const g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            int const b = (298 * c + 516 * d + 128) >> 8;

            dst[4 * x + 0] = clamp_u8(r);
            dst[4 * x + 1] = clamp_u8(g);
            dst[4 * x + 2] = clamp_u8(b);
            dst[4 * x + 3] = 255;
        }
    }
    m_textures->update_rgba8_2d(m_texture.handle, m_width, m_height, m_rgba_scratch.data());
}

void vk_video_surface::draw(vk_ui_renderer& ui, float x, float y, float w, float h, u32 abgr) const
{
    if (m_texture.handle == RHI_INVALID_HANDLE)
        return;
    ui.draw_quad(m_texture.handle, x, y, x + w, y + h, 0.0f, 0.0f, 1.0f, 1.0f, abgr, ui_blend_mode::opaque);
}

void vk_loading_screen::render(
    vk_ui_renderer& ui,
    rhi::rhi_texture_handle background_tex,
    rhi::rhi_texture_handle logo_tex,
    float progress_0_to_1,
    u32 bar_abgr,
    ui_glyph_quad const* status_glyphs,
    size_t status_glyph_count,
    rhi::rhi_texture_handle font_atlas)
{
    float const vw = static_cast<float>(ui.viewport_width());
    float const vh = static_cast<float>(ui.viewport_height());
    float const clamped = std::clamp(progress_0_to_1, 0.0f, 1.0f);

    if (background_tex != RHI_INVALID_HANDLE)
        ui.draw_quad(background_tex, 0.0f, 0.0f, vw, vh, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffffu, ui_blend_mode::opaque);

    if (logo_tex != RHI_INVALID_HANDLE)
    {
        float const lx0 = vw * 0.25f;
        float const lx1 = vw * 0.75f;
        float const ly0 = vh * 0.15f;
        float const ly1 = vh * 0.60f;
        ui.draw_quad(logo_tex, lx0, ly0, lx1, ly1, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffffu, ui_blend_mode::alpha);
    }

    float const bx0 = vw * 0.15f;
    float const bx1 = vw * 0.85f;
    float const by0 = vh * 0.78f;
    float const by1 = vh * 0.84f;
    ui.draw_quad(RHI_INVALID_HANDLE, bx0 - 2.0f, by0 - 2.0f, bx1 + 2.0f, by1 + 2.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xff202020u, ui_blend_mode::opaque);
    if (clamped > 0.0f)
        ui.draw_quad(RHI_INVALID_HANDLE, bx0, by0, bx0 + (bx1 - bx0) * clamped, by1, 0.0f, 0.0f, 1.0f, 1.0f, bar_abgr, ui_blend_mode::opaque);

    if (status_glyphs && status_glyph_count > 0 && font_atlas != RHI_INVALID_HANDLE)
        ui.draw_glyph_quads(font_atlas, status_glyphs, status_glyph_count, ui_blend_mode::alpha);
}

} // namespace xray::render::vulkan
