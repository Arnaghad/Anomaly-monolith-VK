#include "stdafx.h"
#include "r4_backend_ops.h"

#include <d3dx9.h>
#include <xmmintrin.h>

#include "../../build_config_defines.h"
#include "../../xrCore/Lock.hpp"
#include "../../xrCPU_Pipe/xrCPU_Pipe.h"
#include "../../xrEngine/Environment.h"
#include "../../xrEngine/Fmesh.h"
#include "../xrRender/dxRenderDeviceRender.h"
#include "../xrRenderDX10/dx10BufferUtils.h"
#include "../xrRenderDX10/StateManager/dx10SamplerStateCache.h"
#ifdef DEBUG
#include "../xrRenderDX10/3DFluid/dx103DFluidManager.h"
#endif

static_assert(sizeof(FVF::LIT) == sizeof(xray::render::common::WallmarkLitVertex));
static_assert(offsetof(FVF::LIT, p) == offsetof(xray::render::common::WallmarkLitVertex, p));
static_assert(offsetof(FVF::LIT, color) == offsetof(xray::render::common::WallmarkLitVertex, color));
static_assert(offsetof(FVF::LIT, t) == offsetof(xray::render::common::WallmarkLitVertex, t));

namespace
{
using xray::render::common::GpuSlot;
using xray::render::common::VisualBackendOps;

template <typename T>
void r4_destroy_slot(void* p) noexcept
{
    T* obj = static_cast<T*>(p);
    xr_delete(obj);
}

template <typename T>
T& r4_ensure_slot(GpuSlot& slot)
{
    if (auto* p = slot.as<T>())
        return *p;
    auto* p = xr_new<T>();
    slot.reset(p, &r4_destroy_slot<T>);
    return *p;
}

struct R4VisualGpu
{
    ref_shader shader;
};

struct R4MeshGpu
{
    ref_geom rm_geom;
    ID3DVertexBuffer* p_rm_Vertices = nullptr;
    ID3DIndexBuffer* p_rm_Indices = nullptr;
    bool track_vb_stats = false;
    bool track_ib_stats = false;

    ~R4MeshGpu()
    {
        if (HW.pDevice)
        {
            if (track_vb_stats)
                HW.stats_manager.decrement_stats_vb(p_rm_Vertices);
            if (track_ib_stats)
                HW.stats_manager.decrement_stats_ib(p_rm_Indices);
        }
        _RELEASE(p_rm_Vertices);
        _RELEASE(p_rm_Indices);
    }
};

struct R4LodGpu
{
    ref_geom geom;
};

struct R4ParticleGpu
{
    ref_geom geom;
};

struct R4PEDefGpu
{
    ref_shader m_CachedShader;
};

struct R4WallmarkShaderGpu
{
    ref_shader shader;
};

CTexture* r4_get_visual_texture(const GpuSlot& slot)
{
    auto* vg = slot.as<R4VisualGpu>();
    if (!vg)
        return nullptr;
    Shader* pSh = vg->shader._get();
    if (!pSh)
        return nullptr;
    ShaderElement* pShE = pSh->E[0]._get();
    if (!pShE || pShE->passes.empty())
        return nullptr;
    SPass* pPass = pShE->passes[0]._get();
    if (!pPass)
        return nullptr;
    STextureList* pTexList = pPass->T._get();
    if (!pTexList || pTexList->empty())
        return nullptr;
    return pTexList->at(0).second._get();
}

// --- Stage 1A callbacks ---
void r4_console_init_cascades()
{
    if (HW.pDevice)
        RImplementation.init_cacades();
}

void r4_console_set_max_anisotropy(int val)
{
    if (!HW.pDevice)
        return;
    clamp(val, 1, 16);
    SSManager.SetMaxAnisotropy(val);
}

void r4_console_set_mip_lod_bias(float val)
{
    if (HW.pDevice)
        SSManager.SetMipLODBias(val);
}

void r4_console_restore_quad_ib()
{
    if (HW.pDevice)
        RCache.RestoreQuadIBData();
}

void r4_console_dump_models()
{
    if (HW.pDevice && RImplementation.Models)
        RImplementation.Models->dump();
}

void r4_console_dump_resources()
{
    if (HW.pDevice && RImplementation.Models)
        RImplementation.Models->dump();
    if (HW.pDevice && dxRenderDeviceRender::Instance().Resources)
        dxRenderDeviceRender::Instance().Resources->Dump(false);
}

void r4_console_memory_stats()
{
    if (!HW.pDevice)
        return;

    u32 m_base = 0;
    u32 c_base = 0;
    u32 m_lmaps = 0;
    u32 c_lmaps = 0;

    dxRenderDeviceRender::Instance().ResourcesGetMemoryUsage(m_base, c_base, m_lmaps, c_lmaps);

    Msg("memory usage  mb \t \t video    \t managed      \t system \n");

    float vb_video = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_vertex][D3DPOOL_DEFAULT] /
        1024 / 1024;
    float vb_managed = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_vertex][D3DPOOL_MANAGED]
        / 1024 / 1024;
    float vb_system = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_vertex][D3DPOOL_SYSTEMMEM]
        / 1024 / 1024;
    Msg("vertex buffer      \t \t %f \t %f \t %f ", vb_video, vb_managed, vb_system);

    float ib_video = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_index][D3DPOOL_DEFAULT] /
        1024 / 1024;
    float ib_managed = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_index][D3DPOOL_MANAGED] /
        1024 / 1024;
    float ib_system = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_index][D3DPOOL_SYSTEMMEM]
        / 1024 / 1024;
    Msg("index buffer      \t \t %f \t %f \t %f ", ib_video, ib_managed, ib_system);

    float textures_managed = (float)(m_base + m_lmaps) / 1024 / 1024;
    Msg("textures          \t \t %f \t %f \t %f ", 0.f, textures_managed, 0.f);

    float rt_video = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_rtarget][D3DPOOL_DEFAULT] /
        1024 / 1024;
    float rt_managed = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_rtarget][D3DPOOL_MANAGED]
        / 1024 / 1024;
    float rt_system = (float)HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_rtarget][D3DPOOL_SYSTEMMEM]
        / 1024 / 1024;
    Msg("R-Targets         \t \t %f \t %f \t %f ", rt_video, rt_managed, rt_system);

    Msg("\nTotal             \t \t %f \t %f \t %f ", vb_video + ib_video + rt_video,
        textures_managed + vb_managed + ib_managed + rt_managed,
        vb_system + ib_system + rt_system);
}

#ifdef DEBUG
void r4_console_fog_reload()
{
    if (HW.pDevice)
        FluidManager.UpdateProfiles();
}

void r4_hom_debug_render(CDB::MODEL* model)
{
    if (!model)
        return;

    DEFINE_VECTOR(FVF::L, LVec, LVecIt);
    static LVec poly;
    poly.resize(model->get_tris_count() * 3);
    static LVec line;
    line.resize(model->get_tris_count() * 6);
    for (int it = 0; it < model->get_tris_count(); it++)
    {
        CDB::TRI* T = model->get_tris() + it;
        Fvector* verts = model->get_verts();
        poly[it * 3 + 0].set(*(verts + T->verts[0]), 0x80FFFFFF);
        poly[it * 3 + 1].set(*(verts + T->verts[1]), 0x80FFFFFF);
        poly[it * 3 + 2].set(*(verts + T->verts[2]), 0x80FFFFFF);
        line[it * 6 + 0].set(*(verts + T->verts[0]), 0xFFFFFFFF);
        line[it * 6 + 1].set(*(verts + T->verts[1]), 0xFFFFFFFF);
        line[it * 6 + 2].set(*(verts + T->verts[1]), 0xFFFFFFFF);
        line[it * 6 + 3].set(*(verts + T->verts[2]), 0xFFFFFFFF);
        line[it * 6 + 4].set(*(verts + T->verts[2]), 0xFFFFFFFF);
        line[it * 6 + 5].set(*(verts + T->verts[0]), 0xFFFFFFFF);
    }
    RCache.set_xform_world(Fidentity);
    Device.SetNearer(TRUE);
    RCache.set_Shader(dxRenderDeviceRender::Instance().m_SelectionShader);
    RCache.dbg_Draw(D3DPT_TRIANGLELIST, &*poly.begin(), poly.size() / 3);
    Device.SetNearer(FALSE);
    if (bDebug)
        RImplementation.rmNear();
    else
        Device.SetNearer(TRUE);
    RCache.set_Shader(dxRenderDeviceRender::Instance().m_SelectionShader);
    RCache.dbg_Draw(D3DPT_LINELIST, &*line.begin(), line.size() / 2);
    if (bDebug)
        RImplementation.rmNormal();
    else
        Device.SetNearer(FALSE);
}

void r4_occ_debug_draw_obb(const Fmatrix& xform, const Fvector& half_size, u32 color)
{
    Fmatrix xform_copy = xform;
    Fvector half_copy = half_size;
    Device.SetNearer(TRUE);
    RCache.set_Shader(dxRenderDeviceRender::Instance().m_SelectionShader);
    RCache.dbg_DrawOBB(xform_copy, half_copy, color);
    Device.SetNearer(FALSE);
}

void r4_debug_draw_line(const Fmatrix& xform, const Fvector& p0, const Fvector& p1, u32 color)
{
    Fmatrix xf = xform;
    Fvector a = p0;
    Fvector b = p1;
    RCache.dbg_DrawLINE(xf, a, b, color);
}

void r4_debug_draw_obb(const Fmatrix& xform, const Fvector& half_size, u32 color)
{
    Fmatrix xf = xform;
    Fvector hs = half_size;
    RCache.dbg_DrawOBB(xf, hs, color);
}
#endif // DEBUG

// --- Base visual callbacks ---
void r4_visual_load_shader_id(GpuSlot& gpu_visual, u32 shader_id)
{
    if (shader_id && HW.pDevice)
        r4_ensure_slot<R4VisualGpu>(gpu_visual).shader = ::RImplementation.getShader(shader_id);
}

void r4_visual_set_shader_texture(GpuSlot& gpu_visual, LPCSTR shader, LPCSTR texture, s32 skinning, bool hud)
{
    ::Render->m_skinning = skinning;
    bool prev_hud = ::Render->hud_loading;
    ::Render->hud_loading = hud;
    if (HW.pDevice)
    {
        auto& vg = r4_ensure_slot<R4VisualGpu>(gpu_visual);
        if (vg.shader)
            DEV->PinShader(vg.shader);
        vg.shader.create(shader, texture);
    }
    ::Render->hud_loading = prev_hud;
}

void r4_visual_copy(GpuSlot& dst, const GpuSlot& src)
{
    auto* s = src.as<R4VisualGpu>();
    if (!s)
    {
        dst.reset();
        return;
    }
    r4_ensure_slot<R4VisualGpu>(dst).shader = s->shader;
}

void r4_visual_mark_hot(const GpuSlot& gpu_visual, bool is_hot)
{
    if (auto* tex = r4_get_visual_texture(gpu_visual))
        tex->m_is_hot = is_hot;
}

void r4_visual_mark_glowing(const GpuSlot& gpu_visual, bool is_glowing)
{
    if (auto* tex = r4_get_visual_texture(gpu_visual))
        tex->m_is_glowing = is_glowing;
}

// --- Mesh / Fvisual / FProgressive / ModelPool callbacks ---
void r4_mesh_copy(GpuSlot& dst, const GpuSlot& src)
{
    auto* s = src.as<R4MeshGpu>();
    if (!s)
    {
        dst.reset();
        return;
    }
    auto* d = xr_new<R4MeshGpu>();
    d->rm_geom = s->rm_geom;
    d->p_rm_Vertices = s->p_rm_Vertices;
    if (d->p_rm_Vertices)
        d->p_rm_Vertices->AddRef();
    d->p_rm_Indices = s->p_rm_Indices;
    if (d->p_rm_Indices)
        d->p_rm_Indices->AddRef();
    d->track_vb_stats = s->track_vb_stats;
    d->track_ib_stats = s->track_ib_stats;
    dst.reset(d, &r4_destroy_slot<R4MeshGpu>);
}

void r4_fvisual_load(Fvisual& V, IReader* data, u32 dwFlags)
{
    if (!HW.pDevice)
        return;

    auto& mg = r4_ensure_slot<R4MeshGpu>(V.gpu_mesh);
    D3DVERTEXELEMENT9 dcl[MAX_FVF_DECL_SIZE];
    D3DVERTEXELEMENT9* vFormat = nullptr;
    bool loaded_v = false;

    if (data->find_chunk(OGF_GCONTAINER))
    {
        u32 ID = data->r_u32();
        V.vBase = data->r_u32();
        V.vCount = data->r_u32();

        VERIFY(nullptr == mg.p_rm_Vertices);
        mg.p_rm_Vertices = RImplementation.getVB(ID);
        mg.p_rm_Vertices->AddRef();
        vFormat = RImplementation.getVB_Format(ID);
        loaded_v = true;

        ID = data->r_u32();
        V.iBase = data->r_u32();
        V.iCount = data->r_u32();
        V.dwPrimitives = V.iCount / 3;

        VERIFY(nullptr == mg.p_rm_Indices);
        mg.p_rm_Indices = RImplementation.getIB(ID);
        mg.p_rm_Indices->AddRef();

        if (data->find_chunk(OGF_FASTPATH))
        {
            destructor<IReader> geomdef(data->open_chunk(OGF_FASTPATH));
            destructor<IReader> def(geomdef().open_chunk(OGF_GCONTAINER));

            V.m_fast = xr_new<IRender_Mesh>();
            auto& fmg = r4_ensure_slot<R4MeshGpu>(V.m_fast->gpu_mesh);

            ID = def().r_u32();
            V.m_fast->vBase = def().r_u32();
            V.m_fast->vCount = def().r_u32();
            fmg.p_rm_Vertices = RImplementation.getVB(ID, true);
            fmg.p_rm_Vertices->AddRef();
            D3DVERTEXELEMENT9* fmt = RImplementation.getVB_Format(ID, true);

            ID = def().r_u32();
            V.m_fast->iBase = def().r_u32();
            V.m_fast->iCount = def().r_u32();
            V.m_fast->dwPrimitives = V.m_fast->iCount / 3;
            fmg.p_rm_Indices = RImplementation.getIB(ID, true);
            fmg.p_rm_Indices->AddRef();

            fmg.rm_geom.create(fmt, fmg.p_rm_Vertices, fmg.p_rm_Indices);
        }
    }

    if (!loaded_v && (dwFlags & VLOAD_NOVERTICES) == 0)
    {
        if (data->find_chunk(OGF_VCONTAINER))
        {
            R_ASSERT2(0, "pls notify andy about this.");
            u32 ID = data->r_u32();
            V.vBase = data->r_u32();
            V.vCount = data->r_u32();
            VERIFY(nullptr == mg.p_rm_Vertices);
            mg.p_rm_Vertices = RImplementation.getVB(ID);
            mg.p_rm_Vertices->AddRef();
            vFormat = RImplementation.getVB_Format(ID);
        }
        else
        {
            R_ASSERT(data->find_chunk(OGF_VERTICES));
            V.vBase = 0;
            u32 fvf = data->r_u32();
            CHK_DX(D3DXDeclaratorFromFVF(fvf, dcl));
            vFormat = dcl;
            V.vCount = data->r_u32();
            u32 vStride = D3DXGetFVFVertexSize(fvf);

            VERIFY(nullptr == mg.p_rm_Vertices);
            R_CHK(dx10BufferUtils::CreateVertexBuffer(&mg.p_rm_Vertices, data->pointer(), V.vCount * vStride));
            HW.stats_manager.increment_stats_vb(mg.p_rm_Vertices);
            mg.track_vb_stats = true;
        }
    }

    if (!loaded_v)
    {
        V.dwPrimitives = 0;
        if (data->find_chunk(OGF_ICONTAINER))
        {
            R_ASSERT2(0, "pls notify andy about this.");
            u32 ID = data->r_u32();
            V.iBase = data->r_u32();
            V.iCount = data->r_u32();
            V.dwPrimitives = V.iCount / 3;
            VERIFY(nullptr == mg.p_rm_Indices);
            mg.p_rm_Indices = RImplementation.getIB(ID);
            mg.p_rm_Indices->AddRef();
        }
        else
        {
            R_ASSERT(data->find_chunk(OGF_INDICES));
            V.iBase = 0;
            V.iCount = data->r_u32();
            V.dwPrimitives = V.iCount / 3;

            VERIFY(nullptr == mg.p_rm_Indices);
            R_CHK(dx10BufferUtils::CreateIndexBuffer(&mg.p_rm_Indices, data->pointer(), V.iCount * 2));
            HW.stats_manager.increment_stats_ib(mg.p_rm_Indices);
            mg.track_ib_stats = true;
        }
    }

    if (dwFlags & VLOAD_NOVERTICES)
        return;

    mg.rm_geom.create(vFormat, mg.p_rm_Vertices, mg.p_rm_Indices);
}

void r4_fvisual_render(Fvisual& V)
{
    if (V.m_fast && RImplementation.phase == CRender::PHASE_SMAP && !RCache.is_TessEnabled())
    {
        auto* fmg = V.m_fast->gpu_mesh.as<R4MeshGpu>();
        if (!fmg)
            return;
        RCache.set_Geometry(fmg->rm_geom);
        RCache.Render(D3DPT_TRIANGLELIST, V.m_fast->vBase, 0, V.m_fast->vCount, V.m_fast->iBase, V.m_fast->dwPrimitives);
        RCache.stat.r.s_static.add(V.m_fast->vCount);
    }
    else
    {
        auto* mg = V.gpu_mesh.as<R4MeshGpu>();
        if (!mg)
            return;
        RCache.set_Geometry(mg->rm_geom);
        RCache.Render(D3DPT_TRIANGLELIST, V.vBase, 0, V.vCount, V.iBase, V.dwPrimitives);
        RCache.stat.r.s_static.add(V.vCount);
    }
}

void r4_fprogressive_render(FProgressive& V, const FSlideWindowItem& nSWI, const FSlideWindowItem* xSWI, u32& last_lod, float LOD)
{
    if (V.m_fast && RImplementation.phase == CRender::PHASE_SMAP)
    {
        auto* fmg = V.m_fast->gpu_mesh.as<R4MeshGpu>();
        if (!fmg || !xSWI)
            return;
        int lod_id = iFloor((1.f - clampr(LOD, 0.f, 1.f)) * float(xSWI->count - 1) + 0.5f);
        VERIFY(lod_id >= 0 && lod_id < int(xSWI->count));
        FSlideWindow& SW = xSWI->sw[lod_id];
        RCache.set_Geometry(fmg->rm_geom);
        RCache.Render(D3DPT_TRIANGLELIST, V.m_fast->vBase, 0, SW.num_verts, V.m_fast->iBase + SW.offset, SW.num_tris);
        RCache.stat.r.s_static.add(SW.num_verts);
    }
    else
    {
        auto* mg = V.gpu_mesh.as<R4MeshGpu>();
        if (!mg)
            return;
        int lod_id = last_lod;
        if (LOD >= 0.f)
        {
            clamp(LOD, 0.f, 1.f);
            lod_id = iFloor((1.f - LOD) * float(nSWI.count - 1) + 0.5f);
            last_lod = lod_id;
        }
        VERIFY(lod_id >= 0 && lod_id < int(nSWI.count));
        FSlideWindow& SW = nSWI.sw[lod_id];
        RCache.set_Geometry(mg->rm_geom);
        RCache.Render(D3DPT_TRIANGLELIST, V.vBase, 0, SW.num_verts, V.iBase + SW.offset, SW.num_tris);
        RCache.stat.r.s_static.add(SW.num_verts);
    }
}

void r4_mesh_memory_stats(const IRender_Mesh& mesh, u32& vb_video, u32& vb_system, u32& ib_video, u32& ib_system)
{
    auto* mg = mesh.gpu_mesh.as<R4MeshGpu>();
    if (!mg)
        return;

    if (mg->p_rm_Indices)
    {
        D3D_BUFFER_DESC IB_desc;
        mg->p_rm_Indices->GetDesc(&IB_desc);
        ib_video += IB_desc.ByteWidth;
        ib_system += IB_desc.ByteWidth;
    }
    if (mg->p_rm_Vertices)
    {
        D3D_BUFFER_DESC VB_desc;
        mg->p_rm_Vertices->GetDesc(&VB_desc);
        vb_video += VB_desc.ByteWidth;
        vb_system += VB_desc.ByteWidth;
    }
}

// --- Tree / LOD callbacks ---
shared_str g_tree_m_xform;
shared_str g_tree_m_xform_v;
shared_str g_tree_c_consts;
shared_str g_tree_c_wave;
shared_str g_tree_c_wind;
shared_str g_tree_c_c_bias;
shared_str g_tree_c_c_scale;
shared_str g_tree_c_c_sun;
shared_str g_tree_c_prev_wave;
shared_str g_tree_c_prev_wind;
shared_str g_tree_c_c_PrevBendersPos;
shared_str g_tree_c_c_BendersPos;
shared_str g_tree_c_c_BendersSetup;

struct FTreeVisual_setup
{
    u32 dwFrame = 0;
    float scale = 0.f;
    Fvector4 wave{};
    Fvector4 wind{};

    void calculate()
    {
        dwFrame = Device.dwFrame;
        float tm_rot = PI_MUL_2 * Device.fTimeGlobal / ps_r__Tree_w_rot;
#ifdef TREE_WIND_EFFECT
        CEnvDescriptor& E = *g_pGamePersistent->Environment().CurrentEnv;
        float fValue = E.m_fTreeAmplitudeIntensity;
        wind.set(_sin(tm_rot), 0, _cos(tm_rot), 0);
        wind.normalize();
        wind.mul(fValue);
#else
        wind.set(_sin(tm_rot), 0, _cos(tm_rot), 0);
        wind.normalize();
        wind.mul(ps_r__Tree_w_amp);
#endif
        scale = 1.f / float(FTreeVisual_quant);
        wave.set(ps_r__Tree_Wave.x, ps_r__Tree_Wave.y, ps_r__Tree_Wave.z,
                 Device.fTimeGlobal * ps_r__Tree_w_speed);
        wave.div(PI_MUL_2);
    }
};

void r4_tree_load(FTreeVisual& V, u32 vb_id, u32 ib_id)
{
    if (!HW.pDevice)
        return;

    auto& mg = r4_ensure_slot<R4MeshGpu>(V.gpu_mesh);
    D3DVERTEXELEMENT9* vFormat = RImplementation.getVB_Format(vb_id);
    VERIFY(nullptr == mg.p_rm_Vertices);
    mg.p_rm_Vertices = RImplementation.getVB(vb_id);
    mg.p_rm_Vertices->AddRef();

    VERIFY(nullptr == mg.p_rm_Indices);
    mg.p_rm_Indices = RImplementation.getIB(ib_id);
    mg.p_rm_Indices->AddRef();

    mg.rm_geom.create(vFormat, mg.p_rm_Vertices, mg.p_rm_Indices);

    g_tree_m_xform = "m_xform";
    g_tree_m_xform_v = "m_xform_v";
    g_tree_c_consts = "consts";
    g_tree_c_wave = "wave";
    g_tree_c_wind = "wind";
    g_tree_c_c_bias = "c_bias";
    g_tree_c_c_scale = "c_scale";
    g_tree_c_c_sun = "c_sun";
    g_tree_c_prev_wave = "prev_wave";
    g_tree_c_prev_wind = "prev_wind";
    g_tree_c_c_PrevBendersPos = "benders_prevpos";
    g_tree_c_c_BendersPos = "benders_pos";
    g_tree_c_c_BendersSetup = "benders_setup";
}

void r4_tree_render(FTreeVisual& V, float)
{
    static FTreeVisual_setup tvs, prev_tvs;
    if (tvs.dwFrame != Device.dwFrame)
    {
        prev_tvs = tvs;
        tvs.calculate();
    }

    Fmatrix xform = V.GetXForm();
    const auto& c_scale = V.GetScale();
    const auto& c_bias = V.GetBias();

    Fmatrix xform_v;
    xform_v.mul_43(RCache.get_xform_view(), xform);
    RCache.tree.set_m_xform_v(xform_v);
    float s = ps_r__Tree_SBC;
    RCache.tree.set_m_xform(xform);
    RCache.tree.set_consts(tvs.scale, tvs.scale, 0, 0);
    RCache.tree.set_wave(tvs.wave);
    RCache.tree.set_wind(tvs.wind);

    RCache.set_c(g_tree_c_prev_wave, prev_tvs.wave);
    RCache.set_c(g_tree_c_prev_wind, prev_tvs.wind);

    s *= 1.3333f;
    RCache.tree.set_c_scale(s * c_scale.rgb.x, s * c_scale.rgb.y, s * c_scale.rgb.z, s * c_scale.hemi);
    RCache.tree.set_c_bias(s * c_bias.rgb.x, s * c_bias.rgb.y, s * c_bias.rgb.z, s * c_bias.hemi);
    RCache.tree.set_c_sun(s * c_scale.sun, s * c_bias.sun, 0, 0);

    if (ps_ssfx_grass_interactive.y > 0)
    {
        RCache.set_c(g_tree_c_c_BendersSetup, ps_ssfx_int_grass_params_1);

        IGame_Persistent::grass_data& GData = g_pGamePersistent->grass_shader_data;
        Fvector4 player_pos = {0, 0, 0, 0};
        int BendersQty = _min(16, int(ps_ssfx_grass_interactive.y) + 1);

        if (ps_ssfx_grass_interactive.x > 0)
            player_pos.set(Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, -1);

        Fvector4* c_grass = nullptr;
        {
            void* GrassData = nullptr;
            RCache.get_ConstantDirect(g_tree_c_c_BendersPos, BendersQty * sizeof(Fvector4) * 2, &GrassData, 0, 0);
            c_grass = (Fvector4*)GrassData;
        }
        VERIFY(c_grass);
        if (c_grass)
        {
            c_grass[0].set(player_pos);
            c_grass[16].set(0.0f, -99.0f, 0.0f, 1.0f);
            for (int Bend = 1; Bend < BendersQty; Bend++)
            {
                c_grass[Bend].set(GData.pos[Bend].x, GData.pos[Bend].y, GData.pos[Bend].z, GData.radius_curr[Bend]);
                c_grass[Bend + 16].set(GData.dir[Bend].x, GData.dir[Bend].y, GData.dir[Bend].z, GData.str[Bend]);
            }
        }

        Fvector4* c_prevgrass = nullptr;
        {
            void* prevGrassData = nullptr;
            RCache.get_ConstantDirect(g_tree_c_c_PrevBendersPos, BendersQty * sizeof(Fvector4) * 2, &prevGrassData, 0, 0);
            c_prevgrass = (Fvector4*)prevGrassData;
        }
        VERIFY(c_prevgrass);
        if (c_prevgrass)
        {
            for (int Bend = 0; Bend < BendersQty; Bend++)
            {
                c_prevgrass[Bend].set(GData.prev_pos[Bend]);
                c_prevgrass[Bend + 16].set(GData.prev_dir[Bend]);
            }
        }
    }
}

void r4_tree_st_render(FTreeVisual_ST& V, float LOD)
{
    auto* mg = V.gpu_mesh.as<R4MeshGpu>();
    if (!mg)
        return;
    r4_tree_render(V, LOD);
    RCache.set_Geometry(mg->rm_geom);
    RCache.Render(D3DPT_TRIANGLELIST, V.vBase, 0, V.vCount, V.iBase, V.dwPrimitives);
    RCache.stat.r.s_flora.add(V.vCount);
}

FSlideWindowItem* r4_tree_pm_get_swi(u32 swi_id)
{
    return HW.pDevice ? RImplementation.getSWI(swi_id) : nullptr;
}

void r4_tree_pm_render(FTreeVisual_PM& V, FSlideWindowItem* pSWI, u32& last_lod, float LOD)
{
    auto* mg = V.gpu_mesh.as<R4MeshGpu>();
    if (!mg || !pSWI)
        return;
    r4_tree_render(V, LOD);
    int lod_id = last_lod;
    if (LOD >= 0.f)
    {
        lod_id = iFloor((1.f - LOD) * float(pSWI->count - 1) + 0.5f);
        last_lod = lod_id;
    }
    VERIFY(lod_id >= 0 && lod_id < int(pSWI->count));
    FSlideWindow& SW = pSWI->sw[lod_id];
    RCache.set_Geometry(mg->rm_geom);
    RCache.Render(D3DPT_TRIANGLELIST, V.vBase, 0, SW.num_verts, V.iBase + SW.offset, SW.num_tris);
    RCache.stat.r.s_flora.add(SW.num_verts);
}

static D3DVERTEXELEMENT9 g_lod_decl[] = {
    {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
    {0, 12, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 1},
    {0, 24, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
    {0, 36, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 1},
    {0, 48, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0},
    {0, 52, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
    {0, 60, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1},
    {0, 68, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 2},
    {0, 72, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 3},
    D3DDECL_END()
};

void r4_lod_load(GpuSlot& gpu_lod)
{
    if (HW.pDevice)
        r4_ensure_slot<R4LodGpu>(gpu_lod).geom.create(g_lod_decl, RCache.Vertex.Buffer(), RCache.QuadIB);
}

void r4_lod_copy(GpuSlot& dst, const GpuSlot& src)
{
    auto* s = src.as<R4LodGpu>();
    if (!s)
    {
        dst.reset();
        return;
    }
    r4_ensure_slot<R4LodGpu>(dst).geom = s->geom;
}

// --- Skeleton / Skinning / Wallmarks callbacks ---
constexpr u32 kVertRenderFVF = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1;

static u8 q_N_hw(float v)
{
    int _v = clampr(iFloor((v + 1.f) * 127.5f), 0, 255);
    return u8(_v);
}

static D3DVERTEXELEMENT9 dwDecl_01W[] = {
    {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
    {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
    {0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
    {0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
    {0, 28, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
    D3DDECL_END()
};

static D3DVERTEXELEMENT9 dwDecl_2W[] = {
    {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
    {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
    {0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
    {0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
    {0, 28, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
    D3DDECL_END()
};

static D3DVERTEXELEMENT9 dwDecl_3W[] = {
    {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
    {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
    {0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
    {0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
    {0, 28, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
    D3DDECL_END()
};

static D3DVERTEXELEMENT9 dwDecl_4W[] = {
    {0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
    {0, 16, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0},
    {0, 20, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0},
    {0, 24, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_BINORMAL, 0},
    {0, 28, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
    {0, 36, D3DDECLTYPE_D3DCOLOR, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 1},
    D3DDECL_END()
};

#pragma pack(push, 1)
struct vertHW_1W
{
    float _P[4];
    u32 _N_I, _T, _B;
    float _tc[2];

    void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index)
    {
        N.normalize_safe();
        T.normalize_safe();
        B.normalize_safe();
        _P[0] = P.x; _P[1] = P.y; _P[2] = P.z; _P[3] = 1.f;
        _N_I = color_rgba(q_N_hw(N.x), q_N_hw(N.y), q_N_hw(N.z), u8(index));
        _T = color_rgba(q_N_hw(T.x), q_N_hw(T.y), q_N_hw(T.z), 0);
        _B = color_rgba(q_N_hw(B.x), q_N_hw(B.y), q_N_hw(B.z), 0);
        _tc[0] = tc.x; _tc[1] = tc.y;
    }
};

struct vertHW_2W
{
    float _P[4];
    u32 _N_w, _T, _B;
    float _tc_i[4];

    void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index0, int index1, float w)
    {
        N.normalize_safe();
        T.normalize_safe();
        B.normalize_safe();
        _P[0] = P.x; _P[1] = P.y; _P[2] = P.z; _P[3] = 1.f;
        _N_w = color_rgba(q_N_hw(N.x), q_N_hw(N.y), q_N_hw(N.z), u8(clampr(iFloor(w * 255.f + .5f), 0, 255)));
        _T = color_rgba(q_N_hw(T.x), q_N_hw(T.y), q_N_hw(T.z), 0);
        _B = color_rgba(q_N_hw(B.x), q_N_hw(B.y), q_N_hw(B.z), 0);
        _tc_i[0] = tc.x; _tc_i[1] = tc.y; _tc_i[2] = s16(index0); _tc_i[3] = s16(index1);
    }
};

struct vertHW_3W
{
    float _P[4];
    u32 _N_w, _T_w, _B_i;
    float _tc_i[4];

    void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index0, int index1, int index2, float w0, float w1)
    {
        N.normalize_safe();
        T.normalize_safe();
        B.normalize_safe();
        _P[0] = P.x; _P[1] = P.y; _P[2] = P.z; _P[3] = 1.f;
        _N_w = color_rgba(q_N_hw(N.x), q_N_hw(N.y), q_N_hw(N.z), u8(clampr(iFloor(w0 * 255.f + .5f), 0, 255)));
        _T_w = color_rgba(q_N_hw(T.x), q_N_hw(T.y), q_N_hw(T.z), u8(clampr(iFloor(w1 * 255.f + .5f), 0, 255)));
        _B_i = color_rgba(q_N_hw(B.x), q_N_hw(B.y), q_N_hw(B.z), u8(index2));
        _tc_i[0] = tc.x; _tc_i[1] = tc.y; _tc_i[2] = s16(index0); _tc_i[3] = s16(index1);
    }
};

struct vertHW_4W
{
    float _P[4];
    u32 _N_w, _T_w, _B_w;
    float _tc[2];
    u32 _i;

    void set(Fvector3& P, Fvector3 N, Fvector3 T, Fvector3 B, Fvector2& tc, int index0, int index1, int index2, int index3, float w0, float w1, float w2)
    {
        N.normalize_safe();
        T.normalize_safe();
        B.normalize_safe();
        _P[0] = P.x; _P[1] = P.y; _P[2] = P.z; _P[3] = 1.f;
        _N_w = color_rgba(q_N_hw(N.x), q_N_hw(N.y), q_N_hw(N.z), u8(clampr(iFloor(w0 * 255.f + .5f), 0, 255)));
        _T_w = color_rgba(q_N_hw(T.x), q_N_hw(T.y), q_N_hw(T.z), u8(clampr(iFloor(w1 * 255.f + .5f), 0, 255)));
        _B_w = color_rgba(q_N_hw(B.x), q_N_hw(B.y), q_N_hw(B.z), u8(clampr(iFloor(w2 * 255.f + .5f), 0, 255)));
        _tc[0] = tc.x; _tc[1] = tc.y;
        _i = color_rgba(u8(index0), u8(index1), u8(index2), u8(index3));
    }
};
#pragma pack(pop)

u16 r4_skeleton_max_hw_bones()
{
    return u16((HW.Caps.geometry.dwRegisters - 22 - 3) / 3);
}

void r4_skeleton_load_hw(CSkeletonX& skel, Fvisual& V, void* _verts_)
{
    if (!HW.pDevice)
        return;

    auto& mg = r4_ensure_slot<R4MeshGpu>(V.gpu_mesh);
    switch (skel.GetRenderMode())
    {
    case CSkeletonX::RM_SKINNING_SOFT:
        mg.rm_geom.create(kVertRenderFVF, RCache.Vertex.Buffer(), mg.p_rm_Indices);
        break;
    case CSkeletonX::RM_SINGLE:
    case CSkeletonX::RM_SKINNING_1B:
    {
        u32 vStride = D3DXGetDeclVertexSize(dwDecl_01W, 0);
        VERIFY(vStride == sizeof(vertHW_1W));
        VERIFY(nullptr == mg.p_rm_Vertices);
        vertHW_1W* dstOriginal = xr_alloc<vertHW_1W>(V.vCount);
        vertHW_1W* dst = dstOriginal;
        vertBoned1W* src = (vertBoned1W*)_verts_;
        for (u32 it = 0; it < V.vCount; it++)
        {
            Fvector2 uv;
            uv.set(src->u, src->v);
            dst->set(src->P, src->N, src->T, src->B, uv, src->matrix * 3);
            dst++; src++;
        }
        R_CHK(dx10BufferUtils::CreateVertexBuffer(&mg.p_rm_Vertices, dstOriginal, V.vCount * vStride));
        HW.stats_manager.increment_stats_vb(mg.p_rm_Vertices);
        mg.track_vb_stats = true;
        xr_free(dstOriginal);
        mg.rm_geom.create(dwDecl_01W, mg.p_rm_Vertices, mg.p_rm_Indices);
        break;
    }
    case CSkeletonX::RM_SKINNING_2B:
    {
        u32 vStride = D3DXGetDeclVertexSize(dwDecl_2W, 0);
        VERIFY(vStride == sizeof(vertHW_2W));
        VERIFY(nullptr == mg.p_rm_Vertices);
        vertHW_2W* dstOriginal = xr_alloc<vertHW_2W>(V.vCount);
        vertHW_2W* dst = dstOriginal;
        vertBoned2W* src = (vertBoned2W*)_verts_;
        for (u32 it = 0; it < V.vCount; it++)
        {
            Fvector2 uv;
            uv.set(src->u, src->v);
            dst->set(src->P, src->N, src->T, src->B, uv, int(src->matrix0) * 3, int(src->matrix1) * 3, src->w);
            dst++; src++;
        }
        R_CHK(dx10BufferUtils::CreateVertexBuffer(&mg.p_rm_Vertices, dstOriginal, V.vCount * vStride));
        HW.stats_manager.increment_stats_vb(mg.p_rm_Vertices);
        mg.track_vb_stats = true;
        xr_free(dstOriginal);
        mg.rm_geom.create(dwDecl_2W, mg.p_rm_Vertices, mg.p_rm_Indices);
        break;
    }
    case CSkeletonX::RM_SKINNING_3B:
    {
        u32 vStride = D3DXGetDeclVertexSize(dwDecl_3W, 0);
        VERIFY(vStride == sizeof(vertHW_3W));
        VERIFY(nullptr == mg.p_rm_Vertices);
        vertHW_3W* dstOriginal = xr_alloc<vertHW_3W>(V.vCount);
        vertHW_3W* dst = dstOriginal;
        vertBoned3W* src = (vertBoned3W*)_verts_;
        for (u32 it = 0; it < V.vCount; it++)
        {
            Fvector2 uv;
            uv.set(src->u, src->v);
            dst->set(src->P, src->N, src->T, src->B, uv,
                     int(src->m[0]) * 3, int(src->m[1]) * 3, int(src->m[2]) * 3, src->w[0], src->w[1]);
            dst++; src++;
        }
        R_CHK(dx10BufferUtils::CreateVertexBuffer(&mg.p_rm_Vertices, dstOriginal, V.vCount * vStride));
        HW.stats_manager.increment_stats_vb(mg.p_rm_Vertices);
        mg.track_vb_stats = true;
        xr_free(dstOriginal);
        mg.rm_geom.create(dwDecl_3W, mg.p_rm_Vertices, mg.p_rm_Indices);
        break;
    }
    case CSkeletonX::RM_SKINNING_4B:
    {
        u32 vStride = D3DXGetDeclVertexSize(dwDecl_4W, 0);
        VERIFY(vStride == sizeof(vertHW_4W));
        VERIFY(nullptr == mg.p_rm_Vertices);
        vertHW_4W* dstOriginal = xr_alloc<vertHW_4W>(V.vCount);
        vertHW_4W* dst = dstOriginal;
        vertBoned4W* src = (vertBoned4W*)_verts_;
        for (u32 it = 0; it < V.vCount; it++)
        {
            Fvector2 uv;
            uv.set(src->u, src->v);
            dst->set(src->P, src->N, src->T, src->B, uv,
                     int(src->m[0]) * 3, int(src->m[1]) * 3, int(src->m[2]) * 3, int(src->m[3]) * 3,
                     src->w[0], src->w[1], src->w[2]);
            dst++; src++;
        }
        R_CHK(dx10BufferUtils::CreateVertexBuffer(&mg.p_rm_Vertices, dstOriginal, V.vCount * vStride));
        HW.stats_manager.increment_stats_vb(mg.p_rm_Vertices);
        mg.track_vb_stats = true;
        xr_free(dstOriginal);
        mg.rm_geom.create(dwDecl_4W, mg.p_rm_Vertices, mg.p_rm_Indices);
        break;
    }
    }
}

void r4_skeleton_render_soft(CSkeletonX& skel, ref_geom& hGeom, u32 vCount, u32 iOffset, u32 pCount)
{
    u32 vOffset = skel.CacheVOffset();
    _VertexStream& _VS = RCache.Vertex;
    if (skel.CacheDiscardID() != _VS.DiscardID() || vCount != skel.CacheVCount())
    {
        vertRender* Dest = (vertRender*)_VS.Lock(vCount, hGeom->vb_stride, vOffset);
        skel.CacheDiscardID() = _VS.DiscardID();
        skel.CacheVCount() = vCount;
        skel.CacheVOffset() = vOffset;

        CKinematics* Parent = skel.GetParent();
        RDEVICE.Statistic->RenderDUMP_SKIN.Begin();
        if (*skel.Vertices1WRef())
            PSGP.skin1W(Dest, *skel.Vertices1WRef(), vCount, Parent->BoneInstances());
        else if (*skel.Vertices2WRef())
            PSGP.skin2W(Dest, *skel.Vertices2WRef(), vCount, Parent->BoneInstances());
        else if (*skel.Vertices3WRef())
            PSGP.skin3W(Dest, *skel.Vertices3WRef(), vCount, Parent->BoneInstances());
        else if (*skel.Vertices4WRef())
            PSGP.skin4W(Dest, *skel.Vertices4WRef(), vCount, Parent->BoneInstances());
        else
            R_ASSERT2(0, "unsupported soft rendering");
        RDEVICE.Statistic->RenderDUMP_SKIN.End();
        _VS.Unlock(vCount, hGeom->vb_stride);
    }

    RCache.set_Geometry(hGeom);
    RCache.Render(D3DPT_TRIANGLELIST, vOffset, 0, vCount, iOffset, pCount);
}

void r4_skeleton_render(CSkeletonX& skel, Fvisual& V, u32 vCount, u32 iOffset, u32 pCount)
{
    auto* mg = V.gpu_mesh.as<R4MeshGpu>();
    if (!mg)
        return;

    static shared_str s_bones_array_const("sbones_array");
    static shared_str s_bones_array_prev_const("sbones_array_prev");

    CKinematics* Parent = skel.GetParent();
    const u16 mode = skel.GetRenderMode();

    if (RImplementation.o.ssfx_motionvectors)
    {
        if (Device.dwFrame > Parent->MotionCurrentFrame())
        {
            Parent->MotionCurrentFrame() = Device.dwFrame;
            Parent->MotionMatrixPrev().set(Parent->MotionMatrixTemp());
            Parent->MotionMatrixTemp().set(RCache.xforms.m_w);

            for (u16 b = 0; b < Parent->LL_BoneCount(); b++)
            {
                CBoneInstance& Bone = Parent->LL_GetBoneInstance(b);
                Bone.mRenderTransform_prev.set(Bone.mRenderTransform_temp);
                Bone.mRenderTransform_temp.set(Bone.mRenderTransform);
            }
        }

        Fmatrix p_WV, p_WVP;
        if (mode == CSkeletonX::RM_SINGLE)
        {
            Fmatrix Bone_Prev;
            Bone_Prev.mul_43(Parent->MotionMatrixPrev(),
                             Parent->LL_GetBoneInstance(u16(skel.GetRMSBoneId())).mRenderTransform_prev);
            p_WV.mul_43(RCache.xforms.m_v_prev, Bone_Prev);
            p_WVP.mul(RCache.xforms.m_p_prev, p_WV);
        }
        else
        {
            p_WV.mul_43(RCache.xforms.m_v_prev, Parent->MotionMatrixPrev());
            p_WVP.mul(RCache.xforms.m_p_prev, p_WV);
        }
        RCache.set_c("m_wvp_prev", p_WVP);
    }

    RCache.stat.r.s_dynamic.add(vCount);
    switch (mode)
    {
    case CSkeletonX::RM_SKINNING_SOFT:
        r4_skeleton_render_soft(skel, mg->rm_geom, vCount, iOffset, pCount);
        RCache.stat.r.s_dynamic_sw.add(vCount);
        break;
    case CSkeletonX::RM_SINGLE:
    {
        Fmatrix W;
        W.mul_43(RCache.xforms.m_w, Parent->LL_GetTransform_R(u16(skel.GetRMSBoneId())));
        RCache.set_xform_world(W);
        RCache.set_Geometry(mg->rm_geom);
        RCache.Render(D3DPT_TRIANGLELIST, 0, 0, vCount, iOffset, pCount);
        RCache.stat.r.s_dynamic_inst.add(vCount);
        break;
    }
    case CSkeletonX::RM_SKINNING_1B:
    case CSkeletonX::RM_SKINNING_2B:
    case CSkeletonX::RM_SKINNING_3B:
    case CSkeletonX::RM_SKINNING_4B:
    {
        R_constant* array = RCache.get_c(s_bones_array_const);
        R_constant* array_prev = RCache.get_c(s_bones_array_prev_const);
        u32 count = skel.GetRMSBoneCount();
        for (u32 mid = 0; mid < count; mid++)
        {
            Fmatrix& M = Parent->LL_GetTransform_R(u16(mid));
            u32 id = mid * 3;
            RCache.set_ca(&*array, id + 0, M._11, M._21, M._31, M._41);
            RCache.set_ca(&*array, id + 1, M._12, M._22, M._32, M._42);
            RCache.set_ca(&*array, id + 2, M._13, M._23, M._33, M._43);

            if (RImplementation.o.ssfx_motionvectors)
            {
                Fmatrix& Mprev = Parent->LL_GetBoneInstance(u16(mid)).mRenderTransform_prev;
                RCache.set_ca(&*array_prev, id + 0, Mprev._11, Mprev._21, Mprev._31, Mprev._41);
                RCache.set_ca(&*array_prev, id + 1, Mprev._12, Mprev._22, Mprev._32, Mprev._42);
                RCache.set_ca(&*array_prev, id + 2, Mprev._13, Mprev._23, Mprev._33, Mprev._43);
            }
        }
        RCache.set_Geometry(mg->rm_geom);
        RCache.Render(D3DPT_TRIANGLELIST, 0, 0, vCount, iOffset, pCount);
        if (CSkeletonX::RM_SKINNING_1B == mode)
            RCache.stat.r.s_dynamic_1B.add(vCount);
        else if (CSkeletonX::RM_SKINNING_2B == mode)
            RCache.stat.r.s_dynamic_2B.add(vCount);
        else if (CSkeletonX::RM_SKINNING_3B == mode)
            RCache.stat.r.s_dynamic_3B.add(vCount);
        else if (CSkeletonX::RM_SKINNING_4B == mode)
            RCache.stat.r.s_dynamic_4B.add(vCount);
        break;
    }
    }
}

void r4_wallmark_shader_assign(GpuSlot& dst, const void* opaque_shader)
{
    if (!opaque_shader)
    {
        dst.reset();
        return;
    }
    r4_ensure_slot<R4WallmarkShaderGpu>(dst).shader = *static_cast<const ref_shader*>(opaque_shader);
}

bool r4_wallmark_shader_equal(const GpuSlot& slot, const void* opaque_shader)
{
    if (!opaque_shader)
        return false;
    auto* ws = slot.as<R4WallmarkShaderGpu>();
    return ws && (ws->shader == *static_cast<const ref_shader*>(opaque_shader));
}

void r4_kinematics_add_skeleton_wallmark(CSkeletonWallmark* wm)
{
    if (HW.pDevice && wm)
        ::RImplementation.add_SkeletonWallmark(wm);
}

// --- Particle callbacks ---
void r4_pedef_create_shader(GpuSlot& gpu_def, LPCSTR shader, LPCSTR texture)
{
    if (HW.pDevice && shader && shader[0] && texture && texture[0])
        r4_ensure_slot<R4PEDefGpu>(gpu_def).m_CachedShader.create(shader, texture);
}

void r4_pedef_destroy_shader(GpuSlot& gpu_def)
{
    if (auto* dg = gpu_def.as<R4PEDefGpu>())
    {
        if (HW.pDevice)
            dg->m_CachedShader.destroy();
    }
    gpu_def.reset();
}

void r4_particle_bind_def_shader(GpuSlot& gpu_visual, const GpuSlot& gpu_def)
{
    if (HW.pDevice)
    {
        auto* dg = gpu_def.as<R4PEDefGpu>();
        if (dg)
            r4_ensure_slot<R4VisualGpu>(gpu_visual).shader = dg->m_CachedShader;
    }
}

void r4_particle_on_device_create(GpuSlot& gpu_particle, GpuSlot& gpu_visual, const GpuSlot& gpu_def)
{
    if (!HW.pDevice)
        return;
    r4_ensure_slot<R4ParticleGpu>(gpu_particle).geom.create(FVF::F_LIT, RCache.Vertex.Buffer(), RCache.QuadIB);
    if (auto* dg = gpu_def.as<R4PEDefGpu>())
        r4_ensure_slot<R4VisualGpu>(gpu_visual).shader = dg->m_CachedShader;
}

void r4_particle_on_device_destroy(GpuSlot& gpu_particle, GpuSlot& gpu_visual)
{
    if (auto* pg = gpu_particle.as<R4ParticleGpu>())
        pg->geom.destroy();
    if (auto* vg = gpu_visual.as<R4VisualGpu>())
        vg->shader.destroy();
}

static void r4_apply_texgen(const Fmatrix& mVP)
{
    Fmatrix mTexelAdjust = {
        0.5f, 0.0f, 0.0f, 0.0f,
        0.0f, -0.5f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.5f, 0.5f, 0.0f, 1.0f
    };
    Fmatrix mTexgen;
    mTexgen.mul(mTexelAdjust, mVP);
    RCache.set_c("mVPTexgen", mTexgen);
}

static Lock g_r4_sprite_section;

IC void r4_fill_sprite(FVF::LIT*& pv, const Fvector& T, const Fvector& R, const Fvector& pos,
                       const Fvector2& lt, const Fvector2& rb, float r1, float r2, u32 clr, float sina, float cosa)
{
    g_r4_sprite_section.Enter();
    __m128 Vr, Vt, _T, _R, _pos, _zz, _sa, _ca, a, b, c, d;
    _sa = _mm_set1_ps(sina);
    _ca = _mm_set1_ps(cosa);
    _T = _mm_load_ss((float*)&T.x);
    _T = _mm_loadh_pi(_T, (__m64*)&T.y);
    _R = _mm_load_ss((float*)&R.x);
    _R = _mm_loadh_pi(_R, (__m64*)&R.y);
    _pos = _mm_load_ss((float*)&pos.x);
    _pos = _mm_loadh_pi(_pos, (__m64*)&pos.y);
    _zz = _mm_setzero_ps();
    Vr = _mm_mul_ps(_mm_set1_ps(r1), _mm_add_ps(_mm_mul_ps(_T, _sa), _mm_mul_ps(_R, _ca)));
    Vt = _mm_mul_ps(_mm_set1_ps(r2), _mm_sub_ps(_mm_mul_ps(_T, _ca), _mm_mul_ps(_R, _sa)));
    a = _mm_sub_ps(Vt, Vr);
    b = _mm_add_ps(Vt, Vr);
    c = _mm_sub_ps(_zz, a);
    d = _mm_sub_ps(_zz, b);
    a = _mm_add_ps(a, _pos);
    d = _mm_add_ps(d, _pos);
    b = _mm_add_ps(b, _pos);
    c = _mm_add_ps(c, _pos);
    _mm_store_ss((float*)&pv->p.x, d);
    _mm_storeh_pi((__m64*)&pv->p.y, d);
    pv->color = clr; pv->t.set(lt.x, rb.y); pv++;
    _mm_store_ss((float*)&pv->p.x, a);
    _mm_storeh_pi((__m64*)&pv->p.y, a);
    pv->color = clr; pv->t.set(lt.x, lt.y); pv++;
    _mm_store_ss((float*)&pv->p.x, c);
    _mm_storeh_pi((__m64*)&pv->p.y, c);
    pv->color = clr; pv->t.set(rb.x, rb.y); pv++;
    _mm_store_ss((float*)&pv->p.x, b);
    _mm_storeh_pi((__m64*)&pv->p.y, b);
    pv->color = clr; pv->t.set(rb.x, lt.y); pv++;
    g_r4_sprite_section.Leave();
}

IC void r4_fill_sprite_dir(FVF::LIT*& pv, const Fvector& pos, const Fvector& dir,
                           const Fvector2& lt, const Fvector2& rb, float r1, float r2, u32 clr, float sina, float cosa)
{
    const Fvector& T = dir;
    Fvector R;
    __m128 _t = _mm_load_ss((float*)&T.x);
    _t = _mm_loadh_pi(_t, (__m64*)&T.y);
    __m128 _r = _mm_load_ss((float*)&RDEVICE.vCameraDirection.x);
    _r = _mm_loadh_pi(_r, (__m64*)&RDEVICE.vCameraDirection.y);
    __m128 _t1 = _mm_shuffle_ps(_t, _t, _MM_SHUFFLE(0, 3, 1, 2));
    __m128 _t2 = _mm_shuffle_ps(_t, _t, _MM_SHUFFLE(2, 0, 1, 3));
    __m128 _r1 = _mm_shuffle_ps(_r, _r, _MM_SHUFFLE(2, 0, 1, 3));
    __m128 _r2 = _mm_shuffle_ps(_r, _r, _MM_SHUFFLE(0, 3, 1, 2));
    _t1 = _mm_sub_ps(_mm_mul_ps(_t1, _r1), _mm_mul_ps(_t2, _r2));
    _t2 = _mm_mul_ps(_t1, _t1);
    _r1 = _mm_movehl_ps(_t2, _t2);
    _t2 = _mm_add_ss(_t2, _r1);
    _r1 = _mm_shuffle_ps(_r1, _r1, _MM_SHUFFLE(1, 1, 1, 1));
    _t2 = _mm_add_ss(_t2, _r1);
    _r1 = _mm_set_ss(std::numeric_limits<float>::min());
    if (_mm_comigt_ss(_t2, _r1))
    {
        _t2 = _mm_rsqrt_ss(_t2);
        _t2 = _mm_shuffle_ps(_t2, _t2, _MM_SHUFFLE(0, 0, 0, 0));
        _t1 = _mm_mul_ps(_t1, _t2);
    }
    _mm_store_ss((float*)&R.x, _t1);
    _mm_storeh_pi((__m64*)&R.y, _t1);
    r4_fill_sprite(pv, T, R, pos, lt, rb, r1, r2, clr, sina, cosa);
}

__forceinline void r4_magnitude_sse(Fvector& vec, float& res)
{
    __m128 tv = _mm_load_ss((float*)&vec.x);
    tv = _mm_loadh_pi(tv, (__m64*)&vec.y);
    tv = _mm_mul_ps(tv, tv);
    __m128 tu = _mm_movehl_ps(tv, tv);
    tv = _mm_add_ss(tv, tu);
    tu = _mm_shuffle_ps(tu, tu, _MM_SHUFFLE(1, 1, 1, 1));
    tv = _mm_add_ss(tv, tu);
    tv = _mm_sqrt_ss(tv);
    _mm_store_ss((float*)&res, tv);
}

static void r4_particle_render_stream(FVF::LIT* pv, u32 count, PAPI::Particle* particles, PS::CParticleEffect* pPE)
{
    float sina = 0.0f, cosa = 0.0f;
    float angle = 0xFFFFFFFF;
    for (u32 i = 0; i != count; ++i)
    {
        PAPI::Particle& m = particles[i];
        Fvector2 lt, rb;
        lt.set(0.f, 0.f);
        rb.set(1.f, 1.f);
        _mm_prefetch((char*)&particles[i + 1], _MM_HINT_NTA);
        if (angle != m.rot.x)
        {
            angle = m.rot.x;
            sina = std::sinf(*(float*)&angle);
            cosa = std::cosf(*(float*)&angle);
        }
        _mm_prefetch(64 + (char*)&particles[i + 1], _MM_HINT_NTA);
        if (pPE->m_Def->m_Flags.is(PS::CPEDef::dfFramed))
            pPE->m_Def->m_Frame.CalculateTC(iFloor(float(m.frame) / 255.f), lt, rb);
        float r_x = m.size.x * 0.5f;
        float r_y = m.size.y * 0.5f;
        float speed = 0.f;
        bool speed_calculated = false;
        if (pPE->m_Def->m_Flags.is(PS::CPEDef::dfVelocityScale))
        {
            r4_magnitude_sse(m.vel, speed);
            speed_calculated = true;
            r_x += speed * pPE->m_Def->m_VelocityScale.x;
            r_y += speed * pPE->m_Def->m_VelocityScale.y;
        }
        if (pPE->m_Def->m_Flags.is(PS::CPEDef::dfAlignToPath))
        {
            if (!speed_calculated)
                r4_magnitude_sse(m.vel, speed);
            if ((speed < EPS_S) && pPE->m_Def->m_Flags.is(PS::CPEDef::dfWorldAlign))
            {
                Fmatrix M;
                M.setXYZ(pPE->m_Def->m_APDefaultRotation);
                if (pPE->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM))
                {
                    Fvector p;
                    pPE->m_XFORM.transform_tiny(p, m.pos);
                    M.mulA_43(pPE->m_XFORM);
                    r4_fill_sprite(pv, M.k, M.i, p, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
                }
                else
                {
                    r4_fill_sprite(pv, M.k, M.i, m.pos, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
                }
            }
            else if ((speed >= EPS_S) && pPE->m_Def->m_Flags.is(PS::CPEDef::dfFaceAlign))
            {
                Fmatrix M;
                M.identity();
                M.k.div(m.vel, speed);
                M.j.set(0, 1, 0);
                if (_abs(M.j.dotproduct(M.k)) > .99f)
                    M.j.set(0, 0, 1);
                M.i.crossproduct(M.j, M.k);
                M.i.normalize();
                M.j.crossproduct(M.k, M.i);
                M.j.normalize();
                if (pPE->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM))
                {
                    Fvector p;
                    pPE->m_XFORM.transform_tiny(p, m.pos);
                    M.mulA_43(pPE->m_XFORM);
                    r4_fill_sprite(pv, M.j, M.i, p, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
                }
                else
                {
                    r4_fill_sprite(pv, M.j, M.i, m.pos, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
                }
            }
            else
            {
                Fvector dir;
                if (speed >= EPS_S)
                    dir.div(m.vel, speed);
                else
                    dir.setHP(-pPE->m_Def->m_APDefaultRotation.y, -pPE->m_Def->m_APDefaultRotation.x);
                if (pPE->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM))
                {
                    Fvector p, d;
                    pPE->m_XFORM.transform_tiny(p, m.pos);
                    pPE->m_XFORM.transform_dir(d, dir);
                    r4_fill_sprite_dir(pv, p, d, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
                }
                else
                {
                    r4_fill_sprite_dir(pv, m.pos, dir, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
                }
            }
        }
        else
        {
            if (pPE->m_RT_Flags.is(PS::CParticleEffect::flRT_XFORM))
            {
                Fvector p;
                pPE->m_XFORM.transform_tiny(p, m.pos);
                r4_fill_sprite(pv, RDEVICE.vCameraTop, RDEVICE.vCameraRight, p, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
            }
            else
            {
                r4_fill_sprite(pv, RDEVICE.vCameraTop, RDEVICE.vCameraRight, m.pos, lt, rb, r_x, r_y, color_rgba_f(m.colorR, m.colorG, m.colorB, m.colorA), sina, cosa);
            }
        }
    }
}

void r4_particle_render(PS::CParticleEffect& pe)
{
    auto* pg = pe.gpu_particle.as<R4ParticleGpu>();
    if (!pg)
        return;

    PAPI::Particle* particles = nullptr;
    u32 p_cnt = 0;
    PAPI::ParticleManager()->GetParticles(pe.GetHandleEffect(), particles, p_cnt);
    if (p_cnt == 0 || !pe.m_Def || !pe.m_Def->m_Flags.is(PS::CPEDef::dfSprite))
        return;

    u32 dwOffset = 0;
    FVF::LIT* pv_start = (FVF::LIT*)RCache.Vertex.Lock(p_cnt * 4 * 4, pg->geom->vb_stride, dwOffset);
    r4_particle_render_stream(pv_start, p_cnt, particles, &pe);
    u32 dwCount = p_cnt << 2;
    RCache.Vertex.Unlock(dwCount, pg->geom->vb_stride);

    if (dwCount)
    {
        Fmatrix FTold = Device.mFullTransform;
        if (pe.GetHudMode())
        {
            Device.mFullTransform = Device.mFullTransformHud;
            RCache.set_xform_project(Device.mProjectHud);
            RImplementation.rmNear();
            r4_apply_texgen(Device.mFullTransform);
        }

        RCache.set_xform_world(Fidentity);
        RCache.set_Geometry(pg->geom);
        RCache.set_CullMode(pe.m_Def->m_Flags.is(PS::CPEDef::dfCulling)
                                ? (pe.m_Def->m_Flags.is(PS::CPEDef::dfCullCCW) ? CULL_CCW : CULL_CW)
                                : CULL_NONE);
        RCache.Render(D3DPT_TRIANGLELIST, dwOffset, 0, dwCount, 0, dwCount / 2);
        RCache.set_CullMode(CULL_CCW);

        if (pe.GetHudMode())
        {
            RImplementation.rmNormal();
            Device.mFullTransform = FTold;
            RCache.set_xform_project(Device.mProject);
            r4_apply_texgen(Device.mFullTransform);
        }
    }
}

IRenderVisual* r4_create_particle_effect(LPCSTR name)
{
    if (HW.pDevice)
        return RImplementation.model_CreatePE(name);
    return ::Render->model_CreateParticles(name);
}

const VisualBackendOps s_r4_ops{
    &r4_console_init_cascades,
    &r4_console_set_max_anisotropy,
    &r4_console_set_mip_lod_bias,
    &r4_console_restore_quad_ib,
    &r4_console_dump_models,
    &r4_console_dump_resources,
    &r4_console_memory_stats,
#ifdef DEBUG
    &r4_console_fog_reload,
    &r4_hom_debug_render,
    &r4_occ_debug_draw_obb,
#else
    nullptr,
    nullptr,
    nullptr,
#endif
    &r4_visual_load_shader_id,
    &r4_visual_set_shader_texture,
    &r4_visual_copy,
    &r4_visual_mark_hot,
    &r4_visual_mark_glowing,
    &r4_mesh_copy,
    &r4_fvisual_load,
    &r4_fvisual_render,
    &r4_fprogressive_render,
    &r4_mesh_memory_stats,
    &r4_tree_load,
    &r4_tree_render,
    &r4_tree_st_render,
    &r4_tree_pm_get_swi,
    &r4_tree_pm_render,
    &r4_lod_load,
    &r4_lod_copy,
    &r4_skeleton_max_hw_bones,
    &r4_skeleton_load_hw,
    &r4_skeleton_render,
    &r4_wallmark_shader_assign,
    &r4_wallmark_shader_equal,
    &r4_kinematics_add_skeleton_wallmark,
#ifdef DEBUG
    &r4_debug_draw_line,
    &r4_debug_draw_obb,
#else
    nullptr,
    nullptr,
#endif
    &r4_pedef_create_shader,
    &r4_pedef_destroy_shader,
    &r4_particle_bind_def_shader,
    &r4_particle_on_device_create,
    &r4_particle_on_device_destroy,
    &r4_particle_render,
    &r4_create_particle_effect,
};
} // namespace

const VisualBackendOps* r4_get_backend_ops() noexcept
{
    return &s_r4_ops;
}

ref_shader& xrRender_visual_shader(iRender_Visual* V) noexcept
{
    static ref_shader s_empty;
    if (V)
    {
        if (auto* vg = V->gpu_visual.as<R4VisualGpu>())
            return vg->shader;
    }
    s_empty.destroy();
    return s_empty;
}

void xrRender_visual_create_shader(iRender_Visual* V, LPCSTR shader, LPCSTR texture) noexcept
{
    if (V && HW.pDevice)
        r4_ensure_slot<R4VisualGpu>(V->gpu_visual).shader.create(shader, texture);
}

ref_geom& xrRender_lod_geom(FLOD* L) noexcept
{
    static ref_geom s_empty;
    if (L)
    {
        if (auto* lg = L->gpu_lod.as<R4LodGpu>())
            return lg->geom;
    }
    s_empty.destroy();
    return s_empty;
}

ref_shader xrRender_wallmark_shader(const CSkeletonWallmark* wm) noexcept
{
    if (wm)
    {
        if (auto* ws = wm->ShaderSlot().as<R4WallmarkShaderGpu>())
            return ws->shader;
    }
    return ref_shader();
}

void xrRender_kinematics_add_wallmark(
    CKinematics* K,
    const Fmatrix* parent,
    const Fvector3& start,
    const Fvector3& dir,
    ref_shader sh,
    float size,
    float ttl)
{
    if (K)
        K->AddWallmark(parent, start, dir, &sh, size, ttl);
}

void xrRender_kinematics_render_wallmark(
    CKinematics* K,
    intrusive_ptr<CSkeletonWallmark> wm,
    FVF::LIT*& verts,
    u32 first_face,
    u32 faces)
{
    if (!K)
        return;
    auto* lit = reinterpret_cast<xray::render::common::WallmarkLitVertex*>(verts);
    K->RenderWallmark(wm, lit, first_face, faces);
    verts = reinterpret_cast<FVF::LIT*>(lit);
}
