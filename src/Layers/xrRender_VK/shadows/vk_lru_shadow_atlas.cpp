#include "shadows/vk_lru_shadow_atlas.h"

#include "postprocess/vk_taa.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

char const* k_shadow_depth_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos : POSITION0;
};

struct VSOut
{
    float4 pos : SV_Position;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    return o;
}
)";

char const* k_shadow_depth_ps_hlsl = R"(
struct PSIn
{
    float4 pos : SV_Position;
};

void main(PSIn input)
{
}
)";

char const* k_shadow_aref_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos : POSITION0;
    [[vk::location(1)]] float2 uv  : TEXCOORD0;
};

struct VSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.uv = input.uv;
    return o;
}
)";

char const* k_shadow_aref_ps_hlsl = R"(
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);
#if USE_BINDLESS_2D
[[vk::binding(0, 3)]] Texture2D<float4> g_textures[8192] : register(t0, space3);
[[vk::push_constant]] struct BindlessTexPC { uint4 slots; } g_tex_pc;
#else
[[vk::binding(0, 1)]] Texture2D<float4> g_albedo  : register(t0, space1);
#endif

[[vk::binding(0, 2)]] cbuffer ObjectConstants : register(b0, space2)
{
    row_major float4x4 world;
    float4 tint;
    float4 parameters;
};

struct PSIn
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

void main(PSIn input)
{
#if USE_BINDLESS_2D
    float a = g_textures[NonUniformResourceIndex(g_tex_pc.slots.x)].Sample(g_sampler, input.uv).a;
#else
    float a = g_albedo.Sample(g_sampler, input.uv).a;
#endif
    if (a < parameters.x)
        discard;
}
)";

char const* k_pcf_fs_vs_hlsl = R"(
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

char const* k_pcf_shadow_ps_hlsl = R"(
[[vk::binding(0, 2)]] cbuffer ShadowLightingConstants : register(b0, space2)
{
    row_major float4x4 inverse_projection;
    float4 viewport;
    float4 light_direction;
    float4 light_color;
    float4 light_factors;
    float4 light_position_range;
    float4 spot_parameters;
    float4 ambient;
    float4 fog_color_distance;
    float4 fog_parameters;
    row_major float4x4 shadow_matrix0;
    row_major float4x4 shadow_matrix1;
    row_major float4x4 shadow_matrix2;
    row_major float4x4 shadow_matrix3;
    float4 shadow_splits;
    float4 shadow_parameters;
};

[[vk::binding(0, 1)]] Texture2D<float>       scene_depth     : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState           nearest_sampler : register(s0, space1);
[[vk::binding(6, 1)]] SamplerComparisonState shadow_sampler  : register(s6, space1);
[[vk::binding(7, 1)]] Texture2D<float>       shadow_atlas    : register(t7, space1);

struct PSIn
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

float sample_pcf_3x3(float3 q, float2 tile_offset, float2 tile_scale, float texel)
{
    float2 local_uv = q.xy * 0.5f + 0.5f;
    if (any(local_uv < 0.0f) || any(local_uv > 1.0f) || q.z < 0.0f || q.z > 1.0f)
        return 1.0f;

    float2 low = tile_offset + texel * 1.5f;
    float2 high = tile_offset + tile_scale - texel * 1.5f;
    float2 base_uv = tile_offset + local_uv * tile_scale;
    float cmp_d = q.z - spot_parameters.w;

    float sum = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 s_uv = clamp(base_uv + float2(float(x), float(y)) * texel, low, high);
            sum += shadow_atlas.SampleCmpLevelZero(shadow_sampler, s_uv, cmp_d);
        }
    }
    return sum * (1.0f / 9.0f);
}

float4 main(PSIn input) : SV_Target0
{
    float2 uv = viewport.xy + input.uv * viewport.zw;
    float depth = scene_depth.SampleLevel(nearest_sampler, uv, 0).r;
    if (depth >= 0.99999f)
        return float4(ambient.rgb * 0.25f, 1.0f);

    float4 world_h = mul(inverse_projection, float4(input.uv * 2.0f - 1.0f, depth, 1.0f));
    float3 world_pos = world_h.xyz / (abs(world_h.w) > 1e-6f ? world_h.w : 1.0f);

    float3 delta = light_position_range.xyz - world_pos;
    float d2 = dot(delta, delta);
    float range = max(light_position_range.w, 1e-3f);
    float att = saturate(1.0f - d2 / (range * range));
    att *= att;

    float4 light_clip = mul(shadow_matrix0, float4(world_pos, 1.0f));
    float vis = 1.0f;
    if (light_clip.w > 1e-5f)
    {
        float3 q = light_clip.xyz / light_clip.w;
        vis = sample_pcf_3x3(q, shadow_parameters.xy, float2(shadow_parameters.z, shadow_parameters.z), shadow_parameters.w);
    }

    float3 lit = ambient.rgb + light_color.rgb * (light_color.a * att * vis);
    return float4(clamp(lit, 0.0f, 65504.0f), 1.0f);
}
)";

} // namespace

vk_lru_shadow_atlas::~vk_lru_shadow_atlas()
{
    shutdown();
}

bool vk_lru_shadow_atlas::initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_textures = &textures;

    rhi::shader_compile_options opts;
    opts.entry = "main";
    rhi::shader_compile_options aref_ps_opts = opts;
    aref_ps_opts.defines.push_back(backend.supports_bindless() ? "USE_BINDLESS_2D=1" : "USE_BINDLESS_2D=0");
    auto svs = compiler.compile(k_shadow_depth_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto sps = compiler.compile(k_shadow_depth_ps_hlsl, rhi::shader_stage::pixel, opts);
    auto avs = compiler.compile(k_shadow_aref_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto aps = compiler.compile(k_shadow_aref_ps_hlsl, rhi::shader_stage::pixel, aref_ps_opts);
    auto pvs = compiler.compile(k_pcf_fs_vs_hlsl, rhi::shader_stage::vertex, opts);
    auto pps = compiler.compile(k_pcf_shadow_ps_hlsl, rhi::shader_stage::pixel, opts);
    if (!svs.success || !sps.success || !avs.success || !aps.success || !pvs.success || !pps.success)
        throw std::runtime_error("Shadow atlas HLSL compile failed: " + svs.error_log + sps.error_log + avs.error_log + aps.error_log + pvs.error_log + pps.error_log);

    m_shadow_vs = backend.create_shader(rhi::shader_stage::vertex, svs.bytecode.data(), svs.bytecode.size() * sizeof(u32), "main");
    m_shadow_ps = backend.create_shader(rhi::shader_stage::pixel, sps.bytecode.data(), sps.bytecode.size() * sizeof(u32), "main");
    m_shadow_aref_vs = backend.create_shader(rhi::shader_stage::vertex, avs.bytecode.data(), avs.bytecode.size() * sizeof(u32), "main");
    m_shadow_aref_ps = backend.create_shader(rhi::shader_stage::pixel, aps.bytecode.data(), aps.bytecode.size() * sizeof(u32), "main");
    m_pcf_vs = backend.create_shader(rhi::shader_stage::vertex, pvs.bytecode.data(), pvs.bytecode.size() * sizeof(u32), "main");
    m_pcf_ps = backend.create_shader(rhi::shader_stage::pixel, pps.bytecode.data(), pps.bytecode.size() * sizeof(u32), "main");

    m_frame_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(frame_constants), nullptr);
    m_obj_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(object_constants), nullptr);
    m_shadow_lit_cb = backend.create_buffer(rhi::buffer_type::constant, sizeof(shadow_lighting_constants), nullptr);

    rhi::sampler_desc cmp_desc;
    cmp_desc.comparison = true;
    cmp_desc.compare = rhi::comparison_func::less_equal;
    cmp_desc.min_filter = rhi::sampler_filter::linear;
    cmp_desc.mag_filter = rhi::sampler_filter::linear;
    cmp_desc.mip_filter = rhi::sampler_filter::nearest;
    cmp_desc.address_u = rhi::sampler_address::clamp;
    cmp_desc.address_v = rhi::sampler_address::clamp;
    m_cmp_sampler = backend.create_sampler(cmp_desc);

    m_stats = {};
    m_initialized = (m_shadow_vs != RHI_INVALID_HANDLE && m_shadow_ps != RHI_INVALID_HANDLE
        && m_shadow_aref_vs != RHI_INVALID_HANDLE && m_shadow_aref_ps != RHI_INVALID_HANDLE
        && m_pcf_vs != RHI_INVALID_HANDLE && m_pcf_ps != RHI_INVALID_HANDLE
        && m_frame_cb != RHI_INVALID_HANDLE && m_obj_cb != RHI_INVALID_HANDLE
        && m_shadow_lit_cb != RHI_INVALID_HANDLE && m_cmp_sampler != RHI_INVALID_HANDLE);
    return m_initialized;
}

void vk_lru_shadow_atlas::shutdown() noexcept
{
    if (!m_backend)
        return;
    for (auto& slot : m_extent_pool)
    {
        if (slot.static_cache != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(slot.static_cache);
        if (slot.texture != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(slot.texture);
        slot = {};
    }
    if (m_cmp_sampler != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_cmp_sampler);
    if (m_shadow_lit_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_shadow_lit_cb);
    if (m_obj_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_obj_cb);
    if (m_frame_cb != RHI_INVALID_HANDLE)
        m_backend->destroy_buffer(m_frame_cb);
    if (m_pcf_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_pcf_ps);
    if (m_pcf_vs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_pcf_vs);
    if (m_shadow_aref_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_shadow_aref_ps);
    if (m_shadow_aref_vs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_shadow_aref_vs);
    if (m_shadow_ps != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_shadow_ps);
    if (m_shadow_vs != RHI_INVALID_HANDLE)
        m_backend->destroy_shader(m_shadow_vs);

    m_shadow_vs = m_shadow_ps = m_shadow_aref_vs = m_shadow_aref_ps = m_pcf_vs = m_pcf_ps = RHI_INVALID_HANDLE;
    m_frame_cb = m_obj_cb = m_shadow_lit_cb = RHI_INVALID_HANDLE;
    m_cmp_sampler = RHI_INVALID_HANDLE;
    m_active_pass_atlas = RHI_INVALID_HANDLE;
    m_tiles.clear();
    m_light_to_tile.clear();
    m_tile_layout_extent = 0;
    m_extent_serial = 0;
    m_tile_serial = 0;
    m_backend = nullptr;
    m_textures = nullptr;
    m_initialized = false;
}

rhi::rhi_texture_handle vk_lru_shadow_atlas::acquire_atlas_extent(u32 extent)
{
    if (!m_initialized || extent < 128 || extent > 4096 || (extent & (extent - 1)) != 0)
        throw std::runtime_error("Shadow atlas extent must be a power of two in [128, 4096]");

    for (auto& slot : m_extent_pool)
    {
        if (slot.texture != RHI_INVALID_HANDLE && slot.extent == extent)
        {
            slot.last_use = ++m_extent_serial;
            ++m_stats.extent_cache_hits;
            return slot.texture;
        }
    }

    auto target = std::find_if(m_extent_pool.begin(), m_extent_pool.end(),
        [](extent_slot const& s) { return s.texture == RHI_INVALID_HANDLE; });
    bool evicted = false;
    if (target == m_extent_pool.end())
    {
        target = std::min_element(m_extent_pool.begin(), m_extent_pool.end(),
            [](extent_slot const& a, extent_slot const& b) { return a.last_use < b.last_use; });
        evicted = true;
    }

    rhi::texture_desc desc;
    desc.width = extent;
    desc.height = extent;
    desc.pixel_format = rhi::format::d32_float;
    desc.usage = rhi::texture_usage::depth_stencil;
    auto tex = m_backend->create_texture(desc, {});
    if (tex == RHI_INVALID_HANDLE)
        throw std::runtime_error("Failed to allocate d32_float shadow atlas texture");

    if (target->static_cache != RHI_INVALID_HANDLE)
    {
        m_backend->destroy_texture(target->static_cache);
        target->static_cache = RHI_INVALID_HANDLE;
    }
    if (target->texture != RHI_INVALID_HANDLE)
    {
        m_backend->destroy_texture(target->texture);
        if (evicted)
            ++m_stats.extent_evictions;
    }
    target->texture = tex;
    target->extent = extent;
    target->last_use = ++m_extent_serial;
    target->cleared = false;
    target->static_cache_cleared = false;
    ++m_stats.extent_cache_misses;
    return tex;
}

rhi::rhi_texture_handle vk_lru_shadow_atlas::acquire_static_cache(u32 extent)
{
    if (!m_initialized)
        return RHI_INVALID_HANDLE;
    (void)acquire_atlas_extent(extent);
    for (auto& slot : m_extent_pool)
    {
        if (slot.texture != RHI_INVALID_HANDLE && slot.extent == extent)
        {
            if (slot.static_cache == RHI_INVALID_HANDLE)
            {
                rhi::texture_desc desc;
                desc.width = extent;
                desc.height = extent / 2u;
                desc.pixel_format = rhi::format::d32_float;
                desc.usage = rhi::texture_usage::depth_stencil;
                slot.static_cache = m_backend->create_texture(desc, {});
                slot.static_cache_cleared = false;
            }
            if (slot.static_cache != RHI_INVALID_HANDLE && !slot.static_cache_cleared)
            {
                m_backend->transition_texture(slot.static_cache, rhi::resource_state::depth_write);
                rhi::render_pass_desc clear_pass;
                clear_pass.depth.texture = slot.static_cache;
                clear_pass.depth.load = rhi::attachment_load::clear;
                clear_pass.depth.store = rhi::attachment_store::store;
                clear_pass.depth.clear_depth = 1.0f;
                m_backend->begin_render_pass(clear_pass);
                m_backend->end_render_pass();
                slot.static_cache_cleared = true;
            }
            return slot.static_cache;
        }
    }
    return RHI_INVALID_HANDLE;
}

bool vk_lru_shadow_atlas::copy_tile_to_static_cache(u32 atlas_extent, vk_shadow_tile const& tile)
{
    if (!m_initialized || tile.size == 0 || tile.y < atlas_extent / 2u)
        return false;
    rhi::rhi_texture_handle const atlas = acquire_atlas_extent(atlas_extent);
    rhi::rhi_texture_handle const cache = acquire_static_cache(atlas_extent);
    if (atlas == RHI_INVALID_HANDLE || cache == RHI_INVALID_HANDLE)
        return false;
    m_backend->copy_depth_tile(atlas, tile.x, tile.y, cache, tile.x, tile.y - atlas_extent / 2u, tile.size, tile.size);
    return true;
}

bool vk_lru_shadow_atlas::copy_tile_from_static_cache(u32 atlas_extent, vk_shadow_tile const& tile)
{
    if (!m_initialized || tile.size == 0 || tile.y < atlas_extent / 2u)
        return false;
    rhi::rhi_texture_handle const atlas = acquire_atlas_extent(atlas_extent);
    rhi::rhi_texture_handle const cache = acquire_static_cache(atlas_extent);
    if (atlas == RHI_INVALID_HANDLE || cache == RHI_INVALID_HANDLE)
        return false;
    m_backend->copy_depth_tile(cache, tile.x, tile.y - atlas_extent / 2u, atlas, tile.x, tile.y, tile.size, tile.size);
    return true;
}

void vk_lru_shadow_atlas::ensure_atlas_depth_read(u32 atlas_extent)
{
    if (!m_initialized)
        return;
    rhi::rhi_texture_handle const atlas = acquire_atlas_extent(atlas_extent);
    if (atlas != RHI_INVALID_HANDLE)
        m_backend->transition_texture(atlas, rhi::resource_state::depth_read);
}

void vk_lru_shadow_atlas::rebuild_tile_layout(u32 atlas_extent)
{
    if (m_tile_layout_extent == atlas_extent && !m_tiles.empty())
        return;

    m_tiles.clear();
    m_light_to_tile.clear();
    m_tile_layout_extent = atlas_extent;
    float const inv_e = 1.0f / static_cast<float>(atlas_extent);

    auto add_tile = [&](vk_shadow_tile_tier tier, u32 x, u32 y, u32 size)
    {
        vk_shadow_tile t;
        t.tier = tier;
        t.x = x;
        t.y = y;
        t.size = size;
        t.uv_offset[0] = static_cast<float>(x) * inv_e;
        t.uv_offset[1] = static_cast<float>(y) * inv_e;
        t.uv_scale[0] = static_cast<float>(size) * inv_e;
        t.uv_scale[1] = static_cast<float>(size) * inv_e;
        m_tiles.push_back(t);
    };

    // Partition E x E into 3 non-overlapping tiers:
    //   high (2 tiles): E/2 x E/2 across top half [0..E, 0..E/2)
    //   mid  (4 tiles): E/4 x E/4 in bottom-left quadrant [0..E/2, E/2..E)
    //   low  (16 tiles): E/8 x E/8 in bottom-right quadrant [E/2..E, E/2..E)
    u32 const high_sz = atlas_extent / 2;
    u32 const mid_sz = atlas_extent / 4;
    u32 const low_sz = atlas_extent / 8;

    add_tile(vk_shadow_tile_tier::high, 0, 0, high_sz);
    add_tile(vk_shadow_tile_tier::high, high_sz, 0, high_sz);

    for (u32 row = 0; row < 2; ++row)
    {
        for (u32 col = 0; col < 2; ++col)
            add_tile(vk_shadow_tile_tier::mid, col * mid_sz, high_sz + row * mid_sz, mid_sz);
    }

    for (u32 row = 0; row < 4; ++row)
    {
        for (u32 col = 0; col < 4; ++col)
            add_tile(vk_shadow_tile_tier::low, high_sz + col * low_sz, high_sz + row * low_sz, low_sz);
    }
    m_stats.active_tiles = 0;
}

vk_shadow_tile const& vk_lru_shadow_atlas::allocate_or_touch_tile(
    u64 light_id,
    vk_shadow_tile_tier tier,
    u32 atlas_extent,
    bool force_dirty)
{
    rebuild_tile_layout(atlas_extent);

    if (auto it = m_light_to_tile.find(light_id); it != m_light_to_tile.end())
    {
        vk_shadow_tile& existing = m_tiles[it->second];
        if (existing.occupied && existing.light_id == light_id && existing.tier == tier)
        {
            existing.last_use = ++m_tile_serial;
            if (force_dirty)
                existing.dirty = true;
            ++m_stats.tile_cache_hits;
            return existing;
        }
        existing.occupied = false;
        existing.light_id = 0;
        existing.dirty = true;
        m_light_to_tile.erase(it);
        if (m_stats.active_tiles > 0)
            --m_stats.active_tiles;
    }

    size_t free_idx = m_tiles.size();
    size_t lru_idx = m_tiles.size();
    u64 min_use = UINT64_MAX;
    for (size_t i = 0; i < m_tiles.size(); ++i)
    {
        if (m_tiles[i].tier != tier)
            continue;
        if (!m_tiles[i].occupied)
        {
            free_idx = i;
            break;
        }
        if (m_tiles[i].last_use < min_use)
        {
            min_use = m_tiles[i].last_use;
            lru_idx = i;
        }
    }

    size_t const chosen = (free_idx < m_tiles.size()) ? free_idx : lru_idx;
    if (chosen >= m_tiles.size())
        throw std::runtime_error("No shadow atlas tiles exist for requested tier");

    vk_shadow_tile& slot = m_tiles[chosen];
    if (slot.occupied)
    {
        m_light_to_tile.erase(slot.light_id);
        ++m_stats.tile_evictions;
    }
    else
    {
        ++m_stats.active_tiles;
    }

    slot.occupied = true;
    slot.light_id = light_id;
    slot.last_use = ++m_tile_serial;
    slot.dirty = true;
    m_light_to_tile[light_id] = chosen;
    ++m_stats.tile_cache_misses;
    return slot;
}

void vk_lru_shadow_atlas::invalidate_light(u64 light_id)
{
    auto it = m_light_to_tile.find(light_id);
    if (it == m_light_to_tile.end())
        return;
    vk_shadow_tile& slot = m_tiles[it->second];
    slot.occupied = false;
    slot.light_id = 0;
    slot.dirty = true;
    m_light_to_tile.erase(it);
    if (m_stats.active_tiles > 0)
        --m_stats.active_tiles;
}

void vk_lru_shadow_atlas::reset_tiles()
{
    for (auto& tile : m_tiles)
    {
        tile.occupied = false;
        tile.light_id = 0;
        tile.dirty = true;
        tile.last_use = 0;
    }
    m_light_to_tile.clear();
    m_stats.active_tiles = 0;
}

void vk_lru_shadow_atlas::begin_shadow_atlas_pass(u32 atlas_extent, bool clear_atlas)
{
    if (!m_initialized)
        throw std::runtime_error("vk_lru_shadow_atlas is not initialized");
    rhi::rhi_texture_handle atlas = acquire_atlas_extent(atlas_extent);
    m_active_pass_atlas = atlas;

    for (auto& slot : m_extent_pool)
    {
        if (slot.texture == atlas)
        {
            if (!slot.cleared)
            {
                clear_atlas = true;
                slot.cleared = true;
            }
            break;
        }
    }

    m_backend->transition_texture(atlas, rhi::resource_state::depth_write);
    rhi::render_pass_desc pass;
    pass.depth.texture = atlas;
    pass.depth.load = clear_atlas ? rhi::attachment_load::clear : rhi::attachment_load::load;
    pass.depth.store = rhi::attachment_store::store;
    pass.depth.clear_depth = 1.0f;
    pass.depth.clear_stencil = 0;
    m_backend->begin_render_pass(pass);
    m_backend->set_depth_bias(2.5f, 2.75f);
}

void vk_lru_shadow_atlas::render_tile_indirect_opaque(
    vk_shadow_tile const& tile,
    float const light_view[16],
    float const light_proj[16],
    rhi::rhi_buffer_handle vb,
    rhi::rhi_buffer_handle ib,
    u32 vertex_stride,
    u32 position_offset,
    rhi::rhi_buffer_handle indirect_buf,
    rhi::rhi_buffer_handle count_buf,
    u32 max_draw_count,
    bool clear_tile)
{
    if (!m_initialized || m_active_pass_atlas == RHI_INVALID_HANDLE)
        return;

    auto& b = *m_backend;
    if (clear_tile)
        b.clear_depth_rect(tile.x, tile.y, tile.size, tile.size, 1.0f);

    if (vb == RHI_INVALID_HANDLE || ib == RHI_INVALID_HANDLE
        || indirect_buf == RHI_INVALID_HANDLE || count_buf == RHI_INVALID_HANDLE
        || max_draw_count == 0u || !b.supports_draw_indirect_count())
    {
        if (auto it = m_light_to_tile.find(tile.light_id); it != m_light_to_tile.end())
            m_tiles[it->second].dirty = false;
        return;
    }

    frame_constants fc = {};
    std::memcpy(fc.view, light_view, sizeof(fc.view));
    std::memcpy(fc.projection, light_proj, sizeof(fc.projection));
    b.update_buffer(m_frame_cb, &fc, sizeof(fc));

    object_constants oc = {};
    identity(oc.world);
    b.update_buffer(m_obj_cb, &oc, sizeof(oc));

    b.set_viewport(static_cast<float>(tile.x), static_cast<float>(tile.y), static_cast<float>(tile.size), static_cast<float>(tile.size));
    b.set_scissor(tile.x, tile.y, tile.size, tile.size);
    b.set_topology(rhi::topology::triangle_list);
    b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    b.set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    b.set_stencil_state(false);
    b.set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    b.bind_shader(rhi::shader_stage::vertex, m_shadow_vs);
    b.bind_shader(rhi::shader_stage::pixel, m_shadow_ps);
    b.bind_constant_buffer(0, m_frame_cb);
    b.bind_constant_buffer(1, m_obj_cb);

    rhi::vertex_input_layout layout;
    layout.stride = vertex_stride;
    layout.attributes = {{0, rhi::format::r32g32b32_float, position_offset}};
    b.set_vertex_layout(layout);

    b.draw_indexed_indirect_count(vb, ib, indirect_buf, 0u, count_buf, 0u, max_draw_count, 20u);

    if (auto it = m_light_to_tile.find(tile.light_id); it != m_light_to_tile.end())
        m_tiles[it->second].dirty = false;
}

void vk_lru_shadow_atlas::render_tile_casters(
    vk_shadow_tile const& tile,
    float const light_view[16],
    float const light_proj[16],
    std::vector<vk_shadow_caster_draw> const& casters,
    bool clear_tile)
{
    if (!m_initialized || m_active_pass_atlas == RHI_INVALID_HANDLE)
        return;

    auto& b = *m_backend;
    if (clear_tile)
        b.clear_depth_rect(tile.x, tile.y, tile.size, tile.size, 1.0f);
    if (casters.empty())
    {
        if (auto it = m_light_to_tile.find(tile.light_id); it != m_light_to_tile.end())
            m_tiles[it->second].dirty = false;
        return;
    }

    frame_constants fc = {};
    std::memcpy(fc.view, light_view, sizeof(fc.view));
    std::memcpy(fc.projection, light_proj, sizeof(fc.projection));
    b.update_buffer(m_frame_cb, &fc, sizeof(fc));

    b.set_viewport(static_cast<float>(tile.x), static_cast<float>(tile.y), static_cast<float>(tile.size), static_cast<float>(tile.size));
    b.set_scissor(tile.x, tile.y, tile.size, tile.size);
    b.set_topology(rhi::topology::triangle_list);
    b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    b.set_depth_stencil_state(true, true, rhi::comparison_func::less_equal);
    b.set_stencil_state(false);
    b.set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    b.bind_shader(rhi::shader_stage::vertex, m_shadow_vs);
    b.bind_shader(rhi::shader_stage::pixel, m_shadow_ps);
    b.bind_constant_buffer(0, m_frame_cb);

    auto flush_batch = [&]()
    {
        if (!m_draw_batch.empty())
        {
            b.draw_indexed_batch(m_draw_batch);
            m_draw_batch.clear();
        }
    };

    m_draw_batch.clear();
    m_opaque_indices.clear();
    m_aref_indices.clear();
    for (size_t i = 0; i < casters.size(); ++i)
    {
        auto const& c = casters[i];
        if (c.vb == RHI_INVALID_HANDLE || c.ib == RHI_INVALID_HANDLE || c.index_count == 0)
            continue;
        if (c.alpha_texture != RHI_INVALID_HANDLE && c.alpha_cutoff > 0.0f)
            m_aref_indices.push_back(static_cast<u32>(i));
        else
            m_opaque_indices.push_back(static_cast<u32>(i));
    }
    std::sort(m_opaque_indices.begin(), m_opaque_indices.end(), [&](u32 a, u32 b_idx)
    {
        auto const& ca = casters[a];
        auto const& cb = casters[b_idx];
        if (ca.is_identity_world != cb.is_identity_world)
            return ca.is_identity_world > cb.is_identity_world;
        if (ca.vertex_stride != cb.vertex_stride)
            return ca.vertex_stride < cb.vertex_stride;
        if (ca.position_offset != cb.position_offset)
            return ca.position_offset < cb.position_offset;
        if (ca.vb != cb.vb)
            return ca.vb < cb.vb;
        return ca.ib < cb.ib;
    });

    u32 last_stride = UINT32_MAX;
    u32 last_pos_offset = UINT32_MAX;
    bool has_obj_cb = false;
    bool last_identity = false;
    float last_world[16] = {};

    for (u32 idx : m_opaque_indices)
    {
        auto const& c = casters[idx];

        bool const layout_changed = (c.vertex_stride != last_stride || c.position_offset != last_pos_offset);
        bool const world_changed = !has_obj_cb
            || (!(c.is_identity_world && last_identity)
                && std::memcmp(last_world, c.world, sizeof(last_world)) != 0);

        if (layout_changed || world_changed)
        {
            flush_batch();
            if (layout_changed)
            {
                rhi::vertex_input_layout layout;
                layout.stride = c.vertex_stride;
                layout.attributes = {{0, rhi::format::r32g32b32_float, c.position_offset}};
                b.set_vertex_layout(layout);
                last_stride = c.vertex_stride;
                last_pos_offset = c.position_offset;
            }
            if (world_changed)
            {
                object_constants oc = {};
                std::memcpy(oc.world, c.world, sizeof(oc.world));
                b.update_buffer(m_obj_cb, &oc, sizeof(oc));
                b.bind_constant_buffer(1, m_obj_cb);
                std::memcpy(last_world, c.world, sizeof(last_world));
                last_identity = c.is_identity_world;
                has_obj_cb = true;
            }
        }
        m_draw_batch.push_back({c.vb, c.ib, c.index_count, c.first_index, c.vertex_offset});
    }
    flush_batch();

    if (!m_aref_indices.empty())
    {
        bool const use_bindless = b.supports_bindless();
        b.bind_shader(rhi::shader_stage::vertex, m_shadow_aref_vs);
        b.bind_shader(rhi::shader_stage::pixel, m_shadow_aref_ps);
        b.bind_sampler(0, m_textures->linear_repeat_sampler());

        std::sort(m_aref_indices.begin(), m_aref_indices.end(), [&](u32 a, u32 b_idx)
        {
            auto const& ca = casters[a];
            auto const& cb = casters[b_idx];
            if (ca.alpha_texture != cb.alpha_texture)
                return ca.alpha_texture < cb.alpha_texture;
            if (ca.is_identity_world != cb.is_identity_world)
                return ca.is_identity_world > cb.is_identity_world;
            if (ca.alpha_cutoff != cb.alpha_cutoff)
                return ca.alpha_cutoff < cb.alpha_cutoff;
            if (ca.vb != cb.vb)
                return ca.vb < cb.vb;
            return ca.ib < cb.ib;
        });

        last_stride = UINT32_MAX;
        last_pos_offset = UINT32_MAX;
        u32 last_uv_offset = UINT32_MAX;
        rhi::rhi_texture_handle last_tex = RHI_INVALID_HANDLE;
        u32 last_slot = UINT32_MAX;
        has_obj_cb = false;
        last_identity = false;
        float last_cutoff = -1.0f;

        for (u32 idx : m_aref_indices)
        {
            auto const& c = casters[idx];

            u32 const alpha_slot = use_bindless
                ? (c.alpha_slot != 0u ? c.alpha_slot : b.register_bindless_texture(c.alpha_texture))
                : 0u;
            bool const layout_changed = (c.vertex_stride != last_stride || c.position_offset != last_pos_offset || c.uv_offset != last_uv_offset);
            bool const tex_changed = use_bindless ? (alpha_slot != last_slot) : (c.alpha_texture != last_tex);
            bool const cb_changed = !has_obj_cb || c.alpha_cutoff != last_cutoff
                || (!(c.is_identity_world && last_identity) && std::memcmp(last_world, c.world, sizeof(last_world)) != 0);

            if (layout_changed || tex_changed || cb_changed)
            {
                flush_batch();
                if (layout_changed)
                {
                    rhi::vertex_input_layout layout;
                    layout.stride = c.vertex_stride;
                    layout.attributes = {
                        {0, rhi::format::r32g32b32_float, c.position_offset},
                        {1, rhi::format::r32g32_float, c.uv_offset}
                    };
                    b.set_vertex_layout(layout);
                    last_stride = c.vertex_stride;
                    last_pos_offset = c.position_offset;
                    last_uv_offset = c.uv_offset;
                }
                if (tex_changed)
                {
                    if (use_bindless)
                    {
                        u32 const slots[4] = {alpha_slot, 0u, 0u, 0u};
                        b.push_fragment_constants(slots);
                        last_slot = alpha_slot;
                    }
                    else
                    {
                        b.bind_texture(0, c.alpha_texture);
                        last_tex = c.alpha_texture;
                    }
                }
                if (cb_changed)
                {
                    object_constants oc = {};
                    std::memcpy(oc.world, c.world, sizeof(oc.world));
                    oc.parameters[0] = c.alpha_cutoff;
                    b.update_buffer(m_obj_cb, &oc, sizeof(oc));
                    b.bind_constant_buffer(1, m_obj_cb);
                    std::memcpy(last_world, c.world, sizeof(last_world));
                    last_identity = c.is_identity_world;
                    last_cutoff = c.alpha_cutoff;
                    has_obj_cb = true;
                }
            }
            m_draw_batch.push_back({c.vb, c.ib, c.index_count, c.first_index, c.vertex_offset});
        }
        flush_batch();
    }

    if (auto it = m_light_to_tile.find(tile.light_id); it != m_light_to_tile.end())
        m_tiles[it->second].dirty = false;
}

void vk_lru_shadow_atlas::end_shadow_atlas_pass()
{
    if (m_active_pass_atlas == RHI_INVALID_HANDLE)
        return;
    m_backend->set_depth_bias(0.0f, 0.0f);
    m_backend->end_render_pass();
    m_backend->transition_texture(m_active_pass_atlas, rhi::resource_state::depth_read);
    m_active_pass_atlas = RHI_INVALID_HANDLE;
}

void vk_lru_shadow_atlas::render_shadowed_light(
    rhi::rhi_texture_handle scene_depth,
    rhi::rhi_texture_handle atlas_tex,
    vk_shadow_tile const& tile,
    vk_local_shadow_light const& light,
    float const inverse_camera_vp[16],
    u32 viewport_w,
    u32 viewport_h)
{
    if (!m_initialized || scene_depth == RHI_INVALID_HANDLE || atlas_tex == RHI_INVALID_HANDLE || m_tile_layout_extent == 0)
        return;

    shadow_lighting_constants cb = {};
    std::memcpy(cb.lighting.inverse_projection, inverse_camera_vp, sizeof(cb.lighting.inverse_projection));
    cb.lighting.viewport[0] = 0.0f;
    cb.lighting.viewport[1] = 0.0f;
    cb.lighting.viewport[2] = 1.0f;
    cb.lighting.viewport[3] = 1.0f;
    cb.lighting.light_direction[0] = 0.0f;
    cb.lighting.light_direction[1] = -1.0f;
    cb.lighting.light_direction[2] = 0.0f;
    cb.lighting.light_direction[3] = 2.0f;
    cb.lighting.light_color[0] = light.color[0];
    cb.lighting.light_color[1] = light.color[1];
    cb.lighting.light_color[2] = light.color[2];
    cb.lighting.light_color[3] = light.intensity;
    cb.lighting.light_position_range[0] = light.position[0];
    cb.lighting.light_position_range[1] = light.position[1];
    cb.lighting.light_position_range[2] = light.position[2];
    cb.lighting.light_position_range[3] = light.range;
    cb.lighting.spot_parameters[3] = light.depth_bias;
    cb.lighting.ambient[0] = light.ambient;
    cb.lighting.ambient[1] = light.ambient;
    cb.lighting.ambient[2] = light.ambient;
    cb.lighting.ambient[3] = 1.0f;

    vk_taa_renderer::mul_mat4(light.light_proj, light.light_view, cb.matrices[0]);
    identity(cb.matrices[1]);
    identity(cb.matrices[2]);
    identity(cb.matrices[3]);

    cb.parameters[0] = tile.uv_offset[0];
    cb.parameters[1] = tile.uv_offset[1];
    cb.parameters[2] = tile.uv_scale[0];
    cb.parameters[3] = 1.0f / static_cast<float>(m_tile_layout_extent);

    auto& b = *m_backend;
    b.update_buffer(m_shadow_lit_cb, &cb, sizeof(cb));
    b.set_vertex_layout({});
    b.set_topology(rhi::topology::triangle_list);
    b.set_rasterizer_state(rhi::fill_mode::solid, rhi::cull_mode::none);
    b.set_depth_bias(0.0f, 0.0f);
    b.set_depth_stencil_state(false, false, rhi::comparison_func::always);
    b.set_stencil_state(false);
    b.set_blend_state(false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add);
    b.set_viewport(0.0f, 0.0f, static_cast<float>(viewport_w), static_cast<float>(viewport_h));
    b.set_scissor(0, 0, viewport_w, viewport_h);

    b.bind_shader(rhi::shader_stage::vertex, m_pcf_vs);
    b.bind_shader(rhi::shader_stage::pixel, m_pcf_ps);
    b.bind_constant_buffer(1, m_shadow_lit_cb);
    b.bind_sampler(0, m_textures->nearest_clamp_sampler());
    b.bind_sampler(1, m_cmp_sampler);
    b.bind_texture(0, scene_depth);
    b.bind_texture(5, atlas_tex);
    b.draw(3, 0);
}

} // namespace xray::render::vulkan
