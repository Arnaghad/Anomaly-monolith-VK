#include "../src/Layers/xrRenderPC_R4/stdafx.h"
#include "Include/xrRender/RendererBackend.h"
#include "Include/xrRender/RenderDeviceRender.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/UIShader.h"
#include "Include/xrRender/UIRender.h"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/ApplicationRender.h"
#include "Include/xrRender/WallMarkArray.h"
#include "renderer_abi_contract.h"

#include <cstddef>
#include <type_traits>

static_assert(std::is_same_v<decltype(&IRenderVisual::getVisData), vis_data& (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::getType), u32 (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::dcast_PKinematics), IKinematics* (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::dcast_PKinematicsAnimated), IKinematicsAnimated* (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::dcast_ParticleCustom), IParticleCustom* (IRenderVisual::*)()>);
static_assert(static_cast<void (IRenderDeviceRender::*)(const xray::pal::native_surface_handle&, u32&, u32&, float&, float&, bool)>(&IRenderDeviceRender::Create) != nullptr);
static_assert(static_cast<void (IRenderDeviceRender::*)(const xray::pal::native_surface_handle&, u32&, u32&, float&, float&)>(&IRenderDeviceRender::Reset) != nullptr);
static_assert(std::is_same_v<decltype(&IRenderDeviceRender::GetLastCreateError), const char* (IRenderDeviceRender::*)() const>);

static_assert(std::is_same_v<decltype(&Fvisual::Copy), void (Fvisual::*)(iRender_Visual*)>);
static_assert(std::is_same_v<decltype(&Fvisual::Release), void (Fvisual::*)()>);
static_assert(std::is_same_v<decltype(&CSkeletonX_ST::Copy), void (CSkeletonX_ST::*)(iRender_Visual*)>);
static_assert(std::is_same_v<decltype(&CSkeletonX_ST::Release), void (CSkeletonX_ST::*)()>);
static_assert(std::is_same_v<decltype(&CSkeletonX_ST::PickBone), BOOL (CSkeletonX_ST::*)(IKinematics::pick_result&, float, const Fvector&, const Fvector&, u16)>);
static_assert(std::is_same_v<decltype(&CSkeletonX_ST::FillVertices), void (CSkeletonX_ST::*)(const Fmatrix&, CSkeletonWallmark&, const Fvector&, float, u16)>);
static_assert(std::is_same_v<decltype(&CSkeletonX_PM::Copy), void (CSkeletonX_PM::*)(iRender_Visual*)>);
static_assert(std::is_same_v<decltype(&PS::CParticleEffect::Copy), void (PS::CParticleEffect::*)(iRender_Visual*)>);

static_assert(std::is_standard_layout_v<xray::pal::native_surface_handle>);
static_assert(std::is_standard_layout_v<xray::render::BackendInterfaces>);
static_assert(std::is_standard_layout_v<xray::render::BackendDescriptor>);
static_assert(std::is_standard_layout_v<xray::render::common::WallmarkLitVertex>);
static_assert(std::is_standard_layout_v<xray::render::common::GpuSlot>);
static_assert(std::is_standard_layout_v<xray::render::common::VisualBackendOps>);

namespace xray::render::abi_test
{

namespace
{
template <typename T>
constexpr TypeMetrics metrics() noexcept
{
    return {sizeof(T), alignof(T)};
}

void slot_destroy_inc(void* p)
{
    if (p)
        ++(*static_cast<int*>(p));
}
} // namespace

EngineAbiSnapshot abi_collect_r4_engine_env()
{
    EngineAbiSnapshot s{};
    s.render_interface = metrics<IRender_interface>();
    s.render_factory = metrics<IRenderFactory>();
    s.render_device_render = metrics<IRenderDeviceRender>();
    s.render_visual = metrics<IRenderVisual>();
    s.kinematics = metrics<IKinematics>();
    s.kinematics_animated = metrics<IKinematicsAnimated>();
    s.particle_custom = metrics<IParticleCustom>();
    s.ui_shader = metrics<IUIShader>();
    s.ui_render = metrics<IUIRender>();
    s.font_render = metrics<IFontRender>();
    s.application_render = metrics<IApplicationRender>();
    s.wallmark_array = metrics<IWallMarkArray>();
    s.factory_ptr_ui_shader = metrics<FactoryPtr<IUIShader>>();
    s.vis_data_type = metrics<vis_data>();
    s.native_surface_handle = metrics<xray::pal::native_surface_handle>();
    s.backend_descriptor = metrics<xray::render::BackendDescriptor>();
    s.backend_interfaces = metrics<xray::render::BackendInterfaces>();

    s.surface_kind_off = offsetof(xray::pal::native_surface_handle, kind);
    s.surface_display_off = offsetof(xray::pal::native_surface_handle, display);
    s.surface_handle_off = offsetof(xray::pal::native_surface_handle, handle);

    s.bi_render_off = offsetof(xray::render::BackendInterfaces, render);
    s.bi_factory_off = offsetof(xray::render::BackendInterfaces, factory);
    s.bi_du_off = offsetof(xray::render::BackendInterfaces, du);
    s.bi_ui_render_off = offsetof(xray::render::BackendInterfaces, ui_render);
    s.bi_debug_render_off = offsetof(xray::render::BackendInterfaces, debug_render);
    s.bi_visual_ops_off = offsetof(xray::render::BackendInterfaces, visual_ops);

    s.bd_id_off = offsetof(xray::render::BackendDescriptor, id);
    s.bd_tokens_off = offsetof(xray::render::BackendDescriptor, tokens);
    s.bd_get_factory_off = offsetof(xray::render::BackendDescriptor, get_factory);
    s.bd_connect_off = offsetof(xray::render::BackendDescriptor, connect);
    s.bd_disconnect_off = offsetof(xray::render::BackendDescriptor, disconnect);
    s.bd_probe_available_ex_off = offsetof(xray::render::BackendDescriptor, probe_available_ex);
    return s;
}

VisualAbiSnapshot abi_collect_r4_visual_env()
{
    VisualAbiSnapshot v{};
    v.render_mesh = metrics<IRender_Mesh>();
    v.irender_visual = metrics<iRender_Visual>();
    v.fvisual = metrics<Fvisual>();
    v.fprogressive = metrics<FProgressive>();
    v.fhierrarhy_visual = metrics<FHierrarhyVisual>();
    v.ftree_visual = metrics<FTreeVisual>();
    v.flod = metrics<FLOD>();
    v.skeleton_x = metrics<CSkeletonX>();
    v.skeleton_x_ext = metrics<CSkeletonX_ext>();
    v.skeleton_x_st = metrics<CSkeletonX_ST>();
    v.skeleton_x_pm = metrics<CSkeletonX_PM>();
    v.kinematics_cls = metrics<CKinematics>();
    v.kinematics_animated_cls = metrics<CKinematicsAnimated>();
    v.particle_effect = metrics<PS::CParticleEffect>();
    v.particle_group = metrics<PS::CParticleGroup>();
    v.hom = metrics<CHOM>();
    v.gpu_slot = metrics<xray::render::common::GpuSlot>();
    v.wallmark_lit_vertex = metrics<xray::render::common::WallmarkLitVertex>();
    v.visual_backend_ops = metrics<xray::render::common::VisualBackendOps>();

    v.wm_p_off = offsetof(xray::render::common::WallmarkLitVertex, p);
    v.wm_color_off = offsetof(xray::render::common::WallmarkLitVertex, color);
    v.wm_t_off = offsetof(xray::render::common::WallmarkLitVertex, t);

    v.gpu_slot_ptr_off = offsetof(xray::render::common::GpuSlot, ptr);
    v.gpu_slot_destroy_off = offsetof(xray::render::common::GpuSlot, destroy);

    v.vbo_console_init_cascades_off = offsetof(xray::render::common::VisualBackendOps, console_init_cascades);
    v.vbo_visual_copy_off = offsetof(xray::render::common::VisualBackendOps, visual_copy);
    v.vbo_skeleton_render_off = offsetof(xray::render::common::VisualBackendOps, skeleton_render);
    return v;
}

iRender_Visual* abi_r4_create_fvisual(std::uint32_t type, std::uint32_t id, int* slot_destroy_counter)
{
    auto* v = xr_new<Fvisual>();
    v->Type = type;
    v->setID(id);
    v->vis.sphere.set(Fvector().set(1.0f, 2.0f, 3.0f), 4.0f);
    if (slot_destroy_counter)
        v->gpu_visual.reset(slot_destroy_counter, &slot_destroy_inc);
    return v;
}

CSkeletonX_ST* abi_r4_create_skeleton_st(std::uint32_t type, std::uint32_t id)
{
    auto* sk = xr_new<CSkeletonX_ST>();
    sk->Type = type;
    sk->setID(id);
    sk->vis.sphere.set(Fvector().set(0.0f, 1.0f, 0.0f), 2.5f);
    return sk;
}

MultipleInheritanceOffsets abi_r4_measure_mi_offsets(CSkeletonX_ST* sk)
{
    MultipleInheritanceOffsets o{};
    auto const base = reinterpret_cast<std::uintptr_t>(sk);
    o.to_fvisual = static_cast<std::ptrdiff_t>(reinterpret_cast<std::uintptr_t>(static_cast<Fvisual*>(sk)) - base);
    o.to_irender_visual = static_cast<std::ptrdiff_t>(reinterpret_cast<std::uintptr_t>(static_cast<iRender_Visual*>(sk)) - base);
    o.to_render_visual = static_cast<std::ptrdiff_t>(reinterpret_cast<std::uintptr_t>(static_cast<IRenderVisual*>(sk)) - base);
    o.to_skeleton_ext = static_cast<std::ptrdiff_t>(reinterpret_cast<std::uintptr_t>(static_cast<CSkeletonX_ext*>(sk)) - base);
    o.to_skeleton_x = static_cast<std::ptrdiff_t>(reinterpret_cast<std::uintptr_t>(static_cast<CSkeletonX*>(sk)) - base);
    return o;
}

iRender_Visual* abi_r4_copy_fvisual(iRender_Visual* src)
{
    auto* dst = xr_new<Fvisual>();
    dst->Copy(src);
    return dst;
}

void abi_r4_destroy_visual(iRender_Visual* vis)
{
    xr_delete(vis);
}

} // namespace xray::render::abi_test
