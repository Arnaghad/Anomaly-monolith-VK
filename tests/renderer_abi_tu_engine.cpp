#include "xrEngine/stdafx.h"
#include "xrEngine/IRender.h"
#include "xrEngine/vis_common.h"
#include "xrCore/pal/platform_surface.h"
#include "Include/xrRender/RendererBackend.h"
#include "Include/xrRender/RenderDeviceRender.h"
#include "Include/xrRender/RenderVisual.h"
#include "Include/xrRender/Kinematics.h"
#include "Include/xrRender/KinematicsAnimated.h"
#include "Include/xrRender/ParticleCustom.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/UIShader.h"
#include "Include/xrRender/UIRender.h"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/ApplicationRender.h"
#include "Include/xrRender/WallMarkArray.h"
#include "renderer_abi_contract.h"

#include <cstddef>
#include <type_traits>

// Verify key cross-boundary virtual method signatures in the Engine environment.
static_assert(std::is_same_v<decltype(&IRenderVisual::getVisData), vis_data& (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::getType), u32 (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::dcast_PKinematics), IKinematics* (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::dcast_PKinematicsAnimated), IKinematicsAnimated* (IRenderVisual::*)()>);
static_assert(std::is_same_v<decltype(&IRenderVisual::dcast_ParticleCustom), IParticleCustom* (IRenderVisual::*)()>);
static_assert(static_cast<void (IRenderDeviceRender::*)(const xray::pal::native_surface_handle&, u32&, u32&, float&, float&, bool)>(&IRenderDeviceRender::Create) != nullptr);
static_assert(static_cast<void (IRenderDeviceRender::*)(const xray::pal::native_surface_handle&, u32&, u32&, float&, float&)>(&IRenderDeviceRender::Reset) != nullptr);
static_assert(std::is_same_v<decltype(&IRenderDeviceRender::GetLastCreateError), const char* (IRenderDeviceRender::*)() const>);

static_assert(std::is_standard_layout_v<xray::pal::native_surface_handle>);
static_assert(std::is_standard_layout_v<xray::render::BackendInterfaces>);
static_assert(std::is_standard_layout_v<xray::render::BackendDescriptor>);

namespace xray::render::abi_test
{

namespace
{
template <typename T>
constexpr TypeMetrics metrics() noexcept
{
    return {sizeof(T), alignof(T)};
}
} // namespace

EngineAbiSnapshot abi_collect_engine_env()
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

bool abi_engine_verify_visual_virtuals(
    IRenderVisual* vis,
    std::uint32_t expected_type,
    std::uint32_t expected_id,
    std::uint32_t new_id,
    bool expect_kinematics)
{
    (void)new_id;
    if (!vis)
        return false;
    if (vis->getType() != expected_type)
        return false;
    if (vis->getID() != expected_id)
        return false;
    vis_data& vd = vis->getVisData();
    if (vd.sphere.R < 0.0f)
        return false;
    if (vis->dcast_RenderVisual() != vis)
        return false;
    if ((vis->dcast_PKinematics() != nullptr) != expect_kinematics)
        return false;
    if (vis->dcast_ParticleCustom() != nullptr)
        return false;
    return true;
}

bool abi_engine_verify_factory_ptr_roundtrip(IRenderFactory* factory, int* create_count, int* destroy_count)
{
    if (!factory || !create_count || !destroy_count)
        return false;
    *create_count = 0;
    *destroy_count = 0;
    ::RenderFactory = nullptr;
    xray::render::ResetRendererBackendLock();

    bool ok = false;
    {
        FactoryPtr<IUIShader> early;
        if (early || early.owner_factory() != nullptr || *create_count != 0)
            return false;

        xray::render::LockRendererFactory(factory, xray::render::BackendId::R5);
        early->create("hud\\default", "ui\\abi_test");
        if (!early || early.owner_factory() != factory || *create_count != 1)
            return false;

        FactoryPtr<IUIShader> copied(early);
        if (!copied || copied.owner_factory() != factory || *create_count != 2)
            return false;

        // Clear global RenderFactory and lock BEFORE destructors execute.
        ::RenderFactory = nullptr;
        xray::render::ResetRendererBackendLock();
        ok = true;
    }

    return ok && *create_count == 2 && *destroy_count == 2;
}

} // namespace xray::render::abi_test
