#include "pal/os.h"
#include "rhi/content_hash.h"
#include "rhi/shader_compiler.h"
#include "vulkan/material_contract.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_platform_surface.h"

#include <spirv_reflect.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h2_shader_compiler_cache_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void write_text_file(std::filesystem::path const& path, std::string const& text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    check(bool(out), "open temp shader file for write");
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    check(!out.fail(), "flush temp shader file");
}

void set_process_env(char const* name, std::string const& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}

} // namespace

int main()
{
    auto const unique_stamp = std::to_string(xray::pal::current_process_id()) + "_"
        + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path const work_dir = std::filesystem::temp_directory_path() / ("monolith_h2_shader_test_" + unique_stamp);
    std::filesystem::path cache_dir = work_dir / "spirv_cache";
#if defined(_WIN32)
    // Exercise both temporary and final cache filenames beyond MAX_PATH.
    if (cache_dir.native().size() < 190)
        cache_dir /= std::wstring(189 - cache_dir.native().size(), L'x');
#endif
    std::filesystem::path const inc_dir = work_dir / "includes";

    struct cleanup_guard
    {
        std::filesystem::path dir;
        std::filesystem::path cache;
        ~cleanup_guard()
        {
            std::error_code ec;
#if defined(_WIN32)
            // MinGW remove_all can loop on entries its CRT cannot stat.
            for (auto const& entry : std::filesystem::directory_iterator(cache, ec))
                if (!DeleteFileW(xray::render::rhi::cache_util::windows_cache_path(entry.path()).c_str()))
                    return;
            if (ec)
                return;
#endif
            std::filesystem::remove_all(dir, ec);
        }
    } guard{work_dir, cache_dir};

    std::filesystem::create_directories(inc_dir);

    set_process_env("XRAY_SHADER_CACHE_DIR", cache_dir.string());

    // Write initial include file
    std::filesystem::path const inc_file = inc_dir / "test_tint.hlsli";
    write_text_file(inc_file, "float4 apply_tint(float4 c) { return c * float4(1.0, 0.5, 0.25, 1.0); }\n");

    std::string const vs_source = R"(
[[vk::binding(0, 0)]] cbuffer FrameConstants : register(b0, space0)
{
    row_major float4x4 view;
    row_major float4x4 projection;
};

struct VSIn
{
    float3 pos : POSITION0;
    float2 uv  : TEXCOORD0;
};

struct VSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(VSIn input)
{
    VSOut output;
    float4 wp = mul(view, float4(input.pos, 1.0));
    output.pos = mul(projection, wp);
    output.uv = input.uv;
    return output;
}
)";

    std::string const ps_bindless_source = R"(
#include "test_tint.hlsli"

[[vk::binding(0, 1)]] Texture2D<float4> g_diffuse : register(t0, space1);
[[vk::binding(1, 1)]] SamplerState g_sampler : register(s0, space1);
[[vk::binding(0, 3)]] Texture2D<float4> g_bindless[8192] : register(t0, space3);

[[vk::binding(0, 2)]] cbuffer ExtendedGbufferConstants : register(b0, space2)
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

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target0
{
    uint idx = uint(bindless_indices.x);
    float4 sample_a = g_diffuse.Sample(g_sampler, uv);
    float4 sample_b = g_bindless[NonUniformResourceIndex(idx)].Sample(g_sampler, uv);
    return apply_tint((sample_a + sample_b) * tint);
}
)";

    std::string const cs_source = R"(
[[vk::binding(0, 0)]] StructuredBuffer<float4> g_in : register(t0);
[[vk::binding(1, 0)]] RWStructuredBuffer<float4> g_out : register(u1);
[[vk::binding(2, 0)]] cbuffer ComputeParams : register(b2)
{
    float4 scale;
};

[numthreads(64, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    g_out[tid.x] = g_in[tid.x] * scale;
}
)";

    rhi::shader_compile_options ps_opts;
    ps_opts.entry = "main";
    ps_opts.include_directories = {inc_dir.string()};

    {
        rhi::shader_compiler compiler;

        // 1. Compile VS (miss -> populate cache)
        auto vs_res = compiler.compile(vs_source, rhi::shader_stage::vertex);
        if (!vs_res.success)
            std::fprintf(stderr, "VS compile error: %s\n", vs_res.error_log.c_str());
        check(vs_res.success && !vs_res.bytecode.empty() && !vs_res.cache_hit, "VS first compile succeeds (cache miss)");

        // 2. Compile PS with 8192 bindless array + include (miss -> populate disk cache)
        auto ps_res1 = compiler.compile(ps_bindless_source, rhi::shader_stage::pixel, ps_opts);
        if (!ps_res1.success)
            std::fprintf(stderr, "PS compile error: %s\n", ps_res1.error_log.c_str());
        check(ps_res1.success && !ps_res1.bytecode.empty() && !ps_res1.cache_hit, "PS first compile succeeds (cache miss)");

        // 3. Compile CS
        auto cs_res = compiler.compile(cs_source, rhi::shader_stage::compute);
        if (!cs_res.success)
            std::fprintf(stderr, "CS compile error: %s\n", cs_res.error_log.c_str());
        check(cs_res.success && !cs_res.bytecode.empty(), "CS compile succeeds");

        // Verify SPIRV-Reflect reflection of 8192 bindless descriptor binding
        SpvReflectShaderModule module = {};
        check(spvReflectCreateShaderModule(ps_res1.bytecode.size() * sizeof(u32), ps_res1.bytecode.data(), &module) == SPV_REFLECT_RESULT_SUCCESS,
            "spvReflectCreateShaderModule succeeds on DXC output");
        u32 binding_count = 0;
        check(spvReflectEnumerateEntryPointDescriptorBindings(&module, "main", &binding_count, nullptr) == SPV_REFLECT_RESULT_SUCCESS,
            "enumerate descriptor bindings");
        std::vector<SpvReflectDescriptorBinding*> bindings(binding_count);
        check(spvReflectEnumerateEntryPointDescriptorBindings(&module, "main", &binding_count, bindings.data()) == SPV_REFLECT_RESULT_SUCCESS,
            "read descriptor bindings");
        bool found_bindless_8192 = false;
        for (auto const* b : bindings)
        {
            if (b->set == 3 && b->binding == 0 && b->descriptor_type == SPV_REFLECT_DESCRIPTOR_TYPE_SAMPLED_IMAGE && b->count == 8192)
                found_bindless_8192 = true;
        }
        spvReflectDestroyShaderModule(&module);
        check(found_bindless_8192, "SPIRV-Reflect observed set=3 binding=0 count=8192");

        // Feed compiled VS/PS/CS into live vulkan_backend::create_shader (runs reflect_material_contract + vkCreateShaderModule)
        auto surface = xray::pal::native_surface_handle::from_offscreen(2);
        vulkan::surface_adapter::set_surface_extent(surface, 64, 64);
        vulkan::vulkan_backend backend;
        check(backend.initialize(surface), "initialize backend for shader validation");
        auto h_vs = backend.create_shader(rhi::shader_stage::vertex, vs_res.bytecode.data(), vs_res.bytecode.size() * sizeof(u32), "main");
        auto h_ps = backend.create_shader(rhi::shader_stage::pixel, ps_res1.bytecode.data(), ps_res1.bytecode.size() * sizeof(u32), "main");
        auto h_cs = backend.create_shader(rhi::shader_stage::compute, cs_res.bytecode.data(), cs_res.bytecode.size() * sizeof(u32), "main");
        check(h_vs != RHI_INVALID_HANDLE && h_ps != RHI_INVALID_HANDLE && h_cs != RHI_INVALID_HANDLE,
            "vulkan_backend accepted DXC VS/PS(8192-bindless)/CS shaders");
        backend.shutdown();
        vulkan::surface_adapter::clear_surface_properties(surface);

        // 4. Same compiler instance -> in-memory cache hit
        auto ps_res2 = compiler.compile(ps_bindless_source, rhi::shader_stage::pixel, ps_opts);
        check(ps_res2.success && ps_res2.cache_hit && ps_res2.bytecode == ps_res1.bytecode,
            "second compile hits in-memory SPIR-V cache");
    }

    // 5. Fresh compiler instance -> hits XSPV disk cache!
    std::vector<u32> cached_spv;
    {
        rhi::shader_compiler fresh_compiler;
        auto ps_disk_hit = fresh_compiler.compile(ps_bindless_source, rhi::shader_stage::pixel, ps_opts);
        check(ps_disk_hit.success && ps_disk_hit.cache_hit && !ps_disk_hit.bytecode.empty(),
            "fresh compiler hits SPIR-V disk cache");
        cached_spv = ps_disk_hit.bytecode;
    }

    // 6. Modify include file -> disk cache MUST invalidate via include SHA-256!
    write_text_file(inc_file, "float4 apply_tint(float4 c) { return c * float4(0.1, 0.9, 0.2, 1.0); }\n");
    {
        rhi::shader_compiler compiler_after_inc_edit;
        auto ps_recompiled = compiler_after_inc_edit.compile(ps_bindless_source, rhi::shader_stage::pixel, ps_opts);
        check(ps_recompiled.success && !ps_recompiled.cache_hit,
            "include modification invalidates disk cache and triggers recompile");
        check(ps_recompiled.bytecode != cached_spv, "recompiled SPIR-V differs after include change");

        // Verify next fresh compiler sees the newly updated disk cache entry
        rhi::shader_compiler fresh_after_update;
        auto ps_hit2 = fresh_after_update.compile(ps_bindless_source, rhi::shader_stage::pixel, ps_opts);
        check(ps_hit2.success && ps_hit2.cache_hit && ps_hit2.bytecode == ps_recompiled.bytecode,
            "updated disk cache entry hits cleanly");
    }

    // 7. Invalid HLSL reports clean compilation error
    {
        rhi::shader_compiler compiler_err;
        auto bad = compiler_err.compile("float4 main() : SV_Target0 { return undefined_symbol; }", rhi::shader_stage::pixel);
        check(!bad.success && !bad.error_log.empty(), "invalid HLSL fails with diagnostic log");
    }

    std::printf("[PASS] h2_shader_compiler_cache_contract\n");
    return 0;
}
