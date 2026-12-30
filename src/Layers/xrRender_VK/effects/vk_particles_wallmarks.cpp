#include "effects/vk_particles_wallmarks.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_fx_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos     : POSITION0;
    [[vk::location(1)]] float3 normal  : NORMAL0;
    [[vk::location(2)]] float2 uv      : TEXCOORD0;
    [[vk::location(3)]] float2 lmap_uv : TEXCOORD1;
    [[vk::location(4)]] float4 color   : COLOR0;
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

char const* k_fx_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_tex     : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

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
    float4 tex = g_tex.Sample(g_sampler, input.uv);
    if (parameters.y > 1.5f)
    {
        // R4 particle_distort.ps: write 2D distortion normal offset weighted by texture alpha and particle RGB energy.
        float factor = saturate(tex.a * dot(input.color.rgb, float3(0.333333f, 0.333333f, 0.333333f)));
        return float4(tex.rg, 0.0f, factor);
    }
    if (parameters.y > 0.5f)
    {
        // R4 effects_wallmark MUL_2X: 0.5 is identity (2 * 0.5 * dst = dst).
        // Masking with tex.a * life_alpha eliminates DXT3 123/255 border halos on blood drops while preserving DXT1 bullet marks.
        float mask = saturate(tex.a * input.color.a);
        float3 col = lerp(float3(0.5f, 0.5f, 0.5f), tex.rgb * input.color.rgb, mask);
        return float4(col, 1.0f);
    }
    if (parameters.x > 0.5f)
    {
        float r = length(input.uv * 2.0f - 1.0f);
        float disc = smoothstep(0.42f, 0.22f, r);
        float halo = exp(-r * r * 5.5f) * 0.50f * smoothstep(1.0f, 0.55f, r);
        float circle_mask = smoothstep(1.0f, 0.72f, r);
        float3 sun_rgb = tex.rgb * circle_mask + float3(1.0f, 0.97f, 0.90f) * (disc * 0.85f + halo);
        float sun_a = saturate(max(tex.a * circle_mask, disc + halo));
        return float4(sun_rgb * input.color.rgb, sun_a * input.color.a);
    }
    return tex * input.color;
}
)";

void normalize3(float v[3]) noexcept
{
    float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len > 1e-6f)
    {
        v[0] /= len;
        v[1] /= len;
        v[2] /= len;
    }
}

void cross3(float const a[3], float const b[3], float out[3]) noexcept
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

void transform_point(float const m[16], float const p[3], float out[3]) noexcept
{
    out[0] = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
    out[1] = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
    out[2] = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
}

void transform_dir(float const m[16], float const d[3], float out[3]) noexcept
{
    out[0] = m[0] * d[0] + m[1] * d[1] + m[2] * d[2];
    out[1] = m[4] * d[0] + m[5] * d[1] + m[6] * d[2];
    out[2] = m[8] * d[0] + m[9] * d[1] + m[10] * d[2];
    normalize3(out);
}

} // namespace

vk_effects_renderer::~vk_effects_renderer()
{
    shutdown();
}

bool vk_effects_renderer::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";
    auto vs = compiler.compile(k_fx_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps = compiler.compile(k_fx_ps_hlsl, rhi::shader_stage::pixel, opts);
    if (!vs.success || !ps.success)
        throw std::runtime_error("FX HLSL compilation failed: " + vs.error_log + ps.error_log);

    m_vs = backend.create_shader(rhi::shader_stage::vertex, vs.bytecode.data(), vs.bytecode.size() * sizeof(u32), "main");
    m_ps = backend.create_shader(rhi::shader_stage::pixel, ps.bytecode.data(), ps.bytecode.size() * sizeof(u32), "main");

    frame_constants fc = {};
    vk_scene_renderer::set_identity(fc.view);
    vk_scene_renderer::set_identity(fc.projection);
    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(fc), &fc);

    object_constants oc = {};
    vk_scene_renderer::set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;
    m_object_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(oc), &oc);

    m_layout.stride = sizeof(scene_vertex);
    m_layout.attributes = {
        {0, rhi::format::r32g32b32_float,    offsetof(scene_vertex, pos)},
        {1, rhi::format::r32g32b32_float,    offsetof(scene_vertex, normal)},
        {2, rhi::format::r32g32_float,       offsetof(scene_vertex, uv)},
        {3, rhi::format::r32g32_float,       offsetof(scene_vertex, lmap_uv)},
        {4, rhi::format::r32g32b32a32_float, offsetof(scene_vertex, color)}
    };

    if (m_vs == RHI_INVALID_HANDLE || m_ps == RHI_INVALID_HANDLE || m_frame_cb == RHI_INVALID_HANDLE || m_object_cb == RHI_INVALID_HANDLE)
    {
        shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void vk_effects_renderer::shutdown() noexcept
{
    if (m_backend)
    {
        if (m_frame_cb != RHI_INVALID_HANDLE) m_backend->destroy_buffer(m_frame_cb);
        if (m_object_cb != RHI_INVALID_HANDLE) m_backend->destroy_buffer(m_object_cb);
        if (m_vs != RHI_INVALID_HANDLE) m_backend->destroy_shader(m_vs);
        if (m_ps != RHI_INVALID_HANDLE) m_backend->destroy_shader(m_ps);
    }
    m_frame_cb = m_object_cb = RHI_INVALID_HANDLE;
    m_vs = m_ps = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_textures = nullptr;
    m_initialized = false;
}

void vk_effects_renderer::draw_3d_quads(
    scene_camera const& camera,
    scene_vertex const* vertices,
    size_t vertex_count,
    rhi::rhi_texture_handle texture,
    bool additive,
    float depth_bias_constant,
    float depth_bias_slope,
    bool depth_write,
    bool circular_sun)
{
    draw_3d_quads_ex(camera, vertices, vertex_count, texture,
        additive ? vk_fx_blend_mode::additive : vk_fx_blend_mode::alpha,
        depth_bias_constant, depth_bias_slope, depth_write, circular_sun);
}

void vk_effects_renderer::draw_3d_quads_ex(
    scene_camera const& camera,
    scene_vertex const* vertices,
    size_t vertex_count,
    rhi::rhi_texture_handle texture,
    vk_fx_blend_mode blend_mode,
    float depth_bias_constant,
    float depth_bias_slope,
    bool depth_write,
    bool circular_sun)
{
    if (!m_initialized || !vertices || !vertex_count)
        return;

    frame_constants fc = {};
    vk_scene_renderer::set_look_at_lh_vk(fc.view, camera.position, camera.target, camera.up);
    vk_scene_renderer::apply_camera_projection(camera, fc.projection);
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));
    m_backend->bind_constant_buffer(0, m_frame_cb);

    object_constants oc = {};
    vk_scene_renderer::set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;
    oc.parameters[0] = circular_sun ? 1.0f : 0.0f;
    oc.parameters[1] = (blend_mode == vk_fx_blend_mode::distort) ? 2.0f
        : ((blend_mode == vk_fx_blend_mode::mul_2x) ? 1.0f : 0.0f);
    m_backend->update_buffer(m_object_cb, &oc, sizeof(oc));
    m_backend->bind_constant_buffer(1, m_object_cb);

    rhi::rhi_texture_handle bound_tex = m_textures->white_texture();
    if (texture != RHI_INVALID_HANDLE)
    {
        VkImageView view = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (m_backend->get_texture_vk(texture, view, layout))
            bound_tex = texture;
    }
    m_backend->bind_texture(0, bound_tex);
    m_backend->bind_sampler(0, m_textures->linear_clamp_sampler());
    m_backend->set_topology(rhi::topology::triangle_list);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    m_backend->set_depth_stencil_state(true, depth_write, rhi::comparison_func::less_equal);
    m_backend->set_depth_bias(depth_bias_constant, depth_bias_slope);

    rhi::blend src_blend = rhi::blend::src_alpha;
    rhi::blend dst_blend = rhi::blend::inv_src_alpha;
    if (blend_mode == vk_fx_blend_mode::additive)
    {
        src_blend = rhi::blend::src_alpha;
        dst_blend = rhi::blend::one;
    }
    else if (blend_mode == vk_fx_blend_mode::mul_2x)
    {
        src_blend = rhi::blend::dest_color;
        dst_blend = rhi::blend::src_color;
    }
    m_backend->set_blend_state(true, src_blend, dst_blend, rhi::blend_op::add);

    m_backend->set_vertex_layout(m_layout);
    m_backend->bind_shader(rhi::shader_stage::vertex, m_vs);
    m_backend->bind_shader(rhi::shader_stage::pixel, m_ps);
    m_backend->draw_transient_vertices(vertices, vertex_count * sizeof(scene_vertex), static_cast<u32>(vertex_count));
    m_backend->set_depth_bias(0.0f, 0.0f);
}

scene_camera hud_particle_camera(scene_camera const& world, float const (&hud_proj)[16]) noexcept
{
    float const x = std::abs(hud_proj[0]);
    float const y = std::abs(hud_proj[5]);
    if (!(x > 1e-4f && y > 1e-4f && std::isfinite(x) && std::isfinite(y)))
        return world;

    scene_camera camera = world;
    camera.fov_y_rad = 2.0f * std::atan(1.0f / y);
    camera.aspect = y / x;
    return camera;
}

void vk_particle_system::update(float dt)
{
    for (size_t i = 0; i < m_particles.size();)
    {
        auto& p = m_particles[i];
        p.age += dt;
        if (p.age >= p.lifetime)
        {
            m_particles[i] = m_particles.back();
            m_particles.pop_back();
            continue;
        }
        p.position[0] += p.velocity[0] * dt;
        p.position[1] += p.velocity[1] * dt;
        p.position[2] += p.velocity[2] * dt;
        ++i;
    }
}

void vk_particle_system::render(vk_effects_renderer& renderer, scene_camera const& camera) const
{
    if (m_particles.empty())
        return;

    float fwd[3] = {
        camera.target[0] - camera.position[0],
        camera.target[1] - camera.position[1],
        camera.target[2] - camera.position[2]
    };
    normalize3(fwd);
    float right[3] = {};
    cross3(camera.up, fwd, right);
    normalize3(right);
    float up[3] = {};
    cross3(fwd, right, up);

    std::vector<scene_vertex> verts;
    verts.reserve(m_particles.size() * 6);
    for (auto const& p : m_particles)
    {
        float const fade = std::clamp(1.0f - p.age / std::max(1e-4f, p.lifetime), 0.0f, 1.0f);
        float const hs = p.size * 0.5f;

        auto make_v = [&](float sx, float sy, float u, float v)
        {
            scene_vertex sv;
            sv.pos[0] = p.position[0] + right[0] * sx * hs + up[0] * sy * hs;
            sv.pos[1] = p.position[1] + right[1] * sx * hs + up[1] * sy * hs;
            sv.pos[2] = p.position[2] + right[2] * sx * hs + up[2] * sy * hs;
            sv.uv[0] = u;
            sv.uv[1] = v;
            sv.color[0] = p.color[0];
            sv.color[1] = p.color[1];
            sv.color[2] = p.color[2];
            sv.color[3] = p.color[3] * fade;
            return sv;
        };

        scene_vertex const tl = make_v(-1.0f, +1.0f, 0.0f, 0.0f);
        scene_vertex const tr = make_v(+1.0f, +1.0f, 1.0f, 0.0f);
        scene_vertex const br = make_v(+1.0f, -1.0f, 1.0f, 1.0f);
        scene_vertex const bl = make_v(-1.0f, -1.0f, 0.0f, 1.0f);
        verts.push_back(tl); verts.push_back(tr); verts.push_back(br);
        verts.push_back(tl); verts.push_back(br); verts.push_back(bl);
    }

    renderer.draw_3d_quads(camera, verts.data(), verts.size(), m_texture, m_additive);
}

void vk_wallmark_system::add_static_wallmark(
    float const pos[3],
    float const normal[3],
    float radius,
    float const color[4],
    rhi::rhi_texture_handle texture,
    float lifetime,
    float rotation,
    bool mul_2x)
{
    constexpr size_t k_max_wallmarks = 512;
    if (m_decals.size() >= k_max_wallmarks)
        m_decals.erase(m_decals.begin());

    vk_wallmark_decal d;
    d.is_bone_attached = false;
    d.mul_2x = mul_2x;
    std::memcpy(d.position, pos, 12);
    std::memcpy(d.normal, normal, 12);
    normalize3(d.normal);
    d.radius = radius;
    d.rotation = rotation;
    std::memcpy(d.color, color, 16);
    d.texture = texture;
    d.remaining_life = lifetime;
    d.total_life = std::max(lifetime, 0.01f);
    m_decals.push_back(d);
}

void vk_wallmark_system::add_npc_bone_wallmark(
    u32 entity_id,
    u16 bone_id,
    float const local_pos[3],
    float const local_normal[3],
    float radius,
    float const color[4],
    rhi::rhi_texture_handle texture,
    float lifetime)
{
    vk_wallmark_decal d;
    d.is_bone_attached = true;
    d.entity_id = entity_id;
    d.bone_id = bone_id;
    std::memcpy(d.local_pos, local_pos, 12);
    std::memcpy(d.local_normal, local_normal, 12);
    normalize3(d.local_normal);
    std::memcpy(d.position, local_pos, 12);
    std::memcpy(d.normal, d.local_normal, 12);
    d.radius = radius;
    std::memcpy(d.color, color, 16);
    d.texture = texture;
    d.remaining_life = lifetime;
    m_decals.push_back(d);
}

void vk_wallmark_system::update_npc_bones(u32 entity_id, std::vector<std::array<float, 16>> const& bone_worlds)
{
    m_npc_bones[entity_id] = bone_worlds;
    for (auto& d : m_decals)
    {
        if (!d.is_bone_attached || d.entity_id != entity_id || d.bone_id >= bone_worlds.size())
            continue;
        float const* m = bone_worlds[d.bone_id].data();
        transform_point(m, d.local_pos, d.position);
        transform_dir(m, d.local_normal, d.normal);
    }
}

void vk_wallmark_system::step(float dt)
{
    for (size_t i = 0; i < m_decals.size();)
    {
        m_decals[i].remaining_life -= dt;
        if (m_decals[i].remaining_life <= 0.0f)
        {
            m_decals[i] = m_decals.back();
            m_decals.pop_back();
            continue;
        }
        ++i;
    }
}

void vk_wallmark_system::clear()
{
    m_decals.clear();
    m_npc_bones.clear();
}

void vk_wallmark_system::render(vk_effects_renderer& renderer, scene_camera const& camera) const
{
    if (m_decals.empty())
        return;

    struct batch_key
    {
        rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE;
        bool mul_2x = false;
        bool operator==(batch_key const& o) const noexcept { return texture == o.texture && mul_2x == o.mul_2x; }
    };
    struct batch
    {
        batch_key key;
        std::vector<scene_vertex> verts;
    };
    std::vector<batch> batches;

    for (auto const& d : m_decals)
    {
        float n[3] = {d.normal[0], d.normal[1], d.normal[2]};
        normalize3(n);
        float ref_up[3] = {0.0f, 1.0f, 0.0f};
        if (std::abs(n[1]) > 0.9f)
        {
            ref_up[0] = 1.0f; ref_up[1] = 0.0f; ref_up[2] = 0.0f;
        }
        float base_t[3] = {}, base_b[3] = {};
        cross3(ref_up, n, base_t);
        normalize3(base_t);
        cross3(n, base_t, base_b);

        float const ca = std::cos(d.rotation);
        float const sa = std::sin(d.rotation);
        float const tangent[3] = {
            base_t[0] * ca + base_b[0] * sa,
            base_t[1] * ca + base_b[1] * sa,
            base_t[2] * ca + base_b[2] * sa
        };
        float const bitangent[3] = {
            -base_t[0] * sa + base_b[0] * ca,
            -base_t[1] * sa + base_b[1] * ca,
            -base_t[2] * sa + base_b[2] * ca
        };

        float const offset_p[3] = {
            d.position[0] + n[0] * 0.01f,
            d.position[1] + n[1] * 0.01f,
            d.position[2] + n[2] * 0.01f
        };

        float col[4];
        std::memcpy(col, d.color, 16);
        if (d.mul_2x)
        {
            float const fade_window = std::min(3.0f, std::max(0.5f, d.total_life * 0.25f));
            float const life_alpha = std::clamp(d.remaining_life / fade_window, 0.0f, 1.0f);
            col[3] *= life_alpha;
        }

        auto make_v = [&](float sx, float sy, float u, float v)
        {
            scene_vertex sv;
            sv.pos[0] = offset_p[0] + tangent[0] * sx * d.radius + bitangent[0] * sy * d.radius;
            sv.pos[1] = offset_p[1] + tangent[1] * sx * d.radius + bitangent[1] * sy * d.radius;
            sv.pos[2] = offset_p[2] + tangent[2] * sx * d.radius + bitangent[2] * sy * d.radius;
            sv.uv[0] = u;
            sv.uv[1] = v;
            std::memcpy(sv.color, col, 16);
            return sv;
        };

        batch_key const key{d.texture, d.mul_2x};
        auto it = std::find_if(batches.begin(), batches.end(),
            [&](batch const& b) { return b.key == key; });
        if (it == batches.end())
        {
            batches.push_back({key, {}});
            it = std::prev(batches.end());
        }

        scene_vertex const tl = make_v(-1.0f, +1.0f, 0.0f, 0.0f);
        scene_vertex const tr = make_v(+1.0f, +1.0f, 1.0f, 0.0f);
        scene_vertex const br = make_v(+1.0f, -1.0f, 1.0f, 1.0f);
        scene_vertex const bl = make_v(-1.0f, -1.0f, 0.0f, 1.0f);
        it->verts.push_back(tl); it->verts.push_back(tr); it->verts.push_back(br);
        it->verts.push_back(tl); it->verts.push_back(br); it->verts.push_back(bl);
    }

    for (auto const& b : batches)
    {
        if (b.verts.empty())
            continue;
        renderer.draw_3d_quads_ex(camera, b.verts.data(), b.verts.size(), b.key.texture,
            b.key.mul_2x ? vk_fx_blend_mode::mul_2x : vk_fx_blend_mode::alpha,
            -2.0f, -1.0f, false);
    }
}

} // namespace xray::render::vulkan
