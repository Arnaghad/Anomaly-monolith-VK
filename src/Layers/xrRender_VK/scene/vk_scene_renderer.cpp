#include "scene/vk_scene_renderer.h"
#include "vulkan/pipeline_key.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

constexpr u32 k_small_local_shadow_tile_size = 256;
constexpr u32 k_large_local_shadow_tile_size = 512;
constexpr u32 k_local_shadow_border = 2;
constexpr u32 k_point_shadow_face_count = 6;
constexpr float k_static_decal_depth_bias_constant = -4.0f;
constexpr float k_static_decal_depth_bias_slope = -1.0f;
constexpr float k_camouflage_net_sky_transmission = 0.45f;
static_assert(k_max_local_shadow_lights * k_point_shadow_face_count
    <= (k_scene_shadow_atlas_extent / k_small_local_shadow_tile_size)
        * (k_scene_shadow_atlas_extent / 2 / k_small_local_shadow_tile_size));

inline float pack_u32_bits(u32 v) noexcept
{
    float f = 0.0f;
    std::memcpy(&f, &v, sizeof(f));
    return f;
}

constexpr u32 full_light_mask(u32 count) noexcept
{
    return (count >= 32u) ? 0xFFFFFFFFu : ((1u << count) - 1u);
}

char const* k_local_lighting_hlsl = R"(
float3 perturb_normal(float3 N, float3 world_pos, float2 uv, float3 n_ts)
{
    float3 dp1 = ddx(world_pos);
    float3 dp2 = ddy(world_pos);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);
    float3 dp2perp = cross(dp2, N);
    float3 dp1perp = cross(N, dp1);
    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float max_tb = max(dot(T, T), dot(B, B));
    // Both derivatives shrink as the camera approaches. A fixed epsilon on
    // the squared frame length would drop valid normal maps at close range.
    if (max_tb <= 0.0f)
        return N;
    float invmax = rsqrt(max_tb);
    float3x3 TBN = float3x3(T * invmax, B * invmax, N);
    return normalize(mul(n_ts, TBN));
}

float pow075(float x)
{
    float r = sqrt(max(x, 0.0f));
    return r * sqrt(r);
}

float pow24(float x)
{
    float x2 = x * x;
    float x4 = x2 * x2;
    float x8 = x4 * x4;
    return x8 * x8 * x8;
}

#if USE_SHADOW_ATLAS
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
    float border = LOCAL_SHADOW_BORDER * texel;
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
    if (spot)
    {
        // Separable 5x5 PCF (1,3,4,3,1). Pair adjacent comparisons into
        // bilinear taps and interpolate the kernel as the beam moves.
        float2 p = lookup / texel - 0.5f;
        float2 f = frac(p);
        float2 center = (floor(p) + 0.5f) * texel;
        float2 w0 = 4.0f - 3.0f * f;
        float2 w2 = 1.0f + 3.0f * f;
        float2 weights[3] = {w0, float2(7.0f, 7.0f), w2};
        float2 offsets[3] = {(3.0f - 2.0f * f) / w0 - 2.0f, (3.0f + f) / 7.0f, 2.0f + f / w2};
        float filtered = 0.0f;
        [unroll]
        for (int y = 0; y < 3; ++y)
        {
            [unroll]
            for (int x = 0; x < 3; ++x)
            {
                float2 tap = clamp(center + float2(offsets[x].x, offsets[y].y) * texel, low, high);
                filtered += weights[x].x * weights[y].y * g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, tap, depth);
            }
        }
        return filtered * (1.0f / 144.0f);
    }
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

float3 eval_dynamic_lights(float3 world_pos, float4 frag_pos, float3 n, float3 geom_normal, float3 view_dir, float spec_strength)
{
    uint mask = asuint(volume_params.w);
    if (cluster_params.x > 0.0f && mask != 0u)
    {
        int cx = clamp(int(frag_pos.x * cluster_params.x), 0, 31);
        int cy = clamp(int(frag_pos.y * cluster_params.y), 0, 17);
        float z_view = cluster_depth.x / max(cluster_depth.y - frag_pos.z * cluster_depth.z, 1e-4f);
        int cz = clamp(int(floor(log2(max(z_view, cluster_depth.w)) * cluster_params.z + cluster_params.w)), 0, 15);
        mask &= g_light_clusters.Load(int3(cx, cy + cz * 18, 0));
    }
    uint shadow_mask = asuint(r4_params.z);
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
        // Smooth C1-continuous distance attenuation window to avoid a harsh cutoff edge.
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
        float ndotl = saturate(dot(n, ldir));
        if (att <= 0.0f || ndotl <= 0.0f)
            continue;

#if USE_SHADOW_ATLAS
        if ((shadow_mask & (1u << i)) != 0u)
        {
            float slope = 1.0f - saturate(dot(geom_normal, ldir));
            att *= sample_local_shadow(i, to_light, geom_normal, slope, inv_range, spot);
        }
#endif

        float spec = 0.0f;
        if (spec_strength > 0.0f)
        {
            float3 h = normalize(ldir + view_dir);
            spec = pow24(saturate(dot(n, h))) * spec_strength;
        }
        sum += light_color_type[i].rgb * (att * (pow075(ndotl) + spec));
    }
    return sum;
}
)";

char const* k_scene_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos     : POSITION0;
    [[vk::location(1)]] float3 normal  : NORMAL0;
    [[vk::location(2)]] float2 uv      : TEXCOORD0;
#if !SKINNED_OGF
    [[vk::location(3)]] float2 lmap_uv : TEXCOORD1;
    [[vk::location(4)]] float4 color   : COLOR0;
    [[vk::location(5)]] float baked_hemi : TEXCOORD2;
#endif
#if USE_TERRAIN_DETAIL
    [[vk::location(6)]] float4 tangent   : TANGENT0;
    [[vk::location(7)]] float4 binormal  : BINORMAL0;
#endif
};

struct VSOut
{
    float4 pos       : SV_Position;
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
#if !SKINNED_OGF
    float baked_hemi : TEXCOORD4;
#endif
#if USE_TERRAIN_DETAIL
    float3 world_tan : TEXCOORD5;
    float3 world_bin : TEXCOORD6;
#endif
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float3 local_nrm = input.normal;
#if !SKINNED_OGF
    if (volume_params.z > 0.5f && parameters.y > 0.0f && length(input.pos) > 1e-4f)
        local_nrm = normalize(input.pos);
#endif
    float3 world_nrm = mul((float3x3)world, local_nrm);
#if !SKINNED_OGF && !USE_TERRAIN_DETAIL
    if (volume_params.z < -0.1f)
    {
        // Match R4 wmark_shift (shared\wmark.h) so coplanar wallmarks and ground decals
        // stay cleanly in front of terrain/asphalt across grazing angles and distances.
        float wm_scale = -volume_params.z;
        float3 to_eye = viewport_params.xyz - wp.xyz;
        float dist = length(to_eye);
        float w = saturate(dist / 100.0f);
        float cam_shift = lerp(0.003f, 0.011f, w) * wm_scale;
        float nlen = length(world_nrm);
        if (nlen > 1e-4f)
        {
            float3 n_unit = world_nrm / nlen;
            if (dot(n_unit, to_eye) < 0.0f)
                n_unit = -n_unit;
            wp.xyz += n_unit * (0.007f * wm_scale);
        }
        if (dist > 1e-4f)
            wp.xyz += (to_eye / dist) * cam_shift;
    }
#endif
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.world_nrm = world_nrm;
    o.uv = input.uv;
#if SKINNED_OGF
    o.lmap_uv = 0.0f;
    o.color = 1.0f;
#else
    o.lmap_uv = input.lmap_uv;
    o.color = input.color;
    o.baked_hemi = input.baked_hemi;
#endif
#if USE_TERRAIN_DETAIL
    // D3DCOLOR stores BGR in byte order. Alpha carries the fractional UVs.
    o.world_tan = any(input.tangent.rgb) ? mul((float3x3)world, input.tangent.bgr * 2.0f - 1.0f) : 0.0f;
    o.world_bin = any(input.binormal.rgb) ? mul((float3x3)world, input.binormal.bgr * 2.0f - 1.0f) : 0.0f;
#endif
    o.world_pos = wp.xyz;
    return o;
}
)";

char const* k_static_level_ps_prelude = R"(
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
#if USE_BINDLESS_2D && !USE_TERRAIN_DETAIL
[[vk::binding(0, 3)]] Texture2D<float4> g_textures[8192] : register(t0, space3);
[[vk::push_constant]] struct BindlessTexPC { uint4 slots; } g_tex_pc;
#else
[[vk::binding(0, 1)]] Texture2D<float4> g_albedo  : register(t0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_lmap1   : register(t2, space1);
[[vk::binding(3, 1)]] Texture2D<float4> g_lmap2   : register(t3, space1);
#if USE_TERRAIN_DETAIL
[[vk::binding(4, 1)]] Texture2DArray<float4> g_detail : register(t4, space1);
[[vk::binding(5, 1)]] Texture2D<float4> g_mask    : register(t5, space1);
[[vk::binding(8, 1)]] Texture2DArray<float4> g_detail_bump : register(t8, space1);
#else
[[vk::binding(4, 1)]] Texture2D<float4> g_bump    : register(t4, space1);
#endif
#endif
[[vk::binding(9, 1)]] Texture2D<uint> g_light_clusters : register(t9, space1);
#if USE_SHADOW_ATLAS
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
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
    float baked_hemi : TEXCOORD4;
#if USE_TERRAIN_DETAIL
    float3 world_tan : TEXCOORD5;
    float3 world_bin : TEXCOORD6;
#endif
};

float3 srgb_to_linear(float3 c)
{
    return pow(max(c, 0.0f), 2.2f);
}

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

float eval_flora_sss(float3 n, float3 v, float3 l)
{
    float3 sss_vec = l + n * 0.5f;
    return saturate(dot(v, -sss_vec)) * 0.5f + 1.0f;
}

float3 eval_r4_hdiffuse(float3 n, float hemi_vis, float3 hemi_c, float3 amb_c)
{
    float h = saturate(hemi_vis);
    if (h <= 0.015f)
        return amb_c;
    h *= smoothstep(0.015f, 0.06f, h);
    float h_r = sqrt(h);
    float light_h = h_r * sqrt(h_r);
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
    float3 env_d = hemi_c * env_sample;
    env_d *= env_d;
    return env_d * light_h + amb_c;
}

)";

char const* k_static_level_ps_body = R"(
float3 apply_r4_fog_tonemap_skyblend(float3 col, float3 world_pos, float tm_scale, bool apply_skyblend)
{
    float fog = 0.0f;
    if (projection_params.w > 0.0f)
    {
        float dist = length(world_pos - viewport_params.xyz);
        fog = saturate((dist - volume_params.x) / max(volume_params.y - volume_params.x, 1.0f)) * projection_params.w;
        fog = saturate(fog);
    }
    float3 hdr = lerp(col, projection_params.rgb, fog);
    float3 low = tonemap_r4(hdr, tm_scale);
#if USE_BINDLESS_CUBES
    if (apply_skyblend && fog > 0.001f && r4_params.y > 0.5f && env_params.z > 0.5f)
    {
        float skyblend = saturate(fog * fog);
        float3 ray = rotate_y_inv(normalize(world_pos - viewport_params.xyz), sky_params.w);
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
    return low;
}

float3 apply_fog(float3 col, float3 world_pos, bool additive, bool linear_mode)
{
    if (projection_params.w <= 0.0f)
        return col;
    float dist = length(world_pos - viewport_params.xyz);
    float f = saturate((dist - volume_params.x) / max(volume_params.y - volume_params.x, 1.0f)) * projection_params.w;
    f = saturate(f);
    if (additive)
        return col * (1.0f - f);
    float3 fog_c = linear_mode ? srgb_to_linear(projection_params.rgb) : projection_params.rgb;
    return lerp(col, fog_c, f);
}

#if USE_SHADOW_ATLAS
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
    // 4-tap rotated pattern with hardware 2x2 bilinear comparison sampler evaluates 16 depth samples smoothly.
    static const float2 k_pcf4[4] = {
        float2( 0.35f,  0.85f),
        float2(-0.85f,  0.35f),
        float2(-0.35f, -0.85f),
        float2( 0.85f, -0.35f)
    };
    float sum = 0.0f;
    [unroll]
    for (int tap = 0; tap < 4; ++tap)
    {
        float2 s_uv = clamp(base_uv + k_pcf4[tap] * texel, low, high);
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
    float2 base_uv = tile_off + local_uv * tile_scale;
    float cmp_d = clamp(q.z - bias, 0.0f, 1.0f);
    return g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, clamp(base_uv, low, high), cmp_d);
}

float sample_sun_shadow(float3 world_pos, float3 n, float3 l, out float out_cascade_weight)
{
    out_cascade_weight = 0.0f;
    // Fade in camera space so a cached map refresh cannot move the fade boundary.
    float range_t = length(world_pos - viewport_params.xyz) * shadow_params1.w;
    if (shadow_params.z <= 0.0f || range_t >= 1.0f)
        return 1.0f;
    float ndotl_g = saturate(dot(n, l));
    float n_off0 = lerp(0.09f, 0.03f, ndotl_g);
    float d_bias0 = lerp(0.00060f, 0.00018f, ndotl_g);
    float3 biased_pos = world_pos + n * n_off0;
    float edge0 = 1.0f;
    float s0 = sample_shadow_cascade(biased_pos, sun_shadow_vp, shadow_params, d_bias0, edge0);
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
        float n_off1 = lerp(0.24f, 0.07f, ndotl_g);
        float d_bias1 = lerp(0.00130f, 0.00040f, ndotl_g);
        float edge1 = 1.0f;
        float s1 = sample_shadow_cascade_1tap(world_pos + n * n_off1, sun_shadow_vp1, shadow_params1, d_bias1, edge1);
        float w1 = (edge1 < 1.0f) ? 1.0f - smoothstep(0.75f, 1.0f, range_t) : 0.0f;
        out_cascade_weight = max(w0, w1);
        float far_s = lerp(1.0f, s1, w1);
        return lerp(far_s, s0, w0);
    }
    out_cascade_weight = w0;
    return lerp(1.0f, s0, w0);
}
#endif

#if !ENABLE_ALPHA_TEST
[earlydepthstencil]
#endif
float4 main(PSIn input, bool is_front : SV_IsFrontFace) : SV_Target0
{
#if ENABLE_ALPHA_TEST
    bool const is_tree_foliage = (parameters.y > 0.0f && volume_params.z > 0.5f);
    float const cam_dist = length(input.world_pos - viewport_params.xyz);
    float const foliage_mip_bias = is_tree_foliage
        ? (max(bindless_indices.x, 0.0f) + lerp(0.15f, 0.90f, smoothstep(10.0f, 65.0f, cam_dist)))
        : 0.0f;
#if USE_BINDLESS_2D && !USE_TERRAIN_DETAIL
    float4 albedo = is_tree_foliage
        ? g_textures[NonUniformResourceIndex(g_tex_pc.slots.x)].SampleBias(g_sampler, input.uv, foliage_mip_bias) * tint
        : g_textures[NonUniformResourceIndex(g_tex_pc.slots.x)].Sample(g_sampler, input.uv) * tint;
#else
    float4 albedo = is_tree_foliage
        ? g_albedo.SampleBias(g_sampler, input.uv, foliage_mip_bias) * tint
        : g_albedo.Sample(g_sampler, input.uv) * tint;
#endif
#else
#if USE_BINDLESS_2D && !USE_TERRAIN_DETAIL
    float4 albedo = g_textures[NonUniformResourceIndex(g_tex_pc.slots.x)].Sample(g_sampler, input.uv) * tint;
#else
    float4 albedo = g_albedo.Sample(g_sampler, input.uv) * tint;
#endif
#endif
#if USE_TERRAIN_DETAIL
    float4 weights = saturate(g_mask.Sample(g_sampler, input.uv));
    float weight_sum = dot(weights, 1.0f);
    float2 detail_uv = input.uv * bindless_indices.x;
    float2 raw_dx = ddx(detail_uv);
    float2 raw_dy = ddy(detail_uv);
    float2 detail_dx = raw_dx * 0.7071f;
    float2 detail_dy = raw_dy * 0.7071f;
    float3 detail = 0.0f;
    if (weight_sum > 0.001f)
    {
        float3 detail_sum = 0.0f;
        if (weights.x > 0.001f)
            detail_sum += g_detail.SampleGrad(g_sampler, float3(detail_uv, 0), raw_dx, raw_dy).rgb * weights.x;
        if (weights.y > 0.001f)
            detail_sum += g_detail.SampleGrad(g_sampler, float3(detail_uv, 1), raw_dx, raw_dy).rgb * weights.y;
        if (weights.z > 0.001f)
            detail_sum += g_detail.SampleGrad(g_sampler, float3(detail_uv, 2), raw_dx, raw_dy).rgb * weights.z;
        if (weights.w > 0.001f)
            detail_sum += g_detail.SampleGrad(g_sampler, float3(detail_uv, 3), raw_dx, raw_dy).rgb * weights.w;
        detail = detail_sum / weight_sum;
    }
    else
    {
        detail = g_detail.SampleGrad(g_sampler, float3(detail_uv, 4), detail_dx, detail_dy).rgb;
    }
    albedo.rgb *= detail * 2.0f;
#elif ENABLE_ALPHA_TEST
    float a2c_alpha = 1.0f;
    bool const use_a2c = (r4_params.w > 0.5f);
    if (parameters.y > 0.0f)
    {
        if (use_a2c)
        {
            float cutoff = is_tree_foliage ? lerp(0.55f, 0.36f, smoothstep(12.0f, 65.0f, cam_dist)) : parameters.y;
            float edge_w = is_tree_foliage ? clamp(fwidth(albedo.a), 0.14f, 0.45f) : clamp(fwidth(albedo.a), 0.12f, 0.35f);
            a2c_alpha = saturate((albedo.a - cutoff) / edge_w + 0.5f);
            if (a2c_alpha <= 0.02f)
                discard;
        }
        else
        {
            float cutoff = (light_direction.w > 0.0f && is_tree_foliage)
                ? lerp(parameters.y, 125.0f / 255.0f, smoothstep(15.0f, 65.0f, cam_dist))
                : parameters.y;
            if (albedo.a < cutoff)
                discard;
        }
    }
#endif

    bool linear_mode = (parameters.z > 0.5f);
    float exposure = light_direction.w;
#if ENABLE_ALPHA_TEST
    float output_alpha = use_a2c ? a2c_alpha : (light_color.w > 0.5f ? 1.0f : albedo.a);
#else
    float output_alpha = light_color.w > 0.5f ? 1.0f : albedo.a;
#endif

#if !USE_TERRAIN_DETAIL
    // Weak hemisphere samples also occur in open shade and near windows.
    // Attenuate skylight only inside an explicitly enclosed volume.
    float sky_visibility = 1.0f;
    if (volume_params.z <= 0.5f && reflection_parameters.x > 0.0f)
    {
        float3 inside = reflection_parameters.xyz - abs(input.world_pos - extra_forward.xyz);
        sky_visibility -= smoothstep(0.0f, 0.5f, min(inside.x, min(inside.y, inside.z)));
    }
    // Both sides of the cloth share the vertex exposure, which stays
    // continuous across lightmap charts.
    bool const is_thin_fabric = forward_params.w > 0.0f;
    float const fabric_sky_scale = is_thin_fabric && input.color.a < 0.0f ? -input.color.a : 1.0f;
    float const vertex_hemi = saturate(input.baked_hemi);
    float3 transmitted_sky = forward_params.rgb
        * (forward_params.w * vertex_hemi * sky_visibility);
#endif

    if (exposure <= 0.0f)
    {
        float3 base_rgb = linear_mode ? srgb_to_linear(albedo.rgb) : albedo.rgb;
        if (parameters.w > 1.5f)
        {
            float3 em = base_rgb * (linear_mode ? 1.5f : 1.0f);
            em = apply_fog(em, input.world_pos, true, linear_mode);
            return float4(em, output_alpha);
        }
        float n_len0 = length(input.world_nrm);
        float3 n0 = (n_len0 > 1e-5f) ? (input.world_nrm / n_len0) : float3(0.0f, 1.0f, 0.0f);
        float3 l0 = normalize(-light_direction.xyz);
        float ndotl0 = saturate(dot(n0, l0));
#if USE_BINDLESS_2D && !USE_TERRAIN_DETAIL
        float4 lm1_0 = g_textures[NonUniformResourceIndex(g_tex_pc.slots.y)].Sample(g_sampler, input.lmap_uv);
        float4 lm2_0 = g_textures[NonUniformResourceIndex(g_tex_pc.slots.z)].Sample(g_sampler, input.lmap_uv);
#else
        float4 lm1_0 = g_lmap1.Sample(g_sampler, input.lmap_uv);
        float4 lm2_0 = g_lmap2.Sample(g_sampler, input.lmap_uv);
#endif
        float lightmap_hemi = lm2_0.a;
        float3 sky_color = forward_params.rgb;
#if !USE_TERRAIN_DETAIL
        if (is_thin_fabric)
            lightmap_hemi = vertex_hemi;
        sky_color *= fabric_sky_scale;
#endif
        float3 lit0 = (parameters.w < 0.5f)
            ? (lm1_0.rgb * 1.4f + (ambient_color.rgb + sky_color) * lightmap_hemi + light_color.rgb * (ndotl0 * max(lm1_0.a, 0.25f)))
            : (ambient_color.rgb + sky_color + light_color.rgb * ndotl0);
#if !USE_TERRAIN_DETAIL
        float hemi0 = (parameters.w < 0.5f) ? lightmap_hemi : vertex_hemi;
        lit0 += transmitted_sky * ((1.0f - saturate(hemi0)) * fabric_sky_scale);
#endif
        return float4(base_rgb * input.color.rgb * lit0, output_alpha);
    }

    // R4 DX11 operates in UNORM/non-sRGB color space until final combine_2 swapchain encode.
    float3 base_rgb = albedo.rgb;
    float tm_scale = (r4_params.x > 0.0f) ? r4_params.x : exposure;

    if (parameters.w > 1.5f)
    {
        float3 em = apply_r4_fog_tonemap_skyblend(base_rgb * input.color.rgb, input.world_pos, tm_scale, false);
        return float4(em, output_alpha);
    }

    float n_len = length(input.world_nrm);
    float3 n = (n_len > 1e-5f) ? (input.world_nrm / n_len) : float3(0.0f, 1.0f, 0.0f);
    if (!is_front)
        n = -n;
    float3 n_geom = n;
    float3 l = normalize(-light_direction.xyz);

#if USE_TERRAIN_DETAIL
    float4 bump = 0.0f;
    if (weight_sum > 0.001f)
    {
        float4 bump_sum = 0.0f;
        if (weights.x > 0.001f)
            bump_sum += g_detail_bump.SampleGrad(g_sampler, float3(detail_uv, 0), raw_dx, raw_dy) * weights.x;
        if (weights.y > 0.001f)
            bump_sum += g_detail_bump.SampleGrad(g_sampler, float3(detail_uv, 1), raw_dx, raw_dy) * weights.y;
        if (weights.z > 0.001f)
            bump_sum += g_detail_bump.SampleGrad(g_sampler, float3(detail_uv, 2), raw_dx, raw_dy) * weights.z;
        if (weights.w > 0.001f)
            bump_sum += g_detail_bump.SampleGrad(g_sampler, float3(detail_uv, 3), raw_dx, raw_dy) * weights.w;
        bump = bump_sum / weight_sum;
    }
    else
    {
        bump = g_detail_bump.SampleGrad(g_sampler, float3(detail_uv, 4), detail_dx, detail_dy);
    }
    if (bindless_indices.w > 0.5f)
    {
        float3 n_ts = float3(bump.a, bump.b, bump.g) * 2.0f - 1.0f;
        n_ts.z *= (bindless_indices.w > 1.5f) ? 0.35f : 0.5f;
        // Match DX11: apply the blended bump to the tangent frame authored in level.geom.
        float3 mapped = n_ts.x * input.world_tan + n_ts.y * input.world_bin + n_ts.z * input.world_nrm;
        bool has_basis = dot(input.world_tan, input.world_tan) > 0.0f && dot(input.world_bin, input.world_bin) > 0.0f;
        if (has_basis && dot(mapped, mapped) > 1e-8f)
            n = normalize(mapped);
        else if (dot(n_ts, n_ts) > 1e-8f)
            n = perturb_normal(n, input.world_pos, detail_uv, n_ts);
    }
    float gloss = bump.r * max(viewport_params.w, 0.0f);
#else
#if ENABLE_ALPHA_TEST
    float const foliage_detail = is_tree_foliage ? (1.0f - smoothstep(12.0f, 45.0f, cam_dist)) : 1.0f;
#else
    float const foliage_detail = 1.0f;
#endif
#if USE_BINDLESS_2D
    float gloss = (32.0f / 255.0f) * max(viewport_params.w, 0.0f) * foliage_detail;
    if (g_tex_pc.slots.w != 0u)
    {
        float4 bump = g_textures[NonUniformResourceIndex(g_tex_pc.slots.w)].Sample(g_sampler, input.uv);
        if (bindless_indices.w > 0.5f && foliage_detail > 0.01f)
        {
            float3 n_ts = float3(bump.a, bump.b, bump.g) * 2.0f - 1.0f;
            n_ts.xy *= ((bindless_indices.w > 1.5f) ? 1.15f : 0.85f) * foliage_detail;
            float n_ts_len2 = dot(n_ts, n_ts);
            if (n_ts_len2 > 1e-8f)
                n = perturb_normal(n, input.world_pos, input.uv, n_ts * rsqrt(n_ts_len2));
        }
        gloss = bump.r * max(viewport_params.w, 0.0f) * foliage_detail;
    }
#else
    float4 bump = g_bump.Sample(g_sampler, input.uv);
    if (bindless_indices.w > 0.5f && foliage_detail > 0.01f)
    {
        float3 n_ts = float3(bump.a, bump.b, bump.g) * 2.0f - 1.0f;
        n_ts.xy *= ((bindless_indices.w > 1.5f) ? 1.15f : 0.85f) * foliage_detail;
        float n_ts_len = length(n_ts);
        if (n_ts_len > 1e-4f)
            n = perturb_normal(n, input.world_pos, input.uv, n_ts / n_ts_len);
    }
    float gloss = bump.r * max(viewport_params.w, 0.0f) * foliage_detail;
#endif
#endif
#if USE_TERRAIN_DETAIL
    float ndotl_raw = saturate(dot(n, l));
    float ndotl = pow075(ndotl_raw);
    float3 shadow_bias_dir = n_geom;
#elif ENABLE_ALPHA_TEST
    float ndotl_raw = is_tree_foliage
        ? max(saturate(dot(n, l)), saturate(dot(-n, l)) * 0.45f)
        : saturate(dot(n, l));
    float ndotl = pow075(ndotl_raw);
    float3 shadow_bias_dir = is_tree_foliage ? l : n_geom;
#else
    float ndotl_raw = saturate(dot(n, l));
    float ndotl = pow075(ndotl_raw);
    float3 shadow_bias_dir = n_geom;
#endif

    float3 hemi_c = forward_params.rgb;
    float3 amb_c  = ambient_color.rgb;
    float3 sun_c  = light_color.rgb;
    float3 vdir   = normalize(viewport_params.xyz - input.world_pos);
    float3 dyn    = eval_dynamic_lights(input.world_pos, input.pos, n, n_geom, vdir, gloss * 0.5f);
    float3 h_sun  = normalize(l + vdir);
    float sun_spec = pow24(saturate(dot(n, h_sun))) * gloss * 0.5f;

#if !USE_TERRAIN_DETAIL
    bool is_tree = volume_params.z > 0.5f;
    float hemi_vis;
    float baked_sun;
    float sky_access;
    if (parameters.w < 0.5f)
    {
#if USE_BINDLESS_2D
        float4 lm1 = g_textures[NonUniformResourceIndex(g_tex_pc.slots.y)].Sample(g_sampler, input.lmap_uv);
        float4 lm2 = g_textures[NonUniformResourceIndex(g_tex_pc.slots.z)].Sample(g_sampler, input.lmap_uv);
#else
        float4 lm1 = g_lmap1.Sample(g_sampler, input.lmap_uv);
        float4 lm2 = g_lmap2.Sample(g_sampler, input.lmap_uv);
#endif
        hemi_vis = lm2.a;
        baked_sun = saturate(lm1.a * 2.0f);
        sky_access = smoothstep(0.005f, 0.035f, max(hemi_vis, baked_sun));
    }
    else if (is_tree)
    {
        hemi_vis = saturate(input.baked_hemi * extra_forward.w + reflection_parameters.w);
        baked_sun = saturate((input.baked_hemi * bindless_indices.y + bindless_indices.z) * 2.0f);
        sky_access = 1.0f;
    }
    else
    {
        hemi_vis = vertex_hemi;
        baked_sun = saturate(hemi_vis * 1.25f);
        sky_access = smoothstep(0.008f, 0.045f, hemi_vis);
    }
    if (is_thin_fabric)
        hemi_vis = vertex_hemi;
    hemi_vis *= sky_visibility;
    baked_sun *= sky_visibility;
    sky_access *= sky_visibility;
    bool indoor_no_sun = sky_access == 0.0f && baked_sun == 0.0f;
#else
    bool indoor_no_sun = false;
#endif

#if USE_SHADOW_ATLAS
    float cascade_w = 0.0f;
    float sun_shadow = 1.0f;
    if (!indoor_no_sun && (ndotl_raw > 0.0001f || sun_spec > 0.0001f))
        sun_shadow = sample_sun_shadow(input.world_pos, shadow_bias_dir, l, cascade_w);
#else
    float cascade_w = 0.0f;
    float sun_shadow = 1.0f;
#endif

#if USE_TERRAIN_DETAIL
    float hemi_vis = saturate(albedo.a);
    float baked_sun = (parameters.w < 0.5f) ? saturate(g_lmap1.Sample(g_sampler, input.uv).a * 2.0f) : 1.0f;
    float sky_access = 1.0f;
#endif
    float sun_vis = lerp(baked_sun, sky_access, cascade_w) * sun_shadow;

    float3 hdiffuse = eval_r4_hdiffuse(n, hemi_vis, hemi_c, amb_c);
#if !USE_TERRAIN_DETAIL
    hdiffuse += transmitted_sky * (1.0f - saturate(hemi_vis));
    if (is_thin_fabric)
        hdiffuse = lerp(amb_c, hdiffuse, fabric_sky_scale);
#endif
    float3 direct_sun = sun_c * (ndotl * sun_vis);
    float3 total_light = hdiffuse + direct_sun + dyn;
    float3 spec_accum = sun_c * (sun_spec * sun_vis);

    float3 color = base_rgb * total_light + spec_accum;
#if ENABLE_ALPHA_TEST
    color = apply_r4_fog_tonemap_skyblend(color, input.world_pos, tm_scale, true);
#else
    color = apply_r4_fog_tonemap_skyblend(color, input.world_pos, tm_scale, output_alpha >= 0.99f);
#endif
    return float4(color, output_alpha);
}
)";

char const* k_ogf_ps_prelude = R"(
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
#if USE_BINDLESS_2D
[[vk::binding(0, 3)]] Texture2D<float4> g_textures[8192] : register(t0, space3);
[[vk::push_constant]] struct BindlessTexPC { uint4 slots; } g_tex_pc;
#else
[[vk::binding(0, 1)]] Texture2D<float4> g_albedo  : register(t0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_bump    : register(t2, space1);
#endif
[[vk::binding(9, 1)]] Texture2D<uint> g_light_clusters : register(t9, space1);
#if USE_SHADOW_ATLAS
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
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
};

float3 srgb_to_linear(float3 c)
{
    return pow(max(c, 0.0f), 2.2f);
}

float3 srgb_to_linear_exact(float3 c)
{
    c = saturate(c);
    return lerp(c / 12.92f, pow((c + 0.055f) / 1.055f, 2.4f), step(0.04045f, c));
}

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

float3 eval_r4_hdiffuse(float3 n, float hemi_vis, float3 hemi_c, float3 amb_c)
{
    float h = saturate(hemi_vis);
    if (h <= 0.015f)
        return amb_c;
    h *= smoothstep(0.015f, 0.06f, h);
    float h_r = sqrt(h);
    float light_h = h_r * sqrt(h_r);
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
    float3 env_d = hemi_c * env_sample;
    env_d *= env_d;
    return env_d * light_h + amb_c;
}

)";

char const* k_ogf_ps_body = R"(
float3 apply_r4_fog_tonemap_skyblend(float3 col, float3 world_pos, float tm_scale, bool apply_skyblend)
{
    float fog = 0.0f;
    if (projection_params.w > 0.0f)
    {
        float dist = length(world_pos - viewport_params.xyz);
        fog = saturate((dist - volume_params.x) / max(volume_params.y - volume_params.x, 1.0f)) * projection_params.w;
        fog = saturate(fog);
    }
    float3 hdr = lerp(col, projection_params.rgb, fog);
    float3 low = tonemap_r4(hdr, tm_scale);
#if USE_BINDLESS_CUBES
    if (apply_skyblend && fog > 0.001f && r4_params.y > 0.5f && env_params.z > 0.5f)
    {
        float skyblend = saturate(fog * fog);
        float3 ray = rotate_y_inv(normalize(world_pos - viewport_params.xyz), sky_params.w);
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
    return low;
}

float3 apply_fog(float3 col, float3 world_pos, bool additive, bool linear_mode)
{
    if (projection_params.w <= 0.0f)
        return col;
    float dist = length(world_pos - viewport_params.xyz);
    float f = saturate((dist - volume_params.x) / max(volume_params.y - volume_params.x, 1.0f)) * projection_params.w;
    f = saturate(f);
    if (additive)
        return col * (1.0f - f);
    float3 fog_c = linear_mode ? srgb_to_linear(projection_params.rgb) : projection_params.rgb;
    return lerp(col, fog_c, f);
}

#if USE_SHADOW_ATLAS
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
    // 4-tap rotated pattern with hardware 2x2 bilinear comparison sampler evaluates 16 depth samples smoothly.
    static const float2 k_pcf4[4] = {
        float2( 0.35f,  0.85f),
        float2(-0.85f,  0.35f),
        float2(-0.35f, -0.85f),
        float2( 0.85f, -0.35f)
    };
    float sum = 0.0f;
    [unroll]
    for (int tap = 0; tap < 4; ++tap)
    {
        float2 s_uv = clamp(base_uv + k_pcf4[tap] * texel, low, high);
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
    float2 base_uv = tile_off + local_uv * tile_scale;
    float cmp_d = clamp(q.z - bias, 0.0f, 1.0f);
    return g_shadow_atlas.SampleCmpLevelZero(g_shadow_cmp, clamp(base_uv, low, high), cmp_d);
}

float sample_sun_shadow(float3 world_pos, float3 n, float3 l, out float out_cascade_weight)
{
    out_cascade_weight = 0.0f;
    // Fade in camera space so a cached map refresh cannot move the fade boundary.
    float range_t = length(world_pos - viewport_params.xyz) * shadow_params1.w;
    if (shadow_params.z <= 0.0f || range_t >= 1.0f)
        return 1.0f;
    float ndotl_g = saturate(dot(n, l));
    float n_off0 = lerp(0.09f, 0.03f, ndotl_g);
    float d_bias0 = lerp(0.00060f, 0.00018f, ndotl_g);
    float3 biased_pos = world_pos + n * n_off0;
    float edge0 = 1.0f;
    float s0 = sample_shadow_cascade(biased_pos, sun_shadow_vp, shadow_params, d_bias0, edge0);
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
        float n_off1 = lerp(0.24f, 0.07f, ndotl_g);
        float d_bias1 = lerp(0.00130f, 0.00040f, ndotl_g);
        float edge1 = 1.0f;
        float s1 = sample_shadow_cascade_1tap(world_pos + n * n_off1, sun_shadow_vp1, shadow_params1, d_bias1, edge1);
        float w1 = (edge1 < 1.0f) ? 1.0f - smoothstep(0.75f, 1.0f, range_t) : 0.0f;
        out_cascade_weight = max(w0, w1);
        float far_s = lerp(1.0f, s1, w1);
        return lerp(far_s, s0, w0);
    }
    out_cascade_weight = w0;
    return lerp(1.0f, s0, w0);
}
#endif

float4 sample_ogf_base(Texture2D<float4> tex, float2 uv)
{
    float4 base = tex.Sample(g_sampler, uv);
#if !ENABLE_ALPHA_TEST
    // A Dead City pane spans only ~72 texels across glas_g-01. When
    // magnified, retain the broad stains and recover fine grain from the
    // same texture, without repeating its dark frame or changing the view.
    if (parameters.w < 0.5f)
    {
        float lod = tex.CalculateLevelOfDetailUnclamped(g_sampler, uv);
        float close_up = 1.0f - smoothstep(-2.5f, -0.5f, lod);
        float4 stains = tex.SampleLevel(g_sampler, uv, 1.0f);
        // Stagger the streaks between rows and fade out the frame at tile edges.
        float2 detail_uv = frac(uv * 4.0f);
        detail_uv.x = frac(detail_uv.x + floor(uv.y * 4.0f) * 0.37f);
        float2 edge = min(detail_uv, 1.0f - detail_uv);
        float weight = smoothstep(0.04f, 0.14f, min(edge.x, edge.y));
        float4 grain = tex.SampleLevel(g_sampler, detail_uv, clamp(lod + 2.0f, 0.0f, 2.0f))
                     - tex.SampleLevel(g_sampler, detail_uv, 2.0f);
        base = lerp(base, saturate(stains + 0.6f * weight * grain), close_up);
    }
#endif
    return base;
}

#if !ENABLE_ALPHA_TEST
[earlydepthstencil]
#endif
float4 main(PSIn input) : SV_Target0
{
#if USE_BINDLESS_2D
    float4 albedo = sample_ogf_base(g_textures[NonUniformResourceIndex(g_tex_pc.slots.x)], input.uv) * tint * input.color;
#else
    float4 albedo = sample_ogf_base(g_albedo, input.uv) * tint * input.color;
#endif
#if ENABLE_ALPHA_TEST
    if (parameters.y > 0.0f && albedo.a < parameters.y)
        discard;
#endif

    bool linear_mode = (parameters.z > 0.5f);
    float exposure = light_direction.w;
    float output_alpha = light_color.w < -0.5f ? 0.0f : albedo.a;

    if (parameters.w > 2.5f)
    {
        // models/lightplanes is a translucent shaft over the lit scene. Like
        // R4 model_def_lplanes, fade it at grazing angles. Squared weights
        // sum to one for the two perpendicular cards viewed horizontally.
        float3 eye = viewport_params.xyz - input.world_pos;
        float3 n = input.world_nrm;
        float facing = dot(eye, n);
        float weight = saturate(facing * facing / max(dot(eye, eye) * dot(n, n), 1e-8f));
        // Keep the shaft faint even when indoor exposure boosts the bulb.
        float3 shaft = apply_fog(albedo.rgb, input.world_pos, true, false);
        if (r4_params.w > 0.5f || (exposure <= 0.0f && linear_mode))
            shaft = srgb_to_linear_exact(shaft);
        return float4(shaft, output_alpha * weight * 0.25f);
    }

    if (exposure <= 0.0f)
    {
        float3 base_rgb = linear_mode ? srgb_to_linear(albedo.rgb) : albedo.rgb;
        if (parameters.w > 1.5f)
        {
            float3 em = base_rgb * (linear_mode ? 1.5f : 1.0f);
            em = apply_fog(em, input.world_pos, true, linear_mode);
            return float4(em, output_alpha);
        }
        float n_len0 = length(input.world_nrm);
        float3 n0 = (n_len0 > 1e-5f) ? (input.world_nrm / n_len0) : float3(0.0f, 1.0f, 0.0f);
        float3 l0 = normalize(-light_direction.xyz);
        float ndotl0 = saturate(dot(n0, l0));
        float3 lit0 = ambient_color.rgb + light_color.rgb * ndotl0;
        return float4(base_rgb * lit0, output_alpha);
    }

    float3 base_rgb = albedo.rgb;
    float tm_scale = (r4_params.x > 0.0f) ? r4_params.x : exposure;

    if (parameters.w > 1.5f)
    {
        float3 em = apply_r4_fog_tonemap_skyblend(base_rgb, input.world_pos, tm_scale, false);
        if (r4_params.w > 0.5f)
            em = srgb_to_linear_exact(em);
        return float4(em, output_alpha);
    }

    float n_len = length(input.world_nrm);
    float3 n_geom = (n_len > 1e-5f) ? (input.world_nrm / n_len) : float3(0.0f, 1.0f, 0.0f);
    float3 n = n_geom;
    float3 l = normalize(-light_direction.xyz);

#if USE_BINDLESS_2D
    float gloss = (32.0f / 255.0f) * max(viewport_params.w, 0.0f);
    if (g_tex_pc.slots.y != 0u)
    {
        float4 bump = g_textures[NonUniformResourceIndex(g_tex_pc.slots.y)].Sample(g_sampler, input.uv);
        if (bindless_indices.w > 0.5f)
        {
            float3 n_ts = float3(bump.a, bump.b, bump.g) * 2.0f - 1.0f;
            n_ts.xy *= (bindless_indices.w > 1.5f) ? 1.15f : 0.85f;
            float n_ts_len2 = dot(n_ts, n_ts);
            if (n_ts_len2 > 1e-8f)
                n = perturb_normal(n, input.world_pos, input.uv, n_ts * rsqrt(n_ts_len2));
        }
        gloss = bump.r * max(viewport_params.w, 0.0f);
    }
#else
    float4 bump = g_bump.Sample(g_sampler, input.uv);
    if (bindless_indices.w > 0.5f)
    {
        float3 n_ts = float3(bump.a, bump.b, bump.g) * 2.0f - 1.0f;
        n_ts.xy *= (bindless_indices.w > 1.5f) ? 1.15f : 0.85f;
        float n_ts_len = length(n_ts);
        if (n_ts_len > 1e-4f)
            n = perturb_normal(n, input.world_pos, input.uv, n_ts / n_ts_len);
    }
    float gloss = bump.r * max(viewport_params.w, 0.0f);
#endif
    float ndotl = pow075(saturate(dot(n, l)));

    float3 hemi_c = forward_params.rgb;
    float3 amb_c  = ambient_color.rgb;
    float3 sun_c  = light_color.rgb;
    float3 vdir   = normalize(viewport_params.xyz - input.world_pos);
    float hemi_factor = saturate(forward_params.w);
    if (extra_forward.w > 0.5f)
    {
        float3 hc_pos = extra_forward.xyz;
        float3 hc_neg = reflection_parameters.xyz;
        float3 hc_mixed = select(n_geom < 0.0f, hc_neg, hc_pos);
        hemi_factor = saturate(dot(hc_mixed, abs(n_geom)));
    }
    float obj_sun = saturate(ambient_color.w);

    float3 dyn = eval_dynamic_lights(input.world_pos, input.pos, n, n_geom, vdir, gloss * 0.5f);
    float3 h_sun = normalize(l + vdir);
    float sun_spec = pow24(saturate(dot(n, h_sun))) * gloss * 0.5f;
#if USE_SHADOW_ATLAS
    float cascade_w = 0.0f;
    float sun_shadow = 1.0f;
    if (obj_sun > 0.001f && (ndotl > 0.0001f || sun_spec > 0.0001f))
        sun_shadow = sample_sun_shadow(input.world_pos, n_geom, l, cascade_w);
#else
    float cascade_w = 0.0f;
    float sun_shadow = 1.0f;
#endif
    float sun_vis = obj_sun * sun_shadow;
    float3 hdiffuse = eval_r4_hdiffuse(n, hemi_factor, hemi_c, amb_c);
    // Reflected sky illuminates surfaces facing away from the sky or window.
    float3 diffuse_sky = hemi_c * 0.65f;
    float3 sky_bounce = diffuse_sky * diffuse_sky * saturate(bindless_indices.x);
    hdiffuse = max(hdiffuse, amb_c + sky_bounce);
    float3 lit = hdiffuse + sun_c * (ndotl * sun_vis) + dyn;

    float3 color = base_rgb * lit + sun_c * (sun_spec * sun_vis);
    color = apply_r4_fog_tonemap_skyblend(color, input.world_pos, tm_scale, output_alpha >= 0.99f && r4_params.w < 0.5f);
    if (r4_params.w > 0.5f)
        color = srgb_to_linear_exact(color);
    return float4(color, output_alpha);
}
)";

char const* k_sky_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos : POSITION0;
    [[vk::location(1)]] float3 dir : TEXCOORD0;
};

struct VSOut
{
    float4 pos : SV_Position;
    float3 dir : TEXCOORD0;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.pos.z = o.pos.w;
    o.dir = input.dir;
    return o;
}
)";

char const* k_sky_ps_hlsl = R"(
[[vk::binding(0, 1)]] TextureCube<float4> g_sky0    : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState        g_sampler : register(s0, space1);
#if USE_BINDLESS_CUBES
[[vk::binding(1, 3)]] TextureCube<float4> g_cubes[256] : register(t1, space3);
#endif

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

struct PSIn
{
    float4 pos : SV_Position;
    float3 dir : TEXCOORD0;
};

float3 sample_sky_raw(float3 d, bool use_blend, uint idx1, float blend_w)
{
#if USE_BINDLESS_CUBES
    if (use_blend && blend_w >= 0.999f)
        return g_cubes[NonUniformResourceIndex(idx1)].SampleLevel(g_sampler, d, 0.0f).rgb;
#endif
    float3 c = g_sky0.SampleLevel(g_sampler, d, 0.0f).rgb;
#if USE_BINDLESS_CUBES
    if (use_blend && blend_w > 0.001f)
    {
        float3 c1 = g_cubes[NonUniformResourceIndex(idx1)].SampleLevel(g_sampler, d, 0.0f).rgb;
        c = lerp(c, c1, blend_w);
    }
#endif
    return c;
}

float3 sample_sky_deblocked(float3 dir, float strength, bool use_blend, uint idx1, float blend_w)
{
    float3 center = sample_sky_raw(dir, use_blend, idx1, blend_w);
    if (strength <= 0.001f)
        return center;

    uint w = 0, h = 0, mips = 0;
    g_sky0.GetDimensions(0, w, h, mips);
    float face_dim = float(max(w, h));
    if (face_dim < 64.0f)
        return center;

    // Auto-attenuate for 4K+ HD skybox mods while keeping full effect on 512..2048 DXT1 cubemaps.
    float res_fade = saturate((4096.0f - face_dim) / 2048.0f);
    float eff = strength * res_fade;
    if (eff <= 0.001f)
        return center;

    // Angular width of 1 cubemap face texel along the tangent plane at `dir`.
    float major = max(abs(dir.x), max(abs(dir.y), abs(dir.z)));
    float texel_rad = (2.0f / face_dim) * major;

    float3 up = (abs(dir.y) < 0.99f) ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 t = normalize(cross(up, dir));
    float3 b = cross(dir, t);

    // 2 concentric rings rotated by 22.5 deg to bridge 4x4 DXT1 block seams isotropically.
    const float2 ring_dirs[8] = {
        float2( 0.9238795f,  0.3826834f),
        float2(-0.3826834f,  0.9238795f),
        float2(-0.9238795f, -0.3826834f),
        float2( 0.3826834f, -0.9238795f),
        float2( 0.3826834f,  0.9238795f),
        float2(-0.9238795f,  0.3826834f),
        float2(-0.3826834f, -0.9238795f),
        float2( 0.9238795f, -0.3826834f)
    };

    float r1 = texel_rad * (1.35f * eff);
    float r2 = texel_rad * (2.55f * eff);
    // Per-channel RMS color sigma preserves sharp stars/sun/horizon edges while smoothing 4x4 BC1 block steps.
    float sigma = 0.075f * sqrt(eff);
    float inv_six_sigma2 = (1.0f / 6.0f) / max(sigma * sigma, 1e-6f);

    float3 acc = center;
    float w_sum = 1.0f;

    [unroll]
    for (int i = 0; i < 8; ++i)
    {
        float radius = (i < 4) ? r1 : r2;
        float spatial_w = (i < 4) ? 0.85f : 0.55f;
        float2 o = ring_dirs[i] * radius;
        float3 sd = normalize(dir + t * o.x + b * o.y);
        float3 sc = sample_sky_raw(sd, use_blend, idx1, blend_w);
        float3 diff = sc - center;
        float range_w = exp(-dot(diff, diff) * inv_six_sigma2);
        float wt = spatial_w * range_w;
        acc += sc * wt;
        w_sum += wt;
    }

    return acc / w_sum;
}

[earlydepthstencil]
float4 main(PSIn input) : SV_Target0
{
    float3 dir = normalize(input.dir);
    bool use_blend = (bindless_indices.w > 0.5f);
    uint idx1 = uint(bindless_indices.y);
    float blend_w = saturate(parameters.x);
    float deblock = clamp(parameters.y, 0.0f, 3.0f);

    float3 s0 = sample_sky_deblocked(dir, deblock, use_blend, idx1, blend_w);
    float3 col = s0 * tint.rgb;
    if (light_direction.w > 0.0f)
    {
        float3 sky = col * (light_direction.w * 1.7f);
        col = saturate((sky * (1.0f + sky / 2.89f)) / (sky + 1.0f));
        if (deblock > 0.001f)
        {
            float n1 = frac(52.9829189f * frac(dot(input.pos.xy, float2(0.06711056f, 0.00583715f))));
            float n2 = frac(52.9829189f * frac(dot(input.pos.xy + float2(17.0f, 31.0f), float2(0.06711056f, 0.00583715f))));
            col = saturate(col + (n1 - n2) * (0.75f / 255.0f));
        }
        return float4(col, 1.0f);
    }
    if (parameters.z > 0.5f)
        col = pow(max(col, 0.0f), 2.2f);
    return float4(col, 1.0f);
}
)";

char const* k_clouds_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos : POSITION0;
};

struct VSOut
{
    float4 pos   : SV_Position;
    float4 color : COLOR0;
    float2 tc0   : TEXCOORD0;
    float2 tc1   : TEXCOORD1;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.pos.z = o.pos.w;
    float2 d0 = float2(0.0f, 1.0f);
    float2 d1 = float2(-0.9238795f, 0.3826834f);
    float t = parameters.y;
    o.tc0 = input.pos.xz * 0.7f + d0 * t * 0.1f;
    o.tc1 = input.pos.xz * 2.8f + d1 * t * 0.05f;
    float alpha = tint.a * pow(saturate(input.pos.y), 25.0f);
    o.color = float4(tint.rgb, alpha);
    return o;
}
)";

char const* k_clouds_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_clouds0 : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_clouds1 : register(t2, space1);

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

struct PSIn
{
    float4 pos   : SV_Position;
    float4 color : COLOR0;
    float2 tc0   : TEXCOORD0;
    float2 tc1   : TEXCOORD1;
};

[earlydepthstencil]
float4 main(PSIn input) : SV_Target0
{
    float4 s0 = g_clouds0.Sample(g_sampler, input.tc0);
    float4 s1 = g_clouds1.Sample(g_sampler, input.tc1);
    float4 mix = input.color * (s0 + s1);
    float3 x = max(mix.rgb, 0.0f) * parameters.z;
    float3 rgb = saturate((x * (1.0f + x / 2.89f)) / (1.0f + x));
    return float4(rgb, saturate(mix.a));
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

float dot3(float const a[3], float const b[3]) noexcept
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

struct camouflage_net_mesh
{
    size_t batch_index;
    std::span<scene_vertex const> vertices;
    std::span<u16 const> indices;
};

void upload_camouflage_net_shading(vulkan_backend& backend, gpu_level_scene& scene,
    std::vector<camouflage_net_mesh> const& meshes)
{
    struct triangle
    {
        std::array<u32, 3> vertices;
        float normal[3];
        float area;
        size_t parent;
    };
    std::vector<scene_vertex> vertices;
    std::vector<u32> offsets;
    std::vector<triangle> faces;
    std::map<std::array<float, 3>, u32> positions;
    std::map<std::pair<u32, u32>, std::vector<size_t>> directed_edges;
    auto find_side = [&](size_t face)
    {
        while (faces[face].parent != face)
        {
            faces[face].parent = faces[faces[face].parent].parent;
            face = faces[face].parent;
        }
        return face;
    };

    for (auto const& mesh : meshes)
    {
        u32 const base = static_cast<u32>(vertices.size());
        offsets.push_back(base);
        vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        std::vector<u32> welded;
        welded.reserve(mesh.vertices.size());
        for (auto const& v : mesh.vertices)
        {
            std::array const key = {std::round(v.pos[0] * 10000.0f), std::round(v.pos[1] * 10000.0f),
                std::round(v.pos[2] * 10000.0f)};
            welded.push_back(positions.try_emplace(key, static_cast<u32>(positions.size())).first->second);
        }

        for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        {
            u16 const a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            auto const& p = mesh.vertices[a].pos;
            auto const& q = mesh.vertices[b].pos;
            auto const& r = mesh.vertices[c].pos;
            float const pq[] = {q[0] - p[0], q[1] - p[1], q[2] - p[2]};
            float const pr[] = {r[0] - p[0], r[1] - p[1], r[2] - p[2]};
            size_t const face = faces.size();
            triangle tri = {{base + a, base + b, base + c}, {}, 0.0f, face};
            cross3(pq, pr, tri.normal);
            tri.area = std::sqrt(dot3(tri.normal, tri.normal));
            if (tri.area <= 1e-8f)
                continue;
            for (float& n : tri.normal)
                n /= tri.area;
            faces.push_back(tri);

            // Follow the winding across UV seams and batches. Opposite
            // normals at a coincident edge belong to different sides.
            std::array const edge_vertices = {welded[a], welded[b], welded[c]};
            for (size_t j = 0; j < edge_vertices.size(); ++j)
            {
                u32 const from = edge_vertices[j];
                u32 const to = edge_vertices[(j + 1) % edge_vertices.size()];
                auto const reverse = directed_edges.find({to, from});
                if (reverse != directed_edges.end())
                {
                    for (size_t const adjacent : reverse->second)
                    {
                        if (dot3(tri.normal, faces[adjacent].normal) > -0.75f)
                            faces[find_side(face)].parent = find_side(adjacent);
                    }
                }
                directed_edges[{from, to}].push_back(face);
            }
        }
    }

    struct area_sum { float weighted = 0.0f; float area = 0.0f; };
    std::vector<area_sum> side_totals(faces.size());
    std::vector<area_sum> vertex_totals(vertices.size());
    for (size_t i = 0; i < faces.size(); ++i)
    {
        auto& side = side_totals[find_side(i)];
        side.weighted += faces[i].normal[1] * faces[i].area;
        side.area += faces[i].area;
    }
    for (size_t i = 0; i < faces.size(); ++i)
    {
        auto const& side = side_totals[find_side(i)];
        // The underside has a downward average normal, including its
        // hanging folds. Keep some sky fill there through the cloth.
        float const underside = std::clamp((-side.weighted / side.area - 0.05f) / 0.30f, 0.0f, 1.0f);
        float const sky_scale = 1.0f - 0.28f * underside;
        for (u32 const vertex : faces[i].vertices)
        {
            vertex_totals[vertex].weighted += sky_scale * faces[i].area;
            vertex_totals[vertex].area += faces[i].area;
        }
    }
    for (size_t i = 0; i < vertices.size(); ++i)
    {
        auto const& total = vertex_totals[i];
        // Negative vertex alpha marks the net's sky scale, independently of texture alpha.
        vertices[i].color[3] = total.area > 0.0f ? -total.weighted / total.area : -1.0f;
    }

    auto const buffer = backend.create_buffer(rhi::buffer_type::vertex,
        vertices.size() * sizeof(scene_vertex), vertices.data());
    if (buffer == RHI_INVALID_HANDLE)
        return;
    scene.vertex_buffers.push_back(buffer);
    for (size_t i = 0; i < meshes.size(); ++i)
    {
        auto& batch = scene.batches[meshes[i].batch_index];
        batch.vb = buffer;
        batch.vertex_offset = offsets[i];
    }
}

std::string norm_lower(std::string s)
{
    for (char& ch : s)
        ch = (ch == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

bool contains_any(std::string const& s, std::initializer_list<char const*> tokens)
{
    for (char const* tok : tokens)
    {
        if (s.find(tok) != std::string::npos)
            return true;
    }
    return false;
}

bool is_terrain(std::string const& sh, std::string const& tx)
{
    return sh.find("terrain") != std::string::npos || sh.starts_with("impl") || sh.find("/impl") != std::string::npos
        || sh.ends_with("_impl")
        || tx.starts_with("terrain/");
}

u8 classify_decal_bias_mode(std::string const& sh, std::string const& tx, bool is_water)
{
    if (is_water || is_terrain(sh, tx))
        return 0;
    if (contains_any(sh, {"wallmark", "decal"}))
        return 2;
    if (tx.starts_with("wm/") || tx.find("/wm/") != std::string::npos
        || contains_any(tx, {"decal", "decail"}))
        return 1;
    return 0;
}

// Breakable OGFs export each shard as adjacent ABC / ACB triangles
// with distinct vertices for opposite normals. Some windows have only
// one face, so the shader name alone cannot determine the cull mode.
bool has_paired_window_faces(ogf_submesh const& mesh, std::vector<u16> const& indices)
{
    if (indices.size() % 6 != 0)
        return false;
    auto same_position = [&](u16 a, u16 b)
    {
        return a < mesh.vertices.size() && b < mesh.vertices.size()
            && std::equal(mesh.vertices[a].pos, mesh.vertices[a].pos + 3, mesh.vertices[b].pos);
    };
    for (size_t i = 0; i < indices.size(); i += 6)
    {
        if (!same_position(indices[i], indices[i + 3]) || !same_position(indices[i + 1], indices[i + 5])
            || !same_position(indices[i + 2], indices[i + 4]))
            return false;
    }
    return true;
}

scene_material_pass classify_material(std::string const& shader_in, std::string const& texture_in,
    bool has_cutout_alpha, bool tree_geometry, bool& out_double_sided)
{
    std::string const sh = norm_lower(shader_in);
    std::string const tx = norm_lower(texture_in);
    out_double_sided = false;

    if (tx.find("fake_nosun") != std::string::npos)
        return scene_material_pass::sun_shadow_only;

    if (contains_any(sh, {"pda_overlay", "pda_screen"}))
    {
        out_double_sided = false;
        return scene_material_pass::transparent;
    }

    if (contains_any(sh, {"ghost", "nodraw", "invisible", "editor/", "ed/", "portal", "_hom", "clip", "fake", "null", "xdistort"})
        || tx.rfind("ed/", 0) == 0 || tx.rfind("editor/", 0) == 0
        || contains_any(tx, {"prop_fake", "fake_kollision", "fake_nosun", "ed_not_existing", "invisible", "nodraw"}))
    {
        return scene_material_pass::skip;
    }

    if (is_terrain(sh, tx))
        return scene_material_pass::opaque;

    if (sh == "add" || sh.ends_with("_add")
        || contains_any(sh, {"additive", "selflight", "emissive", "glow", "flare", "lightplanes", "effects/light", "fx/", "flame", "fire", "beam", "models/light"}))
    {
        out_double_sided = true;
        return scene_material_pass::additive;
    }

    if (contains_any(sh, {"trans", "glass", "window", "water", "xwindow", "xglass", "decal", "wallmark", "puh", "effects/", "clouds", "rain", "fog"}))
    {
        out_double_sided = true;
        return scene_material_pass::transparent;
    }

    if (has_cutout_alpha && (contains_any(sh, {"aref", "alpha_test", "cutout"}) || (tree_geometry
        && !contains_any(tx, {"bark", "trunk"}))))
    {
        out_double_sided = true;
        return scene_material_pass::alpha_test;
    }

    return scene_material_pass::opaque;
}

void camera_pos_from_view(float const view[16], float out_pos[3]) noexcept
{
    out_pos[0] = -(view[0] * view[3] + view[4] * view[7] + view[8]  * view[11]);
    out_pos[1] = -(view[1] * view[3] + view[5] * view[7] + view[9]  * view[11]);
    out_pos[2] = -(view[2] * view[3] + view[6] * view[7] + view[10] * view[11]);
}

extended_forward_object_constants make_sky_constants(
    float const world[16],
    scene_lighting const& lighting,
    u32 sky0_slot,
    u32 sky1_slot,
    bool bindless_cube_blend)
{
    extended_forward_object_constants c = {};
    std::memcpy(c.world, world, sizeof(c.world));
    std::memcpy(c.tint, lighting.sky_tint, sizeof(c.tint));
    c.parameters[0] = lighting.sky_blend;
    c.parameters[1] = std::clamp(lighting.sky_deblock, 0.0f, 3.0f);
    c.parameters[2] = lighting.srgb_output ? 1.0f : 0.0f;
    c.light_direction[0] = lighting.sun_direction[0];
    c.light_direction[1] = lighting.sun_direction[1];
    c.light_direction[2] = lighting.sun_direction[2];
    c.light_direction[3] = lighting.exposure;
    c.light_color[0] = lighting.sun_color[0];
    c.light_color[1] = lighting.sun_color[1];
    c.light_color[2] = lighting.sun_color[2];
    c.ambient_color[0] = lighting.ambient_color[0];
    c.ambient_color[1] = lighting.ambient_color[1];
    c.ambient_color[2] = lighting.ambient_color[2];
    c.ambient_color[3] = 1.0f;
    c.bindless_indices[0] = static_cast<float>(sky0_slot);
    c.bindless_indices[1] = static_cast<float>(sky1_slot);
    c.bindless_indices[3] = bindless_cube_blend ? 1.0f : 0.0f;
    return c;
}

bool use_scene_shadows(scene_lighting const& lighting) noexcept
{
    return lighting.shadow_atlas_tex != RHI_INVALID_HANDLE
        && lighting.shadow_atlas_sampler != RHI_INVALID_HANDLE
        && (lighting.sun_shadow_params[2] > 0.0f || lighting.local_shadow_mask != 0);
}

float local_light_fov(scene_dynamic_light const& light) noexcept
{
    return light.type == 2 ? std::clamp(light.cone_rad, 0.1f, 3.09f) : 1.57079633f;
}

float local_light_near_plane(scene_dynamic_light const& light) noexcept
{
    float const default_near = std::min(0.06f, light.range * 0.1f);
    if (light.virtual_size > default_near)
        return std::min(light.virtual_size, std::max(default_near, light.range * 0.25f));
    return default_near;
}

u32 compute_aabb_light_mask(scene_lighting const& lighting, float const mn[3], float const mx[3]) noexcept
{
    u32 const lcount = static_cast<u32>(std::min<size_t>(lighting.dynamic_lights.size(), k_max_scene_lights));
    if (lcount == 0u)
        return 0u;
    if (!(mn[0] <= mx[0] && mn[1] <= mx[1] && mn[2] <= mx[2]))
        return full_light_mask(lcount);
    u32 mask = 0u;
    for (u32 i = 0; i < lcount; ++i)
    {
        auto const& dl = lighting.dynamic_lights[i];
        if (dl.range <= 0.05f || dl.type == 0u)
            continue;
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            float const p = dl.position[k];
            if (p < mn[k]) { float const d = mn[k] - p; d2 += d * d; }
            else if (p > mx[k]) { float const d = p - mx[k]; d2 += d * d; }
        }
        if (d2 <= dl.range * dl.range)
            mask |= (1u << i);
    }
    return mask;
}

scene_forward_object_constants make_scene_constants(
    float const world[16],
    float const tint[4],
    scene_lighting const& lighting,
    float const cam_pos[3],
    float alpha_cutoff,
    float material_mode,
    bool is_tree,
    float const* tree_scale,
    float const* tree_bias,
    u32 sky0_slot = 0,
    u32 sky1_slot = 0,
    bool bindless_cubes = false,
    u8 decal_bias_mode = 0,
    u32 light_mask = 0xFFFFFFFFu)
{
    scene_forward_object_constants c = {};
    std::memcpy(c.world, world, sizeof(c.world));
    std::memcpy(c.tint, tint, sizeof(c.tint));
    c.parameters[0] = lighting.sky_blend;
    c.parameters[1] = alpha_cutoff;
    c.parameters[2] = lighting.srgb_output ? 1.0f : 0.0f;
    c.parameters[3] = material_mode;

    c.forward_params[0] = lighting.hemi_color[0];
    c.forward_params[1] = lighting.hemi_color[1];
    c.forward_params[2] = lighting.hemi_color[2];
    c.forward_params[3] = lighting.hemi_factor;

    c.light_direction[0] = lighting.sun_direction[0];
    c.light_direction[1] = lighting.sun_direction[1];
    c.light_direction[2] = lighting.sun_direction[2];
    c.light_direction[3] = lighting.exposure;

    c.light_color[0] = lighting.sun_color[0];
    c.light_color[1] = lighting.sun_color[1];
    c.light_color[2] = lighting.sun_color[2];
    c.light_color[3] = 1.0f;

    c.ambient_color[0] = lighting.ambient_color[0];
    c.ambient_color[1] = lighting.ambient_color[1];
    c.ambient_color[2] = lighting.ambient_color[2];
    c.ambient_color[3] = 1.0f;

    c.projection_params[0] = lighting.fog_color[0];
    c.projection_params[1] = lighting.fog_color[1];
    c.projection_params[2] = lighting.fog_color[2];
    c.projection_params[3] = lighting.fog_density;

    u32 const lcount = static_cast<u32>(std::min<size_t>(lighting.dynamic_lights.size(), k_max_scene_lights));
    u32 const all_mask = full_light_mask(lcount);
    c.volume_params[0] = lighting.fog_near;
    c.volume_params[1] = lighting.fog_far;
    c.volume_params[2] = is_tree ? 1.0f
        : (decal_bias_mode == 2 ? -1.0f : (decal_bias_mode == 1 ? -0.5f : 0.0f));
    c.volume_params[3] = pack_u32_bits(light_mask & all_mask);

    c.viewport_params[0] = cam_pos[0];
    c.viewport_params[1] = cam_pos[1];
    c.viewport_params[2] = cam_pos[2];
    c.viewport_params[3] = std::clamp(lighting.gloss_scale, 0.0f, 4.0f);
    c.bindless_indices[3] = lighting.enable_detail_bump
        ? (lighting.enable_steep_parallax ? 2.0f : 1.0f)
        : 0.0f;

    // Static geometry uses the otherwise unused xyz lanes. Tree lighting
    // uses w, and dynamic OGF draws supply their own directional hemisphere.
    std::copy_n(lighting.sky_occluder.center, 3, c.extra_forward);
    std::copy_n(lighting.sky_occluder.half_extent, 3, c.reflection_parameters);
    if (is_tree)
    {
        float const hemi_scale = lighting.tree_light_scale * (4.0f / 3.0f);
        c.extra_forward[3] = tree_scale[3] * hemi_scale;
        c.reflection_parameters[3] = tree_bias[3] * hemi_scale;
        c.bindless_indices[1] = tree_scale[4] * hemi_scale;
        c.bindless_indices[2] = tree_bias[4] * hemi_scale;
    }

    for (u32 i = 0; i < lcount; ++i)
    {
        auto const& dl = lighting.dynamic_lights[i];
        c.light_pos_range[i][0] = dl.position[0];
        c.light_pos_range[i][1] = dl.position[1];
        c.light_pos_range[i][2] = dl.position[2];
        c.light_pos_range[i][3] = (dl.range > 0.05f) ? (1.0f / dl.range) : 0.0f;

        c.light_color_type[i][0] = dl.color[0];
        c.light_color_type[i][1] = dl.color[1];
        c.light_color_type[i][2] = dl.color[2];
        c.light_color_type[i][3] = static_cast<float>(dl.type);

        float dir[3] = {dl.direction[0], dl.direction[1], dl.direction[2]};
        normalize3(dir);
        c.light_dir_cone[i][0] = dir[0];
        c.light_dir_cone[i][1] = dir[1];
        c.light_dir_cone[i][2] = dir[2];
        c.light_dir_cone[i][3] = std::cos(local_light_fov(dl) * 0.5f);

        auto const& shadow = lighting.local_shadows[i];
        if (shadow.tile_size != 0)
        {
            float const inv_atlas = lighting.sun_shadow_params[3];
            c.local_shadow_layout[i][0] = static_cast<float>(shadow.first_tile);
            c.local_shadow_layout[i][1] = shadow.near_plane;
            c.local_shadow_layout[i][2] = static_cast<float>(shadow.tile_size) * inv_atlas;
            c.local_shadow_layout[i][3] = static_cast<float>(shadow.atlas_y) * inv_atlas;
        }
    }
    if (use_scene_shadows(lighting))
    {
        std::memcpy(c.sun_shadow_vp, lighting.sun_shadow_vp, sizeof(c.sun_shadow_vp));
        std::memcpy(c.shadow_params, lighting.sun_shadow_params, sizeof(c.shadow_params));
        std::memcpy(c.sun_shadow_vp1, lighting.sun_shadow_vp1, sizeof(c.sun_shadow_vp1));
        std::memcpy(c.shadow_params1, lighting.sun_shadow_params1, sizeof(c.shadow_params1));
    }
    else
    {
        vk_scene_renderer::set_identity(c.sun_shadow_vp);
        vk_scene_renderer::set_identity(c.sun_shadow_vp1);
    }

    c.env_params[0] = static_cast<float>(lighting.env0_bindless_slot);
    c.env_params[1] = static_cast<float>(lighting.env1_bindless_slot);
    c.env_params[2] = (lighting.fog_skyblend > 0.5f) ? static_cast<float>(sky0_slot) : 0.0f;
    c.env_params[3] = (lighting.fog_skyblend > 0.5f) ? static_cast<float>(sky1_slot) : 0.0f;

    c.sky_params[0] = lighting.sky_tint[0];
    c.sky_params[1] = lighting.sky_tint[1];
    c.sky_params[2] = lighting.sky_tint[2];
    c.sky_params[3] = lighting.sky_rotation;

    c.r4_params[0] = lighting.exposure;
    c.r4_params[1] = bindless_cubes ? 1.0f : 0.0f;
    c.r4_params[2] = pack_u32_bits(lighting.local_shadow_mask);
    c.r4_params[3] = (lighting.direct_swapchain && lighting.srgb_output) ? 1.0f : 0.0f;
    return c;
}

void set_sky_world(float (&m)[16], float const cam_pos[3], float sky_rotation, float sx = 1.0f, float sy = 1.0f, float sz = 1.0f) noexcept
{
    float const cos_a = std::cos(sky_rotation);
    float const sin_a = std::sin(sky_rotation);
    std::memset(m, 0, sizeof(m));
    m[0] = cos_a * sx;  m[2] = sin_a * sz;  m[3] = cam_pos[0];
    m[5] = sy;                              m[7] = cam_pos[1];
    m[8] = -sin_a * sx; m[10] = cos_a * sz; m[11] = cam_pos[2];
    m[15] = 1.0f;
}

extended_forward_object_constants make_clouds_constants(
    float const world[16],
    scene_lighting const& lighting)
{
    extended_forward_object_constants c = {};
    std::memcpy(c.world, world, sizeof(c.world));
    std::memcpy(c.tint, lighting.clouds_color, sizeof(c.tint));
    c.parameters[0] = lighting.sky_blend;
    c.parameters[1] = lighting.clouds_time;
    c.parameters[2] = (lighting.exposure > 0.0f) ? lighting.exposure : 1.0f;
    c.parameters[3] = lighting.srgb_output ? 1.0f : 0.0f;
    return c;
}

} // namespace

vk_scene_renderer::~vk_scene_renderer()
{
    shutdown();
}

void vk_scene_renderer::set_identity(float (&m)[16]) noexcept
{
    std::memset(m, 0, sizeof(m));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void vk_scene_renderer::set_translation(float (&m)[16], float x, float y, float z) noexcept
{
    set_identity(m);
    m[3] = x;
    m[7] = y;
    m[11] = z;
}

void vk_scene_renderer::set_look_at_lh_vk(float (&view)[16], float const eye[3], float const target[3], float const up[3]) noexcept
{
    float zaxis[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    normalize3(zaxis);
    float xaxis[3] = {};
    cross3(up, zaxis, xaxis);
    normalize3(xaxis);
    float yaxis[3] = {};
    cross3(zaxis, xaxis, yaxis);

    set_identity(view);
    view[0] = xaxis[0]; view[1] = xaxis[1]; view[2] = xaxis[2]; view[3] = -dot3(xaxis, eye);
    view[4] = yaxis[0]; view[5] = yaxis[1]; view[6] = yaxis[2]; view[7] = -dot3(yaxis, eye);
    view[8] = zaxis[0]; view[9] = zaxis[1]; view[10] = zaxis[2]; view[11] = -dot3(zaxis, eye);
}

void vk_scene_renderer::set_perspective_lh_vk(float (&proj)[16], float fov_y_rad, float aspect, float zn, float zf) noexcept
{
    std::memset(proj, 0, sizeof(proj));
    float const y_scale = 1.0f / std::tan(fov_y_rad * 0.5f);
    float const x_scale = y_scale / std::max(1e-4f, aspect);
    float const q = zf / (zf - zn);

    proj[0] = x_scale;
    proj[5] = -y_scale; // flip Y for Vulkan top-down NDC
    proj[10] = q;
    proj[11] = -zn * q;
    proj[14] = 1.0f;
}

void vk_scene_renderer::set_ortho_lh_vk(float (&proj)[16], float left, float right, float bottom, float top, float zn, float zf) noexcept
{
    std::memset(proj, 0, sizeof(proj));
    float const inv_w = 1.0f / std::max(1e-5f, right - left);
    float const inv_h = 1.0f / std::max(1e-5f, top - bottom);
    float const inv_d = 1.0f / std::max(1e-5f, zf - zn);

    proj[0] = 2.0f * inv_w;
    proj[3] = -(right + left) * inv_w;
    proj[5] = -2.0f * inv_h; // flip Y for Vulkan top-down NDC
    proj[7] = (top + bottom) * inv_h;
    proj[10] = inv_d;
    proj[11] = -zn * inv_d;
    proj[15] = 1.0f;
}

void vk_scene_renderer::apply_camera_projection(scene_camera const& camera, float (&proj)[16]) noexcept
{
    set_perspective_lh_vk(proj, camera.fov_y_rad, camera.aspect, camera.near_plane, camera.far_plane);
    if (camera.jitter_x != 0.0f || camera.jitter_y != 0.0f)
    {
        for (int c = 0; c < 4; ++c)
        {
            proj[0 + c] += camera.jitter_x * proj[12 + c];
            proj[4 + c] += camera.jitter_y * proj[12 + c];
        }
    }
}

bool vk_scene_renderer::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler,
    sequence_loader load_sequence)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;
    m_load_sequence = std::move(load_sequence);

    rhi::shader_compile_options opts;
    opts.entry = "main";

    rhi::shader_compile_options ps_opts = opts;
    ps_opts.defines.push_back(backend.supports_bindless() ? "USE_BINDLESS_CUBES=1" : "USE_BINDLESS_CUBES=0");
    ps_opts.defines.push_back(backend.supports_bindless() ? "USE_BINDLESS_2D=1" : "USE_BINDLESS_2D=0");

    rhi::shader_compile_options ps_opaque_opts = ps_opts;
    ps_opaque_opts.defines.push_back("ENABLE_ALPHA_TEST=0");
    rhi::shader_compile_options ps_aref_opts = ps_opts;
    ps_aref_opts.defines.push_back("ENABLE_ALPHA_TEST=1");

    std::string const static_level_ps = std::string(k_static_level_ps_prelude) + k_local_lighting_hlsl + k_static_level_ps_body;
    std::string const ogf_ps = std::string(k_ogf_ps_prelude) + k_local_lighting_hlsl + k_ogf_ps_body;
    auto svs = compiler.compile(k_scene_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto sps = compiler.compile(static_level_ps, rhi::shader_stage::pixel, ps_opaque_opts);
    auto sps_aref = compiler.compile(static_level_ps, rhi::shader_stage::pixel, ps_aref_opts);
    auto ops = compiler.compile(ogf_ps, rhi::shader_stage::pixel, ps_opaque_opts);
    auto ops_aref = compiler.compile(ogf_ps, rhi::shader_stage::pixel, ps_aref_opts);
    auto kvs = compiler.compile(k_sky_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto cvs = compiler.compile(k_clouds_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto cps = compiler.compile(k_clouds_ps_hlsl, rhi::shader_stage::pixel, opts);

    char const* k_soft_water_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_diffuse : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(3, 1)]] Texture2D<float4> g_depth   : register(t2, space1);
[[vk::binding(4, 1)]] Texture2D<float4> g_bump    : register(t3, space1);

[[vk::binding(0, 2)]] cbuffer SceneForwardCB : register(b0, space2)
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
    float4 shadow_params; // x: near_plane, y: far_plane, z: time_sec, w: shore_softness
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
    float4 pos        : SV_Position;
    float3 world_nrm  : TEXCOORD0;
    float2 uv         : TEXCOORD1;
    float2 lmap_uv    : TEXCOORD2;
    float3 world_pos  : TEXCOORD3;
    float4 color      : COLOR0;
    float  baked_hemi : TEXCOORD4;
};

float linearize_depth(float d, float zn, float zf)
{
    return (zn * zf) / max(zf - d * (zf - zn), 1e-4f);
}

float4 main(PSIn input) : SV_Target0
{
    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
    int2 px = clamp(int2(input.pos.xy), int2(0, 0), max_px);
    float scene_d = g_depth.Load(int3(px, 0)).r;
    if (input.pos.z > scene_d + 1e-5f)
        discard;

    float zn = max(shadow_params.x, 0.01f);
    float zf = max(shadow_params.y, zn + 1.0f);
    float water_z = linearize_depth(input.pos.z, zn, zf);
    float scene_z = linearize_depth(scene_d, zn, zf);
    float water_depth = max(0.0f, scene_z - water_z);
    float shore_fade = saturate(water_depth / max(shadow_params.w, 0.1f));

    float t = shadow_params.z;
    float2 uv1 = input.uv + float2(t * 0.025f, t * 0.018f);
    float2 uv2 = input.uv * 1.35f - float2(t * 0.019f, -t * 0.022f);
    float4 tex1 = g_diffuse.Sample(g_sampler, uv1);
    float4 tex2 = g_diffuse.Sample(g_sampler, uv2);
    float3 base_rgb = lerp(tex1.rgb, tex2.rgb, 0.45f) * tint.rgb;

    float3 n_geom = normalize(input.world_nrm + float3(0.0f, 1e-4f, 0.0f));
    float2 b1 = g_bump.Sample(g_sampler, uv1).ag * 2.0f - 1.0f;
    float2 b2 = g_bump.Sample(g_sampler, uv2).ag * 2.0f - 1.0f;
    float2 wave = (b1 + b2) * 0.22f;
    float3 n = normalize(n_geom + float3(wave.x, 0.0f, wave.y));

    float3 view_dir = normalize(viewport_params.xyz - input.world_pos + float3(0.0f, 1e-4f, 0.0f));
    float ndv = saturate(dot(n, view_dir));
    float fresnel = 0.06f + 0.94f * pow(1.0f - ndv, 4.0f);

    float3 sun_dir = normalize(-light_direction.xyz + float3(0.0f, 1e-4f, 0.0f));
    float3 half_v = normalize(sun_dir + view_dir);
    float spec = pow(saturate(dot(n, half_v)), 96.0f) * max(viewport_params.w, 0.1f);

    float3 sky_refl = lerp(ambient_color.rgb, sky_params.rgb * 1.15f, 0.65f);
    float3 water_lit = base_rgb * (ambient_color.rgb + forward_params.rgb * 0.45f + light_color.rgb * saturate(dot(n, sun_dir)) * 0.55f);
    float depth_darken = lerp(0.85f, 0.48f, saturate(water_depth * 0.35f));
    float3 col = lerp(water_lit * depth_darken, sky_refl, saturate(fresnel * 0.78f)) + light_color.rgb * spec * 1.15f;

    // Exponential distance fog matching level pass
    if (projection_params.w > 0.001f)
    {
        float dist = length(input.world_pos - viewport_params.xyz);
        float fog_f = saturate((dist - volume_params.x) / max(volume_params.y - volume_params.x, 1.0f));
        col = lerp(col, projection_params.rgb, fog_f * fog_f);
    }

    // Apply R4 tonemap scale (tm_scale in r4_params.x)
    float tm = max(r4_params.x, 0.01f);
    col = col * (tm / (1.0f + col * tm));

    float alpha = saturate(lerp(0.35f, 0.92f, saturate(fresnel + water_depth * 0.25f))) * shore_fade;
    return float4(col, alpha);
}
)";
    auto soft_water_ps = compiler.compile(k_soft_water_ps_hlsl, rhi::shader_stage::pixel, opts);

    rhi::shader_compile_options shadow_opts = ps_opaque_opts;
    shadow_opts.defines.push_back("USE_SHADOW_ATLAS=1");
    shadow_opts.defines.push_back("LOCAL_SHADOW_BORDER=" + std::to_string(k_local_shadow_border));
    auto sps_shadow = compiler.compile(static_level_ps, rhi::shader_stage::pixel, shadow_opts);
    auto ops_shadow = compiler.compile(ogf_ps, rhi::shader_stage::pixel, shadow_opts);
    rhi::shader_compile_options shadow_aref_opts = ps_aref_opts;
    shadow_aref_opts.defines.push_back("USE_SHADOW_ATLAS=1");
    shadow_aref_opts.defines.push_back("LOCAL_SHADOW_BORDER=" + std::to_string(k_local_shadow_border));
    auto sps_aref_shadow = compiler.compile(static_level_ps, rhi::shader_stage::pixel, shadow_aref_opts);
    auto ops_aref_shadow = compiler.compile(ogf_ps, rhi::shader_stage::pixel, shadow_aref_opts);
    auto terrain_opts = ps_opaque_opts;
    terrain_opts.defines.push_back("USE_TERRAIN_DETAIL=1");
    auto terrain_vs = compiler.compile(k_scene_vs_hlsl, rhi::shader_stage::vertex, terrain_opts);
    auto terrain = compiler.compile(static_level_ps, rhi::shader_stage::pixel, terrain_opts);
    auto terrain_shadow_opts = shadow_opts;
    terrain_shadow_opts.defines.push_back("USE_TERRAIN_DETAIL=1");
    auto terrain_shadow = compiler.compile(static_level_ps, rhi::shader_stage::pixel, terrain_shadow_opts);

    rhi::shader_compile_options skinned_opts = opts;
    skinned_opts.defines.push_back("SKINNED_OGF=1");
    auto skinned_vs = compiler.compile(k_scene_vs_hlsl, rhi::shader_stage::vertex, skinned_opts);
    auto kps = compiler.compile(k_sky_ps_hlsl, rhi::shader_stage::pixel, ps_opts);

    char const* k_pda_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_pda_tex : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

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
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
    float baked_hemi : TEXCOORD4;
};

float pda_hash(float2 p)
{
    return frac(sin(dot(p, float2(12.9898f, 78.233f))) * 43758.5453f);
}

float3 pda_srgb_to_linear(float3 c)
{
    c = max(c, 0.0f);
    return lerp(c / 12.92f, pow((c + 0.055f) / 1.055f, 2.4f), step(0.04045f, c));
}

float4 main(PSIn input) : SV_Target0
{
    float4 col = g_pda_tex.Sample(g_sampler, input.uv);
    float psy = saturate(extra_forward.y);
    if (psy > 0.001f)
    {
        float t = extra_forward.w;
        float amount = pda_hash(float2(t, t * 1.37f)) * 16.0f;
        amount *= sqrt(pda_hash(float2(input.uv.y, t * 0.71f)));
        amount *= pda_hash(input.uv * 37.0f + t);
        amount /= 100.0f;
        float3 glitch_rgb;
        glitch_rgb.r = g_pda_tex.Sample(g_sampler, input.uv - amount).r;
        glitch_rgb.g = g_pda_tex.Sample(g_sampler, input.uv + amount).g;
        glitch_rgb.b = g_pda_tex.Sample(g_sampler, input.uv + amount).b;
        col.rgb = lerp(col.rgb, glitch_rgb, psy);
    }
    float brightness = max(extra_forward.z, 0.0f);
    float alpha = saturate(extra_forward.x * brightness);
    float3 rgb = saturate(col.rgb * brightness);
    if (r4_params.w > 0.5f)
        rgb = pda_srgb_to_linear(rgb);
    return float4(rgb, alpha);
}
)";
    auto pda_ps = compiler.compile(k_pda_ps_hlsl, rhi::shader_stage::pixel, opts);

    if (!svs.success || !sps.success || !sps_aref.success || !ops.success || !ops_aref.success
        || !kvs.success || !kps.success || !cvs.success || !cps.success || !soft_water_ps.success
        || !skinned_vs.success || !sps_shadow.success || !sps_aref_shadow.success
        || !ops_shadow.success || !ops_aref_shadow.success || !terrain_vs.success
        || !terrain.success || !terrain_shadow.success || !pda_ps.success)
    {
        throw std::runtime_error("Scene HLSL compilation failed: " + svs.error_log + sps.error_log + sps_aref.error_log
            + ops.error_log + ops_aref.error_log + sps_shadow.error_log + sps_aref_shadow.error_log
            + ops_shadow.error_log + ops_aref_shadow.error_log + kvs.error_log + kps.error_log
            + cvs.error_log + cps.error_log + soft_water_ps.error_log + skinned_vs.error_log
            + terrain_vs.error_log + terrain.error_log + terrain_shadow.error_log + pda_ps.error_log);
    }

    m_static_vs = backend.create_shader(rhi::shader_stage::vertex, svs.bytecode.data(), svs.bytecode.size() * sizeof(u32), "main");
    m_static_ps = backend.create_shader(rhi::shader_stage::pixel, sps.bytecode.data(), sps.bytecode.size() * sizeof(u32), "main");
    m_static_shadow_ps = backend.create_shader(rhi::shader_stage::pixel,
        sps_shadow.bytecode.data(), sps_shadow.bytecode.size() * sizeof(u32), "main");
    m_static_aref_ps = backend.create_shader(rhi::shader_stage::pixel,
        sps_aref.bytecode.data(), sps_aref.bytecode.size() * sizeof(u32), "main");
    m_static_aref_shadow_ps = backend.create_shader(rhi::shader_stage::pixel,
        sps_aref_shadow.bytecode.data(), sps_aref_shadow.bytecode.size() * sizeof(u32), "main");
    m_terrain_vs = backend.create_shader(rhi::shader_stage::vertex,
        terrain_vs.bytecode.data(), terrain_vs.bytecode.size() * sizeof(u32), "main");
    m_terrain_ps = backend.create_shader(rhi::shader_stage::pixel,
        terrain.bytecode.data(), terrain.bytecode.size() * sizeof(u32), "main");
    m_terrain_shadow_ps = backend.create_shader(rhi::shader_stage::pixel,
        terrain_shadow.bytecode.data(), terrain_shadow.bytecode.size() * sizeof(u32), "main");
    m_skinned_ogf_vs = backend.create_shader(rhi::shader_stage::vertex,
        skinned_vs.bytecode.data(), skinned_vs.bytecode.size() * sizeof(u32), "main");
    m_ogf_ps = backend.create_shader(rhi::shader_stage::pixel, ops.bytecode.data(), ops.bytecode.size() * sizeof(u32), "main");
    m_ogf_shadow_ps = backend.create_shader(rhi::shader_stage::pixel,
        ops_shadow.bytecode.data(), ops_shadow.bytecode.size() * sizeof(u32), "main");
    m_ogf_aref_ps = backend.create_shader(rhi::shader_stage::pixel,
        ops_aref.bytecode.data(), ops_aref.bytecode.size() * sizeof(u32), "main");
    m_ogf_aref_shadow_ps = backend.create_shader(rhi::shader_stage::pixel,
        ops_aref_shadow.bytecode.data(), ops_aref_shadow.bytecode.size() * sizeof(u32), "main");
    m_sky_vs = backend.create_shader(rhi::shader_stage::vertex, kvs.bytecode.data(), kvs.bytecode.size() * sizeof(u32), "main");
    m_sky_ps = backend.create_shader(rhi::shader_stage::pixel, kps.bytecode.data(), kps.bytecode.size() * sizeof(u32), "main");
    m_clouds_vs = backend.create_shader(rhi::shader_stage::vertex, cvs.bytecode.data(), cvs.bytecode.size() * sizeof(u32), "main");
    m_clouds_ps = backend.create_shader(rhi::shader_stage::pixel, cps.bytecode.data(), cps.bytecode.size() * sizeof(u32), "main");
    m_soft_water_ps = backend.create_shader(rhi::shader_stage::pixel, soft_water_ps.bytecode.data(), soft_water_ps.bytecode.size() * sizeof(u32), "main");
    m_pda_ps = backend.create_shader(rhi::shader_stage::pixel, pda_ps.bytecode.data(), pda_ps.bytecode.size() * sizeof(u32), "main");

    if (backend.tessellation_supported())
    {
        char const* k_static_pn_hs_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameCB : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

struct HSIn
{
    float4 pos       : SV_Position;
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
    float baked_hemi : TEXCOORD4;
};

struct HSOut
{
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
    float baked_hemi : TEXCOORD4;
};

struct HSConst
{
    float edges[3] : SV_TessFactor;
    float inside   : SV_InsideTessFactor;
    float3 b210    : TEXCOORD5;
    float3 b120    : TEXCOORD6;
    float3 b021    : TEXCOORD7;
    float3 b012    : TEXCOORD8;
    float3 b102    : TEXCOORD9;
    float3 b201    : TEXCOORD10;
    float3 b111    : TEXCOORD11;
};

float3 safe_nrm(float3 n)
{
    float l = length(n);
    return (l > 1e-4f) ? (n / l) : float3(0.0f, 1.0f, 0.0f);
}

float3 pn_ctrl(float3 pi, float3 pj, float3 ni, float3 nj)
{
    float3 flat_pt = (2.0f * pi + pj) / 3.0f;
    float smooth_w = saturate((dot(ni, nj) - 0.55f) / 0.45f);
    float edge_len = length(pj - pi);
    float max_disp = min(0.06f, 0.12f * edge_len);
    float wij = clamp(dot(pj - pi, ni), -max_disp, max_disp);
    float3 pn_pt = (2.0f * pi + pj - wij * ni) / 3.0f;
    return lerp(flat_pt, pn_pt, smooth_w);
}

float edge_tess(float3 pa, float3 pb)
{
    float3 mid = 0.5f * (pa + pb);
    float d = abs(mul(view, float4(mid, 1.0f)).z);
    return lerp(3.0f, 1.0f, saturate((d - 6.0f) / 22.0f));
}

HSConst PatchConstFn(InputPatch<HSIn, 3> patch, uint patch_id : SV_PrimitiveID)
{
    HSConst o;
    float3 p0 = patch[0].world_pos;
    float3 p1 = patch[1].world_pos;
    float3 p2 = patch[2].world_pos;
    float3 n0 = safe_nrm(patch[0].world_nrm);
    float3 n1 = safe_nrm(patch[1].world_nrm);
    float3 n2 = safe_nrm(patch[2].world_nrm);

    bool flat_tri = (dot(n0, n1) > 0.9995f && dot(n1, n2) > 0.9995f && dot(n2, n0) > 0.9995f);
    if (flat_tri)
    {
        o.edges[0] = 1.0f;
        o.edges[1] = 1.0f;
        o.edges[2] = 1.0f;
        o.inside = 1.0f;
    }
    else
    {
        o.edges[0] = edge_tess(p1, p2);
        o.edges[1] = edge_tess(p2, p0);
        o.edges[2] = edge_tess(p0, p1);
        o.inside = (o.edges[0] + o.edges[1] + o.edges[2]) / 3.0f;
    }

    o.b210 = pn_ctrl(p0, p1, n0, n1);
    o.b120 = pn_ctrl(p1, p0, n1, n0);
    o.b021 = pn_ctrl(p1, p2, n1, n2);
    o.b012 = pn_ctrl(p2, p1, n2, n1);
    o.b102 = pn_ctrl(p2, p0, n2, n0);
    o.b201 = pn_ctrl(p0, p2, n0, n2);

    float3 e_avg = (o.b210 + o.b120 + o.b021 + o.b012 + o.b102 + o.b201) / 6.0f;
    float3 v_avg = (p0 + p1 + p2) / 3.0f;
    o.b111 = e_avg + (e_avg - v_avg) * 0.5f;
    return o;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("PatchConstFn")]
HSOut main(InputPatch<HSIn, 3> patch, uint cp_id : SV_OutputControlPointID)
{
    HSOut o;
    o.world_nrm = patch[cp_id].world_nrm;
    o.uv = patch[cp_id].uv;
    o.lmap_uv = patch[cp_id].lmap_uv;
    o.world_pos = patch[cp_id].world_pos;
    o.color = patch[cp_id].color;
    o.baked_hemi = patch[cp_id].baked_hemi;
    return o;
}
)";

        char const* k_static_pn_ds_hlsl = R"(
[[vk::binding(0, 0)]] cbuffer FrameCB : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

struct HSOut
{
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
    float baked_hemi : TEXCOORD4;
};

struct HSConst
{
    float edges[3] : SV_TessFactor;
    float inside   : SV_InsideTessFactor;
    float3 b210    : TEXCOORD5;
    float3 b120    : TEXCOORD6;
    float3 b021    : TEXCOORD7;
    float3 b012    : TEXCOORD8;
    float3 b102    : TEXCOORD9;
    float3 b201    : TEXCOORD10;
    float3 b111    : TEXCOORD11;
};

struct DSOut
{
    float4 pos       : SV_Position;
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    float4 color     : COLOR0;
    float baked_hemi : TEXCOORD4;
};

[domain("tri")]
DSOut main(HSConst pc, float3 uvw : SV_DomainLocation, const OutputPatch<HSOut, 3> patch)
{
    float u = uvw.x;
    float v = uvw.y;
    float w = uvw.z;
    float uu = u * u;
    float vv = v * v;
    float ww = w * w;

    float3 wp = patch[0].world_pos * (uu * u)
              + patch[1].world_pos * (vv * v)
              + patch[2].world_pos * (ww * w)
              + pc.b210 * (3.0f * uu * v)
              + pc.b120 * (3.0f * u * vv)
              + pc.b021 * (3.0f * vv * w)
              + pc.b012 * (3.0f * v * ww)
              + pc.b102 * (3.0f * ww * u)
              + pc.b201 * (3.0f * w * uu)
              + pc.b111 * (6.0f * u * v * w);

    DSOut o;
    o.world_pos = wp;
    o.world_nrm = patch[0].world_nrm * u + patch[1].world_nrm * v + patch[2].world_nrm * w;
    o.uv        = patch[0].uv * u        + patch[1].uv * v        + patch[2].uv * w;
    o.lmap_uv   = patch[0].lmap_uv * u   + patch[1].lmap_uv * v   + patch[2].lmap_uv * w;
    o.color     = patch[0].color * u     + patch[1].color * v     + patch[2].color * w;
    o.baked_hemi = patch[0].baked_hemi * u + patch[1].baked_hemi * v + patch[2].baked_hemi * w;
    o.pos = mul(projection, mul(view, float4(wp, 1.0f)));
    return o;
}
)";

        auto pn_hs = compiler.compile(k_static_pn_hs_hlsl, rhi::shader_stage::hull, opts);
        auto pn_ds = compiler.compile(k_static_pn_ds_hlsl, rhi::shader_stage::domain, opts);
        if (pn_hs.success && pn_ds.success)
        {
            m_static_pn_hs = backend.create_shader(rhi::shader_stage::hull,
                pn_hs.bytecode.data(), pn_hs.bytecode.size() * sizeof(u32), "main");
            m_static_pn_ds = backend.create_shader(rhi::shader_stage::domain,
                pn_ds.bytecode.data(), pn_ds.bytecode.size() * sizeof(u32), "main");
            if (m_static_pn_hs == RHI_INVALID_HANDLE || m_static_pn_ds == RHI_INVALID_HANDLE)
            {
                if (m_static_pn_hs != RHI_INVALID_HANDLE) backend.destroy_shader(m_static_pn_hs);
                if (m_static_pn_ds != RHI_INVALID_HANDLE) backend.destroy_shader(m_static_pn_ds);
                m_static_pn_hs = m_static_pn_ds = RHI_INVALID_HANDLE;
            }
        }
    }

    // X-Ray half-box skybox geometry (matches dxEnvironmentRender.cpp hbox_verts / hbox_faces):
    // horizon (pos.y = 0) maps to cubemap dir.y = -1.0, giving full vertical texel density above the horizon.
    struct sky_vertex
    {
        float pos[3];
        float dir[3];
    };
    float const p = 50.0f;
    std::array<sky_vertex, 12> const hbox_verts = {{
        {{-p, -p, -p}, {-1.f, -1.01f, -1.f}}, // 0: down
        {{+p, -p, -p}, {+1.f, -1.01f, -1.f}}, // 1: down
        {{-p, -p, +p}, {-1.f, -1.01f, +1.f}}, // 2: down
        {{+p, -p, +p}, {+1.f, -1.01f, +1.f}}, // 3: down
        {{-p, +p, -p}, {-1.f, +1.0f,  -1.f}}, // 4: top
        {{+p, +p, -p}, {+1.f, +1.0f,  -1.f}}, // 5: top
        {{-p, +p, +p}, {-1.f, +1.0f,  +1.f}}, // 6: top
        {{+p, +p, +p}, {+1.f, +1.0f,  +1.f}}, // 7: top
        {{-p, 0.f, -p}, {-1.f, -1.0f, -1.f}}, // 8: horizon
        {{+p, 0.f, -p}, {+1.f, -1.0f, -1.f}}, // 9: horizon
        {{+p, 0.f, +p}, {+1.f, -1.0f, +1.f}}, // 10: horizon
        {{-p, 0.f, +p}, {-1.f, -1.0f, +1.f}}, // 11: horizon
    }};
    std::array<u16, 60> const hbox_indices = {
        0, 2, 3,   3, 1, 0,
        4, 5, 7,   7, 6, 4,
        0, 1, 9,   9, 8, 0,
        8, 9, 5,   5, 4, 8,
        1, 3, 10,  10, 9, 1,
        9, 10, 7,  7, 5, 9,
        3, 2, 11,  11, 10, 3,
        10, 11, 6, 6, 7, 10,
        2, 0, 8,   8, 11, 2,
        11, 8, 4,  4, 6, 11
    };

    m_cube_vb = backend.create_buffer(rhi::buffer_type::vertex, sizeof(hbox_verts), hbox_verts.data());
    m_cube_ib = backend.create_buffer(rhi::buffer_type::index, sizeof(hbox_indices), hbox_indices.data());

    frame_constants fc = {};
    set_identity(fc.view);
    set_identity(fc.projection);
    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(fc), &fc);

    extended_forward_object_constants sky_oc = {};
    set_identity(sky_oc.world);
    m_sky_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(sky_oc), &sky_oc);
    m_clouds_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(sky_oc), &sky_oc);

    scene_forward_object_constants oc = {};
    set_identity(oc.world);
    m_object_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(oc), &oc);

    u8 const flat_bump_px[4] = {32, 255, 128, 128};
    m_flat_bump = textures.create_rgba8_2d("__scene_flat_bump__", 1, 1, flat_bump_px, false).handle;

    char const* k_light_cluster_cull_cs_hlsl = R"(
[[vk::binding(0, 0)]] StructuredBuffer<uint> g_dummy_in : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<uint> g_out_clusters : register(u1, space0);

[[vk::binding(2, 0)]] cbuffer LightClusterCullCB : register(b2, space0)
{
    float4 frustum_params; // x: 1/proj00, y: 1/proj11, z: log_zn, w: z_ratio_step
    uint4 counts;          // x: light_count, y: cluster_x, z: cluster_y, w: cluster_z
    float4 light_view_pos_range[32]; // xyz: view pos, w: range
    float4 light_view_dir_cone[32];  // xyz: normalized view dir, w: cos_half_cone
    float4 light_type_pad[32];       // x: type (0=off, 1=point, 2=spot)
};

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    if (dtid.x >= counts.y || dtid.y >= counts.z || dtid.z >= counts.w)
        return;

    uint cx = dtid.x;
    uint cy = dtid.y;
    uint cz = dtid.z;
    float inv_cx = 1.0f / float(counts.y);
    float inv_cy = 1.0f / float(counts.z);

    float ndc_x0 = -1.0f + 2.0f * (float(cx) * inv_cx);
    float ndc_x1 = -1.0f + 2.0f * (float(cx + 1u) * inv_cx);
    float ndc_y0 = -1.0f + 2.0f * (float(cy) * inv_cy);
    float ndc_y1 = -1.0f + 2.0f * (float(cy + 1u) * inv_cy);

    float z1 = frustum_params.z * pow(frustum_params.w, float(cz + 1u));
    float z0 = (cz == 0u) ? 0.0f : (z1 / frustum_params.w);

    float rx0 = ndc_x0 * frustum_params.x;
    float rx1 = ndc_x1 * frustum_params.x;
    float ry0 = ndc_y0 * frustum_params.y;
    float ry1 = ndc_y1 * frustum_params.y;
    float rx_min = min(rx0, rx1);
    float rx_max = max(rx0, rx1);
    float ry_min = min(ry0, ry1);
    float ry_max = max(ry0, ry1);

    float3 pad = float3(0.01f * z1 + 0.05f, 0.01f * z1 + 0.05f, 0.005f * z1 + 0.05f);
    float3 aabb_min = float3(min(rx_min * z0, rx_min * z1), min(ry_min * z0, ry_min * z1), max(0.0f, z0)) - pad;
    float3 aabb_max = float3(max(rx_max * z0, rx_max * z1), max(ry_max * z0, ry_max * z1), z1) + pad;
    float3 c = 0.5f * (aabb_min + aabb_max);
    float c_radius = length(0.5f * (aabb_max - aabb_min));

    uint mask = 0u;
    uint lcount = min(counts.x, 32u);
    for (uint i = 0u; i < lcount; ++i)
    {
        float range = light_view_pos_range[i].w;
        float ltype = light_type_pad[i].x;
        if (range <= 0.05f || ltype < 0.5f)
            continue;
        float3 lp = light_view_pos_range[i].xyz;
        float3 closest = clamp(lp, aabb_min, aabb_max);
        float3 d = closest - lp;
        if (dot(d, d) > range * range)
            continue;
        if (ltype > 1.5f)
        {
            float cos_outer = light_view_dir_cone[i].w;
            if (cos_outer > 0.05f)
            {
                float3 v = c - lp;
                float vlen_sq = dot(v, v);
                float v1_len = dot(v, light_view_dir_cone[i].xyz);
                if (v1_len < -c_radius || v1_len > range + c_radius)
                    continue;
                float sin_outer = sqrt(max(1.0f - cos_outer * cos_outer, 0.0f));
                float dist_perp = sqrt(max(vlen_sq - v1_len * v1_len, 0.0f));
                float dist_closest = cos_outer * dist_perp - v1_len * sin_outer;
                if (dist_closest > c_radius)
                    continue;
            }
        }
        mask |= (1u << i);
    }
    uint out_idx = (cz * counts.z + cy) * counts.y + cx;
    g_out_clusters[out_idx] = mask;
}
)";

    char const* k_shadow_cull_cs_hlsl = R"(
struct ShadowBatchMeta
{
    float3 bbox_min;
    uint   index_count;
    float3 bbox_max;
    uint   first_index;
    int    vertex_offset;
    float  max_extent;
    uint   flags;
    uint   pad;
};

struct DrawIndexedIndirectCmd
{
    uint index_count;
    uint instance_count;
    uint first_index;
    int  vertex_offset;
    uint first_instance;
};

[[vk::binding(0, 0)]] StructuredBuffer<ShadowBatchMeta> g_meta : register(t0, space0);
[[vk::binding(1, 0)]] RWStructuredBuffer<DrawIndexedIndirectCmd> g_cmds : register(u1, space0);
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> g_draw_count : register(u3, space0);

[[vk::binding(2, 0)]] cbuffer ShadowCullCB : register(b2, space0)
{
    float4 lv_row0;
    float4 lv_row1;
    float4 lv_row2;
    float4 abs_lv0;
    float4 abs_lv1;
    float4 abs_lv2;
    float4 cull_params; // x: half_extent, y: z_far, z: min_extent, w: unused
    uint4  counts;      // x: batch_count, y: include_sun_occluders, z: 0, w: 0
};

[numthreads(64, 1, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
    uint idx = dtid.x;
    if (idx >= counts.x)
        return;

    ShadowBatchMeta m = g_meta[idx];
    if (m.index_count == 0u)
        return;
    if ((m.flags & 4u) != 0u && counts.y == 0u)
        return;

    if ((m.flags & 1u) != 0u)
    {
        if (m.max_extent < cull_params.z)
            return;
        float3 c = 0.5f * (m.bbox_min + m.bbox_max);
        float3 h = 0.5f * (m.bbox_max - m.bbox_min);
        float lx = dot(lv_row0.xyz, c) + lv_row0.w;
        float rx = dot(abs_lv0.xyz, h);
        if (abs(lx) > cull_params.x + rx)
            return;
        float ly = dot(lv_row1.xyz, c) + lv_row1.w;
        float ry = dot(abs_lv1.xyz, h);
        if (abs(ly) > cull_params.x + ry)
            return;
        float lz = dot(lv_row2.xyz, c) + lv_row2.w;
        float rz = dot(abs_lv2.xyz, h);
        if (lz < -rz || lz > cull_params.y + rz)
            return;
    }

    uint dst = 0u;
    InterlockedAdd(g_draw_count[0], 1u, dst);
    DrawIndexedIndirectCmd cmd;
    cmd.index_count = m.index_count;
    cmd.instance_count = 1u;
    cmd.first_index = m.first_index;
    cmd.vertex_offset = m.vertex_offset;
    cmd.first_instance = 0u;
    g_cmds[dst] = cmd;
}
)";

    auto cluster_cs = compiler.compile(k_light_cluster_cull_cs_hlsl, rhi::shader_stage::compute, opts);
    auto shadow_cull_cs = compiler.compile(k_shadow_cull_cs_hlsl, rhi::shader_stage::compute, opts);
    if (!cluster_cs.success || !shadow_cull_cs.success)
        throw std::runtime_error("Scene compute shader compilation failed: " + cluster_cs.error_log + shadow_cull_cs.error_log);

    m_light_cluster_cull_cs = backend.create_shader(rhi::shader_stage::compute,
        cluster_cs.bytecode.data(), cluster_cs.bytecode.size() * sizeof(u32), "main");
    m_shadow_cull_cs = backend.create_shader(rhi::shader_stage::compute,
        shadow_cull_cs.bytecode.data(), shadow_cull_cs.bytecode.size() * sizeof(u32), "main");

    // Cluster cull CB: 16B frustum + 16B counts + 3*32*16B light arrays = 1568 bytes
    m_cluster_cb = backend.create_buffer(rhi::buffer_type::constant, 1568u, nullptr);
    u32 const dummy_u32[4] = {0u, 0u, 0u, 0u};
    m_cluster_dummy_buf = backend.create_buffer(rhi::buffer_type::structured, sizeof(dummy_u32), dummy_u32);
    size_t const cluster_bytes = size_t(k_light_cluster_x) * k_light_cluster_y * k_light_cluster_z * sizeof(u32);
    std::vector<u32> cluster_init(cluster_bytes / sizeof(u32), 0xFFFFFFFFu);
    rhi::texture_desc cdesc;
    cdesc.type = rhi::texture_type::type_2d;
    cdesc.width = k_light_cluster_x;
    cdesc.height = k_light_cluster_y * k_light_cluster_z;
    cdesc.mip_levels = 1;
    cdesc.array_layers = 1;
    cdesc.pixel_format = rhi::format::r32_uint;
    cdesc.usage = rhi::texture_usage::sampled;
    cdesc.samples = 1;
    std::vector<rhi::texture_subresource_data> cinit_data = {
        {0u, 0u, cluster_init.data(), cluster_bytes, size_t(cdesc.width) * sizeof(u32)}
    };
    for (u32 i = 0; i < 2u; ++i)
    {
        m_cluster_buf[i] = backend.create_buffer(rhi::buffer_type::structured, cluster_bytes, nullptr);
        m_cluster_tex[i] = backend.create_texture(cdesc, cinit_data);
    }

    // Shadow cull CB: 8 * float4 = 128 bytes
    m_shadow_cull_cb = backend.create_buffer(rhi::buffer_type::constant, 128u, nullptr);

    m_scene_layout.stride = sizeof(scene_vertex);
    m_scene_layout.attributes = {
        {0, rhi::format::r32g32b32_float,    offsetof(scene_vertex, pos)},
        {1, rhi::format::r32g32b32_float,    offsetof(scene_vertex, normal)},
        {2, rhi::format::r32g32_float,       offsetof(scene_vertex, uv)},
        {3, rhi::format::r32g32_float,       offsetof(scene_vertex, lmap_uv)},
        {4, rhi::format::r32g32b32a32_float, offsetof(scene_vertex, color)},
        {5, rhi::format::r32_float,         offsetof(scene_vertex, baked_hemi)}
    };
    m_terrain_layout = m_scene_layout;
    m_terrain_layout.attributes.push_back({6, rhi::format::r8g8b8a8_unorm, offsetof(scene_vertex, packed_tangent)});
    m_terrain_layout.attributes.push_back({7, rhi::format::r8g8b8a8_unorm, offsetof(scene_vertex, packed_binormal)});
    m_skinned_layout.stride = sizeof(vk_advanced_vertex);
    m_skinned_layout.attributes = {
        {0, rhi::format::r32g32b32_float, offsetof(vk_advanced_vertex, pos)},
        {1, rhi::format::r32g32b32_float, offsetof(vk_advanced_vertex, normal)},
        {2, rhi::format::r32g32_float, offsetof(vk_advanced_vertex, uv)}
    };
    m_sky_layout.stride = sizeof(sky_vertex);
    m_sky_layout.attributes = {
        {0, rhi::format::r32g32b32_float, offsetof(sky_vertex, pos)},
        {1, rhi::format::r32g32b32_float, offsetof(sky_vertex, dir)}
    };
    m_clouds_layout.stride = sizeof(scene_vertex);
    m_clouds_layout.attributes = {{0, rhi::format::r32g32b32_float, offsetof(scene_vertex, pos)}};

    if (m_static_vs == RHI_INVALID_HANDLE || m_static_ps == RHI_INVALID_HANDLE
        || m_static_aref_ps == RHI_INVALID_HANDLE || m_static_aref_shadow_ps == RHI_INVALID_HANDLE
        || m_terrain_vs == RHI_INVALID_HANDLE || m_terrain_ps == RHI_INVALID_HANDLE || m_terrain_shadow_ps == RHI_INVALID_HANDLE
        || m_static_shadow_ps == RHI_INVALID_HANDLE || m_skinned_ogf_vs == RHI_INVALID_HANDLE
        || m_ogf_ps == RHI_INVALID_HANDLE || m_ogf_shadow_ps == RHI_INVALID_HANDLE
        || m_ogf_aref_ps == RHI_INVALID_HANDLE || m_ogf_aref_shadow_ps == RHI_INVALID_HANDLE
        || m_sky_vs == RHI_INVALID_HANDLE || m_sky_ps == RHI_INVALID_HANDLE
        || m_clouds_vs == RHI_INVALID_HANDLE || m_clouds_ps == RHI_INVALID_HANDLE
        || m_soft_water_ps == RHI_INVALID_HANDLE || m_pda_ps == RHI_INVALID_HANDLE
        || m_cube_vb == RHI_INVALID_HANDLE
        || m_cube_ib == RHI_INVALID_HANDLE || m_frame_cb == RHI_INVALID_HANDLE
        || m_object_cb == RHI_INVALID_HANDLE || m_sky_cb == RHI_INVALID_HANDLE || m_clouds_cb == RHI_INVALID_HANDLE
        || m_flat_bump == RHI_INVALID_HANDLE
        || m_light_cluster_cull_cs == RHI_INVALID_HANDLE || m_shadow_cull_cs == RHI_INVALID_HANDLE
        || m_cluster_cb == RHI_INVALID_HANDLE || m_cluster_dummy_buf == RHI_INVALID_HANDLE
        || m_cluster_buf[0] == RHI_INVALID_HANDLE || m_cluster_buf[1] == RHI_INVALID_HANDLE
        || m_cluster_tex[0] == RHI_INVALID_HANDLE || m_cluster_tex[1] == RHI_INVALID_HANDLE
        || m_shadow_cull_cb == RHI_INVALID_HANDLE
        || !m_skinning.initialize(backend, compiler))
    {
        shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void vk_scene_renderer::shutdown() noexcept
{
    m_skinning.shutdown();
    if (m_backend)
    {
        for (auto const& buffer : m_skinning_buffers)
            m_backend->destroy_buffer(buffer.handle);
        for (auto b : {m_cube_vb, m_cube_ib, m_frame_cb, m_object_cb, m_sky_cb, m_clouds_cb,
            m_cluster_cb, m_cluster_dummy_buf, m_cluster_buf[0], m_cluster_buf[1], m_shadow_cull_cb,
            m_sun_indirect_buf[0][0], m_sun_indirect_buf[0][1], m_sun_indirect_buf[1][0], m_sun_indirect_buf[1][1],
            m_sun_count_buf[0][0], m_sun_count_buf[0][1], m_sun_count_buf[1][0], m_sun_count_buf[1][1]})
        {
            if (b != RHI_INVALID_HANDLE)
                m_backend->destroy_buffer(b);
        }
        for (auto t : m_cluster_tex)
        {
            if (t != RHI_INVALID_HANDLE)
                m_backend->destroy_texture(t);
        }
        for (auto s : {m_static_vs, m_static_pn_hs, m_static_pn_ds, m_static_ps, m_static_shadow_ps,
            m_static_aref_ps, m_static_aref_shadow_ps, m_terrain_vs, m_terrain_ps, m_terrain_shadow_ps,
            m_skinned_ogf_vs, m_ogf_ps, m_ogf_shadow_ps, m_ogf_aref_ps, m_ogf_aref_shadow_ps,
            m_sky_vs, m_sky_ps, m_clouds_vs, m_clouds_ps, m_soft_water_ps, m_pda_ps,
            m_light_cluster_cull_cs, m_shadow_cull_cs})
        {
            if (s != RHI_INVALID_HANDLE)
                m_backend->destroy_shader(s);
        }
    }
    m_skinning_buffers.clear();
    m_skinning_alloc_cursor = 0;
    m_cube_vb = m_cube_ib = m_frame_cb = m_object_cb = m_sky_cb = m_clouds_cb = RHI_INVALID_HANDLE;
    m_flat_bump = RHI_INVALID_HANDLE;
    m_light_cluster_cull_cs = m_shadow_cull_cs = RHI_INVALID_HANDLE;
    m_cluster_cb = m_cluster_dummy_buf = m_shadow_cull_cb = RHI_INVALID_HANDLE;
    for (u32 i = 0; i < 2u; ++i)
    {
        m_cluster_buf[i] = RHI_INVALID_HANDLE;
        m_cluster_tex[i] = RHI_INVALID_HANDLE;
        for (u32 c = 0; c < 2u; ++c)
        {
            m_sun_indirect_buf[i][c] = RHI_INVALID_HANDLE;
            m_sun_count_buf[i][c] = RHI_INVALID_HANDLE;
            m_sun_indirect_capacity[i][c] = 0u;
        }
    }
    m_cluster_slot = 0u;
    m_cluster_serial = 0u;
    std::memset(m_cluster_params, 0, sizeof(m_cluster_params));
    std::memset(m_cluster_depth, 0, sizeof(m_cluster_depth));
    m_terrain_vs = m_terrain_ps = m_terrain_shadow_ps = RHI_INVALID_HANDLE;
    m_static_vs = m_static_pn_hs = m_static_pn_ds = m_static_ps = m_static_shadow_ps = RHI_INVALID_HANDLE;
    m_static_aref_ps = m_static_aref_shadow_ps = m_skinned_ogf_vs = m_ogf_ps = m_ogf_shadow_ps = RHI_INVALID_HANDLE;
    m_ogf_aref_ps = m_ogf_aref_shadow_ps = m_sky_vs = m_sky_ps = m_clouds_vs = m_clouds_ps = m_soft_water_ps = m_pda_ps = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_textures = nullptr;
    m_load_sequence = {};
    m_initialized = false;
}

rhi::rhi_texture_handle vk_scene_renderer::resolve_tex(
    std::string const& name,
    std::vector<std::pair<std::string, managed_texture>> const& overrides,
    rhi::rhi_texture_handle fallback) const
{
    if (name.empty())
        return fallback;
    auto norm_fn = [](std::string s)
    {
        for (char& ch : s)
            ch = (ch == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    std::string const norm = norm_fn(name);
    for (auto const& kv : overrides)
    {
        if (norm_fn(kv.first) == norm && kv.second.handle != RHI_INVALID_HANDLE)
            return kv.second.handle;
    }
    managed_texture cached;
    if (m_textures && m_textures->find_cached(norm, cached) && cached.handle != RHI_INVALID_HANDLE)
        return cached.handle;
    return fallback;
}

bool vk_scene_renderer::is_terrain_material(std::string const& shader, std::string const& texture)
{
    return is_terrain(norm_lower(shader), norm_lower(texture));
}

gpu_level_scene vk_scene_renderer::upload_level(
    level_data const& level,
    std::vector<std::pair<std::string, managed_texture>> const& texture_overrides,
    std::span<terrain_detail_textures const> terrain_details)
{
    gpu_level_scene gpu;
    gpu.sector_count = static_cast<u32>(level.sectors.size());
    gpu.portal_count = static_cast<u32>(level.portals.size());
    gpu.hom_tri_count = static_cast<u32>(level.hom_triangles.size());

    std::vector<u32> vb_base_vertex(level.geom.vertex_buffers.size(), 0);
    std::vector<u32> ib_base_index(level.geom.index_buffers.size(), 0);
    rhi::rhi_buffer_handle mega_vb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle mega_ib = RHI_INVALID_HANDLE;

    size_t total_verts = 0;
    for (auto const& vb : level.geom.vertex_buffers)
        total_verts += vb.size();
    size_t total_indices = 0;
    for (auto const& ib : level.geom.index_buffers)
        total_indices += ib.size();

    bool const use_mega = (total_verts > 0 && total_indices > 0
        && total_verts <= static_cast<size_t>(INT32_MAX)
        && total_indices <= static_cast<size_t>(UINT32_MAX));
    if (use_mega)
    {
        std::vector<scene_vertex> mega_verts;
        mega_verts.reserve(total_verts);
        for (size_t i = 0; i < level.geom.vertex_buffers.size(); ++i)
        {
            vb_base_vertex[i] = static_cast<u32>(mega_verts.size());
            auto const& vb = level.geom.vertex_buffers[i];
            if (!vb.empty())
                mega_verts.insert(mega_verts.end(), vb.begin(), vb.end());
        }
        mega_vb = m_backend->create_buffer(rhi::buffer_type::vertex,
            mega_verts.size() * sizeof(scene_vertex), mega_verts.data());

        std::vector<u16> mega_inds;
        mega_inds.reserve(total_indices);
        for (size_t i = 0; i < level.geom.index_buffers.size(); ++i)
        {
            ib_base_index[i] = static_cast<u32>(mega_inds.size());
            auto const& ib = level.geom.index_buffers[i];
            if (!ib.empty())
                mega_inds.insert(mega_inds.end(), ib.begin(), ib.end());
        }
        mega_ib = m_backend->create_buffer(rhi::buffer_type::index,
            mega_inds.size() * sizeof(u16), mega_inds.data());

        if (mega_vb != RHI_INVALID_HANDLE)
            gpu.vertex_buffers.push_back(mega_vb);
        if (mega_ib != RHI_INVALID_HANDLE)
            gpu.index_buffers.push_back(mega_ib);
    }

    if (!use_mega || mega_vb == RHI_INVALID_HANDLE || mega_ib == RHI_INVALID_HANDLE)
    {
        for (auto b : gpu.vertex_buffers)
            if (b != RHI_INVALID_HANDLE) m_backend->destroy_buffer(b);
        for (auto b : gpu.index_buffers)
            if (b != RHI_INVALID_HANDLE) m_backend->destroy_buffer(b);
        gpu.vertex_buffers.assign(level.geom.vertex_buffers.size(), RHI_INVALID_HANDLE);
        gpu.index_buffers.assign(level.geom.index_buffers.size(), RHI_INVALID_HANDLE);
        mega_vb = RHI_INVALID_HANDLE;
        mega_ib = RHI_INVALID_HANDLE;
        std::fill(vb_base_vertex.begin(), vb_base_vertex.end(), 0u);
        std::fill(ib_base_index.begin(), ib_base_index.end(), 0u);
        for (size_t i = 0; i < level.geom.vertex_buffers.size(); ++i)
        {
            auto const& vb = level.geom.vertex_buffers[i];
            if (!vb.empty())
                gpu.vertex_buffers[i] = m_backend->create_buffer(rhi::buffer_type::vertex, vb.size() * sizeof(scene_vertex), vb.data());
        }
        for (size_t i = 0; i < level.geom.index_buffers.size(); ++i)
        {
            auto const& ib = level.geom.index_buffers[i];
            if (!ib.empty())
                gpu.index_buffers[i] = m_backend->create_buffer(rhi::buffer_type::index, ib.size() * sizeof(u16), ib.data());
        }
    }

    bool const packed_mega = (mega_vb != RHI_INVALID_HANDLE && mega_ib != RHI_INVALID_HANDLE);
    std::vector<camouflage_net_mesh> net_meshes;
    for (auto const& ve : level.visuals)
    {
        if (!ve.has_geom || ve.i_count == 0)
            continue;
        if (ve.vb_id >= level.geom.vertex_buffers.size() || ve.ib_id >= level.geom.index_buffers.size())
            continue;
        rhi::rhi_buffer_handle const resolved_vb = packed_mega ? mega_vb : gpu.vertex_buffers[ve.vb_id];
        rhi::rhi_buffer_handle const resolved_ib = packed_mega ? mega_ib : gpu.index_buffers[ve.ib_id];
        if (resolved_vb == RHI_INVALID_HANDLE || resolved_ib == RHI_INVALID_HANDLE
            || level.geom.vertex_buffers[ve.vb_id].empty() || level.geom.index_buffers[ve.ib_id].empty())
            continue;

        gpu_level_batch b;
        b.vb = resolved_vb;
        b.ib = resolved_ib;
        u64 index_offset = ve.i_base;
        u32 index_count = ve.i_count;

        if (ve.has_swi_container && ve.swi_id < level.geom.swis.size() && !level.geom.swis[ve.swi_id].empty())
        {
            auto const& rec = level.geom.swis[ve.swi_id][0];
            index_offset += rec.offset;
            index_count = u32(rec.num_tris) * 3u;
        }
        else if (ve.swi_num_tris > 0)
        {
            index_offset += ve.swi_offset;
            index_count = ve.swi_num_tris * 3u;
        }

        auto const& indices = level.geom.index_buffers[ve.ib_id];
        if (!index_count || index_offset + index_count > indices.size())
            continue;
        u32 const local_vertex_offset = ve.v_base;
        u32 const local_index_offset = static_cast<u32>(index_offset);
        b.vertex_offset = vb_base_vertex[ve.vb_id] + local_vertex_offset;
        b.index_offset = ib_base_index[ve.ib_id] + local_index_offset;
        b.index_count = index_count;

        std::memcpy(b.bbox_min, ve.bbox_min, 12);
        std::memcpy(b.bbox_max, ve.bbox_max, 12);

        rhi::rhi_texture_handle white = m_textures->white_texture();
        if (ve.shader_id < level.shaders.size())
        {
            auto const& sh = level.shaders[ve.shader_id];
            managed_texture material_texture;
            bool const known_texture = m_textures->find_cached(sh.texture, material_texture);
            bool double_sided = false;
            scene_material_pass const pass = sh.terrain_details[0].empty()
                ? classify_material(sh.shader, sh.texture, !known_texture || material_texture.has_cutout_alpha,
                    ve.has_tree_xform, double_sided)
                : scene_material_pass::opaque;
            if (pass == scene_material_pass::skip)
            {
                ++gpu.skipped_batches;
                if (gpu.sample_skipped_shaders.size() < 12)
                {
                    std::string const sample = sh.shader + "|" + sh.texture;
                    if (std::find(gpu.sample_skipped_shaders.begin(), gpu.sample_skipped_shaders.end(), sample)
                        == gpu.sample_skipped_shaders.end())
                        gpu.sample_skipped_shaders.push_back(sample);
                }
                continue;
            }
            b.pass = pass;
            std::string const sh_lo = norm_lower(sh.shader);
            std::string const tx_lo = norm_lower(sh.texture);
            // The net has separately lit, opposite-facing triangles at the same positions.
            // Blending both faces draws both lightmaps over the same part of the cloth.
            b.is_camouflage_net = pass == scene_material_pass::transparent && tx_lo == "prop/prop_mask_setka"
                && (sh_lo == "def_shaders/def_trans" || sh_lo == "def_shaders/def_trans_v");
            b.double_sided = double_sided && !b.is_camouflage_net;
            b.is_water = (pass == scene_material_pass::transparent)
                && (contains_any(sh_lo, {"water"}) || contains_any(tx_lo, {"water/"}));
            b.decal_bias_mode = sh.terrain_details[0].empty()
                ? classify_decal_bias_mode(sh_lo, tx_lo, b.is_water)
                : 0;
            // Ground litter uses def_aref, but its distant mips store fractional
            // coverage (e.g. decail_kamni peaks at 189/255 at 4x4). The solid
            // 200/255 cutout would discard the entire layer over the road.
            if (pass == scene_material_pass::alpha_test && b.decal_bias_mode == 1
                && !ve.has_tree_xform && contains_any(tx_lo, {"decal", "decail"}))
                b.pass = scene_material_pass::transparent;
            if (pass == scene_material_pass::sun_shadow_only)
            {
                b.diffuse_tex = b.lmap1_tex = b.lmap2_tex = white;
                b.bump_tex = m_flat_bump;
            }
            else
            {
                b.diffuse_tex = resolve_tex(sh.texture, texture_overrides, white);
                b.lmap1_tex = resolve_tex(sh.lmap1, texture_overrides, white);
                b.lmap2_tex = resolve_tex(sh.lmap2, texture_overrides, white);
                b.bump_tex = (!sh.texture.empty() && b.diffuse_tex != white)
                    ? resolve_tex(sh.texture + "_bump", texture_overrides, m_flat_bump)
                    : m_flat_bump;
                if (b.bump_tex != m_flat_bump)
                {
                    ++gpu.bump_mapped_batches;
                    if (b.decal_bias_mode == 0 && sh.tessellation_method != 0)
                    {
                        // Only keep PN-triangle tessellation on batches that actually contain curved vertex normals.
                        bool has_curved = false;
                        auto const& verts = level.geom.vertex_buffers[ve.vb_id];
                        size_t const vcount = verts.size();
                        for (u32 ti = 0; ti + 2 < b.index_count; ti += 3)
                        {
                            size_t const i0 = size_t(local_vertex_offset) + indices[local_index_offset + ti];
                            size_t const i1 = size_t(local_vertex_offset) + indices[local_index_offset + ti + 1];
                            size_t const i2 = size_t(local_vertex_offset) + indices[local_index_offset + ti + 2];
                            if (i0 >= vcount || i1 >= vcount || i2 >= vcount)
                                continue;
                            auto const& n0 = verts[i0].normal;
                            auto const& n1 = verts[i1].normal;
                            auto const& n2 = verts[i2].normal;
                            float const d01 = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2];
                            float const d12 = n1[0] * n2[0] + n1[1] * n2[1] + n1[2] * n2[2];
                            float const d20 = n2[0] * n0[0] + n2[1] * n0[1] + n2[2] * n0[2];
                            if (d01 < 0.998f || d12 < 0.998f || d20 < 0.998f)
                            {
                                has_curved = true;
                                break;
                            }
                        }
                        if (has_curved)
                            b.tessellation_method = sh.tessellation_method;
                    }
                }
                b.has_lightmap = (!sh.lmap1.empty() && b.lmap1_tex != white);
                if (pass == scene_material_pass::alpha_test && b.has_lightmap)
                    b.double_sided = false;
                if (ve.shader_id < terrain_details.size() && terrain_details[ve.shader_id].color != RHI_INVALID_HANDLE
                    && terrain_details[ve.shader_id].bump != RHI_INVALID_HANDLE)
                {
                    b.terrain_mask = resolve_tex(sh.texture + "_mask", texture_overrides, RHI_INVALID_HANDLE);
                    if (b.terrain_mask != RHI_INVALID_HANDLE)
                    {
                        b.terrain_details = terrain_details[ve.shader_id];
                        b.terrain_detail_scale = sh.terrain_detail_scale > 0.0f ? sh.terrain_detail_scale : 128.0f;
                        ++gpu.terrain_batches;
                    }
                }
            }
        }
        else
        {
            b.diffuse_tex = b.lmap1_tex = b.lmap2_tex = white;
            b.bump_tex = m_flat_bump;
        }

        if (m_backend->supports_bindless() && b.terrain_mask == RHI_INVALID_HANDLE)
        {
            b.diffuse_slot = m_backend->register_bindless_texture(b.diffuse_tex);
            b.lmap1_slot = m_backend->register_bindless_texture(b.lmap1_tex);
            b.lmap2_slot = m_backend->register_bindless_texture(b.lmap2_tex);
            b.bump_slot = (b.bump_tex != RHI_INVALID_HANDLE && b.bump_tex != m_flat_bump)
                ? m_backend->register_bindless_texture(b.bump_tex)
                : 0u;
        }

        if (ve.has_tree_xform)
        {
            b.has_world = true;
            b.has_lightmap = false;
            std::memcpy(b.world, ve.tree_xform, sizeof(b.world));
            std::memcpy(b.tree_scale, ve.tree_scale, sizeof(b.tree_scale));
            std::memcpy(b.tree_bias, ve.tree_bias, sizeof(b.tree_bias));
        }

        switch (b.pass)
        {
            case scene_material_pass::opaque:      ++gpu.opaque_batches; break;
            case scene_material_pass::alpha_test:  ++gpu.alpha_test_batches; break;
            case scene_material_pass::transparent: ++gpu.transparent_batches; break;
            case scene_material_pass::additive:    ++gpu.additive_batches; break;
            case scene_material_pass::sun_shadow_only: break;
            case scene_material_pass::skip:        break;
        }
        if (b.is_camouflage_net && !b.has_world)
        {
            auto const& vertices = level.geom.vertex_buffers[ve.vb_id];
            auto const used_indices = std::span(indices).subspan(local_index_offset, b.index_count);
            if (size_t(ve.v_base) + ve.v_count <= vertices.size()
                && std::all_of(used_indices.begin(), used_indices.end(), [&](u16 i) { return i < ve.v_count; }))
            {
                auto const used_vertices = std::span(vertices).subspan(ve.v_base, ve.v_count);
                if (std::all_of(used_vertices.begin(), used_vertices.end(), [](auto const& v) {
                    return std::isfinite(v.pos[0]) && std::isfinite(v.pos[1]) && std::isfinite(v.pos[2]);
                }))
                    net_meshes.push_back({gpu.batches.size(), used_vertices, used_indices});
            }
        }
        gpu.batches.push_back(b);
    }

    if (!net_meshes.empty())
        upload_camouflage_net_shading(*m_backend, gpu, net_meshes);

    std::stable_sort(gpu.batches.begin(), gpu.batches.end(),
        [](gpu_level_batch const& a, gpu_level_batch const& b)
        {
            if (a.pass != b.pass) return a.pass < b.pass;
            if (a.decal_bias_mode != b.decal_bias_mode) return a.decal_bias_mode < b.decal_bias_mode;
            if (a.has_world != b.has_world) return a.has_world < b.has_world;
            if (a.diffuse_tex != b.diffuse_tex) return a.diffuse_tex < b.diffuse_tex;
            if (a.lmap1_tex != b.lmap1_tex) return a.lmap1_tex < b.lmap1_tex;
            if (a.vb != b.vb) return a.vb < b.vb;
            return a.ib < b.ib;
        });

    gpu.mega_vb = mega_vb;
    gpu.mega_ib = mega_ib;

    // Build compact static shadow-caster spatial grid (32x32 XZ) + GPU indirect cull metadata.
    {
        auto& sg = gpu.shadow_grid;
        std::vector<gpu_shadow_batch_meta> gpu_meta;
        float min_x = 1e30f, max_x = -1e30f;
        float min_z = 1e30f, max_z = -1e30f;
        sg.entries.reserve(gpu.batches.size());
        gpu_meta.reserve(gpu.batches.size());
        for (u32 bi = 0; bi < static_cast<u32>(gpu.batches.size()); ++bi)
        {
            auto const& b = gpu.batches[bi];
            if (b.decal_bias_mode != 0)
                continue;
            if (b.pass != scene_material_pass::opaque
                && b.pass != scene_material_pass::alpha_test
                && b.pass != scene_material_pass::sun_shadow_only)
                continue;
            if (b.vb == RHI_INVALID_HANDLE || b.ib == RHI_INVALID_HANDLE || b.index_count == 0)
                continue;

            static_shadow_entry e;
            e.batch_index = bi;
            bool const valid_aabb = (b.bbox_min[0] <= b.bbox_max[0]
                && b.bbox_min[1] <= b.bbox_max[1]
                && b.bbox_min[2] <= b.bbox_max[2]);
            if (valid_aabb)
            {
                std::memcpy(e.bbox_min, b.bbox_min, sizeof(e.bbox_min));
                std::memcpy(e.bbox_max, b.bbox_max, sizeof(e.bbox_max));
                e.max_extent = std::max({
                    b.bbox_max[0] - b.bbox_min[0],
                    b.bbox_max[1] - b.bbox_min[1],
                    b.bbox_max[2] - b.bbox_min[2]});
                e.flags |= 1u;
                min_x = std::min(min_x, b.bbox_min[0]);
                max_x = std::max(max_x, b.bbox_max[0]);
                min_z = std::min(min_z, b.bbox_min[2]);
                max_z = std::max(max_z, b.bbox_max[2]);
            }
            if (b.pass == scene_material_pass::alpha_test)
                e.flags |= 2u;
            if (b.pass == scene_material_pass::sun_shadow_only)
                e.flags |= 4u;
            if (b.has_world)
                e.flags |= 8u;
            if ((e.flags & (2u | 8u)) == 0u
                && mega_vb != RHI_INVALID_HANDLE && mega_ib != RHI_INVALID_HANDLE
                && b.vb == mega_vb && b.ib == mega_ib)
            {
                gpu_shadow_batch_meta gm;
                std::memcpy(gm.bbox_min, e.bbox_min, sizeof(gm.bbox_min));
                std::memcpy(gm.bbox_max, e.bbox_max, sizeof(gm.bbox_max));
                gm.index_count = b.index_count;
                gm.first_index = b.index_offset;
                gm.vertex_offset = static_cast<int32_t>(b.vertex_offset);
                gm.max_extent = e.max_extent;
                gm.flags = e.flags;
                gpu_meta.push_back(gm);
                e.flags |= 16u;
            }
            sg.entries.push_back(e);
        }

        if (!gpu_meta.empty())
        {
            gpu.gpu_shadow_meta_buf = m_backend->create_buffer(
                rhi::buffer_type::structured,
                gpu_meta.size() * sizeof(gpu_shadow_batch_meta),
                gpu_meta.data());
            if (gpu.gpu_shadow_meta_buf != RHI_INVALID_HANDLE)
                gpu.gpu_shadow_meta_count = static_cast<u32>(gpu_meta.size());
        }

        if (!sg.entries.empty() && min_x < max_x && min_z < max_z)
        {
            constexpr u32 D = shadow_spatial_grid::k_dim;
            float const span_x = std::max(max_x - min_x, 1.0f);
            float const span_z = std::max(max_z - min_z, 1.0f);
            sg.min_x = min_x;
            sg.min_z = min_z;
            sg.inv_cell_x = static_cast<float>(D) / span_x;
            sg.inv_cell_z = static_cast<float>(D) / span_z;
            for (u32 ei = 0; ei < static_cast<u32>(sg.entries.size()); ++ei)
            {
                auto const& e = sg.entries[ei];
                if ((e.flags & 1u) == 0u)
                {
                    sg.unbounded.push_back(ei);
                    continue;
                }
                int const x0 = std::clamp(static_cast<int>((e.bbox_min[0] - sg.min_x) * sg.inv_cell_x), 0, static_cast<int>(D - 1));
                int const x1 = std::clamp(static_cast<int>((e.bbox_max[0] - sg.min_x) * sg.inv_cell_x), 0, static_cast<int>(D - 1));
                int const z0 = std::clamp(static_cast<int>((e.bbox_min[2] - sg.min_z) * sg.inv_cell_z), 0, static_cast<int>(D - 1));
                int const z1 = std::clamp(static_cast<int>((e.bbox_max[2] - sg.min_z) * sg.inv_cell_z), 0, static_cast<int>(D - 1));
                for (int gz = z0; gz <= z1; ++gz)
                {
                    for (int gx = x0; gx <= x1; ++gx)
                        sg.cells[static_cast<size_t>(gz) * D + static_cast<size_t>(gx)].push_back(ei);
                }
            }
            sg.source_batch_count = gpu.batches.size();
            sg.built = true;
        }
    }

    return gpu;
}

void vk_scene_renderer::destroy_level(gpu_level_scene& level) noexcept
{
    m_local_shadow_cache.clear();
    m_local_shadow_cached_level = nullptr;
    if (!m_backend)
        return;
    for (auto b : level.vertex_buffers)
    {
        if (b != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(b);
    }
    for (auto b : level.index_buffers)
    {
        if (b != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(b);
    }
    if (level.gpu_shadow_meta_buf != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(level.gpu_shadow_meta_buf);
    level.vertex_buffers.clear();
    level.index_buffers.clear();
    level.batches.clear();
    level.shadow_grid = {};
    level.mega_vb = RHI_INVALID_HANDLE;
    level.mega_ib = RHI_INVALID_HANDLE;
    level.gpu_shadow_meta_buf = RHI_INVALID_HANDLE;
    level.gpu_shadow_meta_count = 0;
}

gpu_ogf_model vk_scene_renderer::upload_ogf(ogf_model const& model, rhi::rhi_texture_handle diffuse_override)
{
    gpu_ogf_model gpu;
    if (!m_initialized)
        return gpu;

    bool all_skipped = true;
    for (auto const& sm : model.meshes)
    {
        bool ds = false;
        if (classify_material(sm.shader, sm.texture, true, false, ds) != scene_material_pass::skip)
        {
            all_skipped = false;
            break;
        }
    }

    gpu.submeshes.reserve(model.meshes.size());
    for (auto const& sm : model.meshes)
    {
        auto const& indices = sm.raw_indices.empty() ? sm.indices : sm.raw_indices;
        if (sm.vertices.empty() || indices.empty())
            continue;
        bool ds = false;
        managed_texture tex;
        bool const known_texture = m_textures->find_cached(sm.texture, tex);
        scene_material_pass pass = classify_material(sm.shader, sm.texture, !known_texture || tex.has_cutout_alpha, false, ds);
        if (pass == scene_material_pass::skip)
        {
            if (all_skipped)
                pass = scene_material_pass::opaque;
            else
                continue;
        }

        gpu_ogf_submesh gs;
        gs.pass = pass;
        // Lamp shafts already include the reverse triangles in the OGF.
        auto const shader = norm_lower(sm.shader);
        gs.is_pda_screen = (shader.find("pda_overlay") != std::string::npos || shader.find("pda_screen") != std::string::npos);
        gs.light_plane = pass == scene_material_pass::additive && shader == "models/lightplanes";
        bool const window = shader == "models/window";
        gs.window_dirt = window && norm_lower(sm.texture) == "glas/glas_g-01";
        gs.double_sided = ds && !gs.light_plane && !(window && has_paired_window_faces(sm, indices));
        gs.lod = vk_runtime_lod::build_from_ogf_swi(sm);
        gs.vertex_count = static_cast<u32>(sm.vertices.size());
        // R4 models/selflightl writes an opaque base and adds emissive lighting.
        // Resolve its .seq once at upload, even when a same-name DDS was preloaded.
        if (diffuse_override == RHI_INVALID_HANDLE && m_load_sequence && shader == "models/selflightl")
        {
            gs.screen_sequence = m_load_sequence(sm.texture);
            if (gs.screen_sequence)
            {
                gs.pass = scene_material_pass::opaque;
                gs.double_sided = false;
            }
        }
        gs.diffuse.handle = (diffuse_override != RHI_INVALID_HANDLE)
            ? diffuse_override
            : resolve_tex(sm.texture, {}, m_textures->white_texture());
        gs.bump_tex = !sm.texture.empty()
            ? resolve_tex(sm.texture + "_bump", {}, m_flat_bump)
            : m_flat_bump;
        if (m_backend->supports_bindless())
        {
            gs.diffuse.bindless_slot = m_backend->register_bindless_texture(gs.diffuse.handle);
            gs.bump_slot = (gs.bump_tex != RHI_INVALID_HANDLE && gs.bump_tex != m_flat_bump)
                ? m_backend->register_bindless_texture(gs.bump_tex)
                : 0u;
        }
        gs.vb = m_backend->create_buffer(rhi::buffer_type::vertex, sm.vertices.size() * sizeof(scene_vertex), sm.vertices.data());
        gs.ib = m_backend->create_buffer(rhi::buffer_type::index, indices.size() * sizeof(u16), indices.data());
        if (gs.vb == RHI_INVALID_HANDLE || gs.ib == RHI_INVALID_HANDLE)
        {
            m_backend->destroy_buffer(gs.vb);
            m_backend->destroy_buffer(gs.ib);
            continue;
        }
        if (sm.skeletal_vertices.size() == sm.vertices.size())
            gs.skin_source = m_backend->create_buffer(rhi::buffer_type::structured,
                sm.skeletal_vertices.size() * sizeof(ogf_skeletal_vertex), sm.skeletal_vertices.data());
        gpu.submeshes.push_back(std::move(gs));
    }
    return gpu;
}

void vk_scene_renderer::destroy_ogf(gpu_ogf_model& model) noexcept
{
    if (!m_backend)
        return;
    for (auto& sm : model.submeshes)
    {
        if (sm.vb != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(sm.vb);
        if (sm.ib != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(sm.ib);
        if (sm.skin_source != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(sm.skin_source);
    }
    model.submeshes.clear();
}

void vk_scene_renderer::end_skinning_batch()
{
    m_skinning_batch_active = false;
    if (m_initialized)
        m_skinning.flush_skinning_barriers();
}

bool vk_scene_renderer::try_reuse_ogf_skinning(ogf_instance& instance, u32 calc_serial,
    u64 visibility_lo, u64 visibility_hi) noexcept
{
    if (!m_initialized || !instance.model || calc_serial == 0u)
        return false;
    if (instance.skinned_model != instance.model
        || instance.skinning_calc_serial != calc_serial
        || instance.skinning_vis_lo != visibility_lo
        || instance.skinning_vis_hi != visibility_hi)
        return false;

    auto const& submeshes = instance.model->submeshes;
    if (instance.skinned_vertices.size() != submeshes.size()
        || instance.skinned_buffer_indices.size() != submeshes.size())
        return false;

    u64 const prev_serial = instance.skinning_serial;
    if (prev_serial == 0u)
        return false;

    u64 const serial = m_backend->submitted_serial() + 1;
    // Verify every skinned submesh still owns its previous GPU buffer unmodified.
    for (size_t i = 0; i < submeshes.size(); ++i)
    {
        if (submeshes[i].skin_source == RHI_INVALID_HANDLE)
            continue;
        u32 const buf_idx = instance.skinned_buffer_indices[i];
        if (buf_idx >= m_skinning_buffers.size())
            return false;
        auto const& buf = m_skinning_buffers[buf_idx];
        if (buf.handle != instance.skinned_vertices[i] || buf.serial != prev_serial)
            return false;
    }

    // Touch all owned buffers with the current frame serial so Pass 2 never recycles them.
    for (size_t i = 0; i < submeshes.size(); ++i)
    {
        if (submeshes[i].skin_source == RHI_INVALID_HANDLE)
            continue;
        m_skinning_buffers[instance.skinned_buffer_indices[i]].serial = serial;
    }
    instance.skinning_serial = serial;
    return true;
}

void vk_scene_renderer::prepare_ogf_skinning(ogf_instance& instance, std::span<float const> bone_matrices,
    u64 visibility_lo, u64 visibility_hi, u32 calc_serial)
{
    instance.skinned_model = nullptr;
    if (!m_initialized || !instance.model || bone_matrices.empty())
        return;
    if (bone_matrices.size() % 16 != 0)
        throw std::invalid_argument("OGF skinning requires complete 4x4 bone matrices");

    u32 const bone_count = static_cast<u32>(std::min<size_t>(bone_matrices.size() / 16, k_max_ogf_bones));
    u64 const serial = m_backend->submitted_serial() + 1;
    u64 const completed = m_backend->completed_serial();
    auto const& submeshes = instance.model->submeshes;
    instance.skinned_vertices.assign(submeshes.size(), RHI_INVALID_HANDLE);
    instance.skinned_buffer_indices.assign(submeshes.size(), UINT32_MAX);
    bool dispatched_any = false;
    for (size_t i = 0; i < submeshes.size(); ++i)
    {
        auto const& mesh = submeshes[i];
        if (mesh.skin_source == RHI_INVALID_HANDLE)
            continue;

        size_t const pool_size = m_skinning_buffers.size();
        size_t found_idx = pool_size;
        if (pool_size > 0)
        {
            if (m_skinning_alloc_cursor >= pool_size)
                m_skinning_alloc_cursor = 0;
            for (size_t step = 0; step < pool_size; ++step)
            {
                size_t const idx = (m_skinning_alloc_cursor + step) % pool_size;
                auto const& buffer = m_skinning_buffers[idx];
                if (buffer.serial <= completed && buffer.capacity >= mesh.vertex_count)
                {
                    found_idx = idx;
                    m_skinning_alloc_cursor = (idx + 1u) % pool_size;
                    break;
                }
            }
        }
        if (found_idx == pool_size)
        {
            m_skinning_buffers.emplace_back();
            auto& created = m_skinning_buffers.back();
            created.handle = m_backend->create_buffer(rhi::buffer_type::structured,
                size_t(mesh.vertex_count) * sizeof(vk_advanced_vertex), nullptr);
            if (created.handle == RHI_INVALID_HANDLE)
            {
                m_skinning_buffers.pop_back();
                continue;
            }
            created.capacity = mesh.vertex_count;
            found_idx = m_skinning_buffers.size() - 1u;
        }
        auto& output = m_skinning_buffers[found_idx];
        output.serial = serial;
        m_skinning.dispatch_skinning(mesh.skin_source, output.handle, mesh.vertex_count,
            bone_matrices.data(), bone_count, visibility_lo, visibility_hi, false, dispatched_any);
        dispatched_any = true;
        instance.skinned_vertices[i] = output.handle;
        instance.skinned_buffer_indices[i] = static_cast<u32>(found_idx);
    }
    if (!m_skinning_batch_active)
        m_skinning.flush_skinning_barriers();
    instance.skinning_serial = serial;
    instance.skinning_calc_serial = calc_serial;
    instance.skinning_vis_lo = visibility_lo;
    instance.skinning_vis_hi = visibility_hi;
    instance.skinned_model = instance.model;
}

vk_scene_renderer::ogf_draw vk_scene_renderer::select_ogf_draw(ogf_instance const& instance, size_t mesh_index,
    float const* view, float const* projection, bool allow_cull)
{
    auto const& mesh = instance.model->submeshes[mesh_index];
    if (mesh.lod.levels.empty())
        return {mesh.vb, 0, 0, false};
    auto const& first = mesh.lod.levels.front();
    ogf_draw draw{mesh.vb, first.index_offset, first.index_count, false};
    bool const is_skinned = (instance.skinned_model == instance.model
        && instance.skinning_serial == m_backend->submitted_serial() + 1
        && mesh_index < instance.skinned_vertices.size()
        && instance.skinned_vertices[mesh_index] != RHI_INVALID_HANDLE);
    if (allow_cull && (mesh.lod.levels.size() > 1 || (!is_skinned && m_opt_dynamic > 0)))
    {
        if (instance.lod_model != instance.model || instance.previous_lods.size() != instance.model->submeshes.size())
        {
            instance.previous_lods.assign(instance.model->submeshes.size(), UINT32_MAX);
            instance.lod_model = instance.model;
        }
        auto& previous_lod = instance.previous_lods[mesh_index];
        auto const lod = m_lod.select_lod(mesh.lod, instance.world, view, projection, previous_lod);
        if (!is_skinned)
        {
            if (!lod.frustum_visible || lod.distance_culled)
                return {mesh.vb, 0, 0, false};
            if (m_opt_dynamic > 0 && lod.effective_coverage < 0.002f * static_cast<float>(1 + m_opt_dynamic))
                return {mesh.vb, 0, 0, false};
        }
        if (lod.frustum_visible && !lod.distance_culled)
        {
            previous_lod = lod.lod_index;
            draw.index_offset = lod.index_offset;
            draw.index_count = lod.index_count;
        }
    }
    if (is_skinned)
    {
        draw.vb = instance.skinned_vertices[mesh_index];
        draw.skinned = true;
    }
    return draw;
}

void vk_scene_renderer::render_direct(
    scene_camera const& camera,
    scene_lighting const& lighting,
    managed_texture const& sky0,
    managed_texture const& sky1,
    gpu_level_scene const* level,
    std::vector<ogf_instance> const& instances)
{
    if (!m_initialized)
        return;

    bool const shadow_on = use_scene_shadows(lighting);
    bool const use_clusters = (m_cluster_serial == m_backend->submitted_serial() + 1u
        && m_cluster_params[0] > 0.0f && !lighting.dynamic_lights.empty());
    frame_constants fc = {};
    set_look_at_lh_vk(fc.view, camera.position, camera.target, camera.up);
    apply_camera_projection(camera, fc.projection);
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));
    m_backend->bind_constant_buffer(0, m_frame_cb);

    m_backend->set_topology(rhi::topology::triangle_list);
    m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    m_backend->set_stencil_state(false);

    float id_world[16] = {};
    set_identity(id_world);
    float const white_tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    m_backend->bind_sampler(0, m_textures->scene_repeat_sampler());
    m_backend->bind_texture(7, m_cluster_tex[m_cluster_slot]);
    if (shadow_on)
    {
        m_backend->bind_sampler(1, lighting.shadow_atlas_sampler);
        m_backend->bind_texture(5, lighting.shadow_atlas_tex);
    }

    auto draw_level_pass = [&](scene_material_pass pass_filter, bool depth_write, bool blend_enable,
                               rhi::blend src_blend, rhi::blend dst_blend, float alpha_cutoff)
    {
        if (!level || level->batches.empty())
            return;
        m_backend->set_depth_stencil_state(true, depth_write, rhi::comparison_func::less_equal);
        m_backend->set_blend_state(blend_enable, src_blend, dst_blend, rhi::blend_op::add);
        m_backend->set_vertex_layout(m_scene_layout);
        m_backend->bind_shader(rhi::shader_stage::vertex, m_static_vs);
        int last_mode = -1;
        bool last_world = false;
        bool last_camouflage_net = false;
        bool last_terrain = false;
        bool last_tess = false;
        bool last_depth_bias = false;
        u8 last_decal_mode = 255;
        bool const allow_tess = lighting.enable_tessellation
            && pass_filter == scene_material_pass::opaque
            && m_static_pn_hs != RHI_INVALID_HANDLE
            && m_static_pn_ds != RHI_INVALID_HANDLE;
        bool const use_a2c = (pass_filter == scene_material_pass::alpha_test) && (m_backend->current_pass_samples() > 1u);
        float const foliage_bias_comp = std::max(0.0f, -m_textures->scene_lod_bias());
        if (use_a2c)
            m_backend->set_alpha_to_coverage(true);
        rhi::cull_mode last_cull = rhi::cull_mode::front; // force initial set
        for (auto const& b : level->batches)
        {
            if (b.pass != pass_filter)
                continue;
            bool const terrain = b.terrain_mask != RHI_INVALID_HANDLE;
            bool const use_depth_bias = !terrain && b.decal_bias_mode != 0;
            if (use_depth_bias != last_depth_bias)
            {
                m_backend->set_depth_bias(
                    use_depth_bias ? k_static_decal_depth_bias_constant : 0.0f,
                    use_depth_bias ? k_static_decal_depth_bias_slope : 0.0f);
                last_depth_bias = use_depth_bias;
            }
            if (terrain != last_terrain)
            {
                m_backend->set_vertex_layout(terrain ? m_terrain_layout : m_scene_layout);
                m_backend->bind_shader(rhi::shader_stage::vertex, terrain ? m_terrain_vs : m_static_vs);
                last_terrain = terrain;
            }
            bool const use_tess = allow_tess && !terrain && !use_depth_bias && !b.double_sided && b.tessellation_method != 0;
            if (use_tess != last_tess)
            {
                m_backend->bind_shader(rhi::shader_stage::hull, use_tess ? m_static_pn_hs : RHI_INVALID_HANDLE);
                m_backend->bind_shader(rhi::shader_stage::domain, use_tess ? m_static_pn_ds : RHI_INVALID_HANDLE);
                m_backend->set_topology(use_tess ? rhi::topology::patch_list_3 : rhi::topology::triangle_list);
                last_tess = use_tess;
            }
            m_backend->bind_sampler(0, terrain ? m_textures->terrain_sampler() : m_textures->scene_repeat_sampler());
            rhi::rhi_shader_handle const direct_static_ps = (pass_filter == scene_material_pass::alpha_test)
                ? (shadow_on ? m_static_aref_shadow_ps : m_static_aref_ps)
                : (shadow_on ? m_static_shadow_ps : m_static_ps);
            m_backend->bind_shader(rhi::shader_stage::pixel, terrain
                ? (shadow_on ? m_terrain_shadow_ps : m_terrain_ps)
                : direct_static_ps);
            rhi::cull_mode const target_cull = (b.double_sided
                || (pass_filter == scene_material_pass::alpha_test && !b.has_lightmap))
                ? rhi::cull_mode::none
                : rhi::cull_mode::back;
            if (target_cull != last_cull)
            {
                m_backend->set_rasterizer_state(rhi::fill_mode::solid, target_cull);
                last_cull = target_cull;
            }
            float const mode = (b.pass == scene_material_pass::additive) ? 2.0f : (b.has_lightmap ? 0.0f : 1.0f);
            int const imode = static_cast<int>(mode);
            u8 const decal_mode = terrain ? 0u : b.decal_bias_mode;
            if (terrain || b.has_world || last_world || imode != last_mode || decal_mode != last_decal_mode
                || b.is_camouflage_net != last_camouflage_net)
            {
                auto sc = make_scene_constants(
                    b.has_world ? b.world : id_world,
                    white_tint,
                    lighting,
                    camera.position,
                    alpha_cutoff,
                    mode,
                    b.has_world,
                    b.has_world ? b.tree_scale : nullptr,
                    b.has_world ? b.tree_bias : nullptr,
                    sky0.bindless_slot,
                    sky1.bindless_slot,
                    m_backend->supports_bindless(),
                    decal_mode);
                sc.bindless_indices[0] = terrain
                    ? b.terrain_detail_scale
                    : ((pass_filter == scene_material_pass::alpha_test && b.has_world) ? foliage_bias_comp : 0.0f);
                sc.r4_params[3] = (!terrain && use_a2c) ? 1.0f : 0.0f;
                sc.forward_params[3] = b.is_camouflage_net ? k_camouflage_net_sky_transmission : 0.0f;
                sc.light_color[3] = lighting.taa_history_mask && !blend_enable ? 1.0f : 0.0f;
                if (use_clusters)
                {
                    std::copy_n(m_cluster_params, 4, sc.cluster_params);
                    std::copy_n(m_cluster_depth, 4, sc.cluster_depth);
                }
                m_backend->update_buffer(m_object_cb, &sc, sizeof(sc));
                m_backend->bind_constant_buffer(1, m_object_cb);
                last_world = b.has_world;
                last_camouflage_net = b.is_camouflage_net;
                last_mode = imode;
                last_decal_mode = decal_mode;
            }
            if (!terrain && m_backend->supports_bindless())
            {
                u32 const slots[4] = {b.diffuse_slot, b.lmap1_slot, b.lmap2_slot, b.bump_slot};
                m_backend->push_fragment_constants(slots);
            }
            else
            {
                m_backend->bind_texture(0, b.diffuse_tex);
                m_backend->bind_texture(1, b.lmap1_tex);
                m_backend->bind_texture(2, b.lmap2_tex);
                m_backend->bind_texture(3, terrain ? b.terrain_details.color :
                    (b.bump_tex != RHI_INVALID_HANDLE ? b.bump_tex : m_flat_bump));
                if (terrain)
                {
                    m_backend->bind_texture(4, b.terrain_mask);
                    m_backend->bind_texture(6, b.terrain_details.bump);
                }
            }
            m_backend->bind_vertex_buffer(b.vb, 0);
            m_backend->bind_index_buffer(b.ib, 0, rhi::index_format::uint16);
            m_backend->draw_indexed(b.index_count, b.index_offset, b.vertex_offset);
        }
        if (last_depth_bias)
            m_backend->set_depth_bias(0.0f, 0.0f);
        if (use_a2c)
            m_backend->set_alpha_to_coverage(false);
        if (last_tess)
        {
            m_backend->bind_shader(rhi::shader_stage::hull, RHI_INVALID_HANDLE);
            m_backend->bind_shader(rhi::shader_stage::domain, RHI_INVALID_HANDLE);
            m_backend->set_topology(rhi::topology::triangle_list);
        }
    };

    // 2. Opaque & alpha-test level geometry, then opaque/alpha-test OGF models
    float const aref = (lighting.exposure > 0.0f) ? (200.0f / 255.0f) : 0.45f;
    draw_level_pass(scene_material_pass::opaque, true, false, rhi::blend::one, rhi::blend::zero, 0.0f);
    draw_level_pass(scene_material_pass::alpha_test, true, false, rhi::blend::one, rhi::blend::zero, aref);
    m_backend->bind_sampler(0, m_textures->scene_repeat_sampler());
    draw_ogf_instances(fc.view, fc.projection, lighting, instances, false, sky0.bindless_slot, sky1.bindless_slot, true, use_clusters);

    // 2b. Late-pass Early-Z Skybox + Clouds (depth_enable=true, depth_write=false, depth=1.0)
    {
        float sky_world[16] = {};
        set_sky_world(sky_world, camera.position, lighting.sky_rotation);
        bool const use_blend = m_backend->supports_bindless() && sky1.handle != RHI_INVALID_HANDLE && sky1.bindless_slot > 0;
        auto sky_oc = make_sky_constants(sky_world, lighting, sky0.bindless_slot, sky1.bindless_slot, use_blend);
        m_backend->update_buffer(m_sky_cb, &sky_oc, sizeof(sky_oc));
        m_backend->bind_constant_buffer(1, m_sky_cb);

        rhi::rhi_texture_handle cube0 = (sky0.handle != RHI_INVALID_HANDLE) ? sky0.handle : m_textures->neutral_cubemap();
        m_backend->bind_sampler(0, m_textures->linear_clamp_sampler());
        m_backend->bind_texture(0, cube0);
        m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
        m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
        m_backend->set_depth_stencil_state(true, false, rhi::comparison_func::less_equal);
        m_backend->bind_shader(rhi::shader_stage::vertex, m_sky_vs);
        m_backend->bind_shader(rhi::shader_stage::pixel, m_sky_ps);
        m_backend->set_vertex_layout(m_sky_layout);
        m_backend->bind_vertex_buffer(m_cube_vb, 0);
        m_backend->bind_index_buffer(m_cube_ib, 0, rhi::index_format::uint16);
        m_backend->draw_indexed(60, 0, 0);
    }

    if (lighting.clouds_vb != RHI_INVALID_HANDLE && lighting.clouds_ib != RHI_INVALID_HANDLE
        && lighting.clouds_index_count > 0 && lighting.clouds_color[3] > 0.001f)
    {
        float clouds_world[16] = {};
        set_sky_world(clouds_world, camera.position, lighting.sky_rotation, 10.0f, 0.4f, 10.0f);
        auto clouds_oc = make_clouds_constants(clouds_world, lighting);
        m_backend->update_buffer(m_clouds_cb, &clouds_oc, sizeof(clouds_oc));
        m_backend->bind_constant_buffer(1, m_clouds_cb);
        m_backend->bind_sampler(0, m_textures->linear_repeat_sampler());
        m_backend->bind_texture(0, lighting.clouds0_tex != RHI_INVALID_HANDLE ? lighting.clouds0_tex : m_textures->white_texture());
        m_backend->bind_texture(1, lighting.clouds1_tex != RHI_INVALID_HANDLE ? lighting.clouds1_tex : m_textures->white_texture());
        m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add);
        m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
        m_backend->set_depth_stencil_state(true, false, rhi::comparison_func::less_equal);
        m_backend->bind_shader(rhi::shader_stage::vertex, m_clouds_vs);
        m_backend->bind_shader(rhi::shader_stage::pixel, m_clouds_ps);
        m_backend->set_vertex_layout(m_clouds_layout);
        m_backend->bind_vertex_buffer(lighting.clouds_vb, 0);
        m_backend->bind_index_buffer(lighting.clouds_ib, 0, rhi::index_format::uint16);
        m_backend->draw_indexed(lighting.clouds_index_count, 0, 0);
        m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    }

    m_backend->bind_sampler(0, m_textures->scene_repeat_sampler());
    m_backend->bind_texture(7, m_cluster_tex[m_cluster_slot]);
    if (shadow_on)
    {
        m_backend->bind_sampler(1, lighting.shadow_atlas_sampler);
        m_backend->bind_texture(5, lighting.shadow_atlas_tex);
    }

    // 3. Transparent & additive level geometry and OGF models (depth-read, no depth-write)
    draw_level_pass(scene_material_pass::transparent, false, true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, 0.0f);
    draw_level_pass(scene_material_pass::additive, false, true, rhi::blend::src_alpha, rhi::blend::one, 0.0f);
    draw_ogf_instances(fc.view, fc.projection, lighting, instances, true, sky0.bindless_slot, sky1.bindless_slot, true, use_clusters);

    m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    m_backend->set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::back);
}

void vk_scene_renderer::draw_ogf_instances(
    float const view[16],
    float const projection[16],
    scene_lighting const& lighting,
    std::vector<ogf_instance> const& instances,
    bool transparent_pass,
    u32 sky0_slot,
    u32 sky1_slot,
    bool allow_cull,
    bool enable_clusters)
{
    if (instances.empty())
        return;

    bool const shadow_on = use_scene_shadows(lighting);
    bool const use_clusters = enable_clusters
        && (m_cluster_serial == m_backend->submitted_serial() + 1u)
        && (m_cluster_params[0] > 0.0f)
        && !lighting.dynamic_lights.empty();
    float cam_pos[3] = {};
    camera_pos_from_view(view, cam_pos);
    rhi::rhi_shader_handle const ogf_opaque_ps = shadow_on ? m_ogf_shadow_ps : m_ogf_ps;
    rhi::rhi_shader_handle const ogf_aref_ps = shadow_on ? m_ogf_aref_shadow_ps : m_ogf_aref_ps;
    rhi::rhi_shader_handle last_ogf_ps = RHI_INVALID_HANDLE;
    m_backend->bind_texture(7, m_cluster_tex[m_cluster_slot]);
    if (shadow_on)
    {
        m_backend->bind_sampler(1, lighting.shadow_atlas_sampler);
        m_backend->bind_texture(5, lighting.shadow_atlas_tex);
    }
    m_backend->set_depth_stencil_state(true, !transparent_pass, rhi::comparison_func::less_equal);

    for (auto const& inst : instances)
    {
        if (!inst.model)
            continue;
        bool has_pass_mesh = false;
        for (auto const& sm : inst.model->submeshes)
        {
            bool const is_trans = (sm.pass == scene_material_pass::transparent || sm.pass == scene_material_pass::additive);
            if (is_trans == transparent_pass)
            {
                has_pass_mesh = true;
                break;
            }
        }
        if (!has_pass_mesh)
            continue;

        for (size_t i = 0; i < inst.model->submeshes.size(); ++i)
        {
            auto const& sm = inst.model->submeshes[i];
            bool const is_trans = (sm.pass == scene_material_pass::transparent || sm.pass == scene_material_pass::additive);
            if (is_trans != transparent_pass)
                continue;
            auto const draw = select_ogf_draw(inst, i, view, projection, allow_cull);
            if (!draw.index_count)
                continue;

            if (sm.is_pda_screen)
            {
                if (lighting.pda_screen_tex == RHI_INVALID_HANDLE
                    || m_pda_ps == RHI_INVALID_HANDLE
                    || lighting.pda_params[0] <= 0.001f)
                    continue;
                VkImageView pda_view = VK_NULL_HANDLE;
                VkImageLayout pda_layout = VK_IMAGE_LAYOUT_UNDEFINED;
                if (!m_backend->get_texture_vk(lighting.pda_screen_tex, pda_view, pda_layout))
                    continue;
                if (m_pda_ps != last_ogf_ps)
                {
                    m_backend->bind_shader(rhi::shader_stage::pixel, m_pda_ps);
                    last_ogf_ps = m_pda_ps;
                }
                auto pda_oc = make_scene_constants(inst.world, inst.tint, lighting, cam_pos,
                    0.0f, 1.0f, false, nullptr, nullptr, sky0_slot, sky1_slot, false);
                std::copy_n(lighting.pda_params, 4, pda_oc.extra_forward);
                m_backend->update_buffer(m_object_cb, &pda_oc, sizeof(pda_oc));
                m_backend->bind_constant_buffer(1, m_object_cb);
                m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::back);
                m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add);
                m_backend->bind_shader(rhi::shader_stage::vertex, draw.skinned ? m_skinned_ogf_vs : m_static_vs);
                m_backend->set_vertex_layout(draw.skinned ? m_skinned_layout : m_scene_layout);
                m_backend->bind_sampler(0, m_textures->linear_clamp_sampler());
                m_backend->bind_texture(0, lighting.pda_screen_tex);
                m_backend->bind_vertex_buffer(draw.vb, 0);
                m_backend->bind_index_buffer(sm.ib, 0, rhi::index_format::uint16);
                m_backend->draw_indexed(draw.index_count, draw.index_offset, 0);
                m_backend->bind_sampler(0, m_textures->scene_repeat_sampler());
                continue;
            }

            rhi::rhi_shader_handle const want_ps = (sm.pass == scene_material_pass::alpha_test) ? ogf_aref_ps : ogf_opaque_ps;
            if (want_ps != last_ogf_ps)
            {
                m_backend->bind_shader(rhi::shader_stage::pixel, want_ps);
                last_ogf_ps = want_ps;
            }

            float const aref = (lighting.exposure > 0.0f) ? (200.0f / 255.0f) : 0.45f;
            float const alpha_cutoff = (sm.pass == scene_material_pass::alpha_test) ? aref : 0.0f;
            auto ogf_oc = make_scene_constants(inst.world, inst.tint, lighting, cam_pos,
                alpha_cutoff, sm.material_mode(), false, nullptr, nullptr,
                sky0_slot, sky1_slot, m_backend->supports_bindless());
            if (inst.hemi_factor >= 0.0f)
                ogf_oc.forward_params[3] = inst.hemi_factor;
            if (inst.sun_factor >= 0.0f)
                ogf_oc.ambient_color[3] = inst.sun_factor;
            if (inst.has_hemi_cube)
            {
                ogf_oc.extra_forward[0] = inst.hemi_cube[0];         // +X
                ogf_oc.extra_forward[1] = inst.hemi_cube[2];         // +Y
                ogf_oc.extra_forward[2] = inst.hemi_cube[4];         // +Z
                ogf_oc.extra_forward[3] = 1.0f;                      // directional hemi_cube enabled
                ogf_oc.reflection_parameters[0] = inst.hemi_cube[1]; // -X
                ogf_oc.reflection_parameters[1] = inst.hemi_cube[3]; // -Y
                ogf_oc.reflection_parameters[2] = inst.hemi_cube[5]; // -Z
            }
            // x is unused by the OGF material shaders.
            ogf_oc.bindless_indices[0] = inst.sky_bounce;
            ogf_oc.light_color[3] = lighting.taa_history_mask && !transparent_pass ? -1.0f : 0.0f;
            if (use_clusters)
            {
                std::copy_n(m_cluster_params, 4, ogf_oc.cluster_params);
                std::copy_n(m_cluster_depth, 4, ogf_oc.cluster_depth);
            }
            m_backend->update_buffer(m_object_cb, &ogf_oc, sizeof(ogf_oc));
            m_backend->bind_constant_buffer(1, m_object_cb);

            m_backend->set_rasterizer_state(rhi::fill_mode::solid, sm.double_sided ? rhi::cull_mode::none : rhi::cull_mode::back);
            if (sm.pass == scene_material_pass::transparent)
                m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add);
            else if (sm.pass == scene_material_pass::additive)
                m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::one, rhi::blend_op::add);
            else
                m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);

            m_backend->bind_shader(rhi::shader_stage::vertex, draw.skinned ? m_skinned_ogf_vs : m_static_vs);
            m_backend->set_vertex_layout(draw.skinned ? m_skinned_layout : m_scene_layout);
            auto const& diffuse = sm.diffuse_at(lighting.continual_time_ms);
            if (m_backend->supports_bindless())
            {
                u32 const slots[4] = {diffuse.bindless_slot, sm.bump_slot, 0u, 0u};
                m_backend->push_fragment_constants(slots);
            }
            else
            {
                m_backend->bind_texture(0, diffuse.handle);
                m_backend->bind_texture(1, sm.bump_tex != RHI_INVALID_HANDLE ? sm.bump_tex : m_flat_bump);
            }
            m_backend->bind_vertex_buffer(draw.vb, 0);
            m_backend->bind_index_buffer(sm.ib, 0, rhi::index_format::uint16);
            m_backend->draw_indexed(draw.index_count, draw.index_offset, 0);
        }
    }
}

void vk_scene_renderer::render_overlay_models(
    float const view[16],
    float const projection[16],
    scene_lighting const& lighting,
    std::vector<ogf_instance> const& instances)
{
    if (!m_initialized || instances.empty())
        return;

    frame_constants fc = {};
    std::memcpy(fc.view, view, sizeof(fc.view));
    std::memcpy(fc.projection, projection, sizeof(fc.projection));
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));
    m_backend->bind_constant_buffer(0, m_frame_cb);

    m_backend->set_topology(rhi::topology::triangle_list);
    m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    m_backend->set_stencil_state(false);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::back);
    m_backend->set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    m_backend->bind_sampler(0, m_textures->scene_repeat_sampler());

    draw_ogf_instances(fc.view, fc.projection, lighting, instances, false, 0, 0, false);
    draw_ogf_instances(fc.view, fc.projection, lighting, instances, true, 0, 0, false);

    m_backend->set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    m_backend->set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::back);
}

void vk_scene_renderer::update_light_clusters(
    scene_camera const& camera,
    scene_lighting const& lighting,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || !m_backend)
        return;

    m_cluster_serial = m_backend->submitted_serial() + 1u;
    m_cluster_slot = m_backend->current_frame_index() % 2u;
    std::memset(m_cluster_params, 0, sizeof(m_cluster_params));
    std::memset(m_cluster_depth, 0, sizeof(m_cluster_depth));

    u32 const lcount = static_cast<u32>(std::min<size_t>(lighting.dynamic_lights.size(), k_max_scene_lights));
    if (lcount == 0u || viewport_w == 0u || viewport_h == 0u)
        return;

    float view[16] = {};
    float proj[16] = {};
    float const zn = std::max(camera.near_plane, 1e-3f);
    float const zf = std::max(camera.far_plane, zn + 1.0f);
    float const log_zn = std::max(zn, 0.05f);
    float const log_zf = std::max(zf, log_zn + 1.0f);
    set_look_at_lh_vk(view, camera.position, camera.target, camera.up);
    set_perspective_lh_vk(proj, camera.fov_y_rad, camera.aspect, zn, zf);

    float const z_ratio = log_zf / log_zn;
    float const z_ratio_step = std::pow(z_ratio, 1.0f / static_cast<float>(k_light_cluster_z));
    float const log2_ratio = std::max(std::log2(z_ratio), 1e-4f);

    struct light_cluster_cull_cb
    {
        float frustum_params[4] = {};
        u32 counts[4] = {};
        float light_view_pos_range[32][4] = {};
        float light_view_dir_cone[32][4] = {};
        float light_type_pad[32][4] = {};
    } cb;
    static_assert(sizeof(light_cluster_cull_cb) == 1568);

    cb.frustum_params[0] = (std::abs(proj[0]) > 1e-6f) ? (1.0f / proj[0]) : 1.0f;
    cb.frustum_params[1] = (std::abs(proj[5]) > 1e-6f) ? (1.0f / proj[5]) : -1.0f;
    cb.frustum_params[2] = log_zn;
    cb.frustum_params[3] = z_ratio_step;
    cb.counts[0] = lcount;
    cb.counts[1] = k_light_cluster_x;
    cb.counts[2] = k_light_cluster_y;
    cb.counts[3] = k_light_cluster_z;

    for (u32 i = 0; i < lcount; ++i)
    {
        auto const& dl = lighting.dynamic_lights[i];
        float const px = dl.position[0], py = dl.position[1], pz = dl.position[2];
        cb.light_view_pos_range[i][0] = view[0] * px + view[1] * py + view[2] * pz + view[3];
        cb.light_view_pos_range[i][1] = view[4] * px + view[5] * py + view[6] * pz + view[7];
        cb.light_view_pos_range[i][2] = view[8] * px + view[9] * py + view[10] * pz + view[11];
        cb.light_view_pos_range[i][3] = dl.range;

        float dir[3] = {dl.direction[0], dl.direction[1], dl.direction[2]};
        normalize3(dir);
        float vdir[3] = {
            view[0] * dir[0] + view[1] * dir[1] + view[2] * dir[2],
            view[4] * dir[0] + view[5] * dir[1] + view[6] * dir[2],
            view[8] * dir[0] + view[9] * dir[1] + view[10] * dir[2]
        };
        normalize3(vdir);
        cb.light_view_dir_cone[i][0] = vdir[0];
        cb.light_view_dir_cone[i][1] = vdir[1];
        cb.light_view_dir_cone[i][2] = vdir[2];
        cb.light_view_dir_cone[i][3] = std::cos(local_light_fov(dl) * 0.5f);
        cb.light_type_pad[i][0] = static_cast<float>(dl.type);
    }

    m_backend->update_buffer(m_cluster_cb, &cb, sizeof(cb));
    rhi::rhi_buffer_handle const bufs[2] = {m_cluster_dummy_buf, m_cluster_buf[m_cluster_slot]};
    m_backend->dispatch_compute_buffers(
        m_light_cluster_cull_cs,
        bufs,
        2u,
        m_cluster_cb,
        (k_light_cluster_x + 7u) / 8u,
        (k_light_cluster_y + 7u) / 8u,
        k_light_cluster_z);
    m_backend->copy_buffer_to_texture(m_cluster_buf[m_cluster_slot], m_cluster_tex[m_cluster_slot]);

    m_cluster_params[0] = static_cast<float>(k_light_cluster_x) / static_cast<float>(viewport_w);
    m_cluster_params[1] = static_cast<float>(k_light_cluster_y) / static_cast<float>(viewport_h);
    m_cluster_params[2] = static_cast<float>(k_light_cluster_z) / log2_ratio;
    m_cluster_params[3] = -std::log2(log_zn) * m_cluster_params[2];

    m_cluster_depth[0] = zn * zf;
    m_cluster_depth[1] = zf;
    m_cluster_depth[2] = zf - zn;
    m_cluster_depth[3] = log_zn;
}

gpu_shadow_indirect_args vk_scene_renderer::dispatch_gpu_shadow_cull(
    gpu_level_scene const& level,
    float const light_view[16],
    float light_half_extent,
    float light_z_far,
    u32 cascade_slot,
    bool include_sun_occluders)
{
    gpu_shadow_indirect_args out;
    if (!m_initialized || !m_backend || !m_backend->supports_draw_indirect_count()
        || level.gpu_shadow_meta_buf == RHI_INVALID_HANDLE || level.gpu_shadow_meta_count == 0u
        || level.mega_vb == RHI_INVALID_HANDLE || level.mega_ib == RHI_INVALID_HANDLE
        || !light_view || light_half_extent <= 0.0f)
        return out;

    u32 const fslot = m_backend->current_frame_index() % 2u;
    u32 const cslot = cascade_slot % 2u;
    u32 const need_cap = std::max(level.gpu_shadow_meta_count, 4096u);
    if (m_sun_indirect_buf[fslot][cslot] == RHI_INVALID_HANDLE || m_sun_indirect_capacity[fslot][cslot] < need_cap)
    {
        if (m_sun_indirect_buf[fslot][cslot] != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_sun_indirect_buf[fslot][cslot]);
        if (m_sun_count_buf[fslot][cslot] != RHI_INVALID_HANDLE)
            m_backend->destroy_buffer(m_sun_count_buf[fslot][cslot]);
        m_sun_indirect_buf[fslot][cslot] = m_backend->create_buffer(
            rhi::buffer_type::structured, size_t(need_cap) * 20u, nullptr);
        m_sun_count_buf[fslot][cslot] = m_backend->create_buffer(
            rhi::buffer_type::structured, 16u, nullptr);
        m_sun_indirect_capacity[fslot][cslot] =
            (m_sun_indirect_buf[fslot][cslot] != RHI_INVALID_HANDLE && m_sun_count_buf[fslot][cslot] != RHI_INVALID_HANDLE)
            ? need_cap
            : 0u;
    }

    rhi::rhi_buffer_handle const ind = m_sun_indirect_buf[fslot][cslot];
    rhi::rhi_buffer_handle const cnt = m_sun_count_buf[fslot][cslot];
    if (ind == RHI_INVALID_HANDLE || cnt == RHI_INVALID_HANDLE || m_sun_indirect_capacity[fslot][cslot] < level.gpu_shadow_meta_count)
        return out;

    u32 const zero_count = 0u;
    m_backend->update_buffer_inline(cnt, 0u, &zero_count, sizeof(zero_count));

    struct shadow_cull_cb
    {
        float lv_row0[4] = {};
        float lv_row1[4] = {};
        float lv_row2[4] = {};
        float abs_lv0[4] = {};
        float abs_lv1[4] = {};
        float abs_lv2[4] = {};
        float cull_params[4] = {};
        u32 counts[4] = {};
    } cb;
    static_assert(sizeof(shadow_cull_cb) == 128);

    std::copy_n(light_view + 0, 4, cb.lv_row0);
    std::copy_n(light_view + 4, 4, cb.lv_row1);
    std::copy_n(light_view + 8, 4, cb.lv_row2);
    for (int k = 0; k < 3; ++k)
    {
        cb.abs_lv0[k] = std::abs(light_view[0 + k]);
        cb.abs_lv1[k] = std::abs(light_view[4 + k]);
        cb.abs_lv2[k] = std::abs(light_view[8 + k]);
    }
    cb.cull_params[0] = light_half_extent;
    cb.cull_params[1] = light_z_far;
    cb.cull_params[2] = m_opt_shadow_geom ? (light_half_extent > 30.0f ? 1.2f : 0.35f) : 0.0f;
    cb.counts[0] = level.gpu_shadow_meta_count;
    cb.counts[1] = include_sun_occluders ? 1u : 0u;

    m_backend->update_buffer(m_shadow_cull_cb, &cb, sizeof(cb));
    rhi::rhi_buffer_handle const bufs[3] = {level.gpu_shadow_meta_buf, ind, cnt};
    m_backend->dispatch_compute_buffers(
        m_shadow_cull_cs,
        bufs,
        3u,
        m_shadow_cull_cb,
        (level.gpu_shadow_meta_count + 63u) / 64u,
        1u,
        1u);
    rhi::rhi_buffer_handle const barrier_bufs[2] = {ind, cnt};
    m_backend->compute_to_vertex_barriers(barrier_bufs, 2u);

    out.vb = level.mega_vb;
    out.ib = level.mega_ib;
    out.indirect_buf = ind;
    out.count_buf = cnt;
    out.max_draw_count = level.gpu_shadow_meta_count;
    out.vertex_stride = sizeof(scene_vertex);
    out.position_offset = offsetof(scene_vertex, pos);
    return out;
}

void vk_scene_renderer::collect_shadow_casters(
    gpu_level_scene const* level,
    std::vector<ogf_instance> const& instances,
    float const center[3],
    float radius,
    std::vector<vk_shadow_caster_draw>& out_casters,
    bool include_small_aref,
    float const* light_view,
    float light_half_extent,
    float light_z_far,
    bool include_sun_occluders,
    IRenderable const* ignore_object,
    IRenderable const* ignore_object2,
    std::vector<ogf_instance> const* extra_instances,
    bool skip_gpu_static_opaque)
{
    out_casters.clear();
    if (!m_initialized)
        return;

    bool const use_light_frustum = (light_view != nullptr && light_half_extent > 0.0f);
    float abs_lv[9] = {};
    if (use_light_frustum)
    {
        abs_lv[0] = std::abs(light_view[0]); abs_lv[1] = std::abs(light_view[1]); abs_lv[2] = std::abs(light_view[2]);
        abs_lv[3] = std::abs(light_view[4]); abs_lv[4] = std::abs(light_view[5]); abs_lv[5] = std::abs(light_view[6]);
        abs_lv[6] = std::abs(light_view[8]); abs_lv[7] = std::abs(light_view[9]); abs_lv[8] = std::abs(light_view[10]);
    }
    auto sphere_in_light_frustum = [&](float cx, float cy, float cz, float r) noexcept -> bool
    {
        float const lx = light_view[0] * cx + light_view[1] * cy + light_view[2] * cz + light_view[3];
        if (std::abs(lx) > light_half_extent + r)
            return false;
        float const ly = light_view[4] * cx + light_view[5] * cy + light_view[6] * cz + light_view[7];
        if (std::abs(ly) > light_half_extent + r)
            return false;
        float const lz = light_view[8] * cx + light_view[9] * cy + light_view[10] * cz + light_view[11];
        return lz >= -r && lz <= light_z_far + r;
    };

    float const r_sq = radius * radius;
    auto aabb_within = [&](float const mn[3], float const mx[3]) noexcept -> bool
    {
        if (use_light_frustum)
        {
            // Exact projected half-extents of the world AABB along the orthonormal light-view axes.
            // Zero sqrt and up to 1.73x tighter than a bounding sphere for flat walls/roofs/terrain.
            float const cx = 0.5f * (mn[0] + mx[0]);
            float const cy = 0.5f * (mn[1] + mx[1]);
            float const cz = 0.5f * (mn[2] + mx[2]);
            float const hx = 0.5f * (mx[0] - mn[0]);
            float const hy = 0.5f * (mx[1] - mn[1]);
            float const hz = 0.5f * (mx[2] - mn[2]);
            float const lx = light_view[0] * cx + light_view[1] * cy + light_view[2] * cz + light_view[3];
            float const rx = abs_lv[0] * hx + abs_lv[1] * hy + abs_lv[2] * hz;
            if (std::abs(lx) > light_half_extent + rx)
                return false;
            float const ly = light_view[4] * cx + light_view[5] * cy + light_view[6] * cz + light_view[7];
            float const ry = abs_lv[3] * hx + abs_lv[4] * hy + abs_lv[5] * hz;
            if (std::abs(ly) > light_half_extent + ry)
                return false;
            float const lz = light_view[8] * cx + light_view[9] * cy + light_view[10] * cz + light_view[11];
            float const rz = abs_lv[6] * hx + abs_lv[7] * hy + abs_lv[8] * hz;
            return lz >= -rz && lz <= light_z_far + rz;
        }
        float d2 = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            if (center[k] < mn[k])
            {
                float const d = mn[k] - center[k];
                d2 += d * d;
            }
            else if (center[k] > mx[k])
            {
                float const d = center[k] - mx[k];
                d2 += d * d;
            }
        }
        return d2 <= r_sq;
    };

    if (level && level->shadow_grid.built && level->shadow_grid.source_batch_count == level->batches.size())
    {
        auto const& sg = level->shadow_grid;
        auto emit_entry = [&](u32 ei)
        {
            auto const& e = sg.entries[ei];
            if (skip_gpu_static_opaque && (e.flags & 16u) != 0u)
                return;
            if ((e.flags & 4u) != 0u && !include_sun_occluders)
                return;
            bool const valid_aabb = (e.flags & 1u) != 0u;
            bool const is_aref = (e.flags & 2u) != 0u;
            if (is_aref && !include_small_aref && valid_aabb && e.max_extent < 4.0f)
                return;
            if (valid_aabb)
            {
                if (m_opt_shadow_geom && e.max_extent < 0.35f)
                    return;
                if (m_opt_shadow_geom && use_light_frustum && light_half_extent > 30.0f && e.max_extent < 1.2f)
                    return;
                if (!aabb_within(e.bbox_min, e.bbox_max))
                    return;
            }
            auto const& b = level->batches[e.batch_index];
            if (!valid_aabb && (e.flags & 8u) != 0u)
            {
                if (use_light_frustum)
                {
                    if (!sphere_in_light_frustum(b.world[3], b.world[7], b.world[11], 16.0f))
                        return;
                }
                else
                {
                    float const dx = b.world[3] - center[0];
                    float const dy = b.world[7] - center[1];
                    float const dz = b.world[11] - center[2];
                    float const max_r = radius + 16.0f;
                    if (dx * dx + dy * dy + dz * dz > max_r * max_r)
                        return;
                }
            }

            vk_shadow_caster_draw d;
            d.vb = b.vb;
            d.ib = b.ib;
            d.first_index = b.index_offset;
            d.index_count = b.index_count;
            d.vertex_offset = static_cast<int32_t>(b.vertex_offset);
            d.vertex_stride = sizeof(scene_vertex);
            d.position_offset = offsetof(scene_vertex, pos);
            d.has_bounds = valid_aabb;
            std::copy_n(e.bbox_min, 3, d.bounds_min);
            std::copy_n(e.bbox_max, 3, d.bounds_max);
            if (is_aref)
            {
                d.uv_offset = offsetof(scene_vertex, uv);
                d.alpha_texture = b.diffuse_tex;
                d.alpha_slot = b.diffuse_slot;
                d.alpha_cutoff = 200.0f / 255.0f;
            }
            if ((e.flags & 8u) != 0u)
                std::memcpy(d.world, b.world, sizeof(d.world));
            else
                d.is_identity_world = true;
            out_casters.push_back(d);
        };

        constexpr u32 D = shadow_spatial_grid::k_dim;
        if (m_shadow_visit_stamps.size() < sg.entries.size())
            m_shadow_visit_stamps.assign(sg.entries.size(), 0u);
        if (++m_shadow_visit_gen == 0u)
        {
            std::fill(m_shadow_visit_stamps.begin(), m_shadow_visit_stamps.end(), 0u);
            m_shadow_visit_gen = 1u;
        }
        u32 const gen = m_shadow_visit_gen;

        float min_wx = 0.0f, max_wx = 0.0f, min_wz = 0.0f, max_wz = 0.0f;
        if (!use_light_frustum)
        {
            min_wx = center[0] - radius;
            max_wx = center[0] + radius;
            min_wz = center[2] - radius;
            max_wz = center[2] + radius;
        }
        else
        {
            // Invert rigid orthonormal light_view ([R | t]) to bound the ortho frustum
            // [-half, +half] x [-half, +half] x [0, light_z_far] tightly in world XZ.
            float const tx = light_view[3], ty = light_view[7], tz = light_view[11];
            float const eye_x = -(light_view[0] * tx + light_view[4] * ty + light_view[8] * tz);
            float const eye_z = -(light_view[2] * tx + light_view[6] * ty + light_view[10] * tz);
            float const half_z = 0.5f * light_z_far;
            float const cw_x = eye_x + light_view[8] * half_z;
            float const cw_z = eye_z + light_view[10] * half_z;
            float const hx_w = std::abs(light_view[0]) * light_half_extent
                             + std::abs(light_view[4]) * light_half_extent
                             + std::abs(light_view[8]) * half_z + 16.0f;
            float const hz_w = std::abs(light_view[2]) * light_half_extent
                             + std::abs(light_view[6]) * light_half_extent
                             + std::abs(light_view[10]) * half_z + 16.0f;
            min_wx = cw_x - hx_w;
            max_wx = cw_x + hx_w;
            min_wz = cw_z - hz_w;
            max_wz = cw_z + hz_w;
        }

        int const x0 = std::clamp(static_cast<int>((min_wx - sg.min_x) * sg.inv_cell_x), 0, static_cast<int>(D - 1));
        int const x1 = std::clamp(static_cast<int>((max_wx - sg.min_x) * sg.inv_cell_x), 0, static_cast<int>(D - 1));
        int const z0 = std::clamp(static_cast<int>((min_wz - sg.min_z) * sg.inv_cell_z), 0, static_cast<int>(D - 1));
        int const z1 = std::clamp(static_cast<int>((max_wz - sg.min_z) * sg.inv_cell_z), 0, static_cast<int>(D - 1));
        for (int gz = z0; gz <= z1; ++gz)
        {
            for (int gx = x0; gx <= x1; ++gx)
            {
                for (u32 ei : sg.cells[static_cast<size_t>(gz) * D + static_cast<size_t>(gx)])
                {
                    if (m_shadow_visit_stamps[ei] == gen)
                        continue;
                    m_shadow_visit_stamps[ei] = gen;
                    emit_entry(ei);
                }
            }
        }
        for (u32 ei : sg.unbounded)
            emit_entry(ei);
    }
    else if (level && !level->batches.empty())
    {
        for (auto const& b : level->batches)
        {
            if (b.decal_bias_mode != 0)
                continue;
            if ((b.pass != scene_material_pass::opaque
                    && b.pass != scene_material_pass::alpha_test
                    && !(include_sun_occluders && b.pass == scene_material_pass::sun_shadow_only))
                || b.index_count == 0)
                continue;

            if (b.pass == scene_material_pass::alpha_test && b.diffuse_tex == RHI_INVALID_HANDLE)
                continue;

            if ((!include_small_aref || m_opt_shadow_geom) && b.pass == scene_material_pass::alpha_test)
            {
                float const ex = b.bbox_max[0] - b.bbox_min[0];
                float const ey = b.bbox_max[1] - b.bbox_min[1];
                float const ez = b.bbox_max[2] - b.bbox_min[2];
                float const min_aref_extent = m_opt_shadow_geom ? 0.9f : 0.6f;
                if (std::max({ex, ey, ez}) < min_aref_extent)
                    continue;
            }

            bool const valid_aabb = (b.bbox_min[0] <= b.bbox_max[0]
                && b.bbox_min[1] <= b.bbox_max[1]
                && b.bbox_min[2] <= b.bbox_max[2]);
            if (valid_aabb)
            {
                if (m_opt_shadow_geom)
                {
                    float const ex = b.bbox_max[0] - b.bbox_min[0];
                    float const ey = b.bbox_max[1] - b.bbox_min[1];
                    float const ez = b.bbox_max[2] - b.bbox_min[2];
                    if (std::max({ex, ey, ez}) < 0.35f)
                        continue;
                }
                if (!aabb_within(b.bbox_min, b.bbox_max))
                    continue;
            }
            else if (b.has_world)
            {
                if (use_light_frustum)
                {
                    if (!sphere_in_light_frustum(b.world[3], b.world[7], b.world[11], 16.0f))
                        continue;
                }
                else
                {
                    float const dx = b.world[3] - center[0];
                    float const dy = b.world[7] - center[1];
                    float const dz = b.world[11] - center[2];
                    float const max_r = radius + 16.0f;
                    if (dx * dx + dy * dy + dz * dz > max_r * max_r)
                        continue;
                }
            }

            vk_shadow_caster_draw d;
            d.vb = b.vb;
            d.ib = b.ib;
            d.first_index = b.index_offset;
            d.index_count = b.index_count;
            d.vertex_offset = static_cast<int32_t>(b.vertex_offset);
            d.vertex_stride = sizeof(scene_vertex);
            d.position_offset = offsetof(scene_vertex, pos);
            d.has_bounds = valid_aabb;
            std::copy_n(b.bbox_min, 3, d.bounds_min);
            std::copy_n(b.bbox_max, 3, d.bounds_max);
            if (b.pass == scene_material_pass::alpha_test)
            {
                d.uv_offset = offsetof(scene_vertex, uv);
                d.alpha_texture = b.diffuse_tex;
                d.alpha_slot = b.diffuse_slot;
                d.alpha_cutoff = 200.0f / 255.0f;
            }
            if (b.has_world)
                std::memcpy(d.world, b.world, sizeof(d.world));
            else
                d.is_identity_world = true;
            out_casters.push_back(d);
        }
    }

    u64 const current_serial = m_backend->submitted_serial() + 1;
    auto append_instances = [&](std::vector<ogf_instance> const& list)
    {
        for (auto const& inst : list)
        {
            if (!inst.model
                || (ignore_object && inst.owner == ignore_object)
                || (ignore_object2 && inst.owner == ignore_object2))
                continue;
            if (use_light_frustum)
            {
                if (!sphere_in_light_frustum(inst.world[3], inst.world[7], inst.world[11], 6.0f))
                    continue;
            }
            else
            {
                float const dx = inst.world[3] - center[0];
                float const dy = inst.world[7] - center[1];
                float const dz = inst.world[11] - center[2];
                float const max_r = radius + 12.0f;
                if (dx * dx + dy * dy + dz * dz > max_r * max_r)
                    continue;
            }

            for (size_t i = 0; i < inst.model->submeshes.size(); ++i)
            {
                auto const& sm = inst.model->submeshes[i];
                if (sm.pass != scene_material_pass::opaque && sm.pass != scene_material_pass::alpha_test)
                    continue;
                if (sm.pass == scene_material_pass::alpha_test && sm.diffuse.handle == RHI_INVALID_HANDLE)
                    continue;
                if (sm.lod.levels.empty())
                    continue;
                size_t const shadow_lod_idx = (m_opt_shadow_geom && sm.lod.levels.size() > 1)
                    ? std::min<size_t>(1, sm.lod.levels.size() - 1)
                    : 0;
                auto const& lod0 = sm.lod.levels[shadow_lod_idx];
                if (!lod0.index_count)
                    continue;

                bool const skinned = (inst.skinned_model == inst.model
                    && inst.skinning_serial == current_serial
                    && i < inst.skinned_vertices.size()
                    && inst.skinned_vertices[i] != RHI_INVALID_HANDLE);

                vk_shadow_caster_draw d;
                d.vb = skinned ? inst.skinned_vertices[i] : sm.vb;
                d.ib = sm.ib;
                d.first_index = lod0.index_offset;
                d.index_count = lod0.index_count;
                d.vertex_offset = 0;
                d.vertex_stride = skinned ? sizeof(vk_advanced_vertex) : sizeof(scene_vertex);
                d.position_offset = skinned ? offsetof(vk_advanced_vertex, pos) : offsetof(scene_vertex, pos);
                d.has_bounds = true;
                for (u32 axis = 0; axis < 3; ++axis)
                {
                    float const position = inst.world[axis * 4 + 3];
                    d.bounds_min[axis] = position - 6.0f;
                    d.bounds_max[axis] = position + 6.0f;
                }
                if (sm.pass == scene_material_pass::alpha_test)
                {
                    d.uv_offset = skinned ? offsetof(vk_advanced_vertex, uv) : offsetof(scene_vertex, uv);
                    d.alpha_texture = sm.diffuse.handle;
                    d.alpha_slot = sm.diffuse.bindless_slot;
                    d.alpha_cutoff = 200.0f / 255.0f;
                }
                std::memcpy(d.world, inst.world, sizeof(d.world));
                out_casters.push_back(d);
            }
        }
    };
    append_instances(instances);
    if (extra_instances && !extra_instances->empty())
        append_instances(*extra_instances);
}

u32 vk_scene_renderer::render_local_shadows(vk_lru_shadow_atlas& atlas, scene_lighting& lighting,
    gpu_level_scene const* level, std::vector<ogf_instance> const& instances, IRenderable const* actor_ignore,
    std::vector<ogf_instance> const* extra_instances)
{
    lighting.local_shadow_mask = 0;
    lighting.local_shadows = {};
    if (!m_initialized)
        return 0;

    constexpr u32 extent = k_scene_shadow_atlas_extent;
    constexpr u32 local_height = extent / 2;
    constexpr u32 small_columns = extent / k_small_local_shadow_tile_size;
    constexpr u32 large_columns = extent / k_large_local_shadow_tile_size;
    constexpr u32 max_large_faces = large_columns * (local_height / k_large_local_shadow_tile_size);
    constexpr float point_faces[k_point_shadow_face_count][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
    };

    // Lights are ranked before this pass. Drop excess shadow requests before
    // assigning indices so neither world nor HUD can shade them without depth.
    // Authored unshadowed fills do not consume a shadow slot.
    u32 shadow_lights_used = 0;
    std::erase_if(lighting.dynamic_lights, [&](scene_dynamic_light const& light)
    {
        if (!light.casts_shadow)
            return false;
        if (light.range <= 0.1f || !std::isfinite(light.range))
            return true;
        return ++shadow_lights_used > k_max_local_shadow_lights;
    });

    u32 const light_count = u32(std::min<size_t>(lighting.dynamic_lights.size(), k_max_scene_lights));
    std::array<u32, k_max_scene_lights> face_counts = {};
    for (u32 i = 0; i < light_count; ++i)
    {
        auto const& light = lighting.dynamic_lights[i];
        if (light.casts_shadow)
            face_counts[i] = light.type == 2 ? 1u : k_point_shadow_face_count;
    }

    // Fit higher-resolution maps in the lower half, keeping space for every other light.
    // Small tiles occupy the full 256-rows above the large block plus any unused right-hand
    // columns on the bottom partial 512-row (2 small rows sharing the remaining width).
    struct small_tile_allocator
    {
        struct segment
        {
            u32 cursor = 0;
            u32 end = 0;
        };
        std::array<segment, 3> segments = {};
        u32 segment_count = 0;

        static small_tile_allocator create(u32 large_rows, u32 prefix_faces) noexcept
        {
            small_tile_allocator alloc;
            u32 const small_height = local_height - large_rows * k_large_local_shadow_tile_size;
            u32 const full_small_rows = small_height / k_small_local_shadow_tile_size;
            if (full_small_rows > 0)
                alloc.segments[alloc.segment_count++] = {0u, full_small_rows * small_columns};

            u32 const rem_large = prefix_faces % large_columns;
            if (large_rows > 0 && rem_large != 0)
            {
                u32 const ratio = k_large_local_shadow_tile_size / k_small_local_shadow_tile_size;
                u32 const first_col = rem_large * ratio;
                u32 const base_small_row = (local_height / k_small_local_shadow_tile_size) - ratio;
                for (u32 r = 0; r < ratio && alloc.segment_count < alloc.segments.size(); ++r)
                {
                    u32 const row_start = (base_small_row + r) * small_columns;
                    alloc.segments[alloc.segment_count++] = {row_start + first_col, row_start + small_columns};
                }
            }
            return alloc;
        }

        bool allocate(u32 faces, u32& out_first_tile) noexcept
        {
            for (u32 s = 0; s < segment_count; ++s)
            {
                if (segments[s].cursor + faces <= segments[s].end)
                {
                    out_first_tile = segments[s].cursor;
                    segments[s].cursor += faces;
                    return true;
                }
            }
            return false;
        }
    };

    float const shadow_qual = std::clamp(lighting.local_shadow_quality, 0.5f, 1.0f);
    u32 const allowed_large_faces = (shadow_qual < 0.70f)
        ? 0u
        : static_cast<u32>(std::round(static_cast<float>(max_large_faces) * shadow_qual));
    u32 best_prefix = 0;
    u32 large_rows = 0;
    u32 best_large_faces = 0;
    if (allowed_large_faces > 0)
    {
        u32 prefix_faces = 0;
        for (u32 i = 0; i < light_count; ++i)
        {
            u32 const faces = face_counts[i];
            if (faces == 0)
                continue;
            if (prefix_faces + faces > allowed_large_faces)
                break;
            prefix_faces += faces;
            u32 const rows = (prefix_faces + large_columns - 1) / large_columns;
            auto test_alloc = small_tile_allocator::create(rows, prefix_faces);
            bool fits = true;
            for (u32 j = i + 1; j < light_count; ++j)
            {
                if (face_counts[j] == 0)
                    continue;
                u32 unused = 0;
                if (!test_alloc.allocate(face_counts[j], unused))
                {
                    fits = false;
                    break;
                }
            }
            if (fits)
            {
                best_prefix = i + 1;
                large_rows = rows;
                best_large_faces = prefix_faces;
            }
        }
    }
    std::array<bool, k_max_scene_lights> large_maps = {};
    for (u32 i = 0; i < best_prefix; ++i)
    {
        if (face_counts[i] != 0)
            large_maps[i] = true;
    }

    rhi::rhi_texture_handle const atlas_tex = atlas.acquire_atlas_extent(extent);
    if (atlas_tex != m_local_shadow_cached_atlas || level != m_local_shadow_cached_level)
    {
        m_local_shadow_cache.clear();
        m_local_shadow_cell_gen.fill(0);
        m_local_shadow_cached_atlas = atlas_tex;
        m_local_shadow_cached_level = level;
    }

    auto cells_match_gen = [&](u32 atlas_y, u32 tile_size, u32 first_tile, u32 faces, u64 expected_gen) noexcept -> bool
    {
        if (expected_gen == 0)
            return false;
        u32 const cols = extent / tile_size;
        u32 const span = tile_size / k_small_local_shadow_tile_size;
        for (u32 face = 0; face < faces; ++face)
        {
            u32 const ti = first_tile + face;
            u32 const tx = (ti % cols) * tile_size;
            u32 const ty = atlas_y + (ti / cols) * tile_size;
            if (ty < local_height || ty + tile_size > extent || tx + tile_size > extent)
                return false;
            u32 const cx0 = tx / k_small_local_shadow_tile_size;
            u32 const cy0 = (ty - local_height) / k_small_local_shadow_tile_size;
            for (u32 dy = 0; dy < span; ++dy)
                for (u32 dx = 0; dx < span; ++dx)
                    if (m_local_shadow_cell_gen[(cy0 + dy) * small_columns + (cx0 + dx)] != expected_gen)
                        return false;
        }
        return true;
    };

    auto stamp_cells_gen = [&](u32 atlas_y, u32 tile_size, u32 first_tile, u32 faces, u64 new_gen) noexcept
    {
        u32 const cols = extent / tile_size;
        u32 const span = tile_size / k_small_local_shadow_tile_size;
        for (u32 face = 0; face < faces; ++face)
        {
            u32 const ti = first_tile + face;
            u32 const tx = (ti % cols) * tile_size;
            u32 const ty = atlas_y + (ti / cols) * tile_size;
            if (ty < local_height || ty + tile_size > extent || tx + tile_size > extent)
                continue;
            u32 const cx0 = tx / k_small_local_shadow_tile_size;
            u32 const cy0 = (ty - local_height) / k_small_local_shadow_tile_size;
            for (u32 dy = 0; dy < span; ++dy)
                for (u32 dx = 0; dx < span; ++dx)
                    m_local_shadow_cell_gen[(cy0 + dy) * small_columns + (cx0 + dx)] = new_gen;
        }
    };

    if (m_local_shadow_cache.size() > 64)
    {
        for (auto it = m_local_shadow_cache.begin(); it != m_local_shadow_cache.end(); )
        {
            u64 const sk = it->first;
            u32 const sy = static_cast<u32>(sk >> 32);
            u32 const ssz = static_cast<u32>((sk >> 16) & 0xffffu);
            u32 const sft = static_cast<u32>(sk & 0xffffu);
            auto const& e = it->second;
            if ((e.has_shadow || e.static_cached) && !cells_match_gen(sy, ssz, sft, e.faces, e.gen))
                it = m_local_shadow_cache.erase(it);
            else
                ++it;
        }
    }

    ++m_local_shadow_frame;
    u32 skinned_refreshes_this_frame = 0;
    u32 dyn_refreshes_this_frame = 0;
    u64 const current_serial = m_backend->submitted_serial() + 1;
    auto hash_dynamic_casters = [&](scene_dynamic_light const& light, bool& out_has_skinned, bool& out_has_dynamic) -> u64
    {
        out_has_skinned = false;
        out_has_dynamic = false;
        u64 h = 0xcbf29ce484222325ull;
        auto mix = [&](u64 v)
        {
            h ^= v;
            h *= 0x100000001b3ull;
        };
        float const max_r = light.range + 2.5f;
        float const max_r2 = max_r * max_r;
        auto scan = [&](std::vector<ogf_instance> const& list)
        {
            for (auto const& inst : list)
            {
                if (!inst.model
                    || (light.shadow_ignore && inst.owner == light.shadow_ignore)
                    || (actor_ignore && inst.owner == actor_ignore))
                    continue;
                float const dx = inst.world[3] - light.position[0];
                float const dy = inst.world[7] - light.position[1];
                float const dz = inst.world[11] - light.position[2];
                if (dx * dx + dy * dy + dz * dz > max_r2)
                    continue;
                out_has_dynamic = true;
                mix(reinterpret_cast<uintptr_t>(inst.model));
                for (int k = 0; k < 16; ++k)
                {
                    if (light.type == 2)
                        mix(std::bit_cast<u32>(inst.world[k]));
                    else
                        mix(static_cast<u32>(std::lrintf(inst.world[k] * 33.0f)));
                }
                if (inst.skinned_model == inst.model && inst.skinning_serial == current_serial)
                {
                    out_has_skinned = true;
                    if (light.type == 2)
                    {
                        mix(inst.skinning_calc_serial ? inst.skinning_calc_serial : current_serial);
                        mix(inst.skinning_vis_lo);
                        mix(inst.skinning_vis_hi);
                    }
                }
            }
        };
        scan(instances);
        if (extra_instances && !extra_instances->empty())
            scan(*extra_instances);
        return h;
    };

    enum class local_refresh_mode : u8
    {
        combined = 0,
        static_then_dynamic = 1,
        dynamic_overlay = 2
    };
    struct pending_local_light
    {
        u32 light_index = 0;
        u32 first_tile = 0;
        u32 tile_size = 0;
        u32 columns = 0;
        u32 atlas_y = 0;
        u32 faces = 0;
        local_refresh_mode mode = local_refresh_mode::combined;
        local_shadow_tile_cache_entry cache_entry;
        u64 slot_key = 0;
    };
    std::vector<pending_local_light> pending_lights;
    pending_lights.reserve(light_count);

    constexpr u32 small_rows = local_height / k_small_local_shadow_tile_size;
    constexpr u32 max_small_slots = small_columns * small_rows;
    constexpr u32 large_rows_total = local_height / k_large_local_shadow_tile_size;
    constexpr u32 max_large_slots = large_columns * large_rows_total;
    std::array<bool, 128> cell_used = {};

    auto region_free = [&](u32 tile_size, u32 first_tile, u32 faces) noexcept -> bool
    {
        u32 const cols = extent / tile_size;
        u32 const max_slots = (tile_size == k_large_local_shadow_tile_size) ? max_large_slots : max_small_slots;
        if (first_tile + faces > max_slots)
            return false;
        u32 const span = tile_size / k_small_local_shadow_tile_size;
        for (u32 face = 0; face < faces; ++face)
        {
            u32 const ti = first_tile + face;
            u32 const tx = (ti % cols) * tile_size;
            u32 const ty = local_height + (ti / cols) * tile_size;
            if (ty < local_height || ty + tile_size > extent || tx + tile_size > extent)
                return false;
            u32 const cx0 = tx / k_small_local_shadow_tile_size;
            u32 const cy0 = (ty - local_height) / k_small_local_shadow_tile_size;
            for (u32 dy = 0; dy < span; ++dy)
            {
                for (u32 dx = 0; dx < span; ++dx)
                {
                    u32 const cell_idx = (cy0 + dy) * small_columns + (cx0 + dx);
                    if (cell_idx >= cell_used.size() || cell_used[cell_idx])
                        return false;
                }
            }
        }
        return true;
    };

    auto mark_region_used = [&](u32 tile_size, u32 first_tile, u32 faces) noexcept
    {
        u32 const cols = extent / tile_size;
        u32 const span = tile_size / k_small_local_shadow_tile_size;
        for (u32 face = 0; face < faces; ++face)
        {
            u32 const ti = first_tile + face;
            u32 const tx = (ti % cols) * tile_size;
            u32 const ty = local_height + (ti / cols) * tile_size;
            u32 const cx0 = tx / k_small_local_shadow_tile_size;
            u32 const cy0 = (ty - local_height) / k_small_local_shadow_tile_size;
            for (u32 dy = 0; dy < span; ++dy)
                for (u32 dx = 0; dx < span; ++dx)
                    cell_used[(cy0 + dy) * small_columns + (cx0 + dx)] = true;
        }
    };

    auto region_max_gen = [&](u32 tile_size, u32 first_tile, u32 faces) noexcept -> u64
    {
        u32 const cols = extent / tile_size;
        u32 const span = tile_size / k_small_local_shadow_tile_size;
        u64 max_g = 0;
        for (u32 face = 0; face < faces; ++face)
        {
            u32 const ti = first_tile + face;
            u32 const tx = (ti % cols) * tile_size;
            u32 const ty = local_height + (ti / cols) * tile_size;
            u32 const cx0 = tx / k_small_local_shadow_tile_size;
            u32 const cy0 = (ty - local_height) / k_small_local_shadow_tile_size;
            for (u32 dy = 0; dy < span; ++dy)
                for (u32 dx = 0; dx < span; ++dx)
                    max_g = std::max(max_g, m_local_shadow_cell_gen[(cy0 + dy) * small_columns + (cx0 + dx)]);
        }
        return max_g;
    };

    auto entry_matches_light = [&](local_shadow_tile_cache_entry const& e, scene_dynamic_light const& light,
                                   float near_plane, u32 faces) noexcept -> bool
    {
        if (e.type != light.type || e.faces != faces || e.shadow_ignore != light.shadow_ignore
            || e.actor_ignore != actor_ignore)
            return false;
        // The shader reconstructs the projection from the current beam. A stale
        // map slides across the receiver even for sub-degree head movements.
        if (light.type == 2)
            return std::equal(e.pos, e.pos + 3, light.position)
                && std::equal(e.dir, e.dir + 3, light.direction)
                && e.range == light.range && e.cone == light.cone_rad && e.near_plane == near_plane;
        bool const same_pos = std::abs(e.pos[0] - light.position[0]) < 1.5e-2f
            && std::abs(e.pos[1] - light.position[1]) < 1.5e-2f
            && std::abs(e.pos[2] - light.position[2]) < 1.5e-2f;
        float const range_tol = std::max(0.05f, e.range * 0.03f);
        return same_pos
            && std::abs(e.range - light.range) <= range_tol
            && std::abs(e.cone - light.cone_rad) < 5e-3f
            && std::abs(e.near_plane - near_plane) < 1e-4f;
    };

    bool const allow_tile_cache = (level != nullptr
        && level->shadow_grid.built
        && level->shadow_grid.source_batch_count == level->batches.size());

    std::array<u32, k_max_scene_lights> assigned_first_tile;
    assigned_first_tile.fill(UINT32_MAX);
    std::array<u32, k_max_scene_lights> assigned_tile_size = {};
    std::array<float, k_max_scene_lights> light_near_planes = {};

    // Pass 1: Retain existing cache-hit slots at stable atlas coordinates (atlas_y = local_height).
    for (u32 i = 0; i < light_count; ++i)
    {
        u32 const faces = face_counts[i];
        if (faces == 0)
            continue;
        auto const& light = lighting.dynamic_lights[i];
        float const near_plane = local_light_near_plane(light);
        light_near_planes[i] = near_plane;
        if (!allow_tile_cache)
            continue;

        u32 const desired_tile_size = large_maps[i] ? k_large_local_shadow_tile_size : k_small_local_shadow_tile_size;
        u32 best_ft = UINT32_MAX;
        bool best_cached = false;
        for (auto const& kv : m_local_shadow_cache)
        {
            u64 const sk = kv.first;
            u32 const e_atlas_y = static_cast<u32>(sk >> 32);
            u32 const e_tile_size = static_cast<u32>((sk >> 16) & 0xffffu);
            u32 const e_first_tile = static_cast<u32>(sk & 0xffffu);
            if (e_atlas_y != local_height || e_tile_size != desired_tile_size)
                continue;
            auto const& e = kv.second;
            if (!entry_matches_light(e, light, near_plane, faces))
                continue;
            bool const cells_intact = (!e.has_shadow && !e.static_cached)
                || cells_match_gen(local_height, desired_tile_size, e_first_tile, faces, e.gen);
            if (!cells_intact || !region_free(desired_tile_size, e_first_tile, faces))
                continue;
            bool const has_cached = e.static_cached || e.has_shadow;
            if (best_ft == UINT32_MAX || (has_cached && !best_cached))
            {
                best_ft = e_first_tile;
                best_cached = has_cached;
                if (best_cached)
                    break;
            }
        }
        if (best_ft != UINT32_MAX)
        {
            mark_region_used(desired_tile_size, best_ft, faces);
            assigned_first_tile[i] = best_ft;
            assigned_tile_size[i] = desired_tile_size;
        }
    }

    // Pass 2: LRU-guided fresh allocation for newly active or promoted/demoted lights.
    for (u32 i = 0; i < light_count; ++i)
    {
        u32 const faces = face_counts[i];
        if (faces == 0 || !large_maps[i] || assigned_first_tile[i] != UINT32_MAX)
            continue;

        u32 best_ft = UINT32_MAX;
        u64 best_gen = UINT64_MAX;
        for (u32 ft = max_large_slots - faces; ; --ft)
        {
            if (region_free(k_large_local_shadow_tile_size, ft, faces))
            {
                u64 const mg = region_max_gen(k_large_local_shadow_tile_size, ft, faces);
                if (mg < best_gen)
                {
                    best_gen = mg;
                    best_ft = ft;
                    if (mg == 0)
                        break;
                }
            }
            if (ft == 0)
                break;
        }
        if (best_ft != UINT32_MAX)
        {
            mark_region_used(k_large_local_shadow_tile_size, best_ft, faces);
            assigned_first_tile[i] = best_ft;
            assigned_tile_size[i] = k_large_local_shadow_tile_size;
        }
        else
        {
            for (u32 ft = 0; ft + faces <= max_small_slots; ++ft)
            {
                if (region_free(k_small_local_shadow_tile_size, ft, faces))
                {
                    u64 const mg = region_max_gen(k_small_local_shadow_tile_size, ft, faces);
                    if (mg < best_gen)
                    {
                        best_gen = mg;
                        best_ft = ft;
                        if (mg == 0)
                            break;
                    }
                }
            }
            if (best_ft != UINT32_MAX)
            {
                mark_region_used(k_small_local_shadow_tile_size, best_ft, faces);
                assigned_first_tile[i] = best_ft;
                assigned_tile_size[i] = k_small_local_shadow_tile_size;
            }
        }
    }

    for (u32 i = 0; i < light_count; ++i)
    {
        u32 const faces = face_counts[i];
        if (faces == 0 || assigned_first_tile[i] != UINT32_MAX)
            continue;

        u32 best_ft = UINT32_MAX;
        u64 best_gen = UINT64_MAX;
        for (u32 ft = 0; ft + faces <= max_small_slots; ++ft)
        {
            if (region_free(k_small_local_shadow_tile_size, ft, faces))
            {
                u64 const mg = region_max_gen(k_small_local_shadow_tile_size, ft, faces);
                if (mg < best_gen)
                {
                    best_gen = mg;
                    best_ft = ft;
                    if (mg == 0)
                        break;
                }
            }
        }
        if (best_ft != UINT32_MAX)
        {
            mark_region_used(k_small_local_shadow_tile_size, best_ft, faces);
            assigned_first_tile[i] = best_ft;
            assigned_tile_size[i] = k_small_local_shadow_tile_size;
        }
    }

    // Safety fallback in case Pass-1 retention fragmented cells and prevented a fresh fit.
    bool needs_fallback = false;
    for (u32 i = 0; i < light_count; ++i)
    {
        if (face_counts[i] != 0 && assigned_first_tile[i] == UINT32_MAX)
        {
            needs_fallback = true;
            break;
        }
    }
    if (needs_fallback)
    {
        cell_used.fill(false);
        assigned_first_tile.fill(UINT32_MAX);
        assigned_tile_size.fill(0);
        u32 next_large_tile = (large_rows_total - large_rows) * large_columns;
        for (u32 i = 0; i < light_count; ++i)
        {
            u32 const faces = face_counts[i];
            if (faces == 0 || !large_maps[i])
                continue;
            mark_region_used(k_large_local_shadow_tile_size, next_large_tile, faces);
            assigned_first_tile[i] = next_large_tile;
            assigned_tile_size[i] = k_large_local_shadow_tile_size;
            next_large_tile += faces;
        }
        for (u32 i = 0; i < light_count; ++i)
        {
            u32 const faces = face_counts[i];
            if (faces == 0 || assigned_first_tile[i] != UINT32_MAX)
                continue;
            for (u32 ft = 0; ft + faces <= max_small_slots; ++ft)
            {
                if (region_free(k_small_local_shadow_tile_size, ft, faces))
                {
                    mark_region_used(k_small_local_shadow_tile_size, ft, faces);
                    assigned_first_tile[i] = ft;
                    assigned_tile_size[i] = k_small_local_shadow_tile_size;
                    break;
                }
            }
        }
    }

    u32 faces_rendered = 0;
    for (u32 i = 0; i < light_count; ++i)
    {
        u32 const faces = face_counts[i];
        if (faces == 0 || assigned_first_tile[i] == UINT32_MAX)
            continue;
        auto const& light = lighting.dynamic_lights[i];

        u32 const tile_size = assigned_tile_size[i];
        u32 const columns = extent / tile_size;
        u32 const atlas_y = local_height;
        u32 const first_tile = assigned_first_tile[i];
        float const near_plane = light_near_planes[i];
        lighting.local_shadows[i] = {first_tile, tile_size, atlas_y, near_plane};

        bool has_skinned = false;
        bool has_dynamic = false;
        u64 const dyn_hash = hash_dynamic_casters(light, has_skinned, has_dynamic);
        u64 const slot_key = (u64(atlas_y) << 32) | (u64(tile_size) << 16) | u64(first_tile);
        u32 const stable_bucket = static_cast<u32>(
            std::abs(static_cast<int32_t>(std::floor(light.position[0] * 2.0f))) * 73856093u
            ^ std::abs(static_cast<int32_t>(std::floor(light.position[2] * 2.0f))) * 19349663u);

        bool const spot = light.type == 2;
        bool same_light = false;
        bool reuse_static = false;
        bool prev_has_static = false;
        u64 prev_gen = 0;
        if (allow_tile_cache)
        if (auto it = m_local_shadow_cache.find(slot_key); it != m_local_shadow_cache.end())
        {
            auto const& e = it->second;
            bool const cells_intact = (!e.has_shadow && !e.static_cached)
                || cells_match_gen(atlas_y, tile_size, first_tile, faces, e.gen);
            same_light = cells_intact && entry_matches_light(e, light, near_plane, faces);
            u32 const age = m_local_shadow_frame - e.last_refresh_frame;
            bool const dyn_changed = (e.dyn_hash != dyn_hash);
            // A spot needs only one face. Keep it current without consuming
            // the staggered refresh budget for six-face point lights.
            bool const dyn_due = dyn_changed
                && (spot || age >= 6u || (age >= 2u && dyn_refreshes_this_frame < 1u && (((m_local_shadow_frame + stable_bucket) & 1u) == 0u)));
            bool const skinned_due = !spot && !dyn_changed && has_skinned
                && (age >= 4u)
                && (skinned_refreshes_this_frame < 1u)
                && (((m_local_shadow_frame + stable_bucket) % 4u) == 0u);
            if (same_light && !dyn_due && !skinned_due)
            {
                if (e.has_shadow)
                {
                    lighting.shadow_atlas_tex = atlas_tex;
                    lighting.shadow_atlas_sampler = atlas.comparison_sampler();
                    lighting.sun_shadow_params[3] = 1.0f / float(extent);
                    lighting.local_shadow_mask |= 1u << i;
                }
                continue;
            }
            if (same_light && dyn_due && !spot)
                ++dyn_refreshes_this_frame;
            if (same_light && skinned_due)
                ++skinned_refreshes_this_frame;
            if (same_light && e.static_cached)
            {
                reuse_static = true;
                prev_has_static = e.has_static_shadow;
                prev_gen = e.gen;
            }
        }

        pending_local_light p;
        p.light_index = i;
        p.first_tile = first_tile;
        p.tile_size = tile_size;
        p.columns = columns;
        p.atlas_y = atlas_y;
        p.faces = faces;
        p.slot_key = slot_key;
        std::memcpy(p.cache_entry.pos, light.position, sizeof(p.cache_entry.pos));
        std::memcpy(p.cache_entry.dir, light.direction, sizeof(p.cache_entry.dir));
        p.cache_entry.range = light.range;
        p.cache_entry.cone = light.cone_rad;
        p.cache_entry.near_plane = near_plane;
        p.cache_entry.type = static_cast<u8>(light.type);
        p.cache_entry.faces = faces;
        p.cache_entry.dyn_hash = dyn_hash;
        p.cache_entry.shadow_ignore = light.shadow_ignore;
        p.cache_entry.actor_ignore = actor_ignore;
        p.cache_entry.has_skinned = has_skinned;
        p.cache_entry.last_refresh_frame = m_local_shadow_frame;
        if (reuse_static)
        {
            p.mode = local_refresh_mode::dynamic_overlay;
            p.cache_entry.static_cached = true;
            p.cache_entry.has_static_shadow = prev_has_static;
            p.cache_entry.gen = prev_gen ? prev_gen : ++m_local_shadow_gen;
        }
        // Moving beams cannot reuse a static depth copy until the projection settles.
        else if (allow_tile_cache && has_dynamic && (!spot || same_light))
        {
            p.mode = local_refresh_mode::static_then_dynamic;
            p.cache_entry.gen = ++m_local_shadow_gen;
        }
        else
        {
            p.mode = local_refresh_mode::combined;
            p.cache_entry.gen = ++m_local_shadow_gen;
        }
        stamp_cells_gen(atlas_y, tile_size, first_tile, faces, p.cache_entry.gen);
        pending_lights.push_back(p);
    }

    if (pending_lights.empty())
        return 0;

    auto make_face_view_cull = [&](scene_dynamic_light const& light, u32 tile_size, float near_plane,
                                    u32 face, float (&out_view)[16], float (&out_proj)[16])
    {
        set_perspective_lh_vk(out_proj, local_light_fov(light), 1.0f, near_plane, light.range);
        // Render past each face edge so PCF taps stay inside its tile at point-light seams.
        float const interior_scale = static_cast<float>(tile_size - 2 * k_local_shadow_border) / tile_size;
        out_proj[0] *= interior_scale;
        out_proj[5] *= interior_scale;
        float const tan_half_fov = 1.0f / out_proj[0];
        bool const spot = (light.type == 2);
        float const* dir = spot ? light.direction : point_faces[face];
        float target[3] = {};
        for (u32 axis = 0; axis < 3; ++axis)
            target[axis] = light.position[axis] + dir[axis];
        float forward[3] = {dir[0], dir[1], dir[2]};
        normalize3(forward);
        bool const vertical = std::abs(forward[1]) >= 0.98f;
        float const up[3] = {0.0f, vertical ? 0.0f : 1.0f, vertical ? 1.0f : 0.0f};
        set_look_at_lh_vk(out_view, light.position, target, up);

        float planes[6][4];
        for (u32 j = 0; j < 4; ++j)
        {
            float const scaled_z = out_view[8 + j] * tan_half_fov;
            planes[0][j] = scaled_z + out_view[j];
            planes[1][j] = scaled_z - out_view[j];
            planes[2][j] = scaled_z + out_view[4 + j];
            planes[3][j] = scaled_z - out_view[4 + j];
            planes[4][j] = out_view[8 + j];
            planes[5][j] = -out_view[8 + j];
        }
        planes[4][3] -= near_plane;
        planes[5][3] += light.range;
        m_local_face_casters.clear();
        for (auto const& caster : m_local_casters)
        {
            auto outside = [&](float const (&plane)[4])
            {
                float d = plane[3];
                for (u32 axis = 0; axis < 3; ++axis)
                    d += plane[axis] * (plane[axis] < 0.0f ? caster.bounds_min[axis] : caster.bounds_max[axis]);
                return d < 0.0f;
            };
            if (!caster.has_bounds || std::none_of(std::begin(planes), std::end(planes), outside))
                m_local_face_casters.push_back(caster);
        }
    };

    auto make_tile = [&](pending_local_light const& p, u32 face) -> vk_shadow_tile
    {
        u32 const tile_index = p.first_tile + face;
        vk_shadow_tile tile;
        tile.x = (tile_index % p.columns) * p.tile_size;
        tile.y = p.atlas_y + (tile_index / p.columns) * p.tile_size;
        tile.size = p.tile_size;
        return tile;
    };

    // Step A: Static-only or combined pass.
    std::vector<ogf_instance> const k_empty_ogf;
    bool step_a_pass_open = false;
    bool need_static_copy = false;
    for (auto& p : pending_lights)
    {
        if (p.mode == local_refresh_mode::dynamic_overlay)
            continue;
        auto const& light = lighting.dynamic_lights[p.light_index];
        if (p.mode == local_refresh_mode::combined)
        {
            collect_shadow_casters(level, instances, light.position, light.range, m_local_casters,
                true, nullptr, 0.0f, light.range, false, light.shadow_ignore, actor_ignore, extra_instances);
        }
        else
        {
            collect_shadow_casters(level, k_empty_ogf, light.position, light.range, m_local_casters,
                true, nullptr, 0.0f, light.range, false, light.shadow_ignore, actor_ignore, nullptr);
        }
        if (m_local_casters.empty())
        {
            if (p.mode == local_refresh_mode::static_then_dynamic)
            {
                p.cache_entry.static_cached = true;
                p.cache_entry.has_static_shadow = false;
            }
            continue;
        }
        for (u32 face = 0; face < p.faces; ++face)
        {
            float view[16], projection[16];
            make_face_view_cull(light, p.tile_size, p.cache_entry.near_plane, face, view, projection);
            if (!step_a_pass_open)
            {
                lighting.shadow_atlas_tex = atlas_tex;
                lighting.shadow_atlas_sampler = atlas.comparison_sampler();
                lighting.sun_shadow_params[3] = 1.0f / float(extent);
                atlas.begin_shadow_atlas_pass(extent, false);
                step_a_pass_open = true;
            }
            vk_shadow_tile const tile = make_tile(p, face);
            atlas.render_tile_casters(tile, view, projection, m_local_face_casters, true);
            if (!m_local_face_casters.empty())
            {
                lighting.local_shadow_mask |= 1u << p.light_index;
                p.cache_entry.has_shadow = true;
                if (p.mode == local_refresh_mode::static_then_dynamic)
                    p.cache_entry.has_static_shadow = true;
            }
            ++faces_rendered;
        }
        if (p.mode == local_refresh_mode::static_then_dynamic)
        {
            p.cache_entry.static_cached = true;
            if (p.cache_entry.has_static_shadow)
                need_static_copy = true;
        }
    }
    if (step_a_pass_open)
        atlas.end_shadow_atlas_pass();

    bool atlas_touched_outside_pass = false;
    if (need_static_copy)
    {
        for (auto const& p : pending_lights)
        {
            if (p.mode == local_refresh_mode::static_then_dynamic && p.cache_entry.has_static_shadow)
            {
                for (u32 face = 0; face < p.faces; ++face)
                {
                    if (atlas.copy_tile_to_static_cache(extent, make_tile(p, face)))
                        atlas_touched_outside_pass = true;
                }
            }
        }
    }

    // Step B: Restore cached static tiles for dynamic_overlay lights, then overlay dynamic-only casters.
    for (auto& p : pending_lights)
    {
        if (p.mode == local_refresh_mode::dynamic_overlay && p.cache_entry.has_static_shadow)
        {
            for (u32 face = 0; face < p.faces; ++face)
            {
                if (atlas.copy_tile_from_static_cache(extent, make_tile(p, face)))
                    atlas_touched_outside_pass = true;
            }
            lighting.shadow_atlas_tex = atlas_tex;
            lighting.shadow_atlas_sampler = atlas.comparison_sampler();
            lighting.sun_shadow_params[3] = 1.0f / float(extent);
            lighting.local_shadow_mask |= 1u << p.light_index;
            p.cache_entry.has_shadow = true;
        }
    }

    bool step_b_pass_open = false;
    for (auto& p : pending_lights)
    {
        if (p.mode == local_refresh_mode::combined)
            continue;
        auto const& light = lighting.dynamic_lights[p.light_index];
        collect_shadow_casters(nullptr, instances, light.position, light.range, m_local_casters,
            true, nullptr, 0.0f, light.range, false, light.shadow_ignore, actor_ignore, extra_instances);
        bool const clear_tile_before_dyn = !p.cache_entry.has_static_shadow;
        if (m_local_casters.empty() && !clear_tile_before_dyn)
            continue;
        for (u32 face = 0; face < p.faces; ++face)
        {
            float view[16], projection[16];
            make_face_view_cull(light, p.tile_size, p.cache_entry.near_plane, face, view, projection);
            if (m_local_face_casters.empty() && !clear_tile_before_dyn)
                continue;
            if (!step_b_pass_open)
            {
                lighting.shadow_atlas_tex = atlas_tex;
                lighting.shadow_atlas_sampler = atlas.comparison_sampler();
                lighting.sun_shadow_params[3] = 1.0f / float(extent);
                atlas.begin_shadow_atlas_pass(extent, false);
                step_b_pass_open = true;
            }
            vk_shadow_tile const tile = make_tile(p, face);
            atlas.render_tile_casters(tile, view, projection, m_local_face_casters, clear_tile_before_dyn);
            if (!m_local_face_casters.empty())
            {
                lighting.local_shadow_mask |= 1u << p.light_index;
                p.cache_entry.has_shadow = true;
            }
            ++faces_rendered;
        }
    }
    if (step_b_pass_open)
    {
        atlas.end_shadow_atlas_pass();
        atlas_touched_outside_pass = false;
    }
    else if (atlas_touched_outside_pass)
    {
        atlas.ensure_atlas_depth_read(extent);
    }

    for (auto const& p : pending_lights)
        m_local_shadow_cache[p.slot_key] = p.cache_entry;

    return faces_rendered;
}

void vk_scene_renderer::prewarm_active_pass_pipelines(bool tessellation_enabled)
{
    if (!m_initialized || !m_backend)
        return;

    auto warm = [&](rhi::rhi_shader_handle vs, rhi::rhi_shader_handle ps, rhi::cull_mode cull,
                    bool depth_enable, bool depth_write, rhi::vertex_input_layout const& layout,
                    bool blend_enable = false, rhi::blend src_b = rhi::blend::one, rhi::blend dst_b = rhi::blend::zero,
                    rhi::rhi_shader_handle hs = RHI_INVALID_HANDLE, rhi::rhi_shader_handle ds = RHI_INVALID_HANDLE,
                    bool depth_bias_enable = false, bool alpha_to_coverage = false)
    {
        if (vs == RHI_INVALID_HANDLE || ps == RHI_INVALID_HANDLE)
            return;
        pipeline_key k;
        k.vs_shader = vs;
        k.hs_shader = hs;
        k.ds_shader = ds;
        k.ps_shader = ps;
        k.prim_topology = (hs != RHI_INVALID_HANDLE && ds != RHI_INVALID_HANDLE)
            ? rhi::topology::patch_list_3
            : rhi::topology::triangle_list;
        k.fill = rhi::fill_mode::solid;
        k.cull = cull;
        k.depth_enable = depth_enable;
        k.depth_write = depth_write;
        k.depth_bias_enable = depth_bias_enable;
        k.alpha_to_coverage = alpha_to_coverage;
        k.depth_func = rhi::comparison_func::less_equal;
        k.blend_enable = blend_enable;
        k.src_blend = src_b;
        k.dst_blend = dst_b;
        k.blend_operation = rhi::blend_op::add;
        k.vertex_layout = layout;
        try
        {
            m_backend->resolve_pipeline_for_pass(k);
        }
        catch (...)
        {
        }
    };

    warm(m_sky_vs, m_sky_ps, rhi::cull_mode::none, true, false, m_sky_layout);
    warm(m_clouds_vs, m_clouds_ps, rhi::cull_mode::none, true, false, m_clouds_layout,
        true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha);

    for (auto ps : {m_static_shadow_ps, m_static_ps})
    {
        warm(m_static_vs, ps, rhi::cull_mode::back, true, true, m_scene_layout);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, true, m_scene_layout);
        warm(m_static_vs, ps, rhi::cull_mode::back, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, false, m_scene_layout,
            true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, false, m_scene_layout,
            true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, false, m_scene_layout,
            true, rhi::blend::src_alpha, rhi::blend::one);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, false, m_scene_layout,
            true, rhi::blend::src_alpha, rhi::blend::one, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
    }

    bool const use_a2c = (m_backend->current_pass_samples() > 1u);
    for (auto ps : {m_static_aref_shadow_ps, m_static_aref_ps})
    {
        warm(m_static_vs, ps, rhi::cull_mode::none, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, false, use_a2c);
        warm(m_static_vs, ps, rhi::cull_mode::back, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, false, use_a2c);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true, use_a2c);
        warm(m_static_vs, ps, rhi::cull_mode::back, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true, use_a2c);
    }

    for (auto ps : {m_terrain_shadow_ps, m_terrain_ps})
    {
        warm(m_terrain_vs, ps, rhi::cull_mode::back, true, true, m_terrain_layout);
        if (tessellation_enabled && tessellation_ready())
        {
            warm(m_static_vs, ps == m_terrain_shadow_ps ? m_static_shadow_ps : m_static_ps,
                rhi::cull_mode::back, true, true, m_scene_layout,
                false, rhi::blend::one, rhi::blend::zero, m_static_pn_hs, m_static_pn_ds);
        }
    }

    for (auto ps : {m_ogf_shadow_ps, m_ogf_ps, m_ogf_aref_shadow_ps, m_ogf_aref_ps})
    {
        warm(m_skinned_ogf_vs, ps, rhi::cull_mode::back, true, true, m_skinned_layout);
        warm(m_skinned_ogf_vs, ps, rhi::cull_mode::none, true, true, m_skinned_layout);
        warm(m_skinned_ogf_vs, ps, rhi::cull_mode::none, true, false, m_skinned_layout,
            true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha);
        warm(m_static_vs, ps, rhi::cull_mode::back, true, true, m_scene_layout);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, true, m_scene_layout);
        warm(m_static_vs, ps, rhi::cull_mode::none, true, false, m_scene_layout,
            true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha);
    }

    warm(m_static_vs, m_soft_water_ps, rhi::cull_mode::none, true, false, m_scene_layout,
        true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha);
}

void vk_scene_renderer::build_frame_buckets(
    scene_camera const& camera,
    scene_lighting const& lighting,
    managed_texture const& sky0,
    managed_texture const& sky1,
    gpu_level_scene const* level,
    std::vector<ogf_instance> const& instances,
    std::array<std::vector<secondary_draw_cmd>, vk_secondary_recorder::BUCKET_COUNT>& out_buckets)
{
    for (auto& b : out_buckets)
        b.clear();
    if (!m_initialized)
        return;

    m_ubo_arena.reset();

    bool const shadow_on = use_scene_shadows(lighting);
    VkImageView shadow_view = VK_NULL_HANDLE;
    VkImageLayout shadow_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    VkSampler shadow_sampler = VK_NULL_HANDLE;
    if (shadow_on)
    {
        m_backend->get_texture_vk(lighting.shadow_atlas_tex, shadow_view, shadow_layout);
        m_backend->get_sampler_vk(lighting.shadow_atlas_sampler, shadow_sampler);
    }

    frame_constants fc = {};
    set_look_at_lh_vk(fc.view, camera.position, camera.target, camera.up);
    apply_camera_projection(camera, fc.projection);
    void const* const frame_ptr = m_ubo_arena.push(&fc, sizeof(fc));
    constexpr size_t frame_size = sizeof(fc);

    VkSampler linear_clamp = VK_NULL_HANDLE;
    VkSampler linear_repeat = VK_NULL_HANDLE;
    VkSampler scene_repeat = VK_NULL_HANDLE;
    m_backend->get_sampler_vk(m_textures->linear_clamp_sampler(), linear_clamp);
    m_backend->get_sampler_vk(m_textures->linear_repeat_sampler(), linear_repeat);
    m_backend->get_sampler_vk(m_textures->scene_repeat_sampler(), scene_repeat);
    VkSampler terrain_sampler = VK_NULL_HANDLE;
    m_backend->get_sampler_vk(m_textures->terrain_sampler(), terrain_sampler);

    auto make_key = [&](rhi::rhi_shader_handle vs, rhi::rhi_shader_handle ps, rhi::cull_mode cull,
                        bool depth_enable, bool depth_write, rhi::vertex_input_layout const& layout,
                        bool blend_enable = false, rhi::blend src_b = rhi::blend::one, rhi::blend dst_b = rhi::blend::zero,
                        rhi::rhi_shader_handle hs = RHI_INVALID_HANDLE, rhi::rhi_shader_handle ds = RHI_INVALID_HANDLE,
                        bool depth_bias_enable = false, bool alpha_to_coverage = false)
    {
        pipeline_key k;
        k.vs_shader = vs;
        k.hs_shader = hs;
        k.ds_shader = ds;
        k.ps_shader = ps;
        k.prim_topology = (hs != RHI_INVALID_HANDLE && ds != RHI_INVALID_HANDLE)
            ? rhi::topology::patch_list_3
            : rhi::topology::triangle_list;
        k.fill = rhi::fill_mode::solid;
        k.cull = cull;
        k.depth_enable = depth_enable;
        k.depth_write = depth_write;
        k.depth_bias_enable = depth_bias_enable;
        k.alpha_to_coverage = alpha_to_coverage;
        k.depth_func = rhi::comparison_func::less_equal;
        k.blend_enable = blend_enable;
        k.src_blend = src_b;
        k.dst_blend = dst_b;
        k.blend_operation = rhi::blend_op::add;
        k.vertex_layout = layout;
        return m_backend->resolve_pipeline_for_pass(k);
    };

    // Late-pass Early-Z Skybox + Clouds -> start of bucket particles (runs after all opaque geometry)
    {
        secondary_draw_cmd cmd;
        cmd.pipeline = make_key(m_sky_vs, m_sky_ps, rhi::cull_mode::none, true, false, m_sky_layout);
        VkDeviceSize sz = 0;
        m_backend->get_buffer_vk(m_cube_vb, cmd.vb, sz);
        m_backend->get_buffer_vk(m_cube_ib, cmd.ib, sz);
        cmd.index_type = VK_INDEX_TYPE_UINT16;
        cmd.index_count = 60;
        cmd.set0_ptr = frame_ptr;
        cmd.set0_size = frame_size;

        float sky_world[16] = {};
        set_sky_world(sky_world, camera.position, lighting.sky_rotation);
        bool const use_blend = m_backend->supports_bindless() && sky1.handle != RHI_INVALID_HANDLE && sky1.bindless_slot > 0;
        auto oc = make_sky_constants(sky_world, lighting, sky0.bindless_slot, sky1.bindless_slot, use_blend);
        cmd.set2_ptr = m_ubo_arena.push(&oc, sizeof(oc));
        cmd.set2_size = sizeof(oc);

        rhi::rhi_texture_handle cube0 = (sky0.handle != RHI_INVALID_HANDLE) ? sky0.handle : m_textures->neutral_cubemap();
        m_backend->get_texture_vk(cube0, cmd.image_views[0], cmd.image_layouts[0]);
        cmd.sampler = linear_clamp;
        out_buckets[static_cast<size_t>(render_bucket::particles)].push_back(std::move(cmd));
    }

    if (lighting.clouds_vb != RHI_INVALID_HANDLE && lighting.clouds_ib != RHI_INVALID_HANDLE
        && lighting.clouds_index_count > 0 && lighting.clouds_color[3] > 0.001f)
    {
        secondary_draw_cmd cmd;
        cmd.pipeline = make_key(m_clouds_vs, m_clouds_ps, rhi::cull_mode::none, true, false, m_clouds_layout,
            true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha);
        VkDeviceSize sz = 0;
        m_backend->get_buffer_vk(lighting.clouds_vb, cmd.vb, sz);
        m_backend->get_buffer_vk(lighting.clouds_ib, cmd.ib, sz);
        cmd.index_type = VK_INDEX_TYPE_UINT16;
        cmd.index_count = lighting.clouds_index_count;
        cmd.set0_ptr = frame_ptr;
        cmd.set0_size = frame_size;

        float clouds_world[16] = {};
        set_sky_world(clouds_world, camera.position, lighting.sky_rotation, 10.0f, 0.4f, 10.0f);
        auto oc = make_clouds_constants(clouds_world, lighting);
        cmd.set2_ptr = m_ubo_arena.push(&oc, sizeof(oc));
        cmd.set2_size = sizeof(oc);

        rhi::rhi_texture_handle c0 = (lighting.clouds0_tex != RHI_INVALID_HANDLE) ? lighting.clouds0_tex : m_textures->white_texture();
        rhi::rhi_texture_handle c1 = (lighting.clouds1_tex != RHI_INVALID_HANDLE) ? lighting.clouds1_tex : m_textures->white_texture();
        m_backend->get_texture_vk(c0, cmd.image_views[0], cmd.image_layouts[0]);
        m_backend->get_texture_vk(c1, cmd.image_views[1], cmd.image_layouts[1]);
        cmd.sampler = linear_repeat;
        out_buckets[static_cast<size_t>(render_bucket::particles)].push_back(std::move(cmd));
    }

    size_t const static_prefix_count = out_buckets[static_cast<size_t>(render_bucket::static_geom)].size();

    float id_world[16] = {};
    set_identity(id_world);
    float const white_tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    bool const bindless_ok = m_backend->supports_bindless();
    u32 const lcount_frame = static_cast<u32>(std::min<size_t>(lighting.dynamic_lights.size(), k_max_scene_lights));
    u32 const all_light_mask = full_light_mask(lcount_frame);
    bool const use_clusters = (m_cluster_serial == m_backend->submitted_serial() + 1u
        && m_cluster_params[0] > 0.0f && lcount_frame > 0u);
    VkImageView cluster_view = VK_NULL_HANDLE;
    VkImageLayout cluster_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (m_cluster_tex[m_cluster_slot] != RHI_INVALID_HANDLE)
        m_backend->get_texture_vk(m_cluster_tex[m_cluster_slot], cluster_view, cluster_layout);
    scene_forward_object_constants base_oc = make_scene_constants(
        id_world, white_tint, lighting, camera.position,
        0.0f, 0.0f, false, nullptr, nullptr,
        sky0.bindless_slot, sky1.bindless_slot, bindless_ok, 0u, all_light_mask);
    if (use_clusters)
    {
        std::copy_n(m_cluster_params, 4, base_oc.cluster_params);
        std::copy_n(m_cluster_depth, 4, base_oc.cluster_depth);
    }

    auto quantize_depth_band = [](float d2) noexcept -> u8
    {
        if (d2 < 64.0f) return 0u;
        if (d2 < 256.0f) return 1u;
        if (d2 < 784.0f) return 2u;
        if (d2 < 2025.0f) return 3u;
        if (d2 < 4900.0f) return 4u;
        if (d2 < 12100.0f) return 5u;
        if (d2 < 28900.0f) return 6u;
        return 7u;
    };

    // Static level -> collect into static_geom first, sort front-to-back by depth_band/sort_tier, then split across workers
    if (level && !level->batches.empty())
    {
        rhi::rhi_shader_handle const st_opaque_ps = shadow_on ? m_static_shadow_ps : m_static_ps;
        rhi::rhi_shader_handle const st_aref_ps = shadow_on ? m_static_aref_shadow_ps : m_static_aref_ps;
        bool const use_tess = lighting.enable_tessellation
            && m_static_pn_hs != RHI_INVALID_HANDLE
            && m_static_pn_ds != RHI_INVALID_HANDLE;
        VkPipeline static_opaque_pipe = make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::back, true, true, m_scene_layout);
        VkPipeline static_opaque_tess_pipe = use_tess
            ? make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::back, true, true, m_scene_layout,
                false, rhi::blend::one, rhi::blend::zero, m_static_pn_hs, m_static_pn_ds)
            : static_opaque_pipe;
        VkPipeline static_opaque_ds_pipe = VK_NULL_HANDLE;
        VkPipeline static_opaque_decal_pipe = VK_NULL_HANDLE;
        VkPipeline static_opaque_ds_decal_pipe = VK_NULL_HANDLE;
        bool const use_a2c = (m_backend->current_pass_samples() > 1u);
        float const foliage_bias_comp = std::max(0.0f, -m_textures->scene_lod_bias());
        VkPipeline static_aref_pipe = make_key(m_static_vs, st_aref_ps, rhi::cull_mode::none, true, true, m_scene_layout,
            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, false, use_a2c);
        VkPipeline static_aref_decal_pipe = VK_NULL_HANDLE;
        VkPipeline static_aref_back_pipe = VK_NULL_HANDLE;
        VkPipeline static_aref_back_decal_pipe = VK_NULL_HANDLE;
        VkPipeline static_trans_pipes[2][2] = {};
        VkPipeline static_add_pipe = make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::none, true, false, m_scene_layout, true, rhi::blend::src_alpha, rhi::blend::one);
        VkPipeline static_add_decal_pipe = VK_NULL_HANDLE;
        VkPipeline static_terrain_pipe = VK_NULL_HANDLE;

        struct static_set2_slot { u64 key = 0; void const* ptr = nullptr; };
        constexpr u32 k_static_set2_slots = 256u;
        static_set2_slot static_set2_cache[k_static_set2_slots] = {};
        struct terrain_set2_entry { float scale = 0.0f; bool lm = false; u32 lmask = 0u; void const* ptr = nullptr; };
        terrain_set2_entry terrain_set2_cache[32] = {};
        size_t terrain_cache_count = 0;

        float const aref = (lighting.exposure > 0.0f) ? (200.0f / 255.0f) : 0.45f;
        float const tree_hemi_scale = lighting.tree_light_scale * (4.0f / 3.0f);
        for (auto const& b : level->batches)
        {
            if (b.pass == scene_material_pass::skip || b.pass == scene_material_pass::sun_shadow_only)
                continue;
            if (lighting.enable_soft_water && b.is_water)
                continue;
            bool const terrain = b.terrain_mask != RHI_INVALID_HANDLE;
            u8 const decal_mode = terrain ? 0u : b.decal_bias_mode;
            bool const use_decal_bias = decal_mode != 0u;
            bool const blend = b.pass == scene_material_pass::transparent || b.pass == scene_material_pass::additive;
            u32 const batch_light_mask = use_clusters
                ? all_light_mask
                : (compute_aabb_light_mask(lighting, b.bbox_min, b.bbox_max) & all_light_mask);
            void const* set2_ptr = nullptr;
            constexpr size_t set2_size = sizeof(scene_forward_object_constants);

            auto build_batch_oc = [&]()
            {
                scene_forward_object_constants oc = base_oc;
                if (b.has_world)
                {
                    std::memcpy(oc.world, b.world, sizeof(oc.world));
                    oc.extra_forward[3] = b.tree_scale[3] * tree_hemi_scale;
                    oc.reflection_parameters[3] = b.tree_bias[3] * tree_hemi_scale;
                    oc.bindless_indices[1] = b.tree_scale[4] * tree_hemi_scale;
                    oc.bindless_indices[2] = b.tree_bias[4] * tree_hemi_scale;
                }
                oc.parameters[1] = (b.pass == scene_material_pass::alpha_test) ? aref : 0.0f;
                oc.parameters[3] = (b.pass == scene_material_pass::additive) ? 2.0f : (b.has_lightmap ? 0.0f : 1.0f);
                oc.volume_params[2] = b.has_world ? 1.0f
                    : (decal_mode == 2 ? -1.0f : (decal_mode == 1 ? -0.5f : 0.0f));
                oc.volume_params[3] = pack_u32_bits(batch_light_mask);
                oc.bindless_indices[0] = terrain
                    ? b.terrain_detail_scale
                    : ((b.pass == scene_material_pass::alpha_test && b.has_world) ? foliage_bias_comp : 0.0f);
                oc.r4_params[3] = (!terrain && b.pass == scene_material_pass::alpha_test && use_a2c) ? 1.0f : 0.0f;
                oc.forward_params[3] = b.is_camouflage_net ? k_camouflage_net_sky_transmission : 0.0f;
                oc.light_color[3] = lighting.taa_history_mask && !blend ? 1.0f : 0.0f;
                return m_ubo_arena.push(&oc, sizeof(oc));
            };

            if (b.has_world)
            {
                set2_ptr = build_batch_oc();
            }
            else if (terrain)
            {
                for (size_t ci = 0; ci < terrain_cache_count; ++ci)
                {
                    if (terrain_set2_cache[ci].scale == b.terrain_detail_scale
                        && terrain_set2_cache[ci].lm == b.has_lightmap
                        && terrain_set2_cache[ci].lmask == batch_light_mask)
                    {
                        set2_ptr = terrain_set2_cache[ci].ptr;
                        break;
                    }
                }
                if (!set2_ptr)
                {
                    set2_ptr = build_batch_oc();
                    if (terrain_cache_count < 32)
                        terrain_set2_cache[terrain_cache_count++] = {b.terrain_detail_scale, b.has_lightmap, batch_light_mask, set2_ptr};
                }
            }
            else
            {
                u64 const cache_key = (static_cast<u64>(b.is_camouflage_net) << 38)
                    | (static_cast<u64>(decal_mode) << 36)
                    | ((static_cast<u64>(b.pass) & 7ull) << 33)
                    | ((b.has_lightmap ? 1ull : 0ull) << 32)
                    | static_cast<u64>(batch_light_mask);
                u32 slot = static_cast<u32>(((cache_key ^ (cache_key >> 32)) * 2654435761ull) & (k_static_set2_slots - 1u));
                for (u32 probe = 0; probe < 8u; ++probe)
                {
                    auto& e = static_set2_cache[(slot + probe) & (k_static_set2_slots - 1u)];
                    if (!e.ptr)
                    {
                        e.key = cache_key;
                        e.ptr = build_batch_oc();
                        set2_ptr = e.ptr;
                        break;
                    }
                    if (e.key == cache_key)
                    {
                        set2_ptr = e.ptr;
                        break;
                    }
                }
                if (!set2_ptr)
                    set2_ptr = build_batch_oc();
            }

            float d2 = 0.0f;
            if (b.bbox_min[0] <= b.bbox_max[0] && b.bbox_min[1] <= b.bbox_max[1] && b.bbox_min[2] <= b.bbox_max[2])
            {
                for (int k = 0; k < 3; ++k)
                {
                    float const p = camera.position[k];
                    if (p < b.bbox_min[k]) { float const d = b.bbox_min[k] - p; d2 += d * d; }
                    else if (p > b.bbox_max[k]) { float const d = p - b.bbox_max[k]; d2 += d * d; }
                }
            }
            secondary_draw_cmd cmd;
            cmd.depth_band = quantize_depth_band(d2);
            cmd.sort_tier = (b.pass == scene_material_pass::alpha_test) ? 2u : (use_decal_bias ? 1u : 0u);
            if (terrain)
            {
                if (!static_terrain_pipe)
                    static_terrain_pipe = make_key(m_terrain_vs, shadow_on ? m_terrain_shadow_ps : m_terrain_ps,
                        rhi::cull_mode::back, true, true, m_terrain_layout);
                cmd.pipeline = static_terrain_pipe;
            }
            else if (b.pass == scene_material_pass::transparent)
            {
                auto& pipeline = static_trans_pipes[b.double_sided][use_decal_bias];
                if (!pipeline)
                    pipeline = make_key(m_static_vs, st_opaque_ps,
                        b.double_sided ? rhi::cull_mode::none : rhi::cull_mode::back, true, false,
                        m_scene_layout, true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha,
                        RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, use_decal_bias);
                cmd.pipeline = pipeline;
            }
            else if (b.pass == scene_material_pass::additive)
            {
                if (use_decal_bias)
                {
                    if (!static_add_decal_pipe)
                        static_add_decal_pipe = make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::none, true, false,
                            m_scene_layout, true, rhi::blend::src_alpha, rhi::blend::one,
                            RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
                    cmd.pipeline = static_add_decal_pipe;
                }
                else
                    cmd.pipeline = static_add_pipe;
            }
            else if (b.pass == scene_material_pass::alpha_test)
            {
                bool const cull_none = b.double_sided || !b.has_lightmap;
                if (cull_none)
                {
                    if (use_decal_bias)
                    {
                        if (!static_aref_decal_pipe)
                            static_aref_decal_pipe = make_key(m_static_vs, st_aref_ps, rhi::cull_mode::none, true, true,
                                m_scene_layout, false, rhi::blend::one, rhi::blend::zero,
                                RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true, use_a2c);
                        cmd.pipeline = static_aref_decal_pipe;
                    }
                    else
                        cmd.pipeline = static_aref_pipe;
                }
                else if (use_decal_bias)
                {
                    if (!static_aref_back_decal_pipe)
                        static_aref_back_decal_pipe = make_key(m_static_vs, st_aref_ps, rhi::cull_mode::back, true, true,
                            m_scene_layout, false, rhi::blend::one, rhi::blend::zero,
                            RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true, use_a2c);
                    cmd.pipeline = static_aref_back_decal_pipe;
                }
                else
                {
                    if (!static_aref_back_pipe)
                        static_aref_back_pipe = make_key(m_static_vs, st_aref_ps, rhi::cull_mode::back, true, true, m_scene_layout,
                            false, rhi::blend::one, rhi::blend::zero, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, false, use_a2c);
                    cmd.pipeline = static_aref_back_pipe;
                }
            }
            else if (b.double_sided)
            {
                if (use_decal_bias)
                {
                    if (!static_opaque_ds_decal_pipe)
                        static_opaque_ds_decal_pipe = make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::none, true, true,
                            m_scene_layout, false, rhi::blend::one, rhi::blend::zero,
                            RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
                    cmd.pipeline = static_opaque_ds_decal_pipe;
                }
                else
                {
                    if (!static_opaque_ds_pipe)
                        static_opaque_ds_pipe = make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::none, true, true, m_scene_layout);
                    cmd.pipeline = static_opaque_ds_pipe;
                }
            }
            else if (!use_decal_bias && b.tessellation_method != 0)
            {
                bool const near_cam = (d2 <= 30.0f * 30.0f);
                cmd.pipeline = near_cam ? static_opaque_tess_pipe : static_opaque_pipe;
            }
            else if (use_decal_bias)
            {
                if (!static_opaque_decal_pipe)
                    static_opaque_decal_pipe = make_key(m_static_vs, st_opaque_ps, rhi::cull_mode::back, true, true,
                        m_scene_layout, false, rhi::blend::one, rhi::blend::zero,
                        RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
                cmd.pipeline = static_opaque_decal_pipe;
            }
            else
                cmd.pipeline = static_opaque_pipe;
            if (use_decal_bias)
            {
                cmd.depth_bias_enable = true;
                cmd.depth_bias_constant = k_static_decal_depth_bias_constant;
                cmd.depth_bias_slope = k_static_decal_depth_bias_slope;
            }
            VkDeviceSize sz = 0;
            m_backend->get_buffer_vk(b.vb, cmd.vb, sz);
            m_backend->get_buffer_vk(b.ib, cmd.ib, sz);
            cmd.index_type = VK_INDEX_TYPE_UINT16;
            cmd.index_count = b.index_count;
            cmd.first_index = b.index_offset;
            cmd.vertex_offset = static_cast<int32_t>(b.vertex_offset);
            cmd.set0_ptr = frame_ptr;
            cmd.set0_size = frame_size;
            cmd.set2_ptr = set2_ptr;
            cmd.set2_size = set2_size;

            if (bindless_ok && !terrain)
            {
                cmd.push_constants = {b.diffuse_slot, b.lmap1_slot, b.lmap2_slot, b.bump_slot};
                cmd.has_push_constants = true;
            }
            else
            {
                m_backend->get_texture_vk(b.diffuse_tex, cmd.image_views[0], cmd.image_layouts[0]);
                m_backend->get_texture_vk(b.lmap1_tex, cmd.image_views[1], cmd.image_layouts[1]);
                m_backend->get_texture_vk(b.lmap2_tex, cmd.image_views[2], cmd.image_layouts[2]);
                m_backend->get_texture_vk(terrain ? b.terrain_details.color : (b.bump_tex != RHI_INVALID_HANDLE ? b.bump_tex : m_flat_bump),
                    cmd.image_views[3], cmd.image_layouts[3]);
                if (terrain)
                {
                    m_backend->get_texture_vk(b.terrain_mask, cmd.image_views[4], cmd.image_layouts[4]);
                    m_backend->get_texture_vk(b.terrain_details.bump, cmd.image_views[6], cmd.image_layouts[6]);
                }
            }
            if (shadow_on)
            {
                cmd.image_views[5] = shadow_view;
                cmd.image_layouts[5] = shadow_layout;
                cmd.comparison_sampler = shadow_sampler;
            }
            cmd.image_views[7] = cluster_view;
            cmd.image_layouts[7] = cluster_layout;
            cmd.sampler = terrain ? terrain_sampler : scene_repeat;

            if (blend)
            {
                out_buckets[static_cast<size_t>(render_bucket::particles)].push_back(std::move(cmd));
            }
            else
            {
                out_buckets[static_cast<size_t>(render_bucket::static_geom)].push_back(std::move(cmd));
            }
        }
    }

    // Dynamic OGF -> opaque/alpha_test in dynamic_ogf, transparent/additive in particles
    if (!instances.empty())
    {
        float cam_pos[3] = {};
        camera_pos_from_view(fc.view, cam_pos);
        float const aref = (lighting.exposure > 0.0f) ? (200.0f / 255.0f) : 0.45f;
        rhi::rhi_shader_handle const ogf_opaque_ps = shadow_on ? m_ogf_shadow_ps : m_ogf_ps;
        rhi::rhi_shader_handle const ogf_aref_ps = shadow_on ? m_ogf_aref_shadow_ps : m_ogf_aref_ps;
        VkPipeline ogf_pipes[16] = {};
        auto get_ogf_pipe = [&](bool skinned, bool double_sided, scene_material_pass pass) -> VkPipeline
        {
            bool const blend = (pass == scene_material_pass::transparent || pass == scene_material_pass::additive);
            u32 const pass_idx = (pass == scene_material_pass::opaque) ? 0u
                : (pass == scene_material_pass::alpha_test ? 1u : (pass == scene_material_pass::transparent ? 2u : 3u));
            u32 const cull_idx = double_sided ? 1u : 0u;
            u32 const slot = (skinned ? 8u : 0u) + cull_idx * 4u + pass_idx;
            if (ogf_pipes[slot] == VK_NULL_HANDLE)
            {
                rhi::blend const dst_b = (pass == scene_material_pass::additive)
                    ? rhi::blend::one
                    : rhi::blend::inv_src_alpha;
                rhi::cull_mode const cull = cull_idx ? rhi::cull_mode::none : rhi::cull_mode::back;
                rhi::rhi_shader_handle const ps = (pass == scene_material_pass::alpha_test) ? ogf_aref_ps : ogf_opaque_ps;
                ogf_pipes[slot] = make_key(skinned ? m_skinned_ogf_vs : m_static_vs, ps,
                    cull, true, !blend, skinned ? m_skinned_layout : m_scene_layout,
                    blend, rhi::blend::src_alpha, dst_b);
            }
            return ogf_pipes[slot];
        };
        for (auto const& inst : instances)
        {
            if (!inst.model || inst.model->submeshes.empty())
                continue;
            scene_forward_object_constants inst_oc = base_oc;
            std::memcpy(inst_oc.world, inst.world, sizeof(inst_oc.world));
            std::memcpy(inst_oc.tint, inst.tint, sizeof(inst_oc.tint));
            inst_oc.viewport_params[0] = cam_pos[0];
            inst_oc.viewport_params[1] = cam_pos[1];
            inst_oc.viewport_params[2] = cam_pos[2];
            if (inst.hemi_factor >= 0.0f)
                inst_oc.forward_params[3] = inst.hemi_factor;
            if (inst.sun_factor >= 0.0f)
                inst_oc.ambient_color[3] = inst.sun_factor;
            if (inst.has_hemi_cube)
            {
                inst_oc.extra_forward[0] = inst.hemi_cube[0];         // +X
                inst_oc.extra_forward[1] = inst.hemi_cube[2];         // +Y
                inst_oc.extra_forward[2] = inst.hemi_cube[4];         // +Z
                inst_oc.extra_forward[3] = 1.0f;                      // directional hemi_cube enabled
                inst_oc.reflection_parameters[0] = inst.hemi_cube[1]; // -X
                inst_oc.reflection_parameters[1] = inst.hemi_cube[3]; // -Y
                inst_oc.reflection_parameters[2] = inst.hemi_cube[5]; // -Z
            }
            inst_oc.bindless_indices[0] = inst.sky_bounce;
            float const dx = inst.world[3] - cam_pos[0];
            float const dy = inst.world[7] - cam_pos[1];
            float const dz = inst.world[11] - cam_pos[2];
            u8 const inst_depth_band = quantize_depth_band(dx * dx + dy * dy + dz * dz);
            // A lamp can have both a self-lit bulb and light planes in the additive pass.
            void const* inst_pass_ubo[7] = {}; // opaque, alpha_test, transparent, additive, light planes, screen, window dirt
            for (size_t i = 0; i < inst.model->submeshes.size(); ++i)
            {
                auto const draw = select_ogf_draw(inst, i, fc.view, fc.projection);
                if (!draw.index_count)
                    continue;
                auto const& sm = inst.model->submeshes[i];
                if (sm.pass == scene_material_pass::skip || sm.pass == scene_material_pass::sun_shadow_only)
                    continue;
                bool const blend = (sm.pass == scene_material_pass::transparent || sm.pass == scene_material_pass::additive);
                u32 const pslot = sm.window_dirt ? 6u : sm.screen_sequence ? 5u : (sm.pass == scene_material_pass::opaque) ? 0u
                    : (sm.pass == scene_material_pass::alpha_test) ? 1u
                    : (sm.pass == scene_material_pass::transparent) ? 2u : (sm.light_plane ? 4u : 3u);
                void const* ogf_set2_ptr = inst_pass_ubo[pslot];
                if (!ogf_set2_ptr)
                {
                    inst_oc.parameters[1] = (sm.pass == scene_material_pass::alpha_test) ? aref : 0.0f;
                    inst_oc.parameters[3] = sm.material_mode();
                    inst_oc.light_color[3] = lighting.taa_history_mask && !blend ? -1.0f : 0.0f;
                    ogf_set2_ptr = m_ubo_arena.push(&inst_oc, sizeof(inst_oc));
                    inst_pass_ubo[pslot] = ogf_set2_ptr;
                }
                secondary_draw_cmd cmd;
                cmd.pipeline = get_ogf_pipe(draw.skinned, sm.double_sided, sm.pass);
                VkDeviceSize sz = 0;
                m_backend->get_buffer_vk(draw.vb, cmd.vb, sz);
                m_backend->get_buffer_vk(sm.ib, cmd.ib, sz);
                cmd.index_type = VK_INDEX_TYPE_UINT16;
                cmd.first_index = draw.index_offset;
                cmd.index_count = draw.index_count;
                cmd.set0_ptr = frame_ptr;
                cmd.set0_size = frame_size;
                cmd.set2_ptr = ogf_set2_ptr;
                cmd.set2_size = sizeof(inst_oc);
                auto const& diffuse = sm.diffuse_at(lighting.continual_time_ms);
                if (bindless_ok)
                {
                    cmd.push_constants = {diffuse.bindless_slot, sm.bump_slot, 0u, 0u};
                    cmd.has_push_constants = true;
                }
                else
                {
                    m_backend->get_texture_vk(diffuse.handle, cmd.image_views[0], cmd.image_layouts[0]);
                    m_backend->get_texture_vk(sm.bump_tex != RHI_INVALID_HANDLE ? sm.bump_tex : m_flat_bump,
                        cmd.image_views[1], cmd.image_layouts[1]);
                }
                if (shadow_on)
                {
                    cmd.image_views[5] = shadow_view;
                    cmd.image_layouts[5] = shadow_layout;
                    cmd.comparison_sampler = shadow_sampler;
                }
                cmd.image_views[7] = cluster_view;
                cmd.image_layouts[7] = cluster_layout;
                cmd.sampler = scene_repeat;
                cmd.depth_band = inst_depth_band;
                cmd.sort_tier = (sm.pass == scene_material_pass::alpha_test) ? 2u : 0u;
                render_bucket const dst = blend ? render_bucket::particles : render_bucket::dynamic_ogf;
                out_buckets[static_cast<size_t>(dst)].push_back(std::move(cmd));
            }
        }
    }

    auto state_sort_cmp = [](secondary_draw_cmd const& a, secondary_draw_cmd const& b) noexcept
    {
        if (a.sort_tier != b.sort_tier)
            return a.sort_tier < b.sort_tier;
        if (a.depth_band != b.depth_band)
            return a.depth_band < b.depth_band;
        if (a.pipeline != b.pipeline)
            return a.pipeline < b.pipeline;
        if (a.set2_ptr != b.set2_ptr)
            return a.set2_ptr < b.set2_ptr;
        if (a.vb != b.vb)
            return a.vb < b.vb;
        if (a.ib != b.ib)
            return a.ib < b.ib;
        if (a.sampler != b.sampler)
            return a.sampler < b.sampler;
        if (a.image_views[0] != b.image_views[0])
            return a.image_views[0] < b.image_views[0];
        if (a.image_views[1] != b.image_views[1])
            return a.image_views[1] < b.image_views[1];
        if (a.image_views[3] != b.image_views[3])
            return a.image_views[3] < b.image_views[3];
        if (a.push_constants != b.push_constants)
            return a.push_constants < b.push_constants;
        if (a.first_index != b.first_index)
            return a.first_index < b.first_index;
        return a.vertex_offset < b.vertex_offset;
    };

    auto& st_bucket = out_buckets[static_cast<size_t>(render_bucket::static_geom)];
    if (st_bucket.size() > static_prefix_count + 1)
        std::sort(st_bucket.begin() + static_prefix_count, st_bucket.end(), state_sort_cmp);
    size_t const solid_count = (st_bucket.size() > static_prefix_count) ? (st_bucket.size() - static_prefix_count) : 0u;
    auto& gr_bucket = out_buckets[static_cast<size_t>(render_bucket::grass)];
    auto& sh_bucket = out_buckets[static_cast<size_t>(render_bucket::shadows)];
    if (solid_count >= 256u)
    {
        size_t const split_1 = static_prefix_count + (solid_count + 2u) / 3u;
        size_t const split_2 = static_prefix_count + (solid_count * 2u + 2u) / 3u;
        if (split_2 > split_1)
        {
            gr_bucket.reserve(gr_bucket.size() + (split_2 - split_1));
            gr_bucket.insert(gr_bucket.end(),
                std::make_move_iterator(st_bucket.begin() + split_1),
                std::make_move_iterator(st_bucket.begin() + split_2));
        }
        if (st_bucket.size() > split_2)
        {
            sh_bucket.reserve(sh_bucket.size() + (st_bucket.size() - split_2));
            sh_bucket.insert(sh_bucket.end(),
                std::make_move_iterator(st_bucket.begin() + split_2),
                std::make_move_iterator(st_bucket.end()));
        }
        st_bucket.erase(st_bucket.begin() + split_1, st_bucket.end());
    }
    else
    {
        if (gr_bucket.size() > 1)
            std::sort(gr_bucket.begin(), gr_bucket.end(), state_sort_cmp);
        if (sh_bucket.size() > 1)
            std::sort(sh_bucket.begin(), sh_bucket.end(), state_sort_cmp);
    }
    auto& ogf_bucket = out_buckets[static_cast<size_t>(render_bucket::dynamic_ogf)];
    if (ogf_bucket.size() > 1)
        std::sort(ogf_bucket.begin(), ogf_bucket.end(), state_sort_cmp);
}

u32 vk_scene_renderer::render_soft_water(
    scene_camera const& camera,
    scene_lighting const& lighting,
    gpu_level_scene const* level,
    rhi::rhi_texture_handle scene_depth_tex,
    float time_sec,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || !level || scene_depth_tex == RHI_INVALID_HANDLE || m_soft_water_ps == RHI_INVALID_HANDLE)
        return 0;

    bool any_water = false;
    for (auto const& b : level->batches)
    {
        if (b.is_water)
        {
            any_water = true;
            break;
        }
    }
    if (!any_water)
        return 0;

    frame_constants fc = {};
    set_look_at_lh_vk(fc.view, camera.position, camera.target, camera.up);
    apply_camera_projection(camera, fc.projection);
    m_backend->update_buffer(m_frame_cb, &fc, sizeof(fc));

    m_backend->set_viewport(0.0f, 0.0f, static_cast<float>(std::max(1u, viewport_w)), static_cast<float>(std::max(1u, viewport_h)));
    m_backend->set_scissor(0, 0, std::max(1u, viewport_w), std::max(1u, viewport_h));
    m_backend->set_topology(rhi::topology::triangle_list);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    m_backend->set_depth_stencil_state(false, false, rhi::comparison_func::always);
    m_backend->set_stencil_state(false);
    m_backend->set_blend_state(true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add);
    m_backend->set_vertex_layout(m_scene_layout);

    m_backend->bind_constant_buffer(0, m_frame_cb);
    m_backend->bind_constant_buffer(1, m_object_cb);
    m_backend->bind_sampler(0, m_textures->scene_repeat_sampler());
    m_backend->bind_texture(2, scene_depth_tex);
    m_backend->bind_shader(rhi::shader_stage::vertex, m_static_vs);
    m_backend->bind_shader(rhi::shader_stage::pixel, m_soft_water_ps);

    float id_world[16];
    set_identity(id_world);
    float const white_tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    u32 drawn = 0;

    for (auto const& b : level->batches)
    {
        if (!b.is_water || b.index_count == 0)
            continue;
        auto oc = make_scene_constants(
            b.has_world ? b.world : id_world,
            white_tint,
            lighting,
            camera.position,
            0.0f,
            1.0f,
            false,
            nullptr,
            nullptr,
            0,
            0,
            false);
        oc.shadow_params[0] = std::max(camera.near_plane, 0.01f);
        oc.shadow_params[1] = std::max(camera.far_plane, camera.near_plane + 1.0f);
        oc.shadow_params[2] = time_sec;
        oc.shadow_params[3] = 0.85f;
        m_backend->update_buffer(m_object_cb, &oc, sizeof(oc));

        m_backend->bind_texture(0, b.diffuse_tex != RHI_INVALID_HANDLE ? b.diffuse_tex : m_textures->white_texture());
        m_backend->bind_texture(3, b.bump_tex != RHI_INVALID_HANDLE ? b.bump_tex : m_flat_bump);
        m_backend->bind_vertex_buffer(b.vb, 0);
        m_backend->bind_index_buffer(b.ib, 0, rhi::index_format::uint16);
        m_backend->draw_indexed(b.index_count, b.index_offset, b.vertex_offset);
        ++drawn;
    }

    return drawn;
}

} // namespace xray::render::vulkan
