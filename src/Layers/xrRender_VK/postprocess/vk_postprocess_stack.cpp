#include "postprocess/vk_postprocess_stack.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_fullscreen_vs_hlsl = R"(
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

char const* k_menu_composite_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_menu       : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler    : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_distortion : register(t2, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float2 offset = (g_distortion.Sample(g_sampler, uv).rg - 0.5f) * 0.05f;
    float3 rgb = g_menu.Sample(g_sampler, uv + offset).rgb;
    if (filter.x > 0.0f)
        rgb = lerp(rgb / 12.92f, pow((rgb + 0.055f) / 1.055f, 2.4f), step(0.04045f, rgb));
    return float4(rgb, 1.0f);
}
)";

char const* k_pip_composite_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_main    : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_pip     : register(t2, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 base_col = g_main.Sample(g_sampler, uv);
    float2 delta = (uv - source_bounds.xy) / max(source_bounds.zw, float2(1e-4f, 1e-4f));
    float d2 = dot(delta, delta);
    if (d2 <= 1.0f)
    {
        float2 pip_uv = delta * 0.5f + 0.5f;
        float4 scope_col = g_pip.Sample(g_sampler, pip_uv) * bloom;
        float rim = smoothstep(0.92f, 1.0f, d2);
        return lerp(scope_col, float4(0.05f, 0.05f, 0.05f, 1.0f), rim * 0.5f);
    }
    return base_col;
}
)";

char const* k_ssao_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_depth   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_nearest : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer ScreenEffectCB : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;
    float4 source_bounds;
    float4 ao_parameters;
    float4 filter_parameters;
};

float view_depth(float depth)
{
    float4 view = mul(inverse_projection, float4(0.0f, 0.0f, depth, 1.0f));
    return view.z / view.w;
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float center_d = g_depth.Sample(g_nearest, uv).r;
    if (center_d >= 0.9999f || ao_parameters.x <= 0.0f)
        return float4(1.0f, 1.0f, 1.0f, filter_parameters.x);

    float2 texel = float2(1.0f / max(viewport.x, 1.0f), 1.0f / max(viewport.y, 1.0f));
    float center_z = view_depth(center_d);
    float radius = ao_parameters.x;
    float bias = ao_parameters.y;
    float strength = ao_parameters.z;
    int quality = int(round(ao_parameters.w));
    int mode = int(round(filter_parameters.y));
    float2 inv_focal = abs(float2(inverse_projection[0][0], inverse_projection[1][1]));
    float max_texels = (quality >= 3) ? 5.0f : (quality == 2 ? 3.5f : 2.5f);
    float2 kernel = min(max_texels * texel, 0.5f * radius / (center_z * inv_focal));
    if (mode == 2)
        bias *= 0.65f; // HDAO: tighter local crease sensitivity

    float2 directions[8] = {
        float2(1.0f, 0.0f), float2(0.0f, 1.0f),
        float2(0.707107f, 0.707107f), float2(0.707107f, -0.707107f),
        float2(0.923880f, 0.382683f), float2(0.382683f, 0.923880f),
        float2(-0.382683f, 0.923880f), float2(-0.923880f, 0.382683f)
    };
    int dir_count = (quality >= 3) ? 8 : 4;
    int ring_count = (quality >= 2) ? 2 : 1;
    float inv_samples = 1.0f / float(dir_count * ring_count);

    float occ = 0.0f;
    for (int r = 0; r < ring_count; ++r)
    {
        float ring_scale = (ring_count == 1) ? 1.0f : (r == 0 ? 0.55f : 1.0f);
        float2 ring_kernel = kernel * ring_scale;
        for (int i = 0; i < dir_count; ++i)
        {
            float2 off = directions[i] * ring_kernel;
            float delta_a = center_z - view_depth(g_depth.Sample(g_nearest, saturate(uv + off)).r);
            float delta_b = center_z - view_depth(g_depth.Sample(g_nearest, saturate(uv - off)).r);
            float range_att = 1.0f - smoothstep(radius * 0.5f, radius, max(delta_a, delta_b));
            if (mode == 2)
            {
                // HDAO: sharper high-definition crease occlusion
                float recess = smoothstep(bias, bias * 2.5f, min(delta_a, delta_b));
                occ += pow(recess, 0.85f) * range_att * inv_samples;
            }
            else if (mode == 3)
            {
                // HBAO: horizon elevation approximation using both sides softly
                float ha = saturate((delta_a - bias) / max(radius * ring_scale, 1e-4f));
                float hb = saturate((delta_b - bias) / max(radius * ring_scale, 1e-4f));
                float h_occ = (ha + hb) * 0.5f * (0.5f + 0.5f * step(bias, min(delta_a, delta_b)));
                occ += h_occ * range_att * inv_samples;
            }
            else
            {
                // Default / SSDO: balanced recess occlusion
                float recess = smoothstep(bias, bias * 4.0f, min(delta_a, delta_b));
                occ += recess * range_att * inv_samples;
            }
        }
    }
    if (filter_parameters.w > filter_parameters.z)
    {
        float fog_f = saturate((center_z - filter_parameters.z) / max(filter_parameters.w - filter_parameters.z, 1.0f));
        float fog_att = 1.0f - fog_f;
        occ *= fog_att * fog_att;
    }
    float ao = saturate(1.0f - occ * strength);
    return float4(ao, ao, ao, filter_parameters.x);
}
)";

char const* k_gtao_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_depth   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_nearest : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer ScreenEffectCB : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;          // xy: w, h; zw: 1/w, 1/h
    float4 source_bounds;     // z: temporal frame index (0..63), w: falloff start fraction
    float4 ao_parameters;     // x: radius, y: bias, z: strength, w: quality (1..3)
    float4 filter_parameters; // x: wetness, y: mode (4=GTAO)
};

static const float k_pi = 3.14159265359f;
static const float k_half_pi = 1.57079632679f;

float3 view_pos_from_uv_depth(float2 uv, float depth)
{
    float2 ndc = uv * 2.0f - 1.0f;
    float vw = inverse_projection[3][2] * depth + inverse_projection[3][3];
    float inv_w = rcp(max(abs(vw), 1e-6f));
    float vx = (inverse_projection[0][0] * ndc.x + inverse_projection[0][2] * depth + inverse_projection[0][3]) * inv_w;
    float vy = (inverse_projection[1][1] * ndc.y + inverse_projection[1][2] * depth + inverse_projection[1][3]) * inv_w;
    float vz = (inverse_projection[2][2] * depth + inverse_projection[2][3]) * inv_w;
    return float3(vx, vy, vz);
}

float3 view_pos_from_px(int2 px, float2 inv_depth_dim, out float out_depth)
{
    float2 uv_c = (float2(px) + 0.5f) * inv_depth_dim;
    out_depth = g_depth.Load(int3(px, 0)).r;
    return view_pos_from_uv_depth(uv_c, out_depth);
}

float fast_acos(float x)
{
    float ax = abs(x);
    float res = (-0.0187293f * ax + 0.0742610f) * ax - 0.2121144f;
    res = res * ax + 1.5707288f;
    res *= sqrt(saturate(1.0f - ax));
    return (x < 0.0f) ? (k_pi - res) : res;
}

float ign(float2 p)
{
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float radius = ao_parameters.x;
    if (radius <= 0.0f)
        return float4(1.0f, 1.0f, 1.0f, filter_parameters.x);

    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    float2 depth_dim = float2(float(max(dw, 1u)), float(max(dh, 1u)));
    float2 inv_depth_dim = 1.0f / depth_dim;
    int2 max_px = int2(int(max(dw, 1u)) - 1, int(max(dh, 1u)) - 1);
    int2 center_px = clamp(int2(uv * depth_dim), int2(0, 0), max_px);

    float center_d = 1.0f;
    float3 P = view_pos_from_px(center_px, inv_depth_dim, center_d);
    if (center_d >= 0.9999f)
        return float4(1.0f, 1.0f, 1.0f, filter_parameters.x);

    float2 vp = max(viewport.xy, float2(1.0f, 1.0f));
    float2 texel = float2(1.0f / vp.x, 1.0f / vp.y);
    float center_z = P.z;
    if (center_z <= 1e-4f)
        return float4(1.0f, 1.0f, 1.0f, filter_parameters.x);

    float2 inv_focal = abs(float2(inverse_projection[0][0], inverse_projection[1][1]));
    float2 screen_radius_px = 0.5f * radius * vp / max(center_z * inv_focal, float2(1e-4f, 1e-4f));
    float max_px_r = max(screen_radius_px.x, screen_radius_px.y);
    if (max_px_r < 1.25f)
        return float4(1.0f, 1.0f, 1.0f, filter_parameters.x);

    float dist_fade = saturate((max_px_r - 1.25f) / 1.5f);
    float2 clamped_radius_px = min(screen_radius_px, float2(48.0f, 48.0f));

    // 5-tap min-discontinuity view-space normal reconstruction at exact full-res depth texel centers.
    // Normalize dPdx/dPdy before cross() so close surfaces (z < 0.5m) at high resolutions never underflow.
    bool valid_l = (center_px.x > 0);
    bool valid_r = (center_px.x < max_px.x);
    bool valid_t = (center_px.y > 0);
    bool valid_b = (center_px.y < max_px.y);

    float d_tmp = 0.0f;
    float3 P_l = valid_l ? view_pos_from_px(center_px - int2(1, 0), inv_depth_dim, d_tmp) : P;
    float3 P_r = valid_r ? view_pos_from_px(center_px + int2(1, 0), inv_depth_dim, d_tmp) : P;
    float3 P_t = valid_t ? view_pos_from_px(center_px - int2(0, 1), inv_depth_dim, d_tmp) : P;
    float3 P_b = valid_b ? view_pos_from_px(center_px + int2(0, 1), inv_depth_dim, d_tmp) : P;

    float3 dPdx = (!valid_l) ? (P_r - P)
                : (!valid_r) ? (P - P_l)
                : ((abs(P_r.z - P.z) < abs(P.z - P_l.z)) ? (P_r - P) : (P - P_l));
    float3 dPdy = (!valid_t) ? (P_b - P)
                : (!valid_b) ? (P - P_t)
                : ((abs(P_b.z - P.z) < abs(P.z - P_t.z)) ? (P_b - P) : (P - P_t));

    // Reject isolated 1-2px thin-foliage depth spikes where both neighbors on an axis jump sharply in Z.
    float min_dz_x = (valid_l && valid_r) ? min(abs(P_r.z - P.z), abs(P.z - P_l.z)) : 0.0f;
    float min_dz_y = (valid_t && valid_b) ? min(abs(P_b.z - P.z), abs(P.z - P_t.z)) : 0.0f;
    float spike_dz = max(min_dz_x, min_dz_y);
    float surface_cont = 1.0f - smoothstep(max(center_z * 0.04f, 0.08f), max(center_z * 0.12f, 0.25f), spike_dz);
    if (surface_cont <= 0.01f)
        return float4(1.0f, 1.0f, 1.0f, filter_parameters.x);

    float3 V = normalize(-P);
    float lx = length(dPdx);
    float ly = length(dPdy);
    float3 tx = (lx > 1e-7f) ? (dPdx / lx) : float3(1.0f, 0.0f, 0.0f);
    float3 ty = (ly > 1e-7f) ? (dPdy / ly) : float3(0.0f, -1.0f, 0.0f);
    float3 N = cross(tx, ty);
    float n_len2 = dot(N, N);
    N = (lx > 1e-7f && ly > 1e-7f && n_len2 > 1e-6f) ? (N * rsqrt(n_len2)) : V;
    if (dot(N, V) < 0.0f)
        N = -N;

    float bias = ao_parameters.y;
    float strength = ao_parameters.z;
    int quality = int(round(ao_parameters.w));
    int num_slices = (quality >= 3) ? 3 : 2;
    int num_steps  = (quality >= 2) ? 4 : 3;

    float falloff_start = radius * clamp(source_bounds.w, 0.1f, 0.95f);
    float inv_falloff_range = 1.0f / max(radius - falloff_start, 1e-4f);
    float inv_bias = 1.0f / max(bias, 1e-4f);

    float frame_idx = source_bounds.z;
    float2 jitter_pos = pos.xy + frame_idx * float2(5.588238f, 5.588238f);
    float noise_slice = ign(jitter_pos);
    float noise_step  = ign(jitter_pos + float2(17.0f, 31.0f));
    float2 center_uv = (float2(center_px) + 0.5f) * inv_depth_dim;

    float vis_sum = 0.0f;
    float unocc_sum = 0.0f;

    for (int s = 0; s < num_slices; ++s)
    {
        float phi = (float(s) + noise_slice) * (k_pi / float(num_slices));
        float2 omega = float2(cos(phi), sin(phi));

        // +omega in top-down UV maps to (+omega.x, -omega.y, 0) in LH view space (+Y up)
        float3 slice_dir_vs = float3(omega.x, -omega.y, 0.0f);
        float3 ortho_dir = slice_dir_vs - dot(slice_dir_vs, V) * V;
        float ortho_len = length(ortho_dir);
        if (ortho_len < 1e-5f)
            continue;
        float3 tangent = ortho_dir / ortho_len;
        float3 axis = normalize(cross(tangent, V));

        float3 proj_N = N - axis * dot(N, axis);
        float proj_N_len = length(proj_N);
        if (proj_N_len < 1e-5f)
            continue;
        float3 proj_N_unit = proj_N / proj_N_len;

        float cos_n = clamp(dot(proj_N_unit, V), 0.0f, 1.0f);
        float sin_n = clamp(dot(proj_N_unit, tangent), -1.0f, 1.0f);
        float n = atan2(sin_n, cos_n);

        float cos_h_pos = -1.0f;
        float cos_h_neg = -1.0f;

        for (int j = 0; j < num_steps; ++j)
        {
            float t = (float(j) + 0.25f + 0.75f * noise_step) / float(num_steps);
            float2 step_px = max(float2(1.0f, 1.0f), clamped_radius_px * (t * t));
            float2 uv_off = omega * step_px * texel;

            // +omega direction
            float2 uv_p = center_uv + uv_off;
            if (all(uv_p >= 0.0f) && all(uv_p <= 1.0f))
            {
                int2 px_p = clamp(int2(uv_p * depth_dim), int2(0, 0), max_px);
                float d_p = 1.0f;
                float3 P_p = view_pos_from_px(px_p, inv_depth_dim, d_p);
                if (d_p < 0.9999f)
                {
                    float3 H = P_p - P;
                    float d2 = dot(H, H);
                    float inv_dist = rsqrt(max(d2, 1e-10f));
                    float dist = d2 * inv_dist;
                    float falloff = saturate((radius - dist) * inv_falloff_range);
                    float height = dot(H, N);
                    float bias_w = saturate((height - bias) * inv_bias);
                    float w = falloff * bias_w;
                    if (w > 0.0f && d2 > 1e-10f)
                    {
                        float h_cos = lerp(-1.0f, dot(H, V) * inv_dist, w);
                        cos_h_pos = max(cos_h_pos, h_cos);
                    }
                }
            }

            // -omega direction
            float2 uv_m = center_uv - uv_off;
            if (all(uv_m >= 0.0f) && all(uv_m <= 1.0f))
            {
                int2 px_m = clamp(int2(uv_m * depth_dim), int2(0, 0), max_px);
                float d_m = 1.0f;
                float3 P_m = view_pos_from_px(px_m, inv_depth_dim, d_m);
                if (d_m < 0.9999f)
                {
                    float3 H = P_m - P;
                    float d2 = dot(H, H);
                    float inv_dist = rsqrt(max(d2, 1e-10f));
                    float dist = d2 * inv_dist;
                    float falloff = saturate((radius - dist) * inv_falloff_range);
                    float height = dot(H, N);
                    float bias_w = saturate((height - bias) * inv_bias);
                    float w = falloff * bias_w;
                    if (w > 0.0f && d2 > 1e-10f)
                    {
                        float h_cos = lerp(-1.0f, dot(H, V) * inv_dist, w);
                        cos_h_neg = max(cos_h_neg, h_cos);
                    }
                }
            }
        }

        float h_pos = min(fast_acos(clamp(cos_h_pos, -1.0f, 1.0f)), n + k_half_pi);
        float h_neg = min(fast_acos(clamp(cos_h_neg, -1.0f, 1.0f)), k_half_pi - n);
        h_pos = max(h_pos, 0.0f);
        h_neg = max(h_neg, 0.0f);

        float i_pos = 0.25f * (-cos(2.0f * h_pos - n) + cos_n + 2.0f * h_pos * sin_n);
        float i_neg = 0.25f * (-cos(2.0f * h_neg + n) + cos_n - 2.0f * h_neg * sin_n);

        vis_sum += proj_N_len * max(i_pos + i_neg, 0.0f);
        unocc_sum += proj_N_len * max(cos_n + n * sin_n, 1e-4f);
    }

    float visibility = (unocc_sum > 1e-4f) ? saturate(vis_sum / unocc_sum) : 1.0f;
    float occ = (1.0f - visibility) * dist_fade * surface_cont;
    if (filter_parameters.w > filter_parameters.z)
    {
        float fog_f = saturate((center_z - filter_parameters.z) / max(filter_parameters.w - filter_parameters.z, 1.0f));
        float fog_att = 1.0f - fog_f;
        occ *= fog_att * fog_att;
    }
    float ao = saturate(1.0f - occ * strength);
    return float4(ao, ao, ao, filter_parameters.x);
}
)";

char const* k_ao_bilateral_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_ao      : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_nearest : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_depth   : register(t2, space1);

[[vk::binding(0, 2)]] cbuffer ScreenEffectCB : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;          // xy: w, h; zw: 1/w, 1/h
    float4 source_bounds;
    float4 ao_parameters;
    float4 filter_parameters; // xy: step direction, z: rel depth sigma, w: kernel radius
};

float view_depth(float depth)
{
    float vz = inverse_projection[2][2] * depth + inverse_projection[2][3];
    float vw = inverse_projection[3][2] * depth + inverse_projection[3][3];
    return vz / max(abs(vw), 1e-6f);
}

static const float k_spatial_w[5] = { 1.0f, 0.8007374f, 0.4111123f, 0.1353353f, 0.0285655f };

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 center_ao = g_ao.Sample(g_nearest, uv);
    float center_d = g_depth.Sample(g_nearest, uv).r;
    if (center_d >= 0.9999f)
        return center_ao;

    float center_z = view_depth(center_d);
    float2 texel = viewport.zw;
    float2 dir = filter_parameters.xy;
    float depth_sigma = max(center_z * max(filter_parameters.z, 1e-4f), 0.02f);
    float inv_depth_sigma = 1.0f / depth_sigma;
    int radius = clamp(int(round(filter_parameters.w)), 1, 4);

    float sum = center_ao.r;
    float weight_sum = 1.0f;

    [unroll]
    for (int i = -4; i <= 4; ++i)
    {
        if (i == 0 || abs(i) > radius)
            continue;
        float2 sample_uv = saturate(uv + dir * float(i) * texel);
        float d_s = g_depth.Sample(g_nearest, sample_uv).r;
        if (d_s >= 0.9999f)
            continue;
        float z_s = view_depth(d_s);
        float dz = (z_s - center_z) * inv_depth_sigma;
        float w_z = exp2(-1.44269504f * dz * dz);
        float w_s = k_spatial_w[abs(i)];
        float w = w_s * w_z;
        sum += g_ao.Sample(g_nearest, sample_uv).r * w;
        weight_sum += w;
    }

    float ao = saturate(sum / max(weight_sum, 1e-5f));
    return float4(ao, ao, ao, center_ao.a);
}
)";

char const* k_sss_wetness_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_ao      : register(t2, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float3 compute_colored_ao(float ao, float3 albedo)
{
    float3 a = 2.0404f * albedo - 0.3324f;
    float3 b = -4.7951f * albedo + 0.6417f;
    float3 c = 2.7552f * albedo + 0.6903f;
    return max(ao.xxx, ((ao * a + b) * ao + c) * ao);
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 scene = g_scene.Sample(g_sampler, uv);
    float4 ao_sample = g_ao.Sample(g_sampler, uv);
    float ao = ao_sample.r;

    float wetness = saturate(filter.x);
    float puddle = saturate(filter.y);
    float ssr_int = saturate(filter.z);

    // Darken wet diffuse slightly with Activision colored AO, add SSR lobe from mirrored UV.
    // Preserve an ambient floor in already-dark shadows (matching R4 where L_ambient is unoccluded)
    // and avoid feeding dark shadowed radiance as zero-bounce albedo into colored AO.
    float scene_luma = dot(saturate(scene.rgb), float3(0.299f, 0.587f, 0.114f));
    float ao_eff = lerp(1.0f, ao, lerp(0.45f, 1.0f, smoothstep(0.02f, 0.16f, scene_luma)));
    float3 ao_rgb = compute_colored_ao(ao_eff, max(saturate(scene.rgb), float3(0.28f, 0.28f, 0.28f)));
    float3 wet_albedo = scene.rgb * lerp(1.0f, 0.72f, wetness) * ao_rgb;
    float2 refl_uv = float2(uv.x, saturate(1.0f - uv.y));
    float3 ssr_col = g_scene.Sample(g_sampler, refl_uv).rgb;
    float3 lit = lerp(wet_albedo, ssr_col, saturate(puddle * ssr_int));
    return float4(lit, scene.a);
}
)";

char const* k_ppe_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float2 dual = source_bounds.xy;
    float r = g_scene.Sample(g_sampler, saturate(uv + dual)).r;
    float g = g_scene.Sample(g_sampler, uv).g;
    float b = g_scene.Sample(g_sampler, saturate(uv - dual)).b;
    float3 col = float3(r, g, b);

    float luma = dot(col, float3(0.299f, 0.587f, 0.114f));
    col = lerp(col, float3(luma, luma, luma) * bloom.rgb, saturate(source_bounds.z));
    col = col * filter.rgb + float3(bloom.a, source_bounds.w, filter.a);
    return float4(saturate(col), 1.0f);
}
)";

char const* k_nvg_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float3 col = g_scene.Sample(g_sampler, uv).rgb;
    float mode = source_bounds.x;
    if (mode < 0.5f)
        return float4(col, 1.0f);

    float luma = dot(col, float3(0.299f, 0.587f, 0.114f));
    float gain = source_bounds.y;
    float vig_rad = max(source_bounds.z, 0.1f);
    float boosted = saturate(luma * gain + 0.08f);

    float3 phosphor = (mode > 3.5f)
        ? float3(0.72f, 0.90f, 1.00f)   // White Phosphor
        : float3(0.18f, 1.00f, 0.28f);  // Gen1..Gen3 Green

    float2 d = (uv - 0.5f) * 2.0f;
    float dist = length(d);
    float vignette = 1.0f - smoothstep(vig_rad * 0.78f, vig_rad * 1.15f, dist);
    float noise = frac(sin(dot(uv + filter.y, float2(12.9898f, 78.233f))) * 43758.5453f);
    float3 out_col = phosphor * boosted * vignette + (noise - 0.5f) * filter.x;
    return float4(saturate(out_col), 1.0f);
}
)";

} // namespace

vk_render_target_pair::~vk_render_target_pair()
{
    destroy();
}

bool vk_render_target_pair::create(vulkan_backend& backend, u32 width, u32 height, bool with_depth, rhi::format color_format, u32 samples)
{
    destroy();
    u32 const safe_w = std::max(1u, width);
    u32 const safe_h = std::max(1u, height);

    u32 desired = backend.clamp_msaa_samples(samples);
    while (desired > 1u
        && (!backend.supports_samples(color_format, desired)
            || (with_depth && !backend.supports_samples(rhi::format::d32_float, desired))))
    {
        desired >>= 1u;
    }

    u64 const vram = backend.device_local_memory_bytes();
    if (desired > 1u && vram > 0)
    {
        u64 const bpp = (color_format == rhi::format::r16g16b16a16_float ? 8ull : 4ull) + (with_depth ? 4ull : 0ull);
        u64 const max_msaa_bytes = vram / 12ull;
        while (desired > 1u && u64(safe_w) * u64(safe_h) * bpp * desired > max_msaa_bytes)
            desired >>= 1u;
    }

    for (u32 try_samples = std::max(1u, desired); ; try_samples >>= 1u)
    {
        m_backend = &backend;
        m_width = safe_w;
        m_height = safe_h;
        m_samples = try_samples;

        rhi::texture_desc cdesc;
        cdesc.type = rhi::texture_type::type_2d;
        cdesc.width = m_width;
        cdesc.height = m_height;
        cdesc.pixel_format = color_format;
        cdesc.usage = rhi::texture_usage::render_target;
        cdesc.samples = 1;
        m_color = backend.create_texture(cdesc, {});

        if (m_samples > 1u)
        {
            rhi::texture_desc msaa_cdesc = cdesc;
            msaa_cdesc.samples = m_samples;
            m_msaa_color = backend.create_texture(msaa_cdesc, {});
        }

        if (with_depth)
        {
            rhi::texture_desc ddesc;
            ddesc.type = rhi::texture_type::type_2d;
            ddesc.width = m_width;
            ddesc.height = m_height;
            ddesc.pixel_format = rhi::format::d32_float;
            ddesc.usage = rhi::texture_usage::depth_stencil;
            ddesc.samples = 1;
            m_depth = backend.create_texture(ddesc, {});

            if (m_samples > 1u)
            {
                rhi::texture_desc msaa_ddesc = ddesc;
                msaa_ddesc.samples = m_samples;
                m_msaa_depth = backend.create_texture(msaa_ddesc, {});
            }
        }

        bool const ok_msaa = (m_samples <= 1u)
            || (m_msaa_color != RHI_INVALID_HANDLE && (!with_depth || m_msaa_depth != RHI_INVALID_HANDLE));
        if (m_color != RHI_INVALID_HANDLE && (!with_depth || m_depth != RHI_INVALID_HANDLE) && ok_msaa)
            return true;

        destroy();
        if (try_samples <= 1u)
            return false;
    }
}

void vk_render_target_pair::destroy() noexcept
{
    if (m_backend)
    {
        if (m_msaa_depth != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(m_msaa_depth);
        if (m_msaa_color != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(m_msaa_color);
        if (m_depth != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(m_depth);
        if (m_color != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(m_color);
    }
    m_msaa_depth = RHI_INVALID_HANDLE;
    m_msaa_color = RHI_INVALID_HANDLE;
    m_depth = RHI_INVALID_HANDLE;
    m_color = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_width = m_height = 0;
    m_samples = 1;
}

void vk_render_target_pair::begin_pass(float clear_r, float clear_g, float clear_b, float clear_a)
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    bool const msaa = (m_samples > 1u && m_msaa_color != RHI_INVALID_HANDLE);
    if (msaa)
        m_backend->transition_texture(m_msaa_color, rhi::resource_state::render_target);
    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (m_depth != RHI_INVALID_HANDLE)
    {
        if (msaa && m_msaa_depth != RHI_INVALID_HANDLE)
            m_backend->transition_texture(m_msaa_depth, rhi::resource_state::depth_write);
        m_backend->transition_texture(m_depth, rhi::resource_state::depth_write);
    }

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = msaa ? m_msaa_color : m_color;
    ca.resolve_texture = msaa ? m_color : RHI_INVALID_HANDLE;
    ca.load = rhi::attachment_load::clear;
    ca.store = rhi::attachment_store::store;
    ca.clear[0] = clear_r;
    ca.clear[1] = clear_g;
    ca.clear[2] = clear_b;
    ca.clear[3] = clear_a;
    rp.colors.push_back(ca);

    if (m_depth != RHI_INVALID_HANDLE)
    {
        bool const msaa_d = (msaa && m_msaa_depth != RHI_INVALID_HANDLE);
        rp.depth.texture = msaa_d ? m_msaa_depth : m_depth;
        rp.depth.resolve_texture = msaa_d ? m_depth : RHI_INVALID_HANDLE;
        rp.depth.load = rhi::attachment_load::clear;
        rp.depth.store = rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass(rp);
}

void vk_render_target_pair::begin_pass_secondary(float clear_r, float clear_g, float clear_b, float clear_a,
    bool resolve_depth)
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    bool const msaa = (m_samples > 1u && m_msaa_color != RHI_INVALID_HANDLE);
    m_backend->transition_texture(msaa ? m_msaa_color : m_color, rhi::resource_state::render_target);
    if (m_depth != RHI_INVALID_HANDLE)
    {
        bool const msaa_d = (msaa && m_msaa_depth != RHI_INVALID_HANDLE);
        m_backend->transition_texture(msaa_d ? m_msaa_depth : m_depth, rhi::resource_state::depth_write);
        if (resolve_depth && msaa_d)
            m_backend->transition_texture(m_depth, rhi::resource_state::depth_write);
    }

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = msaa ? m_msaa_color : m_color;
    ca.load = rhi::attachment_load::clear;
    ca.store = rhi::attachment_store::store;
    ca.clear[0] = clear_r;
    ca.clear[1] = clear_g;
    ca.clear[2] = clear_b;
    ca.clear[3] = clear_a;
    rp.colors.push_back(ca);

    if (m_depth != RHI_INVALID_HANDLE)
    {
        bool const msaa_d = (msaa && m_msaa_depth != RHI_INVALID_HANDLE);
        rp.depth.texture = msaa_d ? m_msaa_depth : m_depth;
        if (resolve_depth && msaa_d)
            rp.depth.resolve_texture = m_depth;
        rp.depth.load = rhi::attachment_load::clear;
        rp.depth.store = rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass_secondary(rp);
}

void vk_render_target_pair::transition_depth_for_sampling()
{
    if (m_backend && m_depth != RHI_INVALID_HANDLE)
        m_backend->transition_texture(m_depth, rhi::resource_state::shader_resource);
}

bool vk_render_target_pair::begin_pass_secondary_inline(float clear_r, float clear_g, float clear_b, float clear_a)
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE || !m_backend->supports_inline_secondary())
        return false;

    bool const msaa = (m_samples > 1 && m_msaa_color != RHI_INVALID_HANDLE);
    if (msaa)
        m_backend->transition_texture(m_msaa_color, rhi::resource_state::render_target);
    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (m_depth != RHI_INVALID_HANDLE)
    {
        if (msaa && m_msaa_depth != RHI_INVALID_HANDLE)
            m_backend->transition_texture(m_msaa_depth, rhi::resource_state::depth_write);
        m_backend->transition_texture(m_depth, rhi::resource_state::depth_write);
    }

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = msaa ? m_msaa_color : m_color;
    ca.resolve_texture = msaa ? m_color : RHI_INVALID_HANDLE;
    ca.load = rhi::attachment_load::clear;
    ca.store = msaa ? rhi::attachment_store::discard : rhi::attachment_store::store;
    ca.clear[0] = clear_r;
    ca.clear[1] = clear_g;
    ca.clear[2] = clear_b;
    ca.clear[3] = clear_a;
    rp.colors.push_back(ca);

    if (m_depth != RHI_INVALID_HANDLE)
    {
        bool const msaa_d = (msaa && m_msaa_depth != RHI_INVALID_HANDLE);
        rp.depth.texture = msaa_d ? m_msaa_depth : m_depth;
        rp.depth.resolve_texture = msaa_d ? m_depth : RHI_INVALID_HANDLE;
        rp.depth.load = rhi::attachment_load::clear;
        rp.depth.store = msaa_d ? rhi::attachment_store::discard : rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass_secondary_inline(rp);
    return true;
}

void vk_render_target_pair::begin_pass_merged_inline(float clear_r, float clear_g, float clear_b, float clear_a)
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    bool const msaa = (m_samples > 1 && m_msaa_color != RHI_INVALID_HANDLE);
    if (msaa)
        m_backend->transition_texture(m_msaa_color, rhi::resource_state::render_target);
    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (m_depth != RHI_INVALID_HANDLE)
    {
        if (msaa && m_msaa_depth != RHI_INVALID_HANDLE)
            m_backend->transition_texture(m_msaa_depth, rhi::resource_state::depth_write);
        m_backend->transition_texture(m_depth, rhi::resource_state::depth_write);
    }

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = msaa ? m_msaa_color : m_color;
    ca.resolve_texture = msaa ? m_color : RHI_INVALID_HANDLE;
    ca.load = rhi::attachment_load::clear;
    ca.store = msaa ? rhi::attachment_store::discard : rhi::attachment_store::store;
    ca.clear[0] = clear_r;
    ca.clear[1] = clear_g;
    ca.clear[2] = clear_b;
    ca.clear[3] = clear_a;
    rp.colors.push_back(ca);

    if (m_depth != RHI_INVALID_HANDLE)
    {
        bool const msaa_d = (msaa && m_msaa_depth != RHI_INVALID_HANDLE);
        rp.depth.texture = msaa_d ? m_msaa_depth : m_depth;
        rp.depth.resolve_texture = msaa_d ? m_depth : RHI_INVALID_HANDLE;
        rp.depth.load = rhi::attachment_load::clear;
        rp.depth.store = msaa_d ? rhi::attachment_store::discard : rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass(rp);
}

void vk_render_target_pair::begin_pass_preserve()
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    bool const msaa = (m_samples > 1u && m_msaa_color != RHI_INVALID_HANDLE);
    if (msaa)
        m_backend->transition_texture(m_msaa_color, rhi::resource_state::render_target);
    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (m_depth != RHI_INVALID_HANDLE)
    {
        if (msaa && m_msaa_depth != RHI_INVALID_HANDLE)
            m_backend->transition_texture(m_msaa_depth, rhi::resource_state::depth_write);
        m_backend->transition_texture(m_depth, rhi::resource_state::depth_write);
    }

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = msaa ? m_msaa_color : m_color;
    ca.resolve_texture = msaa ? m_color : RHI_INVALID_HANDLE;
    ca.load = rhi::attachment_load::load;
    ca.store = msaa ? rhi::attachment_store::discard : rhi::attachment_store::store;
    rp.colors.push_back(ca);

    if (m_depth != RHI_INVALID_HANDLE)
    {
        bool const msaa_d = (msaa && m_msaa_depth != RHI_INVALID_HANDLE);
        rp.depth.texture = msaa_d ? m_msaa_depth : m_depth;
        rp.depth.resolve_texture = msaa_d ? m_depth : RHI_INVALID_HANDLE;
        rp.depth.load = rhi::attachment_load::load;
        rp.depth.store = msaa_d ? rhi::attachment_store::discard : rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass(rp);
}

void vk_render_target_pair::begin_color_only_preserve()
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (m_depth != RHI_INVALID_HANDLE)
        m_backend->transition_texture(m_depth, rhi::resource_state::depth_read);

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = m_color;
    ca.load = rhi::attachment_load::load;
    ca.store = rhi::attachment_store::store;
    rp.colors.push_back(ca);
    m_backend->begin_render_pass(rp);
}

void vk_render_target_pair::begin_pass_with_read_only_depth(
    rhi::rhi_texture_handle external_depth,
    float clear_r, float clear_g, float clear_b, float clear_a)
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (external_depth != RHI_INVALID_HANDLE)
        m_backend->transition_texture(external_depth, rhi::resource_state::depth_read);

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = m_color;
    ca.load = rhi::attachment_load::clear;
    ca.store = rhi::attachment_store::store;
    ca.clear[0] = clear_r;
    ca.clear[1] = clear_g;
    ca.clear[2] = clear_b;
    ca.clear[3] = clear_a;
    rp.colors.push_back(ca);

    if (external_depth != RHI_INVALID_HANDLE)
    {
        rp.depth.texture = external_depth;
        rp.depth.load = rhi::attachment_load::load;
        rp.depth.store = rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass(rp);
}

void vk_render_target_pair::begin_pass_with_cleared_depth(
    rhi::rhi_texture_handle external_depth,
    bool preserve_color)
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;

    m_backend->transition_texture(m_color, rhi::resource_state::render_target);
    if (external_depth != RHI_INVALID_HANDLE)
        m_backend->transition_texture(external_depth, rhi::resource_state::depth_write);

    rhi::render_pass_desc rp;
    rhi::color_attachment ca;
    ca.texture = m_color;
    ca.load = preserve_color ? rhi::attachment_load::load : rhi::attachment_load::clear;
    ca.store = rhi::attachment_store::store;
    ca.clear[0] = 0.0f;
    ca.clear[1] = 0.0f;
    ca.clear[2] = 0.0f;
    ca.clear[3] = 1.0f;
    rp.colors.push_back(ca);

    if (external_depth != RHI_INVALID_HANDLE)
    {
        rp.depth.texture = external_depth;
        rp.depth.load = rhi::attachment_load::clear;
        rp.depth.store = rhi::attachment_store::store;
        rp.depth.clear_depth = 1.0f;
    }
    m_backend->begin_render_pass(rp);
    m_backend->set_viewport(0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height));
    m_backend->set_scissor(0, 0, m_width, m_height);
}

void vk_render_target_pair::end_pass_for_sampling()
{
    if (!m_backend || m_color == RHI_INVALID_HANDLE)
        return;
    m_backend->end_render_pass();
    m_backend->transition_texture(m_color, rhi::resource_state::shader_resource);
    if (m_depth != RHI_INVALID_HANDLE)
        m_backend->transition_texture(m_depth, rhi::resource_state::depth_read);
}

vk_postprocess_stack::~vk_postprocess_stack()
{
    shutdown();
}

bool vk_postprocess_stack::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";

    auto comp = [&](char const* src, rhi::shader_stage stage)
    {
        auto r = compiler.compile(src, stage, opts);
        if (!r.success)
            throw std::runtime_error("Postprocess HLSL compilation failed: " + r.error_log);
        return backend.create_shader(stage, r.bytecode.data(), r.bytecode.size() * sizeof(u32), "main");
    };

    m_fs_vs = comp(k_fullscreen_vs_hlsl, rhi::shader_stage::vertex);
    m_menu_ps = comp(k_menu_composite_ps_hlsl, rhi::shader_stage::pixel);
    m_pip_ps = comp(k_pip_composite_ps_hlsl, rhi::shader_stage::pixel);
    m_ssao_ps = comp(k_ssao_ps_hlsl, rhi::shader_stage::pixel);
    m_gtao_ps = comp(k_gtao_ps_hlsl, rhi::shader_stage::pixel);
    m_ao_blur_ps = comp(k_ao_bilateral_ps_hlsl, rhi::shader_stage::pixel);
    m_sss_ps = comp(k_sss_wetness_ps_hlsl, rhi::shader_stage::pixel);
    m_ppe_ps = comp(k_ppe_ps_hlsl, rhi::shader_stage::pixel);
    m_nvg_ps = comp(k_nvg_ps_hlsl, rhi::shader_stage::pixel);
    m_bloom_extract_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float2 texel = filter.zw;
    float3 c0 = g_scene.Sample(g_sampler, saturate(uv + float2(-texel.x, -texel.y))).rgb;
    float3 c1 = g_scene.Sample(g_sampler, saturate(uv + float2(+texel.x, -texel.y))).rgb;
    float3 c2 = g_scene.Sample(g_sampler, saturate(uv + float2(-texel.x, +texel.y))).rgb;
    float3 c3 = g_scene.Sample(g_sampler, saturate(uv + float2(+texel.x, +texel.y))).rgb;
    float3 avg = (c0 + c1 + c2 + c3) * 0.25f;
    float luma = dot(avg, float3(0.299f, 0.587f, 0.114f));
    float hi = max(luma - filter.x, 0.0f) * filter.y;
    float scale = hi / max(luma, 1e-4f);
    return float4(avg * scale, 1.0f);
}
)", rhi::shader_stage::pixel);

    m_lum_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float inv_tm = 1.0f / max(filter.x, 0.25f);
    float2 cell = viewport.zw;
    float log_sum = 0.0f;
    static const float k_offs[4] = {-0.375f, -0.125f, 0.125f, 0.375f};
    [unroll]
    for (int iy = 0; iy < 4; ++iy)
    {
        [unroll]
        for (int ix = 0; ix < 4; ++ix)
        {
            float2 s_uv = saturate(uv + float2(k_offs[ix], k_offs[iy]) * cell);
            float3 col = g_scene.SampleLevel(g_sampler, s_uv, 0).rgb;
            float y = clamp(dot(col, float3(0.299f, 0.587f, 0.114f)), 0.0f, 0.94f);
            float x = 1.445f * ((y - 1.0f) + sqrt((1.0f - y) * (1.0f - y) + y * (4.0f / 2.89f)));
            float hdr = clamp(max(x, 0.0f) * inv_tm, 0.015625f, 1.0f);
            log_sum += log2(hdr);
        }
    }
    float avg_log2 = log_sum * (1.0f / 16.0f);
    float enc = saturate((avg_log2 + 6.0f) * (1.0f / 6.0f));
    return float4(enc, enc, enc, 1.0f);
}
)", rhi::shader_stage::pixel);

    m_bloom_blur_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_src     : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter; // W[1], W[2], W[3], W[4]
    float4 bloom;  // W[5], W[6], W[7], W[0]
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float2 step_uv = source_bounds.xy;
    float3 acc = g_src.Sample(g_sampler, uv).rgb * bloom.w;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 1.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 1.0f)).rgb) * filter.x;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 2.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 2.0f)).rgb) * filter.y;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 3.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 3.0f)).rgb) * filter.z;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 4.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 4.0f)).rgb) * filter.w;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 5.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 5.0f)).rgb) * bloom.x;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 6.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 6.0f)).rgb) * bloom.y;
    acc += (g_src.Sample(g_sampler, saturate(uv + step_uv * 7.0f)).rgb
          + g_src.Sample(g_sampler, saturate(uv - step_uv * 7.0f)).rgb) * bloom.z;
    return float4(acc, 1.0f);
}
)", rhi::shader_stage::pixel);

    m_r4_combine2_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene      : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler    : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_bloom      : register(t2, space1);
[[vk::binding(3, 1)]] Texture2D<float4> g_distortion : register(t3, space1);
[[vk::binding(4, 1)]] Texture2D<float4> g_depth      : register(t4, space1);

[[vk::binding(0, 2)]] cbuffer ScreenEffectCB : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;
    float4 source_bounds;
    float4 ao_parameters;
    float4 filter_parameters;
};

float3 srgb_to_linear_exact(float3 c)
{
    c = saturate(c);
    float3 lo = c / 12.92f;
    float3 hi = pow((c + 0.055f) / 1.055f, 2.4f);
    return lerp(lo, hi, step(0.04045f, c));
}

float3 sample_edge_aa(float2 uv, float2 rcp, int quality)
{
    float3 rgbM = g_scene.SampleLevel(g_sampler, uv, 0).rgb;
    float3 luma_w = float3(0.299f, 0.587f, 0.114f);
    float lumaM = dot(rgbM, luma_w);
    float lumaN = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2( 0.0f, -rcp.y)), 0).rgb, luma_w);
    float lumaS = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2( 0.0f,  rcp.y)), 0).rgb, luma_w);
    float lumaE = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2( rcp.x,  0.0f)), 0).rgb, luma_w);
    float lumaW = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2(-rcp.x,  0.0f)), 0).rgb, luma_w);

    float luma_min = min(lumaM, min(min(lumaN, lumaS), min(lumaE, lumaW)));
    float luma_max = max(lumaM, max(max(lumaN, lumaS), max(lumaE, lumaW)));
    float luma_range = luma_max - luma_min;
    float min_thresh = (quality >= 4) ? 0.0312f : (quality == 3 ? 0.0416f : (quality == 2 ? 0.0625f : 0.0833f));
    float rel_thresh = (quality >= 4) ? 0.063f  : (quality == 3 ? 0.090f  : (quality == 2 ? 0.125f  : 0.166f));
    if (luma_range < max(min_thresh, luma_max * rel_thresh))
        return rgbM;

    float lumaNW = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2(-rcp.x, -rcp.y)), 0).rgb, luma_w);
    float lumaNE = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2( rcp.x, -rcp.y)), 0).rgb, luma_w);
    float lumaSW = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2(-rcp.x,  rcp.y)), 0).rgb, luma_w);
    float lumaSE = dot(g_scene.SampleLevel(g_sampler, saturate(uv + float2( rcp.x,  rcp.y)), 0).rgb, luma_w);

    float lumaNS = lumaN + lumaS;
    float lumaWE = lumaW + lumaE;
    float edge_h = abs(-2.0f * lumaW + lumaNW + lumaSW) + abs(-2.0f * lumaM + lumaNS) * 2.0f + abs(-2.0f * lumaE + lumaNE + lumaSE);
    float edge_v = abs(-2.0f * lumaN + lumaNW + lumaNE) + abs(-2.0f * lumaM + lumaWE) * 2.0f + abs(-2.0f * lumaS + lumaSW + lumaSE);
    bool is_horiz = (edge_h >= edge_v);

    float luma1 = is_horiz ? lumaN : lumaW;
    float luma2 = is_horiz ? lumaS : lumaE;
    float grad1 = luma1 - lumaM;
    float grad2 = luma2 - lumaM;
    bool is1_steepest = abs(grad1) >= abs(grad2);
    float grad_scaled = 0.25f * max(abs(grad1), abs(grad2));

    float step_len = is_horiz ? rcp.y : rcp.x;
    float luma_local_avg = 0.0f;
    if (is1_steepest)
    {
        step_len = -step_len;
        luma_local_avg = 0.5f * (luma1 + lumaM);
    }
    else
    {
        luma_local_avg = 0.5f * (luma2 + lumaM);
    }

    float2 cur_uv = uv;
    if (is_horiz) cur_uv.y += step_len * 0.5f;
    else          cur_uv.x += step_len * 0.5f;

    float2 offset = is_horiz ? float2(rcp.x, 0.0f) : float2(0.0f, rcp.y);
    float2 uv1 = cur_uv - offset;
    float2 uv2 = cur_uv + offset;
    float luma_end1 = dot(g_scene.SampleLevel(g_sampler, saturate(uv1), 0).rgb, luma_w) - luma_local_avg;
    float luma_end2 = dot(g_scene.SampleLevel(g_sampler, saturate(uv2), 0).rgb, luma_w) - luma_local_avg;
    bool reached1 = abs(luma_end1) >= grad_scaled;
    bool reached2 = abs(luma_end2) >= grad_scaled;
    bool reached_both = reached1 && reached2;
    if (!reached1) uv1 -= offset;
    if (!reached2) uv2 += offset;

    if (!reached_both)
    {
        int max_steps = (quality >= 4) ? 12 : (quality == 3 ? 8 : (quality == 2 ? 5 : 3));
        for (int i = 0; i < max_steps; ++i)
        {
            if (!reached1)
                luma_end1 = dot(g_scene.SampleLevel(g_sampler, saturate(uv1), 0).rgb, luma_w) - luma_local_avg;
            if (!reached2)
                luma_end2 = dot(g_scene.SampleLevel(g_sampler, saturate(uv2), 0).rgb, luma_w) - luma_local_avg;
            reached1 = abs(luma_end1) >= grad_scaled;
            reached2 = abs(luma_end2) >= grad_scaled;
            reached_both = reached1 && reached2;
            if (!reached1) uv1 -= offset;
            if (!reached2) uv2 += offset;
            if (reached_both) break;
        }
    }

    float dist1 = is_horiz ? (uv.x - uv1.x) : (uv.y - uv1.y);
    float dist2 = is_horiz ? (uv2.x - uv.x) : (uv2.y - uv.y);
    bool is_dir1 = dist1 < dist2;
    float dist_min = min(dist1, dist2);
    float span = dist1 + dist2;
    bool good_span = ((is_dir1 ? luma_end1 : luma_end2) < 0.0f) != (lumaM < luma_local_avg);
    float pixel_offset = good_span ? (-dist_min / max(span, 1e-4f) + 0.5f) : 0.0f;

    float2 final_uv = uv;
    if (is_horiz) final_uv.y += pixel_offset * step_len;
    else          final_uv.x += pixel_offset * step_len;
    return g_scene.SampleLevel(g_sampler, saturate(final_uv), 0).rgb;
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 img_corr   = inverse_projection[0];
    float4 img_cg_pp  = inverse_projection[1];
    float4 ppe_bounds = inverse_projection[2];
    float4 ppe_base   = inverse_projection[3];
    float4 ppe_gray   = ao_parameters;
    float4 combine_p  = filter_parameters;

    float2 sample_uv = uv;
    if (source_bounds.x > 0.0001f)
    {
        float2 dist_raw = g_distortion.SampleLevel(g_sampler, uv, 0).rg - (127.0f / 255.0f);
        float2 offset = dist_raw * source_bounds.x;
        if (dot(offset, offset) > 1e-8f)
        {
            float2 candidate = saturate(uv + offset);
            bool accept = true;
            if (source_bounds.y > 0.5f)
            {
                uint dw = 1, dh = 1;
                g_depth.GetDimensions(dw, dh);
                int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
                int2 px_orig = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
                int2 px_off  = clamp(int2(candidate * float2(dw, dh)), int2(0, 0), max_px);
                float d_orig = g_depth.Load(int3(px_orig, 0)).r;
                float d_off  = g_depth.Load(int3(px_off, 0)).r;
                float2 dist_off = g_distortion.SampleLevel(g_sampler, candidate, 0).rg - (127.0f / 255.0f);
                if ((d_off + 0.001f < d_orig) && (dot(dist_off, dist_off) < 2.5e-5f))
                    accept = false;
            }
            if (accept)
                sample_uv = candidate;
        }
    }

    float3 col;
    if (img_cg_pp.w > 0.5f)
    {
        float2 dual = ppe_bounds.xy;
        float r = g_scene.Sample(g_sampler, saturate(sample_uv + dual)).r;
        float g = g_scene.Sample(g_sampler, sample_uv).g;
        float b = g_scene.Sample(g_sampler, saturate(sample_uv - dual)).b;
        col = float3(r, g, b);
    }
    else
    {
        int aa_q = int(round(combine_p.y));
        col = (aa_q > 0) ? sample_edge_aa(sample_uv, combine_p.zw, aa_q) : g_scene.Sample(g_sampler, sample_uv).rgb;
    }

    float3 bloom = g_bloom.Sample(g_sampler, sample_uv).rgb * combine_p.x;
    float3 img = 1.0f - (1.0f - saturate(col)) * (1.0f - saturate(bloom));

    if (img_cg_pp.w > 0.5f)
    {
        float luma_p = dot(img, float3(0.299f, 0.587f, 0.114f));
        img = lerp(img, float3(luma_p, luma_p, luma_p) * ppe_gray.rgb, saturate(ppe_bounds.z));
        img = img * ppe_base.rgb + float3(ppe_gray.w, ppe_bounds.w, ppe_base.w);
    }

    // R4 img_corrections
    img = saturate(img * img_corr.x);
    float luma = dot(img, float3(0.299f, 0.587f, 0.114f));
    img = lerp(luma.xxx, img, img_corr.z);
    img = saturate(img + img_cg_pp.xyz * luma);
    if (abs(img_corr.y - 1.0f) > 0.001f)
        img = pow(max(img, 0.0f), 1.0f / max(img_corr.y, 0.01f));

    if (img_corr.w > 0.5f)
        img = srgb_to_linear_exact(img);
    return float4(img, 1.0f);
}
)", rhi::shader_stage::pixel);

    m_dof_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(4, 1)]] Texture2D<float4> g_depth   : register(t4, space1);

[[vk::binding(0, 2)]] cbuffer ScreenEffectCB : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;
    float4 source_bounds;     // x: near_dist, y: focus_dist, z: far_dist, w: sky_dist
    float4 ao_parameters;     // x: kernel_radius, y: aspect_x, z: texel_x, w: texel_y
    float4 filter_parameters; // reserved
};

float dof_view_depth(float d)
{
    if (d >= 0.9999f)
        return source_bounds.w;
    float4 v = mul(inverse_projection, float4(0.0f, 0.0f, d, 1.0f));
    return abs(v.z / (abs(v.w) > 1e-6f ? v.w : 1.0f));
}

float calc_coc(float z)
{
    float near_d = source_bounds.x;
    float focus_d = source_bounds.y;
    float far_d = source_bounds.z;
    float near_blur = (focus_d > near_d + 0.01f && z < focus_d)
        ? saturate((focus_d - z) / max(focus_d - near_d, 0.01f))
        : 0.0f;
    float far_blur = (far_d > focus_d + 0.01f && z > focus_d)
        ? saturate((z - focus_d) / max(far_d - focus_d, 0.01f))
        : 0.0f;
    return max(near_blur, far_blur) * ao_parameters.x;
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 center_col = g_scene.SampleLevel(g_sampler, uv, 0);
    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
    int2 px = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
    float center_z = dof_view_depth(g_depth.Load(int3(px, 0)).r);
    float center_coc = calc_coc(center_z);
    if (center_coc <= 0.025f)
        return center_col;

    // 12-tap Vogel bokeh disc
    static const float2 k_taps[12] = {
        float2( 0.288f,  0.000f),
        float2(-0.369f,  0.333f),
        float2( 0.052f, -0.642f),
        float2( 0.501f,  0.541f),
        float2(-0.819f, -0.068f),
        float2( 0.577f, -0.666f),
        float2( 0.072f,  0.946f),
        float2(-0.777f, -0.630f),
        float2( 0.996f,  0.088f),
        float2(-0.464f,  0.886f),
        float2(-0.331f, -0.944f),
        float2( 0.892f, -0.452f)
    };

    float2 radius_uv = float2(ao_parameters.z, ao_parameters.w) * (center_coc * 14.0f);
    float3 acc = center_col.rgb;
    float weight_sum = 1.0f;
    for (int i = 0; i < 12; ++i)
    {
        float2 suv = saturate(uv + k_taps[i] * radius_uv);
        int2 spx = clamp(int2(suv * float2(dw, dh)), int2(0, 0), max_px);
        float sz = dof_view_depth(g_depth.Load(int3(spx, 0)).r);
        float scoc = calc_coc(sz);
        // Prevent crisp foreground from bleeding onto blurred background
        float w = (sz < center_z - 0.15f) ? saturate(scoc / max(center_coc, 0.001f)) : 1.0f;
        acc += g_scene.SampleLevel(g_sampler, suv, 0).rgb * w;
        weight_sum += w;
    }
    return float4(acc / max(weight_sum, 1e-4f), center_col.a);
}
)", rhi::shader_stage::pixel);

    m_mblur_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(4, 1)]] Texture2D<float4> g_depth   : register(t4, space1);

[[vk::binding(0, 2)]] cbuffer TemporalCB : register(b0, space2)
{
    row_major float4x4 inverse_view_projection;
    row_major float4x4 previous_view_projection;
    float4 viewport;      // xy: w, h; zw: 1/w, 1/h
    float4 source_bounds; // xy: min uv, zw: max uv
    float4 filter;        // x: intensity, y: sample_count, z: max_blur_uv
    float4 temporal;      // reserved
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 center = g_scene.SampleLevel(g_sampler, uv, 0);
    if (filter.x <= 0.001f)
        return center;

    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
    int2 px = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
    float depth = g_depth.Load(int3(px, 0)).r;

    float4 world_h = mul(inverse_view_projection, float4(uv * 2.0f - 1.0f, depth, 1.0f));
    float4 world_p = float4(world_h.xyz / (abs(world_h.w) > 1e-6f ? world_h.w : 1.0f), 1.0f);
    float4 prev_h = mul(previous_view_projection, world_p);
    if (prev_h.w <= 1e-4f)
        return center;

    float2 prev_uv = (prev_h.xy / prev_h.w) * 0.5f + 0.5f;
    float2 vel = (uv - prev_uv) * filter.x;
    if (depth >= 0.9999f)
        vel *= 0.35f;

    float speed = length(vel);
    if (speed < 0.0004f)
        return center;

    float max_blur = max(filter.z, 0.005f);
    if (speed > max_blur)
        vel *= (max_blur / speed);

    int samples = clamp(int(round(filter.y)), 4, 16);
    float3 acc = center.rgb;
    float inv_n = 1.0f / float(samples);
    for (int i = 1; i < samples; ++i)
    {
        float t = (float(i) * inv_n - 0.5f);
        acc += g_scene.SampleLevel(g_sampler, saturate(uv + vel * t), 0).rgb;
    }
    return float4(acc * inv_n, center.a);
}
)", rhi::shader_stage::pixel);

    m_sunshafts_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(4, 1)]] Texture2D<float4> g_depth   : register(t4, space1);

[[vk::binding(0, 2)]] cbuffer ScreenEffectCB : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;          // xy: w, h; zw: 1/w, 1/h
    float4 source_bounds;     // xy: sun_uv, z: sun_visibility, w: intensity
    float4 ao_parameters;     // rgb: sun_color, w: length
    float4 filter_parameters; // x: radius, y: mode (1=vol, 2=ss, 3=comb), z: quality (1..3), w: aspect
};

float ss_view_depth(float d)
{
    if (d >= 0.9995f)
        return 250.0f;
    float4 v = mul(inverse_projection, float4(0.0f, 0.0f, d, 1.0f));
    return abs(v.z / (abs(v.w) > 1e-6f ? v.w : 1.0f));
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    bool scatter_only = (filter_parameters.y < 0.0f);
    float4 base_col = scatter_only ? float4(0.0f, 0.0f, 0.0f, 0.0f) : g_scene.SampleLevel(g_sampler, uv, 0);
    float intensity = source_bounds.w * source_bounds.z;
    int mode = int(round(abs(filter_parameters.y)));
    if (intensity <= 0.001f || mode <= 0)
        return base_col;

    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));

    float2 sun_uv = source_bounds.xy;
    float2 to_sun = sun_uv - uv;
    float aspect = max(filter_parameters.w, 0.25f);
    float2 corr_delta = float2(to_sun.x * aspect, to_sun.y);
    float dist_to_sun = length(corr_delta);

    float shaft_radius = max(filter_parameters.x, 0.25f);
    float radial_mask = saturate(1.0f - dist_to_sun / (1.35f * shaft_radius));
    radial_mask *= radial_mask;
    if (scatter_only && mode == 2 && radial_mask <= 0.001f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float jitter = frac(52.9829189f * frac(dot(pos.xy, float2(0.06711056f, 0.00583715f))));
    int quality = clamp(int(round(filter_parameters.z)), 1, 3);
    int steps = (quality >= 3) ? 24 : (quality == 2 ? 16 : 10);
    float shaft_len = clamp(ao_parameters.w, 0.2f, 1.5f);

    float3 shafts = float3(0.0f, 0.0f, 0.0f);
    float open_frac_accum = 0.0f;

    // Screen-space radial occlusion march (mode == 2 or 3)
    if (mode == 2 || mode == 3)
    {
        float2 step_uv = to_sun * (shaft_len / float(steps));
        float2 cur_uv = uv + step_uv * jitter;
        float decay = 1.0f;
        float decay_rate = (quality >= 3) ? 0.94f : (quality == 2 ? 0.915f : 0.88f);
        float3 accum = float3(0.0f, 0.0f, 0.0f);
        float wsum = 0.0f;
        for (int i = 0; i < steps; ++i)
        {
            if (cur_uv.x < 0.0f || cur_uv.x > 1.0f || cur_uv.y < 0.0f || cur_uv.y > 1.0f)
                break;
            int2 spx = clamp(int2(cur_uv * float2(dw, dh)), int2(0, 0), max_px);
            float sd = g_depth.Load(int3(spx, 0)).r;
            float sky_mask = smoothstep(0.9985f, 0.9999f, sd);
            if (mode == 3)
                open_frac_accum += smoothstep(0.995f, 0.9999f, sd);
            if (sky_mask > 0.001f)
            {
                float3 sc = g_scene.SampleLevel(g_sampler, cur_uv, 0).rgb;
                accum += sc * (sky_mask * decay);
            }
            wsum += decay;
            decay *= decay_rate;
            cur_uv += step_uv;
        }
        float3 ss_col = (accum / max(wsum, 1e-4f)) * ao_parameters.rgb;
        shafts += ss_col * radial_mask * (mode == 3 ? 0.65f : 1.0f);
    }

    // Volumetric scattering component (mode == 1 or 3)
    if (mode == 1 || mode == 3)
    {
        int2 cpx = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
        float view_z = ss_view_depth(g_depth.Load(int3(cpx, 0)).r);
        float depth_scatter = 1.0f - exp(-min(view_z, 180.0f) * 0.018f);

        float open_frac = 0.0f;
        if (mode == 3)
        {
            open_frac = open_frac_accum / float(steps);
        }
        else
        {
            int vsteps = max(8, steps / 2);
            float2 vstep = to_sun * (0.85f * shaft_len / float(vsteps));
            float2 cuv = uv + vstep * jitter;
            for (int i = 0; i < vsteps; ++i)
            {
                if (cuv.x < 0.0f || cuv.x > 1.0f || cuv.y < 0.0f || cuv.y > 1.0f)
                    break;
                int2 spx = clamp(int2(cuv * float2(dw, dh)), int2(0, 0), max_px);
                float sd = g_depth.Load(int3(spx, 0)).r;
                open_frac += smoothstep(0.995f, 0.9999f, sd);
                cuv += vstep;
            }
            open_frac /= float(vsteps);
        }
        float mie = pow(saturate(1.0f - dist_to_sun * 0.65f), 2.5f) * 0.75f + 0.25f * radial_mask;
        shafts += ao_parameters.rgb * (open_frac * depth_scatter * mie) * (mode == 3 ? 0.45f : 0.75f);
    }

    if (scatter_only)
        return float4(shafts * (intensity * 0.55f), 0.0f);
    float3 out_rgb = base_col.rgb + shafts * (intensity * 0.55f);
    return float4(out_rgb, base_col.a);
}
)", rhi::shader_stage::pixel);

    m_vol_lights_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(3, 1)]] Texture2D<float4> g_depth   : register(t3, space1);

[[vk::binding(0, 2)]] cbuffer SceneForwardCB : register(b0, space2)
{
    row_major float4x4 world;            // inverse_view_projection
    float4 tint;
    float4 parameters;
    float4 forward_params;
    float4 light_direction;
    float4 light_color;
    float4 ambient_color;
    float4 projection_params;
    float4 volume_params;                // xy: viewport, z: fog_far, w: active_light_count
    float4 viewport_params;              // xyz: camera_pos, w: global_intensity
    float4 extra_forward;
    float4 reflection_parameters;
    float4 bindless_indices;
    float4 light_pos_range[32];          // xyz: pos, w: range
    float4 light_color_type[32];         // rgb: color * vol_intensity, w: type (1=point, 2=spot)
    float4 light_dir_cone[32];           // xyz: dir, w: cos_half_cone
    row_major float4x4 sun_shadow_vp;
    float4 shadow_params;
    row_major float4x4 sun_shadow_vp1;
    float4 shadow_params1;
    float4 env_params;
    float4 sky_params;
    float4 r4_params;
    float4 local_shadow_layout[32];      // x: distance_scale, y: quality
    float4 cluster_params;
    float4 cluster_depth;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    bool scatter_only = (viewport_params.w < 0.0f);
    float global_int = abs(viewport_params.w);
    float4 base_col = scatter_only ? float4(0.0f, 0.0f, 0.0f, 0.0f) : g_scene.SampleLevel(g_sampler, uv, 0);
    int light_count = clamp(int(round(volume_params.w)), 0, 16);
    if (light_count <= 0 || global_int <= 0.001f)
        return base_col;

    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
    int2 px = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
    float depth = g_depth.Load(int3(px, 0)).r;

    float4 world_h = mul(world, float4(uv * 2.0f - 1.0f, min(depth, 0.9999f), 1.0f));
    float3 world_p = world_h.xyz / (abs(world_h.w) > 1e-6f ? world_h.w : 1.0f);
    float3 cam_pos = viewport_params.xyz;
    float3 ray_vec = world_p - cam_pos;
    float max_dist = min(length(ray_vec), max(volume_params.z, 30.0f));
    if (max_dist <= 0.05f)
        return base_col;
    float3 ray_dir = ray_vec / max(length(ray_vec), 1e-5f);

    float jitter = frac(52.9829189f * frac(dot(pos.xy, float2(0.06711056f, 0.00583715f))));
    float3 scatter = float3(0.0f, 0.0f, 0.0f);
    for (int i = 0; i < light_count; ++i)
    {
        float3 lpos = light_pos_range[i].xyz;
        float lrange = max(light_pos_range[i].w * max(local_shadow_layout[i].x, 0.2f), 0.5f);
        float inv_lrange = 1.0f / lrange;
        float3 lcol = light_color_type[i].rgb;
        float ltype = light_color_type[i].w;
        float3 ldir = light_dir_cone[i].xyz;
        float cos_cone = light_dir_cone[i].w;

        // Intersect ray with light bounding sphere
        float3 oc = cam_pos - lpos;
        float b = dot(oc, ray_dir);
        float c = dot(oc, oc) - lrange * lrange;
        float disc = b * b - c;
        if (disc <= 0.0f)
            continue;
        float sq = sqrt(disc);
        float t0 = max(0.0f, -b - sq);
        float t1 = min(max_dist, -b + sq);
        if (t1 <= t0 + 0.02f)
            continue;

        int steps = (local_shadow_layout[i].y > 0.65f) ? 10 : 6;
        float dt = (t1 - t0) / float(steps);
        float3 acc = float3(0.0f, 0.0f, 0.0f);
        for (int s = 0; s < steps; ++s)
        {
            float t = t0 + (float(s) + jitter) * dt;
            float3 sp = cam_pos + ray_dir * t;
            float3 to_sp = sp - lpos;
            float d2 = dot(to_sp, to_sp);
            float inv_d = rsqrt(max(d2, 1e-8f));
            float d = d2 * inv_d;
            float3 n_to_sp = to_sp * inv_d;
            float att = saturate(1.0f - d * inv_lrange);
            att = att * att;
            if (ltype > 1.5f)
            {
                float spot = smoothstep(cos_cone, min(cos_cone + 0.14f, 0.999f), dot(n_to_sp, ldir));
                att *= spot;
            }
            // Henyey-Greenstein forward scattering approximation (g = 0.55)
            float cos_theta = dot(ray_dir, -n_to_sp);
            float hg = saturate(0.5f - 0.5f * cos_theta);
            float phase = 0.25f + 0.75f * (hg * sqrt(hg));
            acc += lcol * (att * phase * dt);
        }
        scatter += acc * (0.045f / max(lrange * 0.15f, 1.0f));
    }

    return scatter_only
        ? float4(scatter * global_int, 0.0f)
        : float4(base_col.rgb + scatter * global_int, base_col.a);
}
)", rhi::shader_stage::pixel);

    m_vol_smoke_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene   : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
[[vk::binding(3, 1)]] Texture2D<float4> g_depth   : register(t3, space1);

[[vk::binding(0, 2)]] cbuffer SceneForwardCB : register(b0, space2)
{
    row_major float4x4 world;            // inverse_view_projection
    float4 tint;
    float4 parameters;
    float4 forward_params;
    float4 light_direction;
    float4 light_color;
    float4 ambient_color;                // rgb: ambient_color, w: time
    float4 projection_params;
    float4 volume_params;                // xy: viewport, z: fog_far, w: active_box_count
    float4 viewport_params;              // xyz: camera_pos, w: 1.0
    float4 extra_forward;
    float4 reflection_parameters;
    float4 bindless_indices;
    float4 light_pos_range[32];          // xyz: box center, w: bounding radius
    float4 light_color_type[32];         // rgb: smoke color, w: type (0=fog/smoke, 1=fire)
    float4 light_dir_cone[32];           // xyz: half extents, w: density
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

float hash31(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.yzx + 33.33f);
    return frac((p.x + p.y) * p.z);
}

float noise3d(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0f - 2.0f * f);
    float n000 = hash31(i + float3(0, 0, 0));
    float n100 = hash31(i + float3(1, 0, 0));
    float n010 = hash31(i + float3(0, 1, 0));
    float n110 = hash31(i + float3(1, 1, 0));
    float n001 = hash31(i + float3(0, 0, 1));
    float n101 = hash31(i + float3(1, 0, 1));
    float n011 = hash31(i + float3(0, 1, 1));
    float n111 = hash31(i + float3(1, 1, 1));
    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    return lerp(lerp(nx00, nx10, f.y), lerp(nx01, nx11, f.y), f.z);
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 base_col = g_scene.SampleLevel(g_sampler, uv, 0);
    int box_count = clamp(int(round(volume_params.w)), 0, 16);
    if (box_count <= 0)
        return base_col;

    uint dw = 1, dh = 1;
    g_depth.GetDimensions(dw, dh);
    int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
    int2 px = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
    float depth = g_depth.Load(int3(px, 0)).r;

    float4 world_h = mul(world, float4(uv * 2.0f - 1.0f, min(depth, 0.9999f), 1.0f));
    float3 world_p = world_h.xyz / (abs(world_h.w) > 1e-6f ? world_h.w : 1.0f);
    float3 cam_pos = viewport_params.xyz;
    float3 ray_vec = world_p - cam_pos;
    float max_dist = min(length(ray_vec), max(volume_params.z, 30.0f));
    if (max_dist <= 0.05f)
        return base_col;
    float3 ray_dir = ray_vec / max(length(ray_vec), 1e-5f);
    float3 inv_dir = 1.0f / select(abs(ray_dir) > 1e-5f, ray_dir, float3(1e-5f, 1e-5f, 1e-5f));
    float anim_t = ambient_color.w;

    float3 smoke_col = float3(0.0f, 0.0f, 0.0f);
    float transmittance = 1.0f;

    for (int i = 0; i < box_count; ++i)
    {
        float3 bcenter = light_pos_range[i].xyz;
        float3 hext = max(light_dir_cone[i].xyz, float3(0.25f, 0.25f, 0.25f));
        float3 bmin = bcenter - hext;
        float3 bmax = bcenter + hext;

        float3 tmin_v = (bmin - cam_pos) * inv_dir;
        float3 tmax_v = (bmax - cam_pos) * inv_dir;
        float3 tsmall = min(tmin_v, tmax_v);
        float3 tbig = max(tmin_v, tmax_v);
        float t0 = max(0.0f, max(tsmall.x, max(tsmall.y, tsmall.z)));
        float t1 = min(max_dist, min(tbig.x, min(tbig.y, tbig.z)));
        if (t1 <= t0 + 0.02f)
            continue;

        bool is_fire = (light_color_type[i].w > 0.5f);
        float density_mul = max(light_dir_cone[i].w, 0.1f);
        int steps = 10;
        float dt = (t1 - t0) / float(steps);
        for (int s = 0; s < steps; ++s)
        {
            float t = t0 + (float(s) + 0.5f) * dt;
            float3 sp = cam_pos + ray_dir * t;
            float3 local = (sp - bcenter) / hext;
            float edge_fade = saturate(1.0f - dot(local, local));
            float3 np = sp * 0.45f + float3(0.0f, -anim_t * (is_fire ? 1.1f : 0.25f), anim_t * 0.12f);
            float n = noise3d(np) * 0.65f + noise3d(np * 2.1f) * 0.35f;
            float d = edge_fade * saturate(n * 1.4f - 0.25f) * density_mul;
            float alpha = 1.0f - exp(-d * dt * 0.45f);
            float3 sample_rgb = is_fire
                ? lerp(float3(0.85f, 0.25f, 0.04f), float3(1.0f, 0.82f, 0.35f), saturate(n))
                : light_color_type[i].rgb * (ambient_color.rgb + 0.35f);
            smoke_col += transmittance * alpha * sample_rgb;
            transmittance *= (1.0f - alpha);
            if (transmittance < 0.05f)
                break;
        }
    }

    return float4(base_col.rgb * transmittance + smoke_col, base_col.a);
}
)", rhi::shader_stage::pixel);

    m_vol_composite_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_vol     : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

[[vk::binding(0, 2)]] cbuffer PostprocessCB : register(b0, space2)
{
    float4 viewport;
    float4 source_bounds;
    float4 filter;
    float4 bloom;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    return float4(g_vol.SampleLevel(g_sampler, uv, 0).rgb, 0.0f);
}
)", rhi::shader_stage::pixel);

    m_r4_combine2_hdr10_ps = comp(R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_scene      : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler    : register(s0, space1);
[[vk::binding(2, 1)]] Texture2D<float4> g_bloom      : register(t2, space1);
[[vk::binding(3, 1)]] Texture2D<float4> g_depth      : register(t3, space1);
[[vk::binding(4, 1)]] Texture2D<float4> g_distortion : register(t4, space1);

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

float3 srgb_to_linear_exact(float3 c)
{
    c = saturate(c);
    float3 lo = c / 12.92f;
    float3 hi = pow((c + 0.055f) / 1.055f, 2.4f);
    return lerp(lo, hi, step(0.04045f, c));
}

float3 linear_to_srgb_exact(float3 c)
{
    c = saturate(c);
    float3 lo = c * 12.92f;
    float3 hi = 1.055f * pow(max(c, 0.0f), 1.0f / 2.4f) - 0.055f;
    return lerp(lo, hi, step(0.0031308f, c));
}

float3 linear_to_pq(float3 L)
{
    const float m1 = 2610.0f / 16384.0f;
    const float m2 = (2523.0f / 4096.0f) * 128.0f;
    const float c1 = 3424.0f / 4096.0f;
    const float c2 = (2413.0f / 4096.0f) * 32.0f;
    const float c3 = (2392.0f / 4096.0f) * 32.0f;
    float3 Lp = pow(saturate(L), m1);
    return pow(max((c1 + c2 * Lp) / (1.0f + c3 * Lp), 0.0f), m2);
}

float3 tm_aces_narkowicz(float3 x)
{
    return saturate((x * (2.51f * x + 0.03f)) / max(x * (2.43f * x + 0.59f) + 0.14f, 1e-4f));
}

float3 tm_aces_hill(float3 x)
{
    float3x3 m1 = float3x3(
        0.59719f, 0.35458f, 0.04823f,
        0.07600f, 0.90834f, 0.01566f,
        0.02840f, 0.13383f, 0.83777f);
    float3x3 m2 = float3x3(
         1.60475f, -0.53108f, -0.07367f,
        -0.10208f,  1.10813f, -0.00605f,
        -0.00327f, -0.07276f,  1.07602f);
    float3 v = mul(m1, x);
    float3 a = v * (v + 0.0245786f) - 0.000090537f;
    float3 b = v * (0.983729f * v + 0.4329510f) + 0.238081f;
    return saturate(mul(m2, a / max(b, 1e-4f)));
}

float3 hable_partial(float3 x)
{
    const float A = 0.15f, B = 0.50f, C = 0.10f, D = 0.20f, E = 0.02f, F = 0.30f;
    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

float3 tm_uncharted2(float3 x)
{
    float3 curr = hable_partial(x * 2.0f);
    float3 white = hable_partial(float3(11.2f, 11.2f, 11.2f));
    return saturate(curr / max(white, 1e-4f));
}

float3 tm_reinhard(float3 x)
{
    return x / (1.0f + x);
}

float3 tm_reinhard_ext(float3 x)
{
    float l = dot(x, float3(0.2126f, 0.7152f, 0.0722f));
    float max_w = 4.0f;
    float l_new = (l * (1.0f + l / (max_w * max_w))) / (1.0f + l);
    return saturate(x * (l_new / max(l, 1e-4f)));
}

float3 tm_agx(float3 x)
{
    float3x3 agx_in = float3x3(
        0.84247906f, 0.07843360f, 0.07922375f,
        0.04232824f, 0.87846864f, 0.07916613f,
        0.04237565f, 0.07843360f, 0.87914297f);
    float3x3 agx_out = float3x3(
         1.19687900f, -0.09802088f, -0.09902974f,
        -0.05289685f,  1.15190313f, -0.09896118f,
        -0.05297163f, -0.09804345f,  1.15107367f);
    float3 v = mul(agx_in, max(x, 1e-6f));
    v = clamp((log2(v) + 12.47393f) / (4.026069f + 12.47393f), 0.0f, 1.0f);
    float3 v2 = v * v;
    float3 v4 = v2 * v2;
    v = +15.5f * v4 * v2 - 40.14f * v4 * v + 31.96f * v4 - 6.868f * v2 * v + 0.4298f * v2 + 0.1191f * v - 0.00232f;
    v = mul(agx_out, saturate(v));
    return pow(saturate(v), 2.2f);
}

float3 tm_uchimura(float3 x)
{
    const float P = 1.0f;
    const float a = 1.0f;
    const float m = 0.22f;
    const float l = 0.4f;
    const float c = 1.33f;
    const float b = 0.0f;
    float l0 = ((P - m) * l) / a;
    float S0 = m + l0;
    float S1 = m + a * l0;
    float C2 = (a * P) / (P - S1);
    float CP = -C2 / P;
    float3 w0 = 1.0f - smoothstep(0.0f, m, x);
    float3 w2 = step(m + l0, x);
    float3 w1 = 1.0f - w0 - w2;
    float3 T = m * pow(max(x / m, 0.0f), c) + b;
    float3 S = P - (P - S1) * exp(CP * (x - S0));
    float3 L = m + a * (x - m);
    return saturate(T * w0 + L * w1 + S * w2);
}

float3 tm_pbr_neutral(float3 x)
{
    float start_c = 0.8f - 0.04f;
    float x_min = min(x.r, min(x.g, x.b));
    float offset = (x_min < 0.08f) ? (x_min - 6.25f * x_min * x_min) : 0.04f;
    x -= offset;
    float peak = max(x.r, max(x.g, x.b));
    if (peak < start_c)
        return saturate(x);
    float d = 1.0f - start_c;
    float new_peak = 1.0f - d * d / (peak + d - start_c);
    x *= new_peak / max(peak, 1e-4f);
    float g = 1.0f - 1.0f / (0.15f * (peak - new_peak) + 1.0f);
    return saturate(lerp(x, new_peak.xxx, g));
}

float3 apply_hdr10_tonemap(float3 x, int mode)
{
    x = max(x, 0.0f);
    if (mode == 0) return tm_aces_narkowicz(x);
    if (mode == 1) return tm_aces_hill(x);
    if (mode == 2) return tm_uncharted2(x);
    if (mode == 3) return tm_reinhard(x);
    if (mode == 4) return tm_reinhard_ext(x);
    if (mode == 5) return tm_agx(x);
    if (mode == 6) return tm_uchimura(x);
    if (mode == 7) return tm_pbr_neutral(x);
    return saturate(x);
}

float3 convert_gamut_from_709(float3 c, int cs)
{
    if (cs == 1)
    {
        float3x3 m = float3x3(
            0.8224621f, 0.1775380f, 0.0000000f,
            0.0331941f, 0.9668058f, 0.0000000f,
            0.0170827f, 0.0723974f, 0.9105199f);
        return max(mul(m, c), 0.0f);
    }
    if (cs == 2)
    {
        float3x3 m = float3x3(
            0.6274040f, 0.3292820f, 0.0433136f,
            0.0690970f, 0.9195400f, 0.0113612f,
            0.0163916f, 0.0880132f, 0.8955950f);
        return max(mul(m, c), 0.0f);
    }
    return max(c, 0.0f);
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    float4 img_corr   = world[0];
    float4 img_cg_pp  = world[1];
    float4 ppe_bounds = world[2];
    float4 ppe_base   = world[3];
    float4 ppe_gray   = tint;
    float4 combine_p  = parameters;

    float2 sample_uv = uv;
    if (forward_params.x > 0.0001f)
    {
        float2 dist_raw = g_distortion.SampleLevel(g_sampler, uv, 0).rg - (127.0f / 255.0f);
        float2 offset = dist_raw * forward_params.x;
        if (dot(offset, offset) > 1e-8f)
        {
            float2 candidate = saturate(uv + offset);
            bool accept = true;
            if (forward_params.y > 0.5f)
            {
                uint dw = 1, dh = 1;
                g_depth.GetDimensions(dw, dh);
                int2 max_px = max(int2(int(dw) - 1, int(dh) - 1), int2(0, 0));
                int2 px_orig = clamp(int2(uv * float2(dw, dh)), int2(0, 0), max_px);
                int2 px_off  = clamp(int2(candidate * float2(dw, dh)), int2(0, 0), max_px);
                float d_orig = g_depth.Load(int3(px_orig, 0)).r;
                float d_off  = g_depth.Load(int3(px_off, 0)).r;
                float2 dist_off = g_distortion.SampleLevel(g_sampler, candidate, 0).rg - (127.0f / 255.0f);
                if ((d_off + 0.001f < d_orig) && (dot(dist_off, dist_off) < 2.5e-5f))
                    accept = false;
            }
            if (accept)
                sample_uv = candidate;
        }
    }

    float3 col;
    if (img_cg_pp.w > 0.5f)
    {
        float2 dual = ppe_bounds.xy;
        float r = g_scene.Sample(g_sampler, saturate(sample_uv + dual)).r;
        float g = g_scene.Sample(g_sampler, sample_uv).g;
        float b = g_scene.Sample(g_sampler, saturate(sample_uv - dual)).b;
        col = float3(r, g, b);
    }
    else
    {
        col = g_scene.Sample(g_sampler, sample_uv).rgb;
    }

    float3 bloom = g_bloom.Sample(g_sampler, sample_uv).rgb * combine_p.x;
    float3 hdr = max(col, 0.0f) + max(bloom, 0.0f);

    if (img_cg_pp.w > 0.5f)
    {
        float luma_p = dot(hdr, float3(0.299f, 0.587f, 0.114f));
        hdr = lerp(hdr, float3(luma_p, luma_p, luma_p) * ppe_gray.rgb, saturate(ppe_bounds.z));
        hdr = max(hdr * ppe_base.rgb + float3(ppe_gray.w, ppe_bounds.w, ppe_base.w), 0.0f);
    }

    // HDR10 grading in linear space
    float hdr_exposure = max(light_color.x, 0.05f) * max(img_corr.x, 0.05f);
    float hdr_contrast = 1.0f + light_color.y;
    float hdr_midgray  = max(light_color.z, 0.05f);
    float hdr_sat      = max(0.0f, (1.0f + light_color.w) * img_corr.z);
    float hdr_bright   = ambient_color.x;
    float hdr_gamma    = max(ambient_color.y, 0.1f) * max(img_corr.y, 0.1f);

    float3 lin = max(hdr * hdr_exposure, 0.0f);
    lin = max(hdr_midgray * pow(max(lin / hdr_midgray, 1e-5f), hdr_contrast) + hdr_bright, 0.0f);
    float luma_lin = dot(lin, float3(0.2126f, 0.7152f, 0.0722f));
    lin = max(lerp(luma_lin.xxx, lin, hdr_sat) + img_cg_pp.xyz * luma_lin, 0.0f);

    int tm_mode = int(round(light_direction.y));
    float3 mapped = apply_hdr10_tonemap(lin, tm_mode);
    mapped = pow(max(mapped, 0.0f), 1.0f / hdr_gamma);

    bool st2084 = (light_direction.x > 0.5f);
    if (st2084)
    {
        int cs = int(round(light_direction.z));
        float wp_nits = clamp(light_direction.w, 80.0f, 10000.0f);
        float3 wide = convert_gamut_from_709(mapped, cs);
        float3 pq = linear_to_pq(wide * (wp_nits / 10000.0f));
        return float4(pq, 1.0f);
    }

    float3 out_sdr = (img_corr.w > 0.5f) ? mapped : linear_to_srgb_exact(mapped);
    return float4(saturate(out_sdr), 1.0f);
}
)", rhi::shader_stage::pixel);

    postprocess_constants ppc = {};
    m_pp_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(ppc), &ppc);

    screen_effect_constants sec = {};
    m_se_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(sec), &sec);

    temporal_constants tc = {};
    m_temporal_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(tc), &tc);

    scene_forward_object_constants sfc = {};
    m_scene_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(sfc), &sfc);

    if (m_fs_vs == RHI_INVALID_HANDLE || m_menu_ps == RHI_INVALID_HANDLE || m_pip_ps == RHI_INVALID_HANDLE || m_ssao_ps == RHI_INVALID_HANDLE
        || m_gtao_ps == RHI_INVALID_HANDLE || m_ao_blur_ps == RHI_INVALID_HANDLE
        || m_sss_ps == RHI_INVALID_HANDLE || m_ppe_ps == RHI_INVALID_HANDLE || m_nvg_ps == RHI_INVALID_HANDLE
        || m_bloom_extract_ps == RHI_INVALID_HANDLE || m_bloom_blur_ps == RHI_INVALID_HANDLE || m_lum_ps == RHI_INVALID_HANDLE || m_r4_combine2_ps == RHI_INVALID_HANDLE
        || m_r4_combine2_hdr10_ps == RHI_INVALID_HANDLE
        || m_dof_ps == RHI_INVALID_HANDLE || m_mblur_ps == RHI_INVALID_HANDLE || m_sunshafts_ps == RHI_INVALID_HANDLE
        || m_vol_lights_ps == RHI_INVALID_HANDLE || m_vol_smoke_ps == RHI_INVALID_HANDLE
        || m_vol_composite_ps == RHI_INVALID_HANDLE
        || m_pp_cb == RHI_INVALID_HANDLE || m_se_cb == RHI_INVALID_HANDLE || m_temporal_cb == RHI_INVALID_HANDLE || m_scene_cb == RHI_INVALID_HANDLE)
    {
        shutdown();
        return false;
    }

    m_initialized = true;
    return true;
}

void vk_postprocess_stack::shutdown() noexcept
{
    if (m_backend)
    {
        for (auto b : {m_pp_cb, m_se_cb, m_temporal_cb, m_scene_cb})
        {
            if (b != RHI_INVALID_HANDLE)
                m_backend->destroy_buffer(b);
        }
        for (auto s : {m_fs_vs, m_menu_ps, m_pip_ps, m_ssao_ps, m_gtao_ps, m_ao_blur_ps, m_sss_ps, m_ppe_ps, m_nvg_ps,
            m_bloom_extract_ps, m_bloom_blur_ps, m_lum_ps, m_r4_combine2_ps, m_r4_combine2_hdr10_ps,
            m_dof_ps, m_mblur_ps, m_sunshafts_ps, m_vol_lights_ps, m_vol_smoke_ps, m_vol_composite_ps})
        {
            if (s != RHI_INVALID_HANDLE)
                m_backend->destroy_shader(s);
        }
    }
    m_pp_cb = m_se_cb = m_temporal_cb = m_scene_cb = RHI_INVALID_HANDLE;
    m_fs_vs = m_menu_ps = m_pip_ps = m_ssao_ps = m_gtao_ps = m_ao_blur_ps = m_sss_ps = m_ppe_ps = m_nvg_ps = RHI_INVALID_HANDLE;
    m_bloom_extract_ps = m_bloom_blur_ps = m_lum_ps = m_r4_combine2_ps = m_r4_combine2_hdr10_ps = RHI_INVALID_HANDLE;
    m_dof_ps = m_mblur_ps = m_sunshafts_ps = m_vol_lights_ps = m_vol_smoke_ps = m_vol_composite_ps = RHI_INVALID_HANDLE;
    m_backend = nullptr;
    m_textures = nullptr;
    m_initialized = false;
}

void vk_postprocess_stack::draw_fullscreen(
    rhi::rhi_shader_handle ps,
    rhi::rhi_buffer_handle cb,
    rhi::rhi_texture_handle tex0,
    rhi::rhi_texture_handle tex2,
    rhi::rhi_sampler_handle sampler,
    u32 viewport_w,
    u32 viewport_h,
    rhi::rhi_texture_handle tex3,
    rhi::rhi_texture_handle tex4,
    bool additive)
{
    m_backend->set_viewport(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    m_backend->set_scissor(0, 0, viewport_w, viewport_h);
    m_backend->set_topology(rhi::topology::triangle_list);
    m_backend->set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    m_backend->set_depth_stencil_state(false, false, rhi::comparison_func::always);
    m_backend->set_stencil_state(false);
    m_backend->set_blend_state(additive, rhi::blend::one,
        additive ? rhi::blend::one : rhi::blend::zero, rhi::blend_op::add);
    m_backend->set_vertex_layout({});

    m_backend->bind_constant_buffer(1, cb);
    m_backend->bind_texture(0, tex0 != RHI_INVALID_HANDLE ? tex0 : m_textures->white_texture());
    if (tex2 != RHI_INVALID_HANDLE)
        m_backend->bind_texture(1, tex2);
    if (tex3 != RHI_INVALID_HANDLE)
        m_backend->bind_texture(2, tex3);
    if (tex4 != RHI_INVALID_HANDLE)
        m_backend->bind_texture(3, tex4);
    m_backend->bind_sampler(0, sampler);
    m_backend->bind_shader(rhi::shader_stage::vertex, m_fs_vs);
    m_backend->bind_shader(rhi::shader_stage::pixel, ps);
    m_backend->draw(3, 0);
}

void vk_postprocess_stack::composite_pip_scope(
    rhi::rhi_texture_handle main_scene_tex,
    rhi::rhi_texture_handle pip_scope_tex,
    vk_pip_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(viewport_w);
    ppc.viewport[1] = static_cast<float>(viewport_h);
    ppc.source_bounds[0] = params.center_u;
    ppc.source_bounds[1] = params.center_v;
    ppc.source_bounds[2] = params.radius_u;
    ppc.source_bounds[3] = params.radius_v;
    std::memcpy(ppc.bloom, params.reticle_tint, sizeof(ppc.bloom));
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_pip_ps, m_pp_cb, main_scene_tex, pip_scope_tex, m_textures->linear_clamp_sampler(), viewport_w, viewport_h);
}

void vk_postprocess_stack::composite_menu(rhi::rhi_texture_handle color, rhi::rhi_texture_handle distortion,
    bool srgb_output, u32 width, u32 height)
{
    if (!m_initialized)
        return;

    postprocess_constants constants = {};
    constants.filter[0] = srgb_output ? 1.0f : 0.0f;
    m_backend->update_buffer(m_pp_cb, &constants, sizeof(constants));
    draw_fullscreen(m_menu_ps, m_pp_cb, color, distortion, m_textures->linear_clamp_sampler(), width, height);
}

void vk_postprocess_stack::render_ssao(
    rhi::rhi_texture_handle depth_tex,
    vk_sss_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized)
        return;

    u32 const mode = std::clamp<u32>(params.ssao_mode, 1u, 4u);
    float const vw = static_cast<float>(std::max(1u, viewport_w));
    float const vh = static_cast<float>(std::max(1u, viewport_h));

    screen_effect_constants sec = {};
    std::memcpy(sec.inverse_projection, params.inv_projection, sizeof(sec.inverse_projection));
    sec.viewport[0] = vw;
    sec.viewport[1] = vh;
    sec.viewport[2] = 1.0f / vw;
    sec.viewport[3] = 1.0f / vh;
    sec.source_bounds[0] = 1.0f;
    sec.source_bounds[1] = 1.0f;
    sec.source_bounds[2] = static_cast<float>(params.frame_index % 64u);
    sec.source_bounds[3] = std::clamp(params.ao_falloff, 0.1f, 0.95f);
    sec.ao_parameters[0] = params.ao_radius;
    sec.ao_parameters[1] = params.ao_bias;
    sec.ao_parameters[2] = params.ao_strength;
    sec.ao_parameters[3] = static_cast<float>(std::clamp<u32>(params.ssao_quality, 1u, 3u));
    sec.filter_parameters[0] = params.wetness;
    sec.filter_parameters[1] = static_cast<float>(mode);
    sec.filter_parameters[2] = params.fog_near;
    sec.filter_parameters[3] = params.fog_far;
    m_backend->update_buffer(m_se_cb, &sec, sizeof(sec));

    rhi::rhi_shader_handle const ps = (mode == 4u) ? m_gtao_ps : m_ssao_ps;
    draw_fullscreen(ps, m_se_cb, depth_tex, RHI_INVALID_HANDLE, m_textures->nearest_clamp_sampler(), viewport_w, viewport_h);
}

void vk_postprocess_stack::render_ao_bilateral_blur(
    rhi::rhi_texture_handle ao_tex,
    rhi::rhi_texture_handle depth_tex,
    vk_sss_params const& params,
    bool horizontal,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || ao_tex == RHI_INVALID_HANDLE || depth_tex == RHI_INVALID_HANDLE)
        return;

    float const vw = static_cast<float>(std::max(1u, viewport_w));
    float const vh = static_cast<float>(std::max(1u, viewport_h));

    screen_effect_constants sec = {};
    std::memcpy(sec.inverse_projection, params.inv_projection, sizeof(sec.inverse_projection));
    sec.viewport[0] = vw;
    sec.viewport[1] = vh;
    sec.viewport[2] = 1.0f / vw;
    sec.viewport[3] = 1.0f / vh;
    sec.filter_parameters[0] = horizontal ? 1.0f : 0.0f;
    sec.filter_parameters[1] = horizontal ? 0.0f : 1.0f;
    sec.filter_parameters[2] = 0.015f;
    sec.filter_parameters[3] = 2.0f;
    m_backend->update_buffer(m_se_cb, &sec, sizeof(sec));

    draw_fullscreen(m_ao_blur_ps, m_se_cb, ao_tex, depth_tex, m_textures->nearest_clamp_sampler(), viewport_w, viewport_h);
}

void vk_postprocess_stack::render_sss_wetness_ssr(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle ao_mask_tex,
    vk_sss_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(viewport_w);
    ppc.viewport[1] = static_cast<float>(viewport_h);
    ppc.filter[0] = params.wetness;
    ppc.filter[1] = params.puddle_level;
    ppc.filter[2] = params.ssr_intensity;
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_sss_ps, m_pp_cb, scene_color_tex, ao_mask_tex ? ao_mask_tex : m_textures->white_texture(), m_textures->linear_clamp_sampler(), viewport_w, viewport_h);
}

void vk_postprocess_stack::render_ppe(
    rhi::rhi_texture_handle scene_color_tex,
    vk_ppe_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(viewport_w);
    ppc.viewport[1] = static_cast<float>(viewport_h);
    ppc.source_bounds[0] = params.duality_h;
    ppc.source_bounds[1] = params.duality_v;
    ppc.source_bounds[2] = params.gray;
    ppc.source_bounds[3] = params.color_add[1];
    ppc.filter[0] = params.color_base[0];
    ppc.filter[1] = params.color_base[1];
    ppc.filter[2] = params.color_base[2];
    ppc.filter[3] = params.color_add[2];
    ppc.bloom[0] = params.color_gray[0];
    ppc.bloom[1] = params.color_gray[1];
    ppc.bloom[2] = params.color_gray[2];
    ppc.bloom[3] = params.color_add[0];
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_ppe_ps, m_pp_cb, scene_color_tex, RHI_INVALID_HANDLE, m_textures->linear_clamp_sampler(), viewport_w, viewport_h);
}

void vk_postprocess_stack::render_beef_nvg(
    rhi::rhi_texture_handle scene_color_tex,
    vk_nvg_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(viewport_w);
    ppc.viewport[1] = static_cast<float>(viewport_h);
    ppc.source_bounds[0] = static_cast<float>(static_cast<u8>(params.mode));
    ppc.source_bounds[1] = params.gain;
    ppc.source_bounds[2] = params.vignette_radius;
    ppc.source_bounds[3] = static_cast<float>(params.tube_count);
    ppc.filter[0] = params.noise_amount;
    ppc.filter[1] = params.time;
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_nvg_ps, m_pp_cb, scene_color_tex, RHI_INVALID_HANDLE, m_textures->linear_clamp_sampler(), viewport_w, viewport_h);
}

void vk_postprocess_stack::render_bloom_extract(
    rhi::rhi_texture_handle scene_color_tex,
    float threshold,
    float scale,
    u32 src_w,
    u32 src_h,
    u32 out_w,
    u32 out_h)
{
    if (!m_initialized)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(out_w);
    ppc.viewport[1] = static_cast<float>(out_h);
    ppc.filter[0] = std::max(0.0f, threshold);
    ppc.filter[1] = std::max(0.0f, scale);
    ppc.filter[2] = 0.5f / static_cast<float>(std::max(1u, src_w));
    ppc.filter[3] = 0.5f / static_cast<float>(std::max(1u, src_h));
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_bloom_extract_ps, m_pp_cb, scene_color_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), out_w, out_h);
}

void vk_postprocess_stack::render_bloom_blur(
    rhi::rhi_texture_handle src_tex,
    bool horizontal,
    float kernel_g,
    u32 out_w,
    u32 out_h)
{
    if (!m_initialized)
        return;

    auto calc_k7 = [](float r, float (&out_w)[8])
    {
        float const rr = std::max(0.25f, r);
        float mag = 0.0f;
        for (int i = 0; i < 8; ++i)
        {
            out_w[i] = std::exp(-float(i * i) / (2.0f * rr * rr));
            mag += (i == 0) ? out_w[i] : (2.0f * out_w[i]);
        }
        float const inv = (mag > 1e-6f) ? (1.0f / mag) : 1.0f;
        for (int i = 0; i < 8; ++i)
            out_w[i] *= inv;
    };
    float wb[8] = {}, wd[8] = {};
    float const k = std::max(0.5f, kernel_g);
    calc_k7(k, wb);
    calc_k7(k / 3.0f, wd);

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(out_w);
    ppc.viewport[1] = static_cast<float>(out_h);
    ppc.source_bounds[0] = horizontal ? (1.0f / static_cast<float>(std::max(1u, out_w))) : 0.0f;
    ppc.source_bounds[1] = horizontal ? 0.0f : (1.0f / static_cast<float>(std::max(1u, out_h)));
    for (int i = 1; i <= 4; ++i)
        ppc.filter[i - 1] = (wb[i] + wd[i]) * 0.5f;
    for (int i = 5; i <= 7; ++i)
        ppc.bloom[i - 5] = (wb[i] + wd[i]) * 0.5f;
    ppc.bloom[3] = (wb[0] + wd[0]) * 0.5f;
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_bloom_blur_ps, m_pp_cb, src_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), out_w, out_h);
}

void vk_postprocess_stack::render_luminance_downsample(
    rhi::rhi_texture_handle scene_hdr,
    float prev_tm_scale,
    u32 dst_w,
    u32 dst_h)
{
    if (!m_initialized || scene_hdr == RHI_INVALID_HANDLE || dst_w == 0 || dst_h == 0)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(dst_w);
    ppc.viewport[1] = static_cast<float>(dst_h);
    ppc.viewport[2] = 1.0f / static_cast<float>(dst_w);
    ppc.viewport[3] = 1.0f / static_cast<float>(dst_h);
    ppc.filter[0] = std::max(prev_tm_scale, 0.25f);
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_lum_ps, m_pp_cb, scene_hdr, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), dst_w, dst_h);
}

void vk_postprocess_stack::render_r4_combine2(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle bloom_tex,
    vk_r4_combine2_params const& params,
    u32 viewport_w,
    u32 viewport_h,
    rhi::rhi_texture_handle distort_tex,
    rhi::rhi_texture_handle depth_tex)
{
    if (!m_initialized)
        return;

    rhi::rhi_texture_handle bloom = (bloom_tex != RHI_INVALID_HANDLE) ? bloom_tex : m_textures->white_texture();
    rhi::rhi_texture_handle dist = (distort_tex != RHI_INVALID_HANDLE) ? distort_tex : m_textures->white_texture();
    rhi::rhi_texture_handle depth = (depth_tex != RHI_INVALID_HANDLE) ? depth_tex : m_textures->white_texture();

    if (params.hdr10_enabled && m_r4_combine2_hdr10_ps != RHI_INVALID_HANDLE)
    {
        scene_forward_object_constants sfc = {};
        sfc.world[0] = params.img_exposure;
        sfc.world[1] = params.img_gamma;
        sfc.world[2] = params.img_saturation;
        sfc.world[3] = params.srgb_output ? 1.0f : 0.0f;

        sfc.world[4] = params.img_cg[0];
        sfc.world[5] = params.img_cg[1];
        sfc.world[6] = params.img_cg[2];
        sfc.world[7] = params.apply_ppe ? 1.0f : 0.0f;

        sfc.world[8]  = params.ppe.duality_h;
        sfc.world[9]  = params.ppe.duality_v;
        sfc.world[10] = params.ppe.gray;
        sfc.world[11] = params.ppe.color_add[1];

        sfc.world[12] = params.ppe.color_base[0];
        sfc.world[13] = params.ppe.color_base[1];
        sfc.world[14] = params.ppe.color_base[2];
        sfc.world[15] = params.ppe.color_add[2];

        sfc.tint[0] = params.ppe.color_gray[0];
        sfc.tint[1] = params.ppe.color_gray[1];
        sfc.tint[2] = params.ppe.color_gray[2];
        sfc.tint[3] = params.ppe.color_add[0];

        sfc.parameters[0] = (bloom_tex != RHI_INVALID_HANDLE) ? params.bloom_scale : 0.0f;
        sfc.parameters[1] = params.apply_edge_aa ? static_cast<float>(std::clamp<u32>(params.edge_aa_quality, 1u, 4u)) : 0.0f;
        sfc.parameters[2] = 1.0f / static_cast<float>(std::max(1u, viewport_w));
        sfc.parameters[3] = 1.0f / static_cast<float>(std::max(1u, viewport_h));

        sfc.forward_params[0] = (distort_tex != RHI_INVALID_HANDLE) ? params.distort_scale : 0.0f;
        sfc.forward_params[1] = (depth_tex != RHI_INVALID_HANDLE) ? 1.0f : 0.0f;
        sfc.forward_params[2] = static_cast<float>(viewport_w);
        sfc.forward_params[3] = static_cast<float>(viewport_h);

        sfc.light_direction[0] = params.hdr10_st2084_output ? 1.0f : 0.0f;
        sfc.light_direction[1] = static_cast<float>(std::clamp(params.hdr10_tonemapper, 0, 8));
        sfc.light_direction[2] = static_cast<float>(std::clamp(params.hdr10_colorspace, 0, 2));
        sfc.light_direction[3] = std::clamp(params.hdr10_whitepoint_nits, 80.0f, 10000.0f);

        sfc.light_color[0] = params.hdr10_exposure;
        sfc.light_color[1] = params.hdr10_contrast;
        sfc.light_color[2] = params.hdr10_contrast_midgray;
        sfc.light_color[3] = params.hdr10_saturation;

        sfc.ambient_color[0] = params.hdr10_brightness;
        sfc.ambient_color[1] = params.hdr10_gamma;

        m_backend->update_buffer(m_scene_cb, &sfc, sizeof(sfc));
        draw_fullscreen(m_r4_combine2_hdr10_ps, m_scene_cb, scene_color_tex, bloom,
            m_textures->linear_clamp_sampler(), viewport_w, viewport_h, depth, dist);
        return;
    }

    screen_effect_constants sec = {};
    sec.inverse_projection[0] = params.img_exposure;
    sec.inverse_projection[1] = params.img_gamma;
    sec.inverse_projection[2] = params.img_saturation;
    sec.inverse_projection[3] = params.srgb_output ? 1.0f : 0.0f;

    sec.inverse_projection[4] = params.img_cg[0];
    sec.inverse_projection[5] = params.img_cg[1];
    sec.inverse_projection[6] = params.img_cg[2];
    sec.inverse_projection[7] = params.apply_ppe ? 1.0f : 0.0f;

    sec.inverse_projection[8]  = params.ppe.duality_h;
    sec.inverse_projection[9]  = params.ppe.duality_v;
    sec.inverse_projection[10] = params.ppe.gray;
    sec.inverse_projection[11] = params.ppe.color_add[1];

    sec.inverse_projection[12] = params.ppe.color_base[0];
    sec.inverse_projection[13] = params.ppe.color_base[1];
    sec.inverse_projection[14] = params.ppe.color_base[2];
    sec.inverse_projection[15] = params.ppe.color_add[2];

    sec.viewport[0] = static_cast<float>(viewport_w);
    sec.viewport[1] = static_cast<float>(viewport_h);
    sec.source_bounds[0] = (distort_tex != RHI_INVALID_HANDLE) ? params.distort_scale : 0.0f;
    sec.source_bounds[1] = (depth_tex != RHI_INVALID_HANDLE) ? 1.0f : 0.0f;
    sec.ao_parameters[0] = params.ppe.color_gray[0];
    sec.ao_parameters[1] = params.ppe.color_gray[1];
    sec.ao_parameters[2] = params.ppe.color_gray[2];
    sec.ao_parameters[3] = params.ppe.color_add[0];
    sec.filter_parameters[0] = (bloom_tex != RHI_INVALID_HANDLE) ? params.bloom_scale : 0.0f;
    sec.filter_parameters[1] = params.apply_edge_aa ? static_cast<float>(std::clamp<u32>(params.edge_aa_quality, 1u, 4u)) : 0.0f;
    sec.filter_parameters[2] = 1.0f / static_cast<float>(std::max(1u, viewport_w));
    sec.filter_parameters[3] = 1.0f / static_cast<float>(std::max(1u, viewport_h));
    m_backend->update_buffer(m_se_cb, &sec, sizeof(sec));

    draw_fullscreen(m_r4_combine2_ps, m_se_cb, scene_color_tex, bloom,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h, dist, depth);
}

void vk_postprocess_stack::render_dof(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle depth_tex,
    vk_dof_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || depth_tex == RHI_INVALID_HANDLE)
        return;

    screen_effect_constants sec = {};
    std::memcpy(sec.inverse_projection, params.inv_projection, sizeof(sec.inverse_projection));
    sec.viewport[0] = static_cast<float>(std::max(1u, viewport_w));
    sec.viewport[1] = static_cast<float>(std::max(1u, viewport_h));
    sec.source_bounds[0] = params.near_dist;
    sec.source_bounds[1] = params.focus_dist;
    sec.source_bounds[2] = params.far_dist;
    sec.source_bounds[3] = params.sky_dist;
    sec.ao_parameters[0] = std::clamp(params.kernel_radius, 0.0f, 2.0f);
    sec.ao_parameters[1] = sec.viewport[0] / sec.viewport[1];
    sec.ao_parameters[2] = 1.0f / sec.viewport[0];
    sec.ao_parameters[3] = 1.0f / sec.viewport[1];
    m_backend->update_buffer(m_se_cb, &sec, sizeof(sec));

    draw_fullscreen(m_dof_ps, m_se_cb, scene_color_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h, RHI_INVALID_HANDLE, depth_tex);
}

void vk_postprocess_stack::render_motion_blur(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle depth_tex,
    vk_mblur_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || depth_tex == RHI_INVALID_HANDLE)
        return;

    temporal_constants tc = {};
    std::memcpy(tc.inverse_view_projection, params.inv_view_proj, sizeof(tc.inverse_view_projection));
    std::memcpy(tc.previous_view_projection, params.prev_view_proj, sizeof(tc.previous_view_projection));
    tc.viewport[0] = static_cast<float>(std::max(1u, viewport_w));
    tc.viewport[1] = static_cast<float>(std::max(1u, viewport_h));
    tc.viewport[2] = 1.0f / tc.viewport[0];
    tc.viewport[3] = 1.0f / tc.viewport[1];
    tc.source_bounds[0] = 0.0f;
    tc.source_bounds[1] = 0.0f;
    tc.source_bounds[2] = 1.0f;
    tc.source_bounds[3] = 1.0f;
    tc.filter[0] = std::clamp(params.intensity, 0.0f, 1.0f);
    tc.filter[1] = static_cast<float>(std::clamp<u32>(params.sample_count, 4u, 16u));
    tc.filter[2] = 0.04f;
    m_backend->update_buffer(m_temporal_cb, &tc, sizeof(tc));

    draw_fullscreen(m_mblur_ps, m_temporal_cb, scene_color_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h, RHI_INVALID_HANDLE, depth_tex);
}

void vk_postprocess_stack::render_sunshafts(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle depth_tex,
    vk_sunshafts_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || depth_tex == RHI_INVALID_HANDLE)
        return;

    screen_effect_constants sec = {};
    std::memcpy(sec.inverse_projection, params.inv_projection, sizeof(sec.inverse_projection));
    sec.viewport[0] = static_cast<float>(std::max(1u, viewport_w));
    sec.viewport[1] = static_cast<float>(std::max(1u, viewport_h));
    sec.viewport[2] = 1.0f / sec.viewport[0];
    sec.viewport[3] = 1.0f / sec.viewport[1];
    sec.source_bounds[0] = params.sun_screen_uv[0];
    sec.source_bounds[1] = params.sun_screen_uv[1];
    sec.source_bounds[2] = std::clamp(params.sun_visibility, 0.0f, 1.0f);
    sec.source_bounds[3] = std::max(0.0f, params.intensity);
    sec.ao_parameters[0] = params.sun_color[0];
    sec.ao_parameters[1] = params.sun_color[1];
    sec.ao_parameters[2] = params.sun_color[2];
    sec.ao_parameters[3] = std::clamp(params.length, 0.2f, 1.5f);
    sec.filter_parameters[0] = std::clamp(params.radius, 0.25f, 2.5f);
    sec.filter_parameters[1] = (params.scatter_only ? -1.0f : 1.0f) * static_cast<float>(std::min<u32>(params.mode, 3u));
    sec.filter_parameters[2] = static_cast<float>(std::clamp<u32>(params.quality, 1u, 3u));
    sec.filter_parameters[3] = sec.viewport[0] / sec.viewport[1];
    m_backend->update_buffer(m_se_cb, &sec, sizeof(sec));

    draw_fullscreen(m_sunshafts_ps, m_se_cb, scene_color_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h, RHI_INVALID_HANDLE, depth_tex, params.additive);
}

void vk_postprocess_stack::render_volumetric_lights(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle depth_tex,
    vk_volumetric_lights_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || depth_tex == RHI_INVALID_HANDLE || !params.lights || params.light_count == 0)
        return;

    scene_forward_object_constants sfc = {};
    std::memcpy(sfc.world, params.inv_view_proj, sizeof(sfc.world));
    sfc.volume_params[0] = static_cast<float>(std::max(1u, viewport_w));
    sfc.volume_params[1] = static_cast<float>(std::max(1u, viewport_h));
    sfc.volume_params[2] = std::max(params.fog_far, 30.0f);
    u32 const count = std::min<u32>(params.light_count, 16u);
    sfc.volume_params[3] = static_cast<float>(count);
    sfc.viewport_params[0] = params.camera_pos[0];
    sfc.viewport_params[1] = params.camera_pos[1];
    sfc.viewport_params[2] = params.camera_pos[2];
    sfc.viewport_params[3] = (params.scatter_only ? -1.0f : 1.0f) * std::max(0.0f, params.global_intensity);
    for (u32 i = 0; i < count; ++i)
    {
        auto const& l = params.lights[i];
        sfc.light_pos_range[i][0] = l.position[0];
        sfc.light_pos_range[i][1] = l.position[1];
        sfc.light_pos_range[i][2] = l.position[2];
        sfc.light_pos_range[i][3] = std::max(l.range, 0.25f);
        sfc.light_color_type[i][0] = l.color[0] * l.intensity;
        sfc.light_color_type[i][1] = l.color[1] * l.intensity;
        sfc.light_color_type[i][2] = l.color[2] * l.intensity;
        sfc.light_color_type[i][3] = static_cast<float>(l.type);
        sfc.light_dir_cone[i][0] = l.direction[0];
        sfc.light_dir_cone[i][1] = l.direction[1];
        sfc.light_dir_cone[i][2] = l.direction[2];
        sfc.light_dir_cone[i][3] = l.cos_half_cone;
        sfc.local_shadow_layout[i][0] = std::clamp(l.distance_scale, 0.2f, 2.0f);
        sfc.local_shadow_layout[i][1] = std::clamp(l.quality, 0.1f, 1.0f);
    }
    m_backend->update_buffer(m_scene_cb, &sfc, sizeof(sfc));

    draw_fullscreen(m_vol_lights_ps, m_scene_cb, scene_color_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h, depth_tex, RHI_INVALID_HANDLE, params.additive);
}

void vk_postprocess_stack::render_volumetric_smoke(
    rhi::rhi_texture_handle scene_color_tex,
    rhi::rhi_texture_handle depth_tex,
    vk_volumetric_smoke_params const& params,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || depth_tex == RHI_INVALID_HANDLE || !params.boxes || params.box_count == 0)
        return;

    scene_forward_object_constants sfc = {};
    std::memcpy(sfc.world, params.inv_view_proj, sizeof(sfc.world));
    sfc.ambient_color[0] = params.ambient_color[0];
    sfc.ambient_color[1] = params.ambient_color[1];
    sfc.ambient_color[2] = params.ambient_color[2];
    sfc.ambient_color[3] = params.time;
    sfc.volume_params[0] = static_cast<float>(std::max(1u, viewport_w));
    sfc.volume_params[1] = static_cast<float>(std::max(1u, viewport_h));
    sfc.volume_params[2] = std::max(params.fog_far, 30.0f);
    u32 const count = std::min<u32>(params.box_count, 16u);
    sfc.volume_params[3] = static_cast<float>(count);
    sfc.viewport_params[0] = params.camera_pos[0];
    sfc.viewport_params[1] = params.camera_pos[1];
    sfc.viewport_params[2] = params.camera_pos[2];
    sfc.viewport_params[3] = 1.0f;
    for (u32 i = 0; i < count; ++i)
    {
        auto const& b = params.boxes[i];
        sfc.light_pos_range[i][0] = b.center[0];
        sfc.light_pos_range[i][1] = b.center[1];
        sfc.light_pos_range[i][2] = b.center[2];
        sfc.light_pos_range[i][3] = std::max(b.radius, 0.25f);
        sfc.light_color_type[i][0] = b.color[0];
        sfc.light_color_type[i][1] = b.color[1];
        sfc.light_color_type[i][2] = b.color[2];
        sfc.light_color_type[i][3] = b.is_fire ? 1.0f : 0.0f;
        sfc.light_dir_cone[i][0] = std::max(b.half_extents[0], 0.25f);
        sfc.light_dir_cone[i][1] = std::max(b.half_extents[1], 0.25f);
        sfc.light_dir_cone[i][2] = std::max(b.half_extents[2], 0.25f);
        sfc.light_dir_cone[i][3] = std::max(b.density, 0.05f);
    }
    m_backend->update_buffer(m_scene_cb, &sfc, sizeof(sfc));

    draw_fullscreen(m_vol_smoke_ps, m_scene_cb, scene_color_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h, depth_tex, RHI_INVALID_HANDLE);
}

void vk_postprocess_stack::composite_volumetric_additive(
    rhi::rhi_texture_handle vol_tex,
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || vol_tex == RHI_INVALID_HANDLE)
        return;

    postprocess_constants ppc = {};
    ppc.viewport[0] = static_cast<float>(std::max(1u, viewport_w));
    ppc.viewport[1] = static_cast<float>(std::max(1u, viewport_h));
    m_backend->update_buffer(m_pp_cb, &ppc, sizeof(ppc));

    draw_fullscreen(m_vol_composite_ps, m_pp_cb, vol_tex, RHI_INVALID_HANDLE,
        m_textures->linear_clamp_sampler(), viewport_w, viewport_h,
        RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, true);
}

} // namespace xray::render::vulkan
