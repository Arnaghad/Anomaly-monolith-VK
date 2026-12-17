#include "materials/vk_material_library.h"
#include "scene/vk_level_loader.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace xray::render::vulkan
{

namespace
{

#pragma pack(push, 4)
struct raw_blender_desc
{
    u64 cls;
    char name[128];
    char computer[32];
    u32 time;
    u16 version;
};
#pragma pack(pop)

char const* k_mat_vs_hlsl = R"(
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
    [[vk::location(0)]] float3 pos     : POSITION0;
    [[vk::location(1)]] float3 normal  : NORMAL0;
    [[vk::location(2)]] float2 uv      : TEXCOORD0;
    [[vk::location(3)]] float2 lmap_uv : TEXCOORD1;
    [[vk::location(4)]] float4 color   : COLOR0;
};

struct VSOut
{
    float4 pos       : SV_Position;
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float4 color     : COLOR0;
};

VSOut main(VSIn input)
{
    VSOut o;
    float4 wp = mul(world, float4(input.pos, 1.0f));
    float4 vp = mul(view, wp);
    o.pos = mul(projection, vp);
    o.world_nrm = mul((float3x3)world, input.normal);
    o.uv = input.uv;
    o.lmap_uv = input.lmap_uv;
    o.color = input.color;
    return o;
}
)";

char const* k_mat_ps_hlsl = R"(
[[vk::binding(0, 1)]] Texture2D<float4> g_albedo  : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState      g_sampler : register(s0, space1);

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
    float4 pos       : SV_Position;
    float3 world_nrm : TEXCOORD0;
    float2 uv        : TEXCOORD1;
    float2 lmap_uv   : TEXCOORD2;
    float4 color     : COLOR0;
};

float4 main(PSIn input) : SV_Target0
{
    float4 albedo = g_albedo.Sample(g_sampler, input.uv) * tint * input.color;
#if ALPHA_TEST
    if (albedo.a < max(0.01f, parameters.x))
        discard;
#endif
#if SELFLIGHT
    return albedo;
#else
    float3 n = normalize(input.world_nrm);
    float3 l = normalize(-light_direction.xyz);
    float ndotl = saturate(dot(n, l));
    float3 lit = ambient_color.rgb + light_color.rgb * ndotl;
    return float4(albedo.rgb * lit, albedo.a);
#endif
}
)";

std::string strip_lua_comments(std::string const& src)
{
    std::istringstream iss(src);
    std::string line, out;
    while (std::getline(iss, line))
    {
        auto pos = line.find("--");
        if (pos != std::string::npos)
            line.erase(pos);
        out += line;
        out.push_back('\n');
    }
    return out;
}

rhi::blend parse_blend_token(std::string tok)
{
    for (char& c : tok)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (tok.find("srcalpha") != std::string::npos && tok.find("inv") == std::string::npos)
        return rhi::blend::src_alpha;
    if (tok.find("invsrcalpha") != std::string::npos)
        return rhi::blend::inv_src_alpha;
    if (tok.find("srccolor") != std::string::npos && tok.find("inv") == std::string::npos)
        return rhi::blend::src_color;
    if (tok.find("invsrccolor") != std::string::npos)
        return rhi::blend::inv_src_color;
    if (tok.find("destalpha") != std::string::npos && tok.find("inv") == std::string::npos)
        return rhi::blend::dest_alpha;
    if (tok.find("destcolor") != std::string::npos && tok.find("inv") == std::string::npos)
        return rhi::blend::dest_color;
    if (tok.find("one") != std::string::npos)
        return rhi::blend::one;
    return rhi::blend::zero;
}

bool parse_bool_token(std::string tok)
{
    for (char& c : tok)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return tok.find("true") != std::string::npos || tok.find('1') != std::string::npos;
}

std::string trim(std::string s)
{
    auto not_ws = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_ws));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_ws).base(), s.end());
    return s;
}

} // namespace

pipeline_key vk_compiled_material::make_pipeline_key(rhi::vertex_input_layout const& layout) const
{
    pipeline_key key;
    key.vs_shader = vs;
    key.ps_shader = ps;
    key.prim_topology = rhi::topology::triangle_list;
    key.fill = rhi::fill_mode::solid;
    key.cull = desc.cull;
    key.depth_enable = desc.depth_test;
    key.depth_write = desc.depth_write;
    key.depth_func = rhi::comparison_func::less_equal;
    key.blend_enable = desc.blend_enable;
    key.src_blend = desc.src_blend;
    key.dst_blend = desc.dst_blend;
    key.blend_operation = desc.blend_op;
    key.vertex_layout = layout;
    return key;
}

vk_material_library::~vk_material_library()
{
    shutdown();
}

std::string vk_material_library::canonical_name(std::string s)
{
    for (char& c : s)
        c = (c == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void vk_material_library::compile_profile_shaders()
{
    rhi::shader_compile_options base_opts;
    base_opts.entry = "main";

    auto compile_stage = [&](char const* src, rhi::shader_stage stage, std::vector<std::string> const& defs)
    {
        rhi::shader_compile_options opts = base_opts;
        opts.defines = defs;
        auto res = m_compiler->compile(src, stage, opts);
        if (!res.success)
            throw std::runtime_error("Material shader compilation failed: " + res.error_log);
        ++m_stats.shader_variants_compiled;
        if (res.cache_hit)
            ++m_stats.shader_cache_hits;
        return m_backend->create_shader(stage, res.bytecode.data(), res.bytecode.size() * sizeof(u32), "main");
    };

    m_vs = compile_stage(k_mat_vs_hlsl, rhi::shader_stage::vertex, {});
    m_ps_opaque = compile_stage(k_mat_ps_hlsl, rhi::shader_stage::pixel, {"ALPHA_TEST=0", "SELFLIGHT=0"});
    m_ps_aref = compile_stage(k_mat_ps_hlsl, rhi::shader_stage::pixel, {"ALPHA_TEST=1", "SELFLIGHT=0"});
    m_ps_selflight = compile_stage(k_mat_ps_hlsl, rhi::shader_stage::pixel, {"ALPHA_TEST=0", "SELFLIGHT=1"});

    if (m_vs == RHI_INVALID_HANDLE || m_ps_opaque == RHI_INVALID_HANDLE
        || m_ps_aref == RHI_INVALID_HANDLE || m_ps_selflight == RHI_INVALID_HANDLE)
        throw std::runtime_error("Failed creating material VkShaderModules");
}

bool vk_material_library::initialize(vulkan_backend& backend, rhi::shader_compiler& compiler)
{
    shutdown();
    m_backend = &backend;
    m_compiler = &compiler;
    m_stats = {};

    compile_profile_shaders();

    // Built-in Anomaly baseline material presets
    register_material({"default", "base", "base", {}, vk_material_profile::opaque_lit, false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add, true, true, rhi::cull_mode::back, false, 0.0f, 0, false, true});
    register_material({"def_shaders/def_vertex", "base", "base", {}, vk_material_profile::opaque_lit, false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add, true, true, rhi::cull_mode::back, false, 0.0f, 0, false, true});
    register_material({"def_shaders/def_aref", "base", "base", {}, vk_material_profile::alpha_test, false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add, true, true, rhi::cull_mode::none, true, 0.35f, 1, false, true});
    register_material({"flora/def_aref", "flora", "flora", {}, vk_material_profile::alpha_test, false, rhi::blend::one, rhi::blend::zero, rhi::blend_op::add, true, true, rhi::cull_mode::none, true, 0.35f, 1, false, false});
    register_material({"effects/additive", "effects", "effects", {}, vk_material_profile::additive_fx, true, rhi::blend::src_alpha, rhi::blend::one, rhi::blend_op::add, true, false, rhi::cull_mode::none, false, 0.0f, 2, true, false});
    register_material({"hud/default", "hud", "hud", {}, vk_material_profile::alpha_blend, true, rhi::blend::src_alpha, rhi::blend::inv_src_alpha, rhi::blend_op::add, false, false, rhi::cull_mode::none, false, 0.0f, 3, true, false});

    m_initialized = true;
    return true;
}

void vk_material_library::shutdown() noexcept
{
    if (m_backend)
    {
        for (auto s : {m_vs, m_ps_opaque, m_ps_aref, m_ps_selflight})
        {
            if (s != RHI_INVALID_HANDLE)
                m_backend->destroy_shader(s);
        }
    }
    m_vs = m_ps_opaque = m_ps_aref = m_ps_selflight = RHI_INVALID_HANDLE;
    m_materials.clear();
    m_backend = nullptr;
    m_compiler = nullptr;
    m_initialized = false;
}

void vk_material_library::register_material(vk_material_desc desc)
{
    vk_compiled_material mat;
    mat.desc = std::move(desc);
    mat.desc.name = canonical_name(mat.desc.name);
    mat.vs = m_vs;
    switch (mat.desc.profile)
    {
        case vk_material_profile::alpha_test:
            mat.ps = m_ps_aref;
            break;
        case vk_material_profile::additive_fx:
        case vk_material_profile::alpha_blend:
        case vk_material_profile::selflight:
            mat.ps = m_ps_selflight;
            break;
        case vk_material_profile::opaque_lit:
        default:
            mat.ps = m_ps_opaque;
            break;
    }
    if (!m_materials.contains(mat.desc.name))
        ++m_stats.materials_registered;
    m_materials[mat.desc.name] = std::move(mat);
}

vk_compiled_material const* vk_material_library::resolve(std::string const& name) const
{
    std::string const key = canonical_name(name);
    if (auto it = m_materials.find(key); it != m_materials.end())
        return &it->second;
    if (auto it = m_materials.find("default"); it != m_materials.end())
        return &it->second;
    return nullptr;
}

bool vk_material_library::parse_shaders_xr_bytes(u8 const* data, size_t size)
{
    if (!m_initialized || !data || size < 8)
        return false;

    iff_reader root(data, size);
    iff_chunk_view blenders_ch;
    if (!root.find_chunk(2 /*blenders*/, blenders_ch))
        return false;

    iff_reader br(blenders_ch.data, blenders_ch.size);
    iff_chunk_view bch;
    size_t parsed = 0;
    while (br.next_chunk(bch))
    {
        if (bch.size < sizeof(raw_blender_desc))
            continue;
        raw_blender_desc bd = {};
        std::memcpy(&bd, bch.data, sizeof(bd));
        bd.name[sizeof(bd.name) - 1] = '\0';

        std::string const nm = canonical_name(bd.name);
        if (nm.empty())
            continue;

        vk_material_desc md;
        md.name = nm;
        md.is_lmap_compatible = (nm.find("lmap") != std::string::npos || nm.find("default") != std::string::npos);

        if (nm.find("aref") != std::string::npos || nm.find("flora") != std::string::npos
            || nm.find("tree") != std::string::npos || nm.find("fence") != std::string::npos)
        {
            md.profile = vk_material_profile::alpha_test;
            md.alpha_test = true;
            md.alpha_ref = 0.35f;
            md.cull = rhi::cull_mode::none;
            md.sorting_priority = 1;
        }
        else if (nm.find("effect") != std::string::npos || nm.find("selflight") != std::string::npos
            || nm.find("flame") != std::string::npos || nm.find("particle") != std::string::npos)
        {
            md.profile = vk_material_profile::additive_fx;
            md.blend_enable = true;
            md.src_blend = rhi::blend::src_alpha;
            md.dst_blend = rhi::blend::one;
            md.depth_write = false;
            md.cull = rhi::cull_mode::none;
            md.sorting_priority = 2;
        }
        else if (nm.find("trans") != std::string::npos || nm.find("hud") != std::string::npos
            || nm.find("ui") != std::string::npos || nm.find("glass") != std::string::npos)
        {
            md.profile = vk_material_profile::alpha_blend;
            md.blend_enable = true;
            md.src_blend = rhi::blend::src_alpha;
            md.dst_blend = rhi::blend::inv_src_alpha;
            md.depth_write = false;
            md.sorting_priority = 3;
        }
        else
        {
            md.profile = vk_material_profile::opaque_lit;
        }

        register_material(std::move(md));
        ++parsed;
    }

    return parsed > 0;
}

bool vk_material_library::load_shaders_xr_file(std::filesystem::path const& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    auto const sz = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    std::vector<u8> bytes(sz);
    if (sz > 0 && !f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz)))
        return false;
    return parse_shaders_xr_bytes(bytes.data(), bytes.size());
}

bool vk_material_library::parse_shader_script_text(std::string const& name, std::string const& lua_source)
{
    if (!m_initialized || name.empty())
        return false;

    std::string const clean = strip_lua_comments(lua_source);
    vk_material_desc md;
    md.name = canonical_name(name);

    std::smatch m;
    if (std::regex_search(clean, m, std::regex(R"re(:\s*begin\s*\(\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\))re")))
    {
        md.vs_name = m[1].str();
        md.ps_name = m[2].str();
    }

    if (std::regex_search(clean, m, std::regex(R"(:\s*blend\s*\(\s*([^,]+),\s*([^,]+),\s*([^)]+)\))")))
    {
        md.blend_enable = parse_bool_token(m[1].str());
        md.src_blend = parse_blend_token(m[2].str());
        md.dst_blend = parse_blend_token(m[3].str());
        if (md.blend_enable)
        {
            md.profile = (md.dst_blend == rhi::blend::one)
                ? vk_material_profile::additive_fx
                : vk_material_profile::alpha_blend;
            md.cull = rhi::cull_mode::none;
        }
    }

    if (std::regex_search(clean, m, std::regex(R"(:\s*zb\s*\(\s*([^,]+),\s*([^)]+)\))")))
    {
        md.depth_test = parse_bool_token(m[1].str());
        md.depth_write = parse_bool_token(m[2].str());
    }

    if (std::regex_search(clean, m, std::regex(R"(:\s*aref\s*\(\s*([^,]+),\s*([^)]+)\))")))
    {
        md.alpha_test = parse_bool_token(m[1].str());
        if (md.alpha_test)
        {
            int raw_ref = std::atoi(trim(m[2].str()).c_str());
            md.alpha_ref = std::clamp(float(raw_ref) / 255.0f, 0.01f, 0.99f);
            if (!md.blend_enable)
                md.profile = vk_material_profile::alpha_test;
        }
    }

    if (std::regex_search(clean, m, std::regex(R"(:\s*sorting\s*\(\s*([^,]+),\s*([^)]+)\))")))
    {
        md.sorting_priority = static_cast<u8>(std::clamp(std::atoi(trim(m[1].str()).c_str()), 0, 255));
        md.strict_sorting = parse_bool_token(m[2].str());
    }

    if (clean.find("selflight") != std::string::npos || md.ps_name.find("selflight") != std::string::npos)
        md.profile = vk_material_profile::selflight;

    register_material(std::move(md));
    return true;
}

bool vk_material_library::load_shader_script_file(std::string const& name, std::filesystem::path const& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    auto const sz = static_cast<size_t>(f.tellg());
    f.seekg(0, std::ios::beg);
    std::string text(sz, '\0');
    if (sz > 0 && !f.read(text.data(), static_cast<std::streamsize>(sz)))
        return false;
    return parse_shader_script_text(name, text);
}

} // namespace xray::render::vulkan
