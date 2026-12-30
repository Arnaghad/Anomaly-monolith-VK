#include "effects/vk_detail_grass.h"
#include "scene/vk_level_loader.h"
#include "vulkan/material_contract.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

#pragma pack(push, 1)
struct raw_detail_header
{
    u32 version;
    u32 object_count;
    int offs_x;
    int offs_z;
    u32 size_x;
    u32 size_z;
};

struct raw_detail_slot_v3
{
    u32 y_base   : 12;
    u32 y_height : 8;
    u32 id0      : 6;
    u32 id1      : 6;
    u32 id2      : 6;
    u32 id3      : 6;
    u32 c_dir    : 4;
    u32 c_hemi   : 4;
    u32 c_r      : 4;
    u32 c_g      : 4;
    u32 c_b      : 4;
    u16 palette[4];
};
static_assert(sizeof(raw_detail_slot_v3) == 16);

struct raw_detail_slot_v4
{
    u32 id0      : 14;
    u32 id1      : 14;
    u32 c_dir    : 4;
    u32 id2      : 14;
    u32 id3      : 14;
    u32 c_hemi   : 4;
    u32 y_base   : 12;
    u32 y_height : 8;
    u32 c_r      : 4;
    u32 c_g      : 4;
    u32 c_b      : 4;
    u16 palette[4];
};
static_assert(sizeof(raw_detail_slot_v4) == 20);
#pragma pack(pop)

constexpr u32 k_grass_max_indirect_draws = 128u;
constexpr u32 k_grass_indirect_header_verts = 32u; // 32 * 64 = 2048 bytes = 128 VkDrawIndirectCommands

struct alignas(16) compute_grass_params
{
    float cam_pos_dist[4]; // xyz = camera, w = max_dist
    float wind_params[4];  // x = time, y = strength, z = count, w = rotate
    float frustum_vp[16];
    float cull_flags[4];   // x > 0.5 => frustum cull, y > 0.5 => 16x16 HOM cell mask
    float cell_grid[4];    // x = min_x, y = min_z, z = 16 / span_x, w = 16 / span_z
    u32 cell_mask[8];      // 256-bit visibility mask for 16x16 cells
};

struct grass_gpu_vertex
{
    float pos_u[4];
    float color_v[4];
    float lighting[4];
    float normal_pad[4];
};
static_assert(sizeof(grass_gpu_vertex) == 64);

struct grass_template_vertex
{
    float pos_u[4];
    float v_bend[4];
};
static_assert(sizeof(grass_template_vertex) == 32);

void append_billboard_template_verts(std::vector<std::array<float, 4>>& dst)
{
    for (u32 i = 0; i < 6u; ++i)
    {
        bool const top = (i == 0u || i == 1u || i == 3u);
        bool const right = (i == 1u || i == 2u || i == 4u);
        dst.push_back({right ? 0.5f : -0.5f, top ? 1.0f : 0.0f, 0.0f, right ? 1.0f : 0.0f});
        dst.push_back({top ? 0.0f : 1.0f, top ? 1.0f : 0.0f, 0.0f, 0.0f});
    }
}

char const* k_grass_cull_cs_hlsl = R"(
// Four float4 records per instance. Mesh vertices live in the static template VB.
[[vk::binding(0, 0)]] StructuredBuffer<float4> g_in : register(t0);
[[vk::binding(1, 0)]] RWByteAddressBuffer g_out : register(u1);
[[vk::binding(2, 0)]] cbuffer GrassCullCB : register(b2)
{
    float4 cam_pos_dist;
    float4 wind_params;
    row_major float4x4 frustum_vp;
    float4 cull_flags;
    float4 cell_grid;
    uint4 cell_mask[2];
};

groupshared uint gs_first_draw;
groupshared uint gs_multi_draw;
groupshared uint gs_global_base;
groupshared uint gs_scan[64];

[numthreads(64, 1, 1)]
void main(uint3 dtid : SV_DispatchThreadID, uint3 gtid3 : SV_GroupThreadID)
{
    uint gtid = gtid3.x;
    uint idx = dtid.x;
    bool visible = idx < uint(wind_params.z);

    float4 pos_scale = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (visible)
    {
        pos_scale = g_in[idx * 4];
        float3 delta = pos_scale.xyz - cam_pos_dist.xyz;
        visible = dot(delta, delta) <= cam_pos_dist.w * cam_pos_dist.w;
        if (visible && cull_flags.y > 0.5f)
        {
            uint cx = min(15u, uint(max(0.0f, (pos_scale.x - cell_grid.x) * cell_grid.z)));
            uint cz = min(15u, uint(max(0.0f, (pos_scale.z - cell_grid.y) * cell_grid.w)));
            uint bit_idx = cz * 16u + cx;
            uint widx = bit_idx >> 5;
            uint word = (widx < 4u) ? cell_mask[0][widx] : cell_mask[1][widx - 4u];
            visible = ((word & (1u << (bit_idx & 31u))) != 0u);
        }
        if (visible && cull_flags.x > 0.5f)
        {
            float4 clip = mul(frustum_vp, float4(pos_scale.xyz + float3(0.0f, 0.5f, 0.0f), 1.0f));
            float pad = 2.5f + pos_scale.w;
            visible = (clip.w >= -pad)
                && (abs(clip.x) <= clip.w + pad)
                && (abs(clip.y) <= clip.w + pad)
                && (clip.z <= clip.w + pad);
        }
    }

    float4 color_hemi = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 wind = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 mesh = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint draw_first = 0u;
    uint draw_idx = 0u;
    bool is_billboard = false;

    if (visible)
    {
        color_hemi = g_in[idx * 4 + 1];
        wind = g_in[idx * 4 + 2];
        mesh = g_in[idx * 4 + 3];
        draw_first = asuint(mesh.x);
        draw_idx = asuint(mesh.y);
        is_billboard = mesh.z > 0.5f;
    }

    if (gtid == 0u)
    {
        gs_first_draw = 0xFFFFFFFFu;
        gs_multi_draw = 0u;
        gs_global_base = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (visible)
        InterlockedMin(gs_first_draw, draw_idx);
    GroupMemoryBarrierWithGroupSync();

    if (visible && draw_idx != gs_first_draw)
        InterlockedOr(gs_multi_draw, 1u);
    gs_scan[gtid] = visible ? 1u : 0u;
    GroupMemoryBarrierWithGroupSync();

    uint dst = 0u;
    if (gs_multi_draw == 0u)
    {
        // Homogeneous workgroup: Hillis-Steele inclusive prefix sum -> 1 global atomic on instance_count (+4u).
        [unroll]
        for (uint stride = 1u; stride < 64u; stride <<= 1u)
        {
            uint val = (gtid >= stride) ? gs_scan[gtid - stride] : 0u;
            GroupMemoryBarrierWithGroupSync();
            gs_scan[gtid] += val;
            GroupMemoryBarrierWithGroupSync();
        }
        if (gtid == 63u && gs_scan[63] > 0u)
            g_out.InterlockedAdd(gs_first_draw * 16u + 4u, gs_scan[63], gs_global_base);
        GroupMemoryBarrierWithGroupSync();
        if (!visible)
            return;
        dst = gs_global_base + gs_scan[gtid] - 1u;
    }
    else
    {
        if (!visible)
            return;
        g_out.InterlockedAdd(draw_idx * 16u + 4u, 1u, dst);
    }

    float dist = length(pos_scale.xyz - cam_pos_dist.xyz);
    float wind_dist_fade = 1.0f - smoothstep(18.0f, 45.0f, dist);
    float edge_scale = 1.0f - smoothstep(cam_pos_dist.w * 0.80f, cam_pos_dist.w, dist);
    float eff_scale = pos_scale.w * edge_scale;
    float wave_phase = pos_scale.x * 0.35f + pos_scale.z * 0.25f + wind.x * 0.15f;
    float sway = sin(wind_params.x * 2.2f + wave_phase) * wind_params.y * wind.y * wind_dist_fade;
    float angle = wind_params.w > 0.5f ? wind.x : 0.0f;
    float sn, cs;
    sincos(angle, sn, cs);
    float3 wind_offset = float3(0.82f, 0.0f, 0.57f) * sway;
    float scale_xz = is_billboard ? (eff_scale * wind.z) : eff_scale;
    float scale_y = is_billboard ? (eff_scale * wind.w) : eff_scale;

    uint byte_off = (32u + draw_first + dst) * 64u;
    g_out.Store4(byte_off + 0u,  asuint(float4(pos_scale.xyz, scale_xz)));
    g_out.Store4(byte_off + 16u, asuint(float4(color_hemi.rgb, scale_y)));
    g_out.Store4(byte_off + 32u, asuint(float4(cs, sn, wind_offset.x, wind_offset.z)));
    g_out.Store4(byte_off + 48u, asuint(float4(color_hemi.w, mesh.w, eff_scale, 0.0f)));
}
)";

char const* k_grass_vs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

[[vk::binding(0, 2)]] cbuffer SceneForwardConstants : register(b0, space2)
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
    float4 light_pos_range[32];
    float4 light_color_type[32];
    float4 light_dir_cone[32];
    row_major float4x4 sun_shadow_vp;
    float4 shadow_params;
    row_major float4x4 sun_shadow_vp1;
    float4 shadow_params1;
    float4 env_params;
    float4 sky_params;
    float4 r4_params;
    float4 local_shadow_layout[32];
    float4 cluster_params;
    float4 cluster_depth;
};

struct VSIn
{
    [[vk::location(0)]] float4 pos_u         : POSITION0;
    [[vk::location(1)]] float4 v_bend        : TEXCOORD0;
    [[vk::location(2)]] float4 inst_pos_sx   : TEXCOORD1;
    [[vk::location(3)]] float4 inst_col_sy   : TEXCOORD2;
    [[vk::location(4)]] float4 inst_rot_wind : TEXCOORD3;
    [[vk::location(5)]] float4 inst_lighting : TEXCOORD4;
};

struct VSOut
{
    float4 pos       : SV_Position;
    float4 color     : COLOR0;
    float2 uv        : TEXCOORD0;
    float3 world_pos : TEXCOORD1;
    float4 lighting  : TEXCOORD2;
    float3 world_nrm : TEXCOORD3;
};

VSOut main(VSIn input)
{
    VSOut o;
    float3 local = input.pos_u.xyz;
    float2 uv = float2(input.pos_u.w, input.v_bend.x);
    float bend = input.v_bend.y;
    float cs = input.inst_rot_wind.x;
    float sn = input.inst_rot_wind.y;
    float3 oriented = float3(local.x * cs - local.z * sn, local.y, local.x * sn + local.z * cs);
    float3 base_rel = float3(oriented.x * input.inst_pos_sx.w, oriented.y * input.inst_col_sy.w, oriented.z * input.inst_pos_sx.w);
    float3 wind_disp = float3(input.inst_rot_wind.z, 0.0f, input.inst_rot_wind.w) * (bend * bend) * input.inst_lighting.z;
    float3 pos = input.inst_pos_sx.xyz + base_rel + wind_disp;
    float3 n = normalize(lerp(normalize(base_rel + float3(0.0f, 0.75f, 0.0f)), oriented, 0.25f));
    float4 wp = mul(world, float4(pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.color = float4(input.inst_col_sy.rgb * tint.rgb, tint.a);
    o.uv = uv;
    o.world_pos = wp.xyz;
    o.lighting = float4(input.inst_lighting.x, input.inst_lighting.y, wind_disp.x, wind_disp.z);
    o.world_nrm = n;
    return o;
}
)";

char const* k_grass_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_tex     : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
#if USE_SUN_SHADOW
[[vk::binding(6, 1)]] SamplerComparisonState g_shadow_cmp   : register(s6, space1);
[[vk::binding(7, 1)]] Texture2D<float>       g_shadow_atlas : register(t7, space1);
#endif
#if USE_BINDLESS_CUBES
[[vk::binding(1, 3)]] TextureCube<float4> g_cubes[256] : register(t1, space3);
#endif

[[vk::binding(0, 2)]] cbuffer SceneForwardConstants : register(b0, space2)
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
    float4 light_pos_range[32];
    float4 light_color_type[32];
    float4 light_dir_cone[32];
    row_major float4x4 sun_shadow_vp;
    float4 shadow_params;
    row_major float4x4 sun_shadow_vp1;
    float4 shadow_params1;
    float4 env_params;
    float4 sky_params;
    float4 r4_params;
    float4 local_shadow_layout[32];
    float4 cluster_params;
    float4 cluster_depth;
};

struct PSIn
{
    float4 pos       : SV_Position;
    float4 color     : COLOR0;
    float2 uv        : TEXCOORD0;
    float3 world_pos : TEXCOORD1;
    float4 lighting  : TEXCOORD2;
    float3 world_nrm : TEXCOORD3;
};

float3 tonemap_r4(float3 rgb, float scale)
{
    float3 x = max(rgb, 0.0f) * scale;
    return saturate((x * (1.0f + x / 2.89f)) / (1.0f + x));
}

float3 rotate_y_inv(float3 v, float a)
{
    float s, c;
    sincos(a, s, c);
    return float3(v.x * c - v.z * s, v.y, v.x * s + v.z * c);
}

float pow075(float x)
{
    float s = sqrt(max(x, 0.0f));
    return s * sqrt(s);
}

#if USE_SUN_SHADOW
float sample_local_shadow(uint index, float3 to_light, float3 geom_normal, float slope, float inv_range, bool spot)
{
    uint face = 0;
    float3 forward = light_dir_cone[index].xyz;
    float tan_half_fov = 1.0f;
    if (spot)
    {
        float c = light_dir_cone[index].w;
        tan_half_fov = sqrt(1.0f - c * c) / c;
    }

    float4 layout = local_shadow_layout[index];
    float tile_scale = layout.z;
    float texel = shadow_params.w;
    float border = 2.0f * texel;
    float usable_scale = max(tile_scale - 2.0f * border, texel);
    float dist = length(to_light);
    float world_texel = (2.0f * dist * tan_half_fov * texel) / usable_scale;
    float normal_bias = clamp(max(0.015f + 0.025f * slope, world_texel * (0.75f + 1.25f * slope)), 0.015f, 0.12f);
    float3 offset = geom_normal * normal_bias - to_light;

    if (!spot)
    {
        float3 a = abs(offset);
        if (a.x >= max(a.y, a.z))
        {
            face = offset.x < 0.0f ? 1u : 0u;
            forward = float3(sign(offset.x), 0.0f, 0.0f);
        }
        else if (a.y >= a.z)
        {
            face = offset.y < 0.0f ? 3u : 2u;
            forward = float3(0.0f, sign(offset.y), 0.0f);
        }
        else
        {
            face = offset.z < 0.0f ? 5u : 4u;
            forward = float3(0.0f, 0.0f, sign(offset.z));
        }
    }

    float z = dot(offset, forward);
    float near_z = layout.y > 0.0f ? layout.y : min(0.06f, 0.1f / inv_range);
    if (z <= near_z)
        return 1.0f;

    float3 up = abs(forward.y) < 0.98f ? float3(0.0f, 1.0f, 0.0f) : float3(0.0f, 0.0f, 1.0f);
    float3 right = normalize(cross(up, forward));
    up = cross(forward, right);
    float2 uv = 0.5f + float2(dot(offset, right), -dot(offset, up)) * (0.5f / (tan_half_fov * z));

    uint tile = (uint)layout.x + face;
    uint columns = max((uint)round(1.0f / max(tile_scale, 1e-4f)), 1u);
    float2 base = float2(tile % columns, tile / columns) * tile_scale + float2(0.0f, layout.w);
    float inset = 0.5f * texel;
    float2 lookup = base + border + uv * (tile_scale - 2.0f * border);
    float2 low = base + inset;
    float2 high = base + tile_scale - inset;
    float depth = (1.0f - near_z / max(near_z, z - 0.02f)) / (1.0f - near_z * inv_range);
    if (dist > 12.0f)
        return g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, clamp(lookup, low, high), depth);
    float sum = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; y += 2)
    {
        [unroll]
        for (int x = -1; x <= 1; x += 2)
        {
            float2 tap = clamp(lookup + float2(x, y) * (0.5f * texel), low, high);
            sum += g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, tap, depth);
        }
    }
    return sum * 0.25f;
}
#endif

float3 eval_grass_dynamic_lights(float3 world_pos, float3 n)
{
    uint mask = asuint(volume_params.w);
    if (mask == 0u)
        return 0.0f;
#if USE_SUN_SHADOW
    uint shadow_mask = asuint(r4_params.w);
#endif
    float3 sum = 0.0f;
    while (mask != 0u)
    {
        uint i = firstbitlow(mask);
        mask &= mask - 1u;
        float inv_range = light_pos_range[i].w;
        float light_type = light_color_type[i].w;
        if (inv_range <= 0.0f || light_type < 0.5f)
            continue;
        float3 to_light = light_pos_range[i].xyz - world_pos;
        float distance_squared = dot(to_light, to_light);
        float inv_attenuation_range = inv_range / 0.95f;
        float att = saturate(1.0f - distance_squared * inv_attenuation_range * inv_attenuation_range);
        if (att <= 0.0005f)
            continue;
        att *= att;

        float3 ldir = to_light * rsqrt(max(distance_squared, 1e-8f));
        bool spot = light_type > 1.5f;
        if (spot)
        {
            float cos_ang = dot(-ldir, light_dir_cone[i].xyz);
            float cos_outer = light_dir_cone[i].w;
            float cos_inner = lerp(cos_outer, 1.0f, 0.25f);
            att *= smoothstep(cos_outer, cos_inner, cos_ang);
        }
        // Wrapped two-sided foliage diffuse so horizontal lights illuminate upright blades.
        float ndotl = saturate(dot(n, ldir) * 0.5f + 0.5f);
        if (att <= 0.0f || ndotl <= 0.0f)
            continue;

#if USE_SUN_SHADOW
        if ((shadow_mask & (1u << i)) != 0u)
        {
            float3 bias_nrm = normalize(ldir + float3(0.0f, 0.35f, 0.0f));
            att *= sample_local_shadow(i, to_light, bias_nrm, 0.25f, inv_range, spot);
        }
#endif
        sum += light_color_type[i].rgb * (att * pow075(ndotl));
    }
    return sum;
}

#if USE_SUN_SHADOW
float sample_shadow_cascade(float3 biased_pos, row_major float4x4 vp, float4 sp, float bias, out float out_edge)
{
    out_edge = 1.0f;
    if (sp.z <= 0.0f)
        return 1.0f;
    float4 lc = mul(vp, float4(biased_pos, 1.0f));
    if (lc.w <= 1e-5f)
        return 1.0f;
    float3 q = lc.xyz / lc.w;
    out_edge = max(abs(q.x), abs(q.y));
    if (out_edge >= 1.0f || q.z <= 0.0f || q.z >= 1.0f)
    {
        out_edge = 1.0f;
        return 1.0f;
    }
    float2 local_uv = q.xy * 0.5f + 0.5f;
    float texel = sp.w;
    float2 tile_off = sp.xy;
    float tile_scale = sp.z;
    float2 low = tile_off + texel * 1.5f;
    float2 high = tile_off + tile_scale - texel * 1.5f;
    float2 base_uv = tile_off + local_uv * tile_scale;
    float cmp_d = clamp(q.z - bias, 0.0f, 1.0f);
    // 4-tap rotated hardware bilinear PCF matches the scene renderer and cuts grass shadow taps 2.25x.
    static const float2 k_pcf_offsets[4] = {
        float2(-0.85f, -0.35f),
        float2( 0.35f, -0.85f),
        float2( 0.85f,  0.35f),
        float2(-0.35f,  0.85f)
    };
    float sum = 0.0f;
    [unroll]
    for (int t = 0; t < 4; ++t)
    {
        float2 s_uv = clamp(base_uv + k_pcf_offsets[t] * texel, low, high);
        sum += g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, s_uv, cmp_d);
    }
    return sum * 0.25f;
}

float sample_shadow_cascade_1tap(float3 biased_pos, row_major float4x4 vp, float4 sp, float bias, out float out_edge)
{
    out_edge = 1.0f;
    if (sp.z <= 0.0f)
        return 1.0f;
    float4 lc = mul(vp, float4(biased_pos, 1.0f));
    if (lc.w <= 1e-5f)
        return 1.0f;
    float3 q = lc.xyz / lc.w;
    out_edge = max(abs(q.x), abs(q.y));
    if (out_edge >= 1.0f || q.z <= 0.0f || q.z >= 1.0f)
    {
        out_edge = 1.0f;
        return 1.0f;
    }
    float2 local_uv = q.xy * 0.5f + 0.5f;
    float texel = shadow_params.w;
    float2 tile_off = sp.xy;
    float tile_scale = sp.z;
    float2 low = tile_off + texel * 1.5f;
    float2 high = tile_off + tile_scale - texel * 1.5f;
    float2 base_uv = clamp(tile_off + local_uv * tile_scale, low, high);
    float cmp_d = clamp(q.z - bias, 0.0f, 1.0f);
    return g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, base_uv, cmp_d);
}

float sample_sun_shadow(float3 world_pos, float3 l, out float out_cascade_weight)
{
    out_cascade_weight = 0.0f;
    // Fade in camera space so a cached map refresh cannot move the fade boundary.
    float range_t = length(world_pos - viewport_params.xyz) * shadow_params1.w;
    if (shadow_params.z <= 0.0f || range_t >= 1.0f)
        return 1.0f;
    // Double-sided grass blades sit directly on sloped terrain: bias toward sun + slightly up
    // instead of along the random swaying blade normal so terrain depth texels never self-shadow grass.
    float3 bias_dir = normalize(l + float3(0.0f, 0.45f, 0.0f));
    float sun_elev = saturate(l.y);
    float n_off0 = lerp(0.14f, 0.06f, sun_elev);
    float d_bias0 = lerp(0.00075f, 0.00028f, sun_elev);
    float edge0 = 1.0f;
    float s0 = sample_shadow_cascade(world_pos + bias_dir * n_off0, sun_shadow_vp, shadow_params, d_bias0, edge0);
    // Looking along the sun axis, even distant receivers project into the near tile.
    // Finish the handoff before the outer fade starts.
    float w0 = (1.0f - smoothstep(0.70f, 1.0f, edge0)) * (1.0f - smoothstep(0.55f, 0.75f, range_t));
    if (w0 >= 0.999f)
    {
        out_cascade_weight = 1.0f;
        return s0;
    }
    if (shadow_params1.z > 0.0f)
    {
        float n_off1 = lerp(0.42f, 0.20f, sun_elev);
        float d_bias1 = lerp(0.00220f, 0.00090f, sun_elev);
        float edge1 = 1.0f;
        float s1 = sample_shadow_cascade_1tap(world_pos + bias_dir * n_off1, sun_shadow_vp1, shadow_params1, d_bias1, edge1);
        float w1 = (edge1 < 1.0f) ? 1.0f - smoothstep(0.75f, 1.0f, range_t) : 0.0f;
        out_cascade_weight = max(w0, w1);
        if (out_cascade_weight <= 1e-4f)
            return 1.0f;
        return lerp(s1, s0, w0 / out_cascade_weight);
    }
    out_cascade_weight = w0;
    return s0;
}
#endif

float4 main(PSIn input) : SV_Target0
{
    // Test the final, wind-displaced position. An instance can straddle the
    // roof even when its pivot is outside the room.
    if (all(abs(input.world_pos - extra_forward.xyz) < reflection_parameters.xyz))
        discard;

    float dist = length(input.world_pos - viewport_params.xyz);
    // Gentle positive mip bias keeps thin grass blades temporally stable across pixel boundaries while walking.
    float mip_bias = lerp(0.25f, 0.85f, smoothstep(4.0f, 35.0f, dist));
    float4 tex = g_tex.SampleBias(g_sampler, input.uv, mip_bias);
    float exposure = light_direction.w;
    if (exposure <= 0.0f)
    {
        if (tex.a < 0.35f)
            discard;
        float3 dyn = eval_grass_dynamic_lights(input.world_pos, float3(0.0f, 1.0f, 0.0f));
        float3 lit = ambient_color.rgb + light_color.rgb + dyn;
        return float4(tex.rgb * input.color.rgb * lit, 1.0f);
    }

    float out_alpha = 1.0f;
    if (r4_params.z > 0.5f)
    {
        // Rescale around 0.50 cutoff with bounded derivative width so opaque blade interiors (tex.a == 1.0)
        // ALWAYS reach full 1.0 MSAA coverage (zero screen-door holes) while edges remain smoothly anti-aliased.
        float a2c_cutoff = lerp(0.50f, 0.34f, smoothstep(10.0f, 50.0f, dist));
        float edge_w = clamp(fwidth(tex.a), 0.14f, 0.45f);
        out_alpha = saturate((tex.a - a2c_cutoff) / edge_w + 0.5f);
        if (out_alpha <= 0.02f)
            discard;
    }
    else
    {
        float cutoff = lerp(190.0f / 255.0f, 115.0f / 255.0f, smoothstep(12.0f, 55.0f, dist));
        if (tex.a < cutoff)
            discard;
    }

    float tm_scale = (r4_params.x > 0.0f) ? r4_params.x : exposure;
    // Blend crossed-card blade normals toward upward foliage normal so dark/bright card halves
    // never beat against the pixel grid as the player walks.
    float3 n = (dist < 30.0f)
        ? normalize(lerp(normalize(input.world_nrm), float3(0.0f, 1.0f, 0.0f), lerp(0.55f, 1.0f, smoothstep(8.0f, 30.0f, dist))))
        : float3(0.0f, 1.0f, 0.0f);
    float3 l = normalize(-light_direction.xyz);
    float ndotl = saturate(dot(n, l) * 0.65f + 0.35f);

    float hemi_vis = saturate(input.lighting.x);
    float3 hdiffuse = ambient_color.rgb;
    if (hemi_vis > 0.001f)
    {
        float light_h = pow(hemi_vis, 0.75f);
        float3 env_sample = 0.65f;
#if USE_BINDLESS_CUBES
        if (r4_params.y > 0.5f && env_params.x > 0.5f)
        {
            float3 dir_env = rotate_y_inv(n, sky_params.w);
            uint idx0 = uint(env_params.x);
            uint idx1 = uint(env_params.y);
            float blend_w = saturate(parameters.x);
            if (env_params.y <= 0.5f || idx0 == idx1 || blend_w <= 0.001f)
            {
                env_sample = g_cubes[NonUniformResourceIndex(idx0)].SampleLevel(g_sampler, dir_env, 0).rgb;
            }
            else if (blend_w >= 0.999f)
            {
                env_sample = g_cubes[NonUniformResourceIndex(idx1)].SampleLevel(g_sampler, dir_env, 0).rgb;
            }
            else
            {
                float3 e0 = g_cubes[NonUniformResourceIndex(idx0)].SampleLevel(g_sampler, dir_env, 0).rgb;
                float3 e1 = g_cubes[NonUniformResourceIndex(idx1)].SampleLevel(g_sampler, dir_env, 0).rgb;
                env_sample = lerp(e0, e1, blend_w);
            }
        }
#endif
        float3 env_d = forward_params.rgb * env_sample;
        env_d *= env_d;
        hdiffuse += env_d * light_h;
    }

    float fog = 0.0f;
    if (projection_params.w > 0.0f)
    {
        fog = saturate((dist - volume_params.x) / max(volume_params.y - volume_params.x, 1.0f)) * projection_params.w;
        fog = saturate(fog);
    }

    float3 shadow_pos = float3(input.world_pos.x - input.lighting.z, input.world_pos.y, input.world_pos.z - input.lighting.w);
    float baked_sun = saturate(input.lighting.y);
#if USE_SUN_SHADOW
    float shadow_fade = (1.0f - smoothstep(32.0f, 70.0f, dist)) * (1.0f - smoothstep(0.20f, 0.60f, fog));
    float sun_vis = baked_sun;
    if (shadow_fade > 0.001f)
    {
        float cascade_w = 0.0f;
        float sun_shadow = sample_sun_shadow(shadow_pos, l, cascade_w);
        sun_vis = lerp(baked_sun, sun_shadow, cascade_w * shadow_fade);
    }
#else
    float sun_vis = baked_sun;
#endif
    float3 dyn = eval_grass_dynamic_lights(shadow_pos, n);
    float3 lit = hdiffuse + light_color.rgb * (ndotl * sun_vis) + dyn;
    float3 col = tex.rgb * input.color.rgb * lit;

    float3 hdr = lerp(col, projection_params.rgb, fog);
    float3 low = tonemap_r4(hdr, tm_scale);
#if USE_BINDLESS_CUBES
    if (fog > 0.001f && r4_params.y > 0.5f && env_params.z > 0.5f)
    {
        float skyblend = saturate(fog * fog);
        float3 ray = rotate_y_inv(normalize(input.world_pos - viewport_params.xyz), sky_params.w);
        float m_xz = max(abs(ray.x), abs(ray.z));
        float3 hbox_ray = float3(ray.x, (ray.y >= m_xz) ? ray.y : (2.0f * max(ray.y, 0.0f) - m_xz), ray.z);
        uint sidx0 = uint(env_params.z);
        uint sidx1 = uint(env_params.w);
        float blend_w = saturate(parameters.x);
        float3 sky_cub;
        if (env_params.w <= 0.5f || sidx0 == sidx1 || blend_w <= 0.001f)
        {
            sky_cub = g_cubes[NonUniformResourceIndex(sidx0)].SampleLevel(g_sampler, hbox_ray, 0).rgb;
        }
        else if (blend_w >= 0.999f)
        {
            sky_cub = g_cubes[NonUniformResourceIndex(sidx1)].SampleLevel(g_sampler, hbox_ray, 0).rgb;
        }
        else
        {
            float3 s0 = g_cubes[NonUniformResourceIndex(sidx0)].SampleLevel(g_sampler, hbox_ray, 0).rgb;
            float3 s1 = g_cubes[NonUniformResourceIndex(sidx1)].SampleLevel(g_sampler, hbox_ray, 0).rgb;
            sky_cub = lerp(s0, s1, blend_w);
        }
        float3 sky = sky_params.rgb * (tm_scale * 1.7f) * sky_cub;
        float3 sky_low = saturate((sky * (1.0f + sky / 2.89f)) / (sky + 1.0f));
        low = lerp(low, sky_low, skyblend);
    }
#endif
    return float4(low, out_alpha);
}
)";

} // namespace

bool parse_detail_model_bytes(u8 const* data, size_t size, detail_model_data& out)
{
    out = {};
    if (!data || size < 16)
        return false;

    size_t c = 0;
    out.shader = iff_reader::read_cstr(data, size, c);
    out.texture = iff_reader::read_cstr(data, size, c);
    if (c + 20 > size)
        return false;

    u32 v_count = 0, i_count = 0;
    std::memcpy(&out.flags, data + c, 4); c += 4;
    std::memcpy(&out.min_scale, data + c, 4); c += 4;
    std::memcpy(&out.max_scale, data + c, 4); c += 4;
    std::memcpy(&v_count, data + c, 4); c += 4;
    std::memcpy(&i_count, data + c, 4); c += 4;

    if (v_count == 0 || i_count == 0 || i_count % 3u || !std::isfinite(out.min_scale) || !std::isfinite(out.max_scale)
        || out.min_scale <= 0.0f || out.max_scale <= 0.0f
        || c + size_t(v_count) * sizeof(detail_vertex_in) + size_t(i_count) * sizeof(u16) > size)
        return false;

    out.vertices.resize(v_count);
    if (v_count > 0)
    {
        std::memcpy(out.vertices.data(), data + c, size_t(v_count) * sizeof(detail_vertex_in));
        c += size_t(v_count) * sizeof(detail_vertex_in);
    }
    out.indices.resize(i_count);
    std::memcpy(out.indices.data(), data + c, size_t(i_count) * sizeof(u16));
    return std::all_of(out.indices.begin(), out.indices.end(), [&](u16 index) { return index < v_count; });
}

bool parse_level_details_bytes(u8 const* data, size_t size, grass_level_data& out)
{
    out = {};
    if (!data || size < 8)
        return false;

    iff_reader root(data, size);
    iff_chunk_view hdr_ch;
    if (!root.find_chunk(0, hdr_ch) || hdr_ch.size < sizeof(raw_detail_header))
        return false;

    raw_detail_header hdr = {};
    std::memcpy(&hdr, hdr_ch.data, sizeof(hdr));
    if (hdr.version != 3 && hdr.version != 4)
        return false;

    out.version = hdr.version;
    out.offs_x = hdr.offs_x;
    out.offs_z = hdr.offs_z;
    out.size_x = hdr.size_x;
    out.size_z = hdr.size_z;

    u32 const empty_id = hdr.version == 3 ? 0x3fu : 0x3fffu;
    if (hdr.object_count > empty_id || !hdr.size_x || !hdr.size_z)
        return false;

    out.models.resize(hdr.object_count);
    iff_chunk_view objs_ch;
    if (root.find_chunk(1, objs_ch))
    {
        iff_reader objects(objs_ch.data, objs_ch.size);
        iff_chunk_view ch;
        while (objects.next_chunk(ch))
        {
            if (ch.id >= out.models.size())
                continue;
            detail_model_data model;
            if (parse_detail_model_bytes(ch.data, ch.size, model))
                out.models[ch.id] = std::move(model);
        }
    }

    iff_chunk_view slots_ch;
    if (!root.find_chunk(2, slots_ch))
        return false;
    size_t const slot_size = hdr.version == 3 ? sizeof(raw_detail_slot_v3) : sizeof(raw_detail_slot_v4);
    u64 const count = u64(hdr.size_x) * hdr.size_z;
    if (count > slots_ch.size / slot_size)
        return false;

    for (size_t i = 0; i < count; ++i)
    {
        grass_slot slot;
        slot.x = int(i % hdr.size_x) - hdr.offs_x;
        slot.z = int(i / hdr.size_x) - hdr.offs_z;
        auto const unpack_slot = [&](auto const& packed)
        {
            slot.model_ids = {u16(packed.id0), u16(packed.id1), u16(packed.id2), u16(packed.id3)};
            std::memcpy(slot.palette.data(), packed.palette, sizeof(packed.palette));
            slot.y_base = float(packed.y_base) * 0.2f - 200.0f;
            slot.y_height = float(packed.y_height) * 0.1f;
            slot.sun = float(packed.c_dir) / 15.0f;
            slot.hemi = float(packed.c_hemi) / 15.0f;
        };
        if (hdr.version == 3)
        {
            raw_detail_slot_v3 packed;
            std::memcpy(&packed, slots_ch.data + i * slot_size, sizeof(packed));
            unpack_slot(packed);
        }
        else
        {
            raw_detail_slot_v4 packed;
            std::memcpy(&packed, slots_ch.data + i * slot_size, sizeof(packed));
            unpack_slot(packed);
        }
        if (std::any_of(slot.model_ids.begin(), slot.model_ids.end(), [&](u16 id)
            { return id < out.models.size() && !out.models[id].indices.empty(); }))
            out.slots.push_back(slot);
    }

    return true;
}

void scatter_grass_slot(grass_slot const& slot, std::vector<detail_model_data> const& models,
    float spacing, float height_scale, std::vector<grass_instance_desc>& result)
{
    constexpr float slot_size = 2.0f;
    auto const cells = u32(std::ceil(slot_size / std::clamp(spacing, 0.04f, slot_size)));
    u32 seed = (u32(slot.x) * 0x9e3779b9u) ^ (u32(slot.z) * 0x85ebca6bu);
    auto const random = [&]()
    {
        seed += 0x9e3779b9u;
        u32 value = seed;
        value = (value ^ (value >> 16)) * 0x85ebca6bu;
        value = (value ^ (value >> 13)) * 0xc2b2ae35u;
        return float((value ^ (value >> 16)) >> 8) * (1.0f / 16777216.0f);
    };
    auto const coverage = [](u16 palette, float u, float v)
    {
        auto const p = [&](u32 corner) { return float((palette >> (corner * 4)) & 15u) / 15.0f; };
        return std::lerp(std::lerp(p(0), p(1), u), std::lerp(p(2), p(3), u), v);
    };

    for (u32 z = 0; z < cells; ++z)
        for (u32 x = 0; x < cells; ++x)
        {
            float const u = (float(x) + random()) / float(cells);
            float const v = (float(z) + random()) / float(cells);
            std::array<float, 4> cumulative{};
            float total = 0.0f;
            for (size_t layer = 0; layer < slot.model_ids.size(); ++layer)
            {
                auto const id = slot.model_ids[layer];
                if (id < models.size() && !models[id].indices.empty())
                    total += coverage(slot.palette[layer], u, v);
                cumulative[layer] = total;
            }
            if (total <= 0.0f || random() >= std::min(total, 1.0f))
                continue;
            auto const layer = size_t(std::upper_bound(cumulative.begin(), cumulative.end(), random() * total) - cumulative.begin());
            if (layer >= slot.model_ids.size())
                continue;
            u32 const model_id = slot.model_ids[layer];
            auto const& model = models[model_id];

            grass_instance_desc instance;
            instance.pos_scale[0] = (float(slot.x) + u) * slot_size;
            instance.pos_scale[1] = slot.y_base;
            instance.pos_scale[2] = (float(slot.z) + v) * slot_size;
            instance.pos_scale[3] = std::lerp(model.min_scale * 0.5f, model.max_scale * 0.9f, random()) * height_scale;
            instance.color_hemi[0] = instance.color_hemi[1] = instance.color_hemi[2] = 1.0f;
            instance.color_hemi[3] = slot.hemi;
            instance.wind_phase[0] = random() * 6.2831853f;
            instance.wind_phase[1] = (model.flags & 1u) ? 0.0f : 0.25f; // DO_NO_WAVING
            instance.model_id = model_id;
            instance.direct_visibility = slot.sun;
            result.push_back(instance);
        }
}

bool load_level_details_file(std::filesystem::path const& path, grass_level_data& out)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    auto const sz = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    std::vector<u8> bytes(sz);
    if (sz > 0 && !f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz)))
        return false;
    return parse_level_details_bytes(bytes.data(), bytes.size(), out);
}

vk_detail_grass::~vk_detail_grass()
{
    shutdown();
}

bool vk_detail_grass::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";
    rhi::shader_compile_options ps_opts = opts;
    ps_opts.defines.push_back(backend.supports_bindless() ? "USE_BINDLESS_CUBES=1" : "USE_BINDLESS_CUBES=0");
    rhi::shader_compile_options ps_shadow_opts = ps_opts;
    ps_shadow_opts.defines.push_back("USE_SUN_SHADOW=1");

    auto cs = compiler.compile(k_grass_cull_cs_hlsl, rhi::shader_stage::compute, opts);
    auto vs = compiler.compile(k_grass_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto ps = compiler.compile(k_grass_ps_hlsl, rhi::shader_stage::pixel, ps_opts);
    auto ps_shadow = compiler.compile(k_grass_ps_hlsl, rhi::shader_stage::pixel, ps_shadow_opts);
    if (!cs.success || !vs.success || !ps.success || !ps_shadow.success)
        throw std::runtime_error("Grass HLSL compilation failed: " + cs.error_log + vs.error_log + ps.error_log + ps_shadow.error_log);

    m_cull_cs = backend.create_shader(rhi::shader_stage::compute, cs.bytecode.data(), cs.bytecode.size() * sizeof(u32), "main");
    m_grass_vs = backend.create_shader(rhi::shader_stage::vertex, vs.bytecode.data(), vs.bytecode.size() * sizeof(u32), "main");
    m_grass_ps = backend.create_shader(rhi::shader_stage::pixel, ps.bytecode.data(), ps.bytecode.size() * sizeof(u32), "main");
    m_grass_shadow_ps = backend.create_shader(rhi::shader_stage::pixel, ps_shadow.bytecode.data(), ps_shadow.bytecode.size() * sizeof(u32), "main");

    compute_grass_params cbp = {};
    m_compute_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(cbp), &cbp);

    frame_constants fc = {};
    vk_scene_renderer::set_identity(fc.view);
    vk_scene_renderer::set_identity(fc.projection);
    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(fc), &fc);

    scene_forward_object_constants oc = {};
    vk_scene_renderer::set_identity(oc.world);
    m_object_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(oc), &oc);

    m_mesh_data.clear();
    append_billboard_template_verts(m_mesh_data);
    m_mesh_vb = backend.create_buffer(rhi::buffer_type::vertex, m_mesh_data.size() * 16u, m_mesh_data.data());

    m_grass_layout.stride = sizeof(grass_template_vertex);
    m_grass_layout.instance_stride = sizeof(grass_gpu_vertex);
    m_grass_layout.attributes = {
        {0, rhi::format::r32g32b32a32_float, offsetof(grass_template_vertex, pos_u), 0},
        {1, rhi::format::r32g32b32a32_float, offsetof(grass_template_vertex, v_bend), 0},
        {2, rhi::format::r32g32b32a32_float, 0u, 1},
        {3, rhi::format::r32g32b32a32_float, 16u, 1},
        {4, rhi::format::r32g32b32a32_float, 32u, 1},
        {5, rhi::format::r32g32b32a32_float, 48u, 1}
    };

    if (m_cull_cs == RHI_INVALID_HANDLE || m_grass_vs == RHI_INVALID_HANDLE || m_grass_ps == RHI_INVALID_HANDLE
        || m_grass_shadow_ps == RHI_INVALID_HANDLE
        || m_mesh_vb == RHI_INVALID_HANDLE
        || m_compute_cb == RHI_INVALID_HANDLE || m_frame_cb == RHI_INVALID_HANDLE || m_object_cb == RHI_INVALID_HANDLE)
    {
        shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void vk_detail_grass::shutdown() noexcept
{
    if (m_backend)
    {
        for (auto b : {m_instance_ssbo, m_expanded_vb, m_mesh_vb, m_compute_cb, m_frame_cb, m_object_cb})
        {
            if (b != RHI_INVALID_HANDLE)
                m_backend->destroy_buffer(b);
        }
        for (auto s : {m_cull_cs, m_grass_vs, m_grass_ps, m_grass_shadow_ps})
        {
            if (s != RHI_INVALID_HANDLE)
                m_backend->destroy_shader(s);
        }
    }
    m_instance_ssbo = m_expanded_vb = m_mesh_vb = m_compute_cb = m_frame_cb = m_object_cb = RHI_INVALID_HANDLE;
    m_cull_cs = m_grass_vs = m_grass_ps = m_grass_shadow_ps = RHI_INVALID_HANDLE;
    m_instance_count = m_vertex_count = m_model_count = 0;
    m_last_max_distance = 0.0f;
    m_instance_ssbo_capacity = 0;
    m_expanded_vb_capacity = 0;
    m_buffer_reallocations = 0;
    m_meshes.clear();
    m_mesh_data.clear();
    m_draws.clear();
    m_backend = nullptr;
    m_textures = nullptr;
    m_initialized = false;
}

void vk_detail_grass::set_models(std::vector<detail_model_data> const& models,
    std::vector<rhi::rhi_texture_handle> const& textures)
{
    upload_instances({});
    m_meshes.clear();
    m_meshes.resize(models.size());
    m_mesh_data.clear();
    append_billboard_template_verts(m_mesh_data);
    m_model_count = 0;
    for (size_t id = 0; id < models.size() && id < textures.size(); ++id)
    {
        auto const& model = models[id];
        if (model.indices.empty() || model.vertices.empty() || textures[id] == RHI_INVALID_HANDLE)
            continue;
        auto const [bottom, top] = std::minmax_element(model.vertices.begin(), model.vertices.end(),
            [](auto const& left, auto const& right) { return left.y < right.y; });
        float const height = std::max(top->y - bottom->y, 0.001f);
        u32 const first_vert = static_cast<u32>(m_mesh_data.size() / 2u);
        m_meshes[id] = {first_vert, u32(model.indices.size()), textures[id]};
        for (u16 index : model.indices)
        {
            auto const& vertex = model.vertices[index];
            m_mesh_data.push_back({vertex.x, vertex.y, vertex.z, vertex.u});
            m_mesh_data.push_back({vertex.v, (vertex.y - bottom->y) / height, 0.0f, 0.0f});
        }
        ++m_model_count;
    }
    if (m_backend)
    {
        if (m_mesh_vb != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_mesh_vb);
        m_mesh_vb = m_backend->create_buffer(rhi::buffer_type::vertex, m_mesh_data.size() * 16u, m_mesh_data.data());
    }
}

void vk_detail_grass::upload_instances(std::vector<grass_instance_desc> const& instances)
{
    if (!m_initialized)
        return;
    m_instance_count = m_vertex_count = 0;
    m_draws.clear();
    if (instances.empty())
        return;

    size_t const billboard = m_meshes.size();
    std::vector<std::vector<grass_instance_desc const*>> groups(billboard + 1);
    for (auto const& instance : instances)
    {
        if (instance.model_id == u32(-1))
            groups[billboard].push_back(&instance);
        else if (instance.model_id < m_meshes.size() && m_meshes[instance.model_id].count)
            groups[instance.model_id].push_back(&instance);
        else
            continue;
        ++m_instance_count;
    }
    if (!m_instance_count)
        return;

    // Order model groups by texture handle to minimize texture rebinds between indirect draws.
    std::vector<size_t> order;
    order.reserve(groups.size());
    for (size_t id = 0; id < groups.size(); ++id)
    {
        if (!groups[id].empty())
            order.push_back(id);
    }
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b)
    {
        rhi::rhi_texture_handle const ta = (a == billboard) ? RHI_INVALID_HANDLE : m_meshes[a].texture;
        rhi::rhi_texture_handle const tb = (b == billboard) ? RHI_INVALID_HANDLE : m_meshes[b].texture;
        return ta < tb;
    });

    u32 placed_instances = 0;
    std::vector<std::array<float, 4>> packed;
    packed.reserve(size_t(m_instance_count) * 4u);
    for (size_t id : order)
    {
        if (m_draws.size() >= k_grass_max_indirect_draws)
            break;
        auto const mesh = id == billboard ? mesh_range{0u, 6u, RHI_INVALID_HANDLE} : m_meshes[id];
        u32 const draw_idx = static_cast<u32>(m_draws.size());
        u32 const first_inst = placed_instances;
        float const is_billboard = (id == billboard) ? 1.0f : 0.0f;
        for (auto const* instance : groups[id])
        {
            auto const& pos = instance->pos_scale;
            auto const& shade = instance->color_hemi;
            auto const& wind = instance->wind_phase;
            packed.push_back({pos[0], pos[1], pos[2], pos[3]});
            packed.push_back({shade[0], shade[1], shade[2], shade[3]});
            packed.push_back({wind[0], wind[1], wind[2], wind[3]});
            packed.push_back({std::bit_cast<float>(first_inst), std::bit_cast<float>(draw_idx),
                is_billboard, instance->direct_visibility});
            ++placed_instances;
            m_vertex_count += mesh.count;
        }
        m_draws.push_back({first_inst, placed_instances - first_inst, mesh.first, mesh.count, mesh.texture});
    }
    m_instance_count = placed_instances;

    // Persistent grow-only buffers: update in-place when existing capacity suffices.
    size_t const required_ssbo_bytes = packed.size() * sizeof(packed[0]);
    if (m_instance_ssbo != RHI_INVALID_HANDLE && m_instance_ssbo_capacity >= required_ssbo_bytes)
    {
        m_backend->update_buffer(m_instance_ssbo, packed.data(), required_ssbo_bytes);
    }
    else
    {
        if (m_instance_ssbo != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_instance_ssbo);
        size_t const alloc_bytes = std::max(required_ssbo_bytes, m_instance_ssbo_capacity + m_instance_ssbo_capacity / 2u);
        if (alloc_bytes == required_ssbo_bytes)
        {
            m_instance_ssbo = m_backend->create_buffer(rhi::buffer_type::structured, alloc_bytes, packed.data());
        }
        else
        {
            m_instance_ssbo = m_backend->create_buffer(rhi::buffer_type::structured, alloc_bytes, nullptr);
            if (m_instance_ssbo != RHI_INVALID_HANDLE)
                m_backend->update_buffer(m_instance_ssbo, packed.data(), required_ssbo_bytes);
        }
        m_instance_ssbo_capacity = (m_instance_ssbo != RHI_INVALID_HANDLE) ? alloc_bytes : 0;
        ++m_buffer_reallocations;
    }

    size_t const required_vb_bytes = (size_t(k_grass_indirect_header_verts) + size_t(m_instance_count)) * sizeof(grass_gpu_vertex);
    if (m_expanded_vb == RHI_INVALID_HANDLE || m_expanded_vb_capacity < required_vb_bytes)
    {
        if (m_expanded_vb != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_expanded_vb);
        size_t const alloc_bytes = std::max(required_vb_bytes, m_expanded_vb_capacity + m_expanded_vb_capacity / 2u);
        m_expanded_vb = m_backend->create_buffer(rhi::buffer_type::structured, alloc_bytes, nullptr);
        m_expanded_vb_capacity = (m_expanded_vb != RHI_INVALID_HANDLE) ? alloc_bytes : 0;
        ++m_buffer_reallocations;
    }
}

void vk_detail_grass::dispatch_cull_and_wind(
    float const cam_pos[3],
    float max_distance,
    float time_sec,
    float wind_strength,
    bool rotate_blades,
    float const* view_proj,
    float const* cell_grid,
    u32 const* cell_mask_words)
{
    if (!m_initialized || m_instance_count == 0 || m_draws.empty()
        || m_instance_ssbo == RHI_INVALID_HANDLE || m_expanded_vb == RHI_INVALID_HANDLE)
        return;

    struct draw_indirect_cmd { u32 vertex_count, instance_count, first_vertex, first_instance; };
    draw_indirect_cmd init_cmds[k_grass_max_indirect_draws];
    u32 const draw_count = static_cast<u32>(std::min<size_t>(m_draws.size(), k_grass_max_indirect_draws));
    for (u32 i = 0; i < draw_count; ++i)
        init_cmds[i] = {m_draws[i].mesh_vertex_count, 0u, m_draws[i].mesh_first_vertex, 0u};
    m_backend->update_buffer_inline(m_expanded_vb, 0, init_cmds, size_t(draw_count) * sizeof(draw_indirect_cmd));

    m_last_max_distance = max_distance;
    compute_grass_params cb = {};
    cb.cam_pos_dist[0] = cam_pos[0];
    cb.cam_pos_dist[1] = cam_pos[1];
    cb.cam_pos_dist[2] = cam_pos[2];
    cb.cam_pos_dist[3] = max_distance;
    cb.wind_params[0] = time_sec;
    cb.wind_params[1] = wind_strength;
    cb.wind_params[2] = static_cast<float>(m_instance_count);
    cb.wind_params[3] = rotate_blades ? 1.0f : 0.0f;
    if (view_proj)
    {
        std::memcpy(cb.frustum_vp, view_proj, sizeof(cb.frustum_vp));
        cb.cull_flags[0] = 1.0f;
    }
    if (cell_grid && cell_mask_words)
    {
        cb.cull_flags[1] = 1.0f;
        std::memcpy(cb.cell_grid, cell_grid, sizeof(cb.cell_grid));
        std::memcpy(cb.cell_mask, cell_mask_words, sizeof(cb.cell_mask));
    }
    m_backend->update_buffer(m_compute_cb, &cb, sizeof(cb));

    rhi::rhi_buffer_handle ssbos[2] = {m_instance_ssbo, m_expanded_vb};
    u32 const groups = (m_instance_count + 63u) / 64u;
    m_backend->dispatch_compute_buffers(m_cull_cs, ssbos, 2, m_compute_cb, groups, 1, 1);
    m_backend->compute_to_vertex_barrier(m_expanded_vb);
}

void vk_detail_grass::render(
    scene_camera const& camera,
    scene_lighting const& lighting,
    rhi::rhi_texture_handle grass_texture,
    u32 sky0_slot,
    u32 sky1_slot)
{
    if (!m_initialized || m_instance_count == 0 || m_expanded_vb == RHI_INVALID_HANDLE
        || m_mesh_vb == RHI_INVALID_HANDLE)
        return;

    bool const atlas_valid = lighting.shadow_atlas_tex != RHI_INVALID_HANDLE
        && lighting.shadow_atlas_sampler != RHI_INVALID_HANDLE;
    bool const sun_shadow_on = lighting.enable_grass_shadow
        && atlas_valid
        && lighting.sun_shadow_params[2] > 0.0f;

    frame_constants fc = {};
    vk_scene_renderer::set_look_at_lh_vk(fc.view, camera.position, camera.target, camera.up);
    vk_scene_renderer::apply_camera_projection(camera, fc.projection);
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));
    m_backend->bind_constant_buffer(0, m_frame_cb);

    scene_forward_object_constants oc = {};
    vk_scene_renderer::set_identity(oc.world);
    oc.tint[0] = oc.tint[1] = oc.tint[2] = oc.tint[3] = 1.0f;
    oc.parameters[0] = lighting.sky_blend;
    oc.parameters[2] = lighting.srgb_output ? 1.0f : 0.0f;
    oc.forward_params[0] = lighting.hemi_color[0];
    oc.forward_params[1] = lighting.hemi_color[1];
    oc.forward_params[2] = lighting.hemi_color[2];
    oc.forward_params[3] = lighting.hemi_factor;
    oc.light_direction[0] = lighting.sun_direction[0];
    oc.light_direction[1] = lighting.sun_direction[1];
    oc.light_direction[2] = lighting.sun_direction[2];
    oc.light_direction[3] = lighting.exposure;
    oc.light_color[0] = lighting.sun_color[0];
    oc.light_color[1] = lighting.sun_color[1];
    oc.light_color[2] = lighting.sun_color[2];
    oc.ambient_color[0] = lighting.ambient_color[0];
    oc.ambient_color[1] = lighting.ambient_color[1];
    oc.ambient_color[2] = lighting.ambient_color[2];
    oc.projection_params[0] = lighting.fog_color[0];
    oc.projection_params[1] = lighting.fog_color[1];
    oc.projection_params[2] = lighting.fog_color[2];
    oc.projection_params[3] = lighting.fog_density;
    oc.volume_params[0] = lighting.fog_near;
    oc.volume_params[1] = lighting.fog_far;

    u32 light_mask = 0u;
    u32 local_shadow_mask = 0u;
    u32 const lcount = static_cast<u32>(std::min<size_t>(lighting.dynamic_lights.size(), k_max_scene_lights));
    for (u32 i = 0; i < lcount; ++i)
    {
        auto const& dl = lighting.dynamic_lights[i];
        if (dl.range <= 0.05f || dl.type == 0u)
            continue;
        if (m_last_max_distance > 0.0f)
        {
            float const dx = dl.position[0] - camera.position[0];
            float const dy = dl.position[1] - camera.position[1];
            float const dz = dl.position[2] - camera.position[2];
            float const max_r = m_last_max_distance + dl.range + 4.0f;
            if (dx * dx + dy * dy + dz * dz > max_r * max_r)
                continue;
        }
        oc.light_pos_range[i][0] = dl.position[0];
        oc.light_pos_range[i][1] = dl.position[1];
        oc.light_pos_range[i][2] = dl.position[2];
        oc.light_pos_range[i][3] = 1.0f / dl.range;

        oc.light_color_type[i][0] = dl.color[0];
        oc.light_color_type[i][1] = dl.color[1];
        oc.light_color_type[i][2] = dl.color[2];
        oc.light_color_type[i][3] = static_cast<float>(dl.type);

        float dir[3] = {dl.direction[0], dl.direction[1], dl.direction[2]};
        float const len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (len > 1e-5f)
        {
            dir[0] /= len;
            dir[1] /= len;
            dir[2] /= len;
        }
        else
        {
            dir[0] = 0.0f;
            dir[1] = 0.0f;
            dir[2] = 1.0f;
        }
        float const fov = (dl.type == 2) ? std::clamp(dl.cone_rad, 0.1f, 3.09f) : 1.57079633f;
        oc.light_dir_cone[i][0] = dir[0];
        oc.light_dir_cone[i][1] = dir[1];
        oc.light_dir_cone[i][2] = dir[2];
        oc.light_dir_cone[i][3] = std::cos(fov * 0.5f);
        light_mask |= (1u << i);

        auto const& shadow = lighting.local_shadows[i];
        if (atlas_valid && lighting.sun_shadow_params[3] > 0.0f
            && (lighting.local_shadow_mask & (1u << i)) != 0u && shadow.tile_size != 0u)
        {
            float const inv_atlas = lighting.sun_shadow_params[3];
            oc.local_shadow_layout[i][0] = static_cast<float>(shadow.first_tile);
            oc.local_shadow_layout[i][1] = shadow.near_plane;
            oc.local_shadow_layout[i][2] = static_cast<float>(shadow.tile_size) * inv_atlas;
            oc.local_shadow_layout[i][3] = static_cast<float>(shadow.atlas_y) * inv_atlas;
            local_shadow_mask |= (1u << i);
        }
    }
    bool const local_shadow_on = (local_shadow_mask != 0u) && atlas_valid && lighting.sun_shadow_params[3] > 0.0f;
    bool const shadow_on = sun_shadow_on || local_shadow_on;
    oc.volume_params[3] = std::bit_cast<float>(light_mask);

    std::copy_n(lighting.grass_exclusion.center, 3, oc.extra_forward);
    std::copy_n(lighting.grass_exclusion.half_extent, 3, oc.reflection_parameters);
    oc.viewport_params[0] = camera.position[0];
    oc.viewport_params[1] = camera.position[1];
    oc.viewport_params[2] = camera.position[2];
    if (sun_shadow_on)
    {
        std::memcpy(oc.sun_shadow_vp, lighting.sun_shadow_vp, sizeof(oc.sun_shadow_vp));
        std::memcpy(oc.shadow_params, lighting.sun_shadow_params, sizeof(oc.shadow_params));
        std::memcpy(oc.sun_shadow_vp1, lighting.sun_shadow_vp1, sizeof(oc.sun_shadow_vp1));
        std::memcpy(oc.shadow_params1, lighting.sun_shadow_params1, sizeof(oc.shadow_params1));
    }
    else
    {
        vk_scene_renderer::set_identity(oc.sun_shadow_vp);
        vk_scene_renderer::set_identity(oc.sun_shadow_vp1);
        if (local_shadow_on)
            oc.shadow_params[3] = lighting.sun_shadow_params[3];
    }
    oc.env_params[0] = static_cast<float>(lighting.env0_bindless_slot);
    oc.env_params[1] = static_cast<float>(lighting.env1_bindless_slot);
    oc.env_params[2] = (lighting.fog_skyblend > 0.5f) ? static_cast<float>(sky0_slot) : 0.0f;
    oc.env_params[3] = (lighting.fog_skyblend > 0.5f) ? static_cast<float>(sky1_slot) : 0.0f;
    oc.sky_params[0] = lighting.sky_tint[0];
    oc.sky_params[1] = lighting.sky_tint[1];
    oc.sky_params[2] = lighting.sky_tint[2];
    oc.sky_params[3] = lighting.sky_rotation;
    bool const use_a2c = (m_backend->current_pass_samples() > 1u);
    oc.r4_params[0] = lighting.exposure;
    oc.r4_params[1] = m_backend->supports_bindless() ? 1.0f : 0.0f;
    oc.r4_params[2] = use_a2c ? 1.0f : 0.0f;
    oc.r4_params[3] = std::bit_cast<float>(local_shadow_mask);
    m_backend->update_buffer(m_object_cb, &oc, sizeof(oc));
    m_backend->bind_constant_buffer(1, m_object_cb);

    rhi::rhi_texture_handle tex = (grass_texture != RHI_INVALID_HANDLE) ? grass_texture : m_textures->white_texture();
    m_backend->bind_sampler(0, m_textures->linear_clamp_sampler());
    if (shadow_on)
    {
        m_backend->bind_sampler(1, lighting.shadow_atlas_sampler);
        m_backend->bind_texture(5, lighting.shadow_atlas_tex);
    }
    m_backend->set_topology(rhi::topology::triangle_list);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    m_backend->set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    m_backend->set_alpha_to_coverage(use_a2c);
    m_backend->set_vertex_layout(m_grass_layout);
    m_backend->bind_shader(rhi::shader_stage::vertex, m_grass_vs);
    m_backend->bind_shader(rhi::shader_stage::pixel, shadow_on ? m_grass_shadow_ps : m_grass_ps);
    m_backend->bind_vertex_buffer(m_mesh_vb, 0);
    rhi::rhi_texture_handle bound_tex = RHI_INVALID_HANDLE;
    for (size_t di = 0; di < m_draws.size() && di < k_grass_max_indirect_draws; ++di)
    {
        auto const& draw = m_draws[di];
        rhi::rhi_texture_handle const draw_tex = draw.texture != RHI_INVALID_HANDLE ? draw.texture : tex;
        if (draw_tex != bound_tex)
        {
            m_backend->bind_texture(0, draw_tex);
            bound_tex = draw_tex;
        }
        u32 const inst_offset = (k_grass_indirect_header_verts + draw.first_instance) * sizeof(grass_gpu_vertex);
        m_backend->bind_instance_vertex_buffer(m_expanded_vb, inst_offset);
        m_backend->draw_indirect(m_expanded_vb, di * 16u);
    }
    m_backend->set_alpha_to_coverage(false);
}

void vk_detail_grass::prewarm_active_pass_pipelines()
{
    if (!m_initialized || !m_backend)
        return;
    bool const use_a2c = (m_backend->current_pass_samples() > 1u);
    for (auto ps : {m_grass_shadow_ps, m_grass_ps})
    {
        if (m_grass_vs == RHI_INVALID_HANDLE || ps == RHI_INVALID_HANDLE)
            continue;
        pipeline_key k;
        k.vs_shader = m_grass_vs;
        k.ps_shader = ps;
        k.prim_topology = rhi::topology::triangle_list;
        k.fill = rhi::fill_mode::solid;
        k.cull = rhi::cull_mode::none;
        k.depth_enable = true;
        k.depth_write = true;
        k.depth_func = rhi::comparison_func::less_equal;
        k.blend_enable = false;
        k.alpha_to_coverage = use_a2c;
        k.src_blend = rhi::blend::one;
        k.dst_blend = rhi::blend::zero;
        k.blend_operation = rhi::blend_op::add;
        k.vertex_layout = m_grass_layout;
        try
        {
            m_backend->resolve_pipeline_for_pass(k);
        }
        catch (...)
        {
        }
    }
}

} // namespace xray::render::vulkan
