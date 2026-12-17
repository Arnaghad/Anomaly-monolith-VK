#pragma once

#include "rhi/rhi_enums.h"
#include "rhi/rhi_types.h"
#include "rhi/shader_compiler.h"
#include "vulkan/pipeline_key.h"
#include "vulkan/vulkan_backend.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace xray::render::vulkan
{

enum class vk_material_profile : u8
{
    opaque_lit = 0,
    alpha_test,
    alpha_blend,
    additive_fx,
    selflight
};

struct vk_material_desc
{
    std::string name;
    std::string vs_name = "base";
    std::string ps_name = "base";
    std::string base_texture;
    vk_material_profile profile = vk_material_profile::opaque_lit;

    bool blend_enable = false;
    rhi::blend src_blend = rhi::blend::one;
    rhi::blend dst_blend = rhi::blend::zero;
    rhi::blend_op blend_op = rhi::blend_op::add;

    bool depth_test = true;
    bool depth_write = true;
    rhi::cull_mode cull = rhi::cull_mode::back;

    bool alpha_test = false;
    float alpha_ref = 0.35f;

    u8 sorting_priority = 0;
    bool strict_sorting = false;
    bool is_lmap_compatible = false;
};

struct vk_compiled_material
{
    vk_material_desc desc;
    rhi::rhi_shader_handle vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle ps = RHI_INVALID_HANDLE;

    pipeline_key make_pipeline_key(rhi::vertex_input_layout const& layout) const;
};

class XRAY_RENDER_VK_API vk_material_library
{
public:
    vk_material_library() = default;
    ~vk_material_library();

    vk_material_library(vk_material_library const&) = delete;
    vk_material_library& operator=(vk_material_library const&) = delete;

    bool initialize(vulkan_backend& backend, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    bool parse_shaders_xr_bytes(u8 const* data, size_t size);
    bool load_shaders_xr_file(std::filesystem::path const& path);

    bool parse_shader_script_text(std::string const& name, std::string const& lua_source);
    bool load_shader_script_file(std::string const& name, std::filesystem::path const& path);

    void register_material(vk_material_desc desc);
    vk_compiled_material const* resolve(std::string const& name) const;
    size_t material_count() const noexcept { return m_materials.size(); }

    struct stats
    {
        u32 shader_variants_compiled = 0;
        u32 shader_cache_hits = 0;
        u32 materials_registered = 0;
    };
    stats library_stats() const noexcept { return m_stats; }

private:
    static std::string canonical_name(std::string s);
    void compile_profile_shaders();

    vulkan_backend* m_backend = nullptr;
    rhi::shader_compiler* m_compiler = nullptr;

    rhi::rhi_shader_handle m_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ps_opaque = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ps_aref = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ps_selflight = RHI_INVALID_HANDLE;

    std::unordered_map<std::string, vk_compiled_material> m_materials;
    stats m_stats;
    bool m_initialized = false;
};

} // namespace xray::render::vulkan
