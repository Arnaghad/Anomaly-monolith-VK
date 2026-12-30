#include "xrEngine/stdafx.h"
#include "xrEngine/Fmesh.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/UIShader.h"
#include "renderer_abi_contract.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace
{
using namespace xray::render::abi_test;

int g_failures = 0;

void check(bool cond, char const* label)
{
    if (!cond)
    {
        std::cerr << "FAIL: " << label << "\n";
        ++g_failures;
    }
}

void compare_engine_snapshots(EngineAbiSnapshot const& a, EngineAbiSnapshot const& b, char const* label)
{
    auto const eq_m = [&](TypeMetrics const& ma, TypeMetrics const& mb, char const* field)
    {
        if (ma != mb)
        {
            std::cerr << "FAIL [" << label << "] " << field
                      << ": (" << ma.size << "," << ma.align << ") != (" << mb.size << "," << mb.align << ")\n";
            ++g_failures;
        }
    };
    auto const eq_o = [&](std::size_t oa, std::size_t ob, char const* field)
    {
        if (oa != ob)
        {
            std::cerr << "FAIL [" << label << "] offset " << field << ": " << oa << " != " << ob << "\n";
            ++g_failures;
        }
    };

    eq_m(a.render_interface, b.render_interface, "IRender_interface");
    eq_m(a.render_factory, b.render_factory, "IRenderFactory");
    eq_m(a.render_device_render, b.render_device_render, "IRenderDeviceRender");
    eq_m(a.render_visual, b.render_visual, "IRenderVisual");
    eq_m(a.kinematics, b.kinematics, "IKinematics");
    eq_m(a.kinematics_animated, b.kinematics_animated, "IKinematicsAnimated");
    eq_m(a.particle_custom, b.particle_custom, "IParticleCustom");
    eq_m(a.ui_shader, b.ui_shader, "IUIShader");
    eq_m(a.ui_render, b.ui_render, "IUIRender");
    eq_m(a.font_render, b.font_render, "IFontRender");
    eq_m(a.application_render, b.application_render, "IApplicationRender");
    eq_m(a.wallmark_array, b.wallmark_array, "IWallMarkArray");
    eq_m(a.factory_ptr_ui_shader, b.factory_ptr_ui_shader, "FactoryPtr<IUIShader>");
    eq_m(a.vis_data_type, b.vis_data_type, "vis_data");
    eq_m(a.native_surface_handle, b.native_surface_handle, "native_surface_handle");
    eq_m(a.backend_descriptor, b.backend_descriptor, "BackendDescriptor");
    eq_m(a.backend_interfaces, b.backend_interfaces, "BackendInterfaces");

    eq_o(a.surface_kind_off, b.surface_kind_off, "native_surface_handle::kind");
    eq_o(a.surface_display_off, b.surface_display_off, "native_surface_handle::display");
    eq_o(a.surface_handle_off, b.surface_handle_off, "native_surface_handle::handle");

    eq_o(a.bi_render_off, b.bi_render_off, "BackendInterfaces::render");
    eq_o(a.bi_factory_off, b.bi_factory_off, "BackendInterfaces::factory");
    eq_o(a.bi_du_off, b.bi_du_off, "BackendInterfaces::du");
    eq_o(a.bi_ui_render_off, b.bi_ui_render_off, "BackendInterfaces::ui_render");
    eq_o(a.bi_debug_render_off, b.bi_debug_render_off, "BackendInterfaces::debug_render");
    eq_o(a.bi_visual_ops_off, b.bi_visual_ops_off, "BackendInterfaces::visual_ops");

    eq_o(a.bd_id_off, b.bd_id_off, "BackendDescriptor::id");
    eq_o(a.bd_tokens_off, b.bd_tokens_off, "BackendDescriptor::tokens");
    eq_o(a.bd_get_factory_off, b.bd_get_factory_off, "BackendDescriptor::get_factory");
    eq_o(a.bd_connect_off, b.bd_connect_off, "BackendDescriptor::connect");
    eq_o(a.bd_disconnect_off, b.bd_disconnect_off, "BackendDescriptor::disconnect");
    eq_o(a.bd_probe_available_ex_off, b.bd_probe_available_ex_off, "BackendDescriptor::probe_available_ex");
}

#if defined(XRAY_ABI_HAS_R4) && defined(XRAY_ABI_HAS_R5)
void compare_visual_snapshots(VisualAbiSnapshot const& a, VisualAbiSnapshot const& b)
{
    auto const eq_m = [&](TypeMetrics const& ma, TypeMetrics const& mb, char const* field)
    {
        if (ma != mb)
        {
            std::cerr << "FAIL [R4 vs R5] " << field
                      << ": (" << ma.size << "," << ma.align << ") != (" << mb.size << "," << mb.align << ")\n";
            ++g_failures;
        }
    };
    auto const eq_o = [&](std::size_t oa, std::size_t ob, char const* field)
    {
        if (oa != ob)
        {
            std::cerr << "FAIL [R4 vs R5] offset " << field << ": " << oa << " != " << ob << "\n";
            ++g_failures;
        }
    };

    eq_m(a.render_mesh, b.render_mesh, "IRender_Mesh");
    eq_m(a.irender_visual, b.irender_visual, "iRender_Visual");
    eq_m(a.fvisual, b.fvisual, "Fvisual");
    eq_m(a.fprogressive, b.fprogressive, "FProgressive");
    eq_m(a.fhierrarhy_visual, b.fhierrarhy_visual, "FHierrarhyVisual");
    eq_m(a.ftree_visual, b.ftree_visual, "FTreeVisual");
    eq_m(a.flod, b.flod, "FLOD");
    eq_m(a.skeleton_x, b.skeleton_x, "CSkeletonX");
    eq_m(a.skeleton_x_ext, b.skeleton_x_ext, "CSkeletonX_ext");
    eq_m(a.skeleton_x_st, b.skeleton_x_st, "CSkeletonX_ST");
    eq_m(a.skeleton_x_pm, b.skeleton_x_pm, "CSkeletonX_PM");
    eq_m(a.kinematics_cls, b.kinematics_cls, "CKinematics");
    eq_m(a.kinematics_animated_cls, b.kinematics_animated_cls, "CKinematicsAnimated");
    eq_m(a.particle_effect, b.particle_effect, "PS::CParticleEffect");
    eq_m(a.particle_group, b.particle_group, "PS::CParticleGroup");
    eq_m(a.hom, b.hom, "CHOM");
    eq_m(a.gpu_slot, b.gpu_slot, "GpuSlot");
    eq_m(a.wallmark_lit_vertex, b.wallmark_lit_vertex, "WallmarkLitVertex");
    eq_m(a.visual_backend_ops, b.visual_backend_ops, "VisualBackendOps");

    eq_o(a.wm_p_off, b.wm_p_off, "WallmarkLitVertex::p");
    eq_o(a.wm_color_off, b.wm_color_off, "WallmarkLitVertex::color");
    eq_o(a.wm_t_off, b.wm_t_off, "WallmarkLitVertex::t");
    eq_o(a.gpu_slot_ptr_off, b.gpu_slot_ptr_off, "GpuSlot::ptr");
    eq_o(a.gpu_slot_destroy_off, b.gpu_slot_destroy_off, "GpuSlot::destroy");
    eq_o(a.vbo_console_init_cascades_off, b.vbo_console_init_cascades_off, "VisualBackendOps::console_init_cascades");
    eq_o(a.vbo_visual_copy_off, b.vbo_visual_copy_off, "VisualBackendOps::visual_copy");
    eq_o(a.vbo_skeleton_render_off, b.vbo_skeleton_render_off, "VisualBackendOps::skeleton_render");
}
#endif

struct MockUIShader final : IUIShader
{
    std::string tex;
    bool ready = false;
    void Copy(IUIShader& other) override
    {
        auto const& src = static_cast<MockUIShader const&>(other);
        tex = src.tex;
        ready = src.ready;
    }
    void create(LPCSTR, LPCSTR t, bool) override
    {
        tex = t ? t : "";
        ready = true;
    }
    bool inited() override { return ready; }
    LPCSTR texture_name() const noexcept override { return tex.c_str(); }
};

struct MockFactory final : IRenderFactory
{
    int created = 0;
    int destroyed = 0;

    IUIShader* CreateUIShader() override { ++created; return xr_new<MockUIShader>(); }
    void DestroyUIShader(IUIShader* p) override { ++destroyed; xr_delete(p); }

    [[noreturn]] static void unexpected() { std::abort(); }
    IUISequenceVideoItem* CreateUISequenceVideoItem() override { unexpected(); }
    void DestroyUISequenceVideoItem(IUISequenceVideoItem*) override { unexpected(); }
    IStatGraphRender* CreateStatGraphRender() override { unexpected(); }
    void DestroyStatGraphRender(IStatGraphRender*) override { unexpected(); }
    IConsoleRender* CreateConsoleRender() override { unexpected(); }
    void DestroyConsoleRender(IConsoleRender*) override { unexpected(); }
    IRenderDeviceRender* CreateRenderDeviceRender() override { unexpected(); }
    void DestroyRenderDeviceRender(IRenderDeviceRender*) override { unexpected(); }
#ifdef DEBUG
    IObjectSpaceRender* CreateObjectSpaceRender() override { unexpected(); }
    void DestroyObjectSpaceRender(IObjectSpaceRender*) override { unexpected(); }
#endif
    IApplicationRender* CreateApplicationRender() override { unexpected(); }
    void DestroyApplicationRender(IApplicationRender*) override { unexpected(); }
    IWallMarkArray* CreateWallMarkArray() override { unexpected(); }
    void DestroyWallMarkArray(IWallMarkArray*) override { unexpected(); }
    IStatsRender* CreateStatsRender() override { unexpected(); }
    void DestroyStatsRender(IStatsRender*) override { unexpected(); }
    IEnvironmentRender* CreateEnvironmentRender() override { unexpected(); }
    void DestroyEnvironmentRender(IEnvironmentRender*) override { unexpected(); }
    IEnvDescriptorMixerRender* CreateEnvDescriptorMixerRender() override { unexpected(); }
    void DestroyEnvDescriptorMixerRender(IEnvDescriptorMixerRender*) override { unexpected(); }
    IEnvDescriptorRender* CreateEnvDescriptorRender() override { unexpected(); }
    void DestroyEnvDescriptorRender(IEnvDescriptorRender*) override { unexpected(); }
    IRainRender* CreateRainRender() override { unexpected(); }
    void DestroyRainRender(IRainRender*) override { unexpected(); }
    ILensFlareRender* CreateLensFlareRender() override { unexpected(); }
    void DestroyLensFlareRender(ILensFlareRender*) override { unexpected(); }
    IThunderboltRender* CreateThunderboltRender() override { unexpected(); }
    void DestroyThunderboltRender(IThunderboltRender*) override { unexpected(); }
    IThunderboltDescRender* CreateThunderboltDescRender() override { unexpected(); }
    void DestroyThunderboltDescRender(IThunderboltDescRender*) override { unexpected(); }
    IFlareRender* CreateFlareRender() override { unexpected(); }
    void DestroyFlareRender(IFlareRender*) override { unexpected(); }
    IImGuiRender* CreateImGuiRender() override { unexpected(); }
    void DestroyImGuiRender(IImGuiRender*) override { unexpected(); }
    IFontRender* CreateFontRender() override { unexpected(); }
    void DestroyFontRender(IFontRender*) override { unexpected(); }
};
} // namespace

int main()
{
    Core._initialize("renderer_abi_contract", nullptr, FALSE);
    std::string envs = "engine";
    EngineAbiSnapshot const eng = abi_collect_engine_env();

#ifdef XRAY_ABI_HAS_R5
    envs += "+r5";
    EngineAbiSnapshot const r5_eng = abi_collect_r5_engine_env();
    compare_engine_snapshots(eng, r5_eng, "engine vs r5");
    VisualAbiSnapshot const r5_vis = abi_collect_r5_visual_env();
    (void)r5_vis;
#endif

#ifdef XRAY_ABI_HAS_R4
    envs += "+r4";
    EngineAbiSnapshot const r4_eng = abi_collect_r4_engine_env();
    compare_engine_snapshots(eng, r4_eng, "engine vs r4");
    VisualAbiSnapshot const r4_vis = abi_collect_r4_visual_env();
    (void)r4_vis;
#endif

#if defined(XRAY_ABI_HAS_R4) && defined(XRAY_ABI_HAS_R5)
    compare_visual_snapshots(r4_vis, r5_vis);

    // Multiple-inheritance offset parity & cross-TU creation/destruction
    CSkeletonX_ST* sk = abi_r5_create_skeleton_st(MT_SKELETON_RIGID, 77);
    MultipleInheritanceOffsets const off_r5 = abi_r5_measure_mi_offsets(sk);
    MultipleInheritanceOffsets const off_r4 = abi_r4_measure_mi_offsets(sk);
    check(off_r5 == off_r4, "CSkeletonX_ST multiple-inheritance offsets match between R4 and R5");
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(sk), MT_SKELETON_RIGID, 77, 78, false),
          "Engine virtual dispatch on R5-created CSkeletonX_ST");
    abi_r4_destroy_visual(reinterpret_cast<iRender_Visual*>(sk));

    // R5 -> R4 Fvisual create/copy/destroy + tracked GpuSlot
    int destroy_r5 = 0;
    iRender_Visual* v_r5 = abi_r5_create_fvisual(MT_NORMAL, 101, &destroy_r5);
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r5), MT_NORMAL, 101, 102, false),
          "Engine virtual dispatch on R5 Fvisual");
    iRender_Visual* v_r5_copy = abi_r4_copy_fvisual(v_r5);
    abi_r4_destroy_visual(v_r5);
    check(destroy_r5 == 1, "R4 destroy released R5 Fvisual GpuSlot exactly once");
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r5_copy), MT_NORMAL, 101, 103, false),
          "R4 copy of R5 Fvisual survives original destroy");
    abi_r5_destroy_visual(v_r5_copy);

    // R4 -> R5 Fvisual create/copy/destroy + tracked GpuSlot
    int destroy_r4 = 0;
    iRender_Visual* v_r4 = abi_r4_create_fvisual(MT_NORMAL, 202, &destroy_r4);
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r4), MT_NORMAL, 202, 203, false),
          "Engine virtual dispatch on R4 Fvisual");
    iRender_Visual* v_r4_copy = abi_r5_copy_fvisual(v_r4);
    abi_r5_destroy_visual(v_r4);
    check(destroy_r4 == 1, "R5 destroy released R4 Fvisual GpuSlot exactly once");
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r4_copy), MT_NORMAL, 202, 204, false),
          "R5 copy of R4 Fvisual survives original destroy");
    abi_r4_destroy_visual(v_r4_copy);
#elif defined(XRAY_ABI_HAS_R5)
    int destroy_r5 = 0;
    iRender_Visual* v_r5 = abi_r5_create_fvisual(MT_NORMAL, 101, &destroy_r5);
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r5), MT_NORMAL, 101, 102, false),
          "Engine virtual dispatch on R5 Fvisual");
    iRender_Visual* v_r5_copy = abi_r5_copy_fvisual(v_r5);
    abi_r5_destroy_visual(v_r5);
    check(destroy_r5 == 1, "R5 destroy released Fvisual GpuSlot exactly once");
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r5_copy), MT_NORMAL, 101, 103, false),
          "R5 Fvisual copy survives original destroy");
    abi_r5_destroy_visual(v_r5_copy);
#elif defined(XRAY_ABI_HAS_R4)
    int destroy_r4 = 0;
    iRender_Visual* v_r4 = abi_r4_create_fvisual(MT_NORMAL, 202, &destroy_r4);
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r4), MT_NORMAL, 202, 203, false),
          "Engine virtual dispatch on R4 Fvisual");
    iRender_Visual* v_r4_copy = abi_r4_copy_fvisual(v_r4);
    abi_r4_destroy_visual(v_r4);
    check(destroy_r4 == 1, "R4 destroy released Fvisual GpuSlot exactly once");
    check(abi_engine_verify_visual_virtuals(reinterpret_cast<IRenderVisual*>(v_r4_copy), MT_NORMAL, 202, 204, false),
          "R4 Fvisual copy survives original destroy");
    abi_r4_destroy_visual(v_r4_copy);
#endif

    MockFactory mock;
    check(abi_engine_verify_factory_ptr_roundtrip(&mock, &mock.created, &mock.destroyed),
          "FactoryPtr owner-factory create/copy/destroy roundtrip");

    Core._destroy();
    if (g_failures != 0)
    {
        std::cerr << "FAILED renderer_abi_contract (" << g_failures << " failures)\n";
        return 1;
    }
    std::cout << "PASS renderer_abi_contract (envs=" << envs << ")\n";
    return 0;
}
