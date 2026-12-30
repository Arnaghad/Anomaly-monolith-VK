#pragma once

#include <cstddef>
#include <cstdint>

class IRenderVisual;
class IRenderFactory;
class iRender_Visual;
class CSkeletonX_ST;

namespace xray::render::abi_test
{

struct TypeMetrics
{
    std::size_t size = 0;
    std::size_t align = 0;

    bool operator==(const TypeMetrics& other) const = default;
};

struct EngineAbiSnapshot
{
    TypeMetrics render_interface;
    TypeMetrics render_factory;
    TypeMetrics render_device_render;
    TypeMetrics render_visual;
    TypeMetrics kinematics;
    TypeMetrics kinematics_animated;
    TypeMetrics particle_custom;
    TypeMetrics ui_shader;
    TypeMetrics ui_render;
    TypeMetrics font_render;
    TypeMetrics application_render;
    TypeMetrics wallmark_array;
    TypeMetrics factory_ptr_ui_shader;
    TypeMetrics vis_data_type;
    TypeMetrics native_surface_handle;
    TypeMetrics backend_descriptor;
    TypeMetrics backend_interfaces;

    // Standard-layout field offsets
    std::size_t surface_kind_off = 0;
    std::size_t surface_display_off = 0;
    std::size_t surface_handle_off = 0;

    std::size_t bi_render_off = 0;
    std::size_t bi_factory_off = 0;
    std::size_t bi_du_off = 0;
    std::size_t bi_ui_render_off = 0;
    std::size_t bi_debug_render_off = 0;
    std::size_t bi_visual_ops_off = 0;

    std::size_t bd_id_off = 0;
    std::size_t bd_tokens_off = 0;
    std::size_t bd_get_factory_off = 0;
    std::size_t bd_connect_off = 0;
    std::size_t bd_disconnect_off = 0;
    std::size_t bd_probe_available_ex_off = 0;
};

struct VisualAbiSnapshot
{
    TypeMetrics render_mesh;
    TypeMetrics irender_visual;
    TypeMetrics fvisual;
    TypeMetrics fprogressive;
    TypeMetrics fhierrarhy_visual;
    TypeMetrics ftree_visual;
    TypeMetrics flod;
    TypeMetrics skeleton_x;
    TypeMetrics skeleton_x_ext;
    TypeMetrics skeleton_x_st;
    TypeMetrics skeleton_x_pm;
    TypeMetrics kinematics_cls;
    TypeMetrics kinematics_animated_cls;
    TypeMetrics particle_effect;
    TypeMetrics particle_group;
    TypeMetrics hom;
    TypeMetrics gpu_slot;
    TypeMetrics wallmark_lit_vertex;
    TypeMetrics visual_backend_ops;

    // Standard-layout field offsets
    std::size_t wm_p_off = 0;
    std::size_t wm_color_off = 0;
    std::size_t wm_t_off = 0;

    std::size_t gpu_slot_ptr_off = 0;
    std::size_t gpu_slot_destroy_off = 0;

    std::size_t vbo_console_init_cascades_off = 0;
    std::size_t vbo_visual_copy_off = 0;
    std::size_t vbo_skeleton_render_off = 0;
};

struct MultipleInheritanceOffsets
{
    std::ptrdiff_t to_fvisual = 0;
    std::ptrdiff_t to_irender_visual = 0;
    std::ptrdiff_t to_render_visual = 0;
    std::ptrdiff_t to_skeleton_ext = 0;
    std::ptrdiff_t to_skeleton_x = 0;

    bool operator==(const MultipleInheritanceOffsets& other) const = default;
};

// Engine TU
EngineAbiSnapshot abi_collect_engine_env();
bool abi_engine_verify_visual_virtuals(
    IRenderVisual* vis,
    std::uint32_t expected_type,
    std::uint32_t expected_id,
    std::uint32_t new_id,
    bool expect_kinematics);
bool abi_engine_verify_factory_ptr_roundtrip(IRenderFactory* factory, int* create_count, int* destroy_count);

#ifdef XRAY_ABI_HAS_R5
EngineAbiSnapshot abi_collect_r5_engine_env();
VisualAbiSnapshot abi_collect_r5_visual_env();
iRender_Visual* abi_r5_create_fvisual(std::uint32_t type, std::uint32_t id, int* slot_destroy_counter);
CSkeletonX_ST* abi_r5_create_skeleton_st(std::uint32_t type, std::uint32_t id);
MultipleInheritanceOffsets abi_r5_measure_mi_offsets(CSkeletonX_ST* sk);
iRender_Visual* abi_r5_copy_fvisual(iRender_Visual* src);
void abi_r5_destroy_visual(iRender_Visual* vis);
#endif

#ifdef XRAY_ABI_HAS_R4
EngineAbiSnapshot abi_collect_r4_engine_env();
VisualAbiSnapshot abi_collect_r4_visual_env();
iRender_Visual* abi_r4_create_fvisual(std::uint32_t type, std::uint32_t id, int* slot_destroy_counter);
CSkeletonX_ST* abi_r4_create_skeleton_st(std::uint32_t type, std::uint32_t id);
MultipleInheritanceOffsets abi_r4_measure_mi_offsets(CSkeletonX_ST* sk);
iRender_Visual* abi_r4_copy_fvisual(iRender_Visual* src);
void abi_r4_destroy_visual(iRender_Visual* vis);
#endif

} // namespace xray::render::abi_test
