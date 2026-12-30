#ifndef xrRender_backend_opsH
#define xrRender_backend_opsH
#pragma once

#include "../../xrCore/xrCore.h"

namespace CDB
{
class MODEL;
}

class IReader;
struct FSlideWindowItem;
struct IRender_Mesh;
class iRender_Visual;
class Fvisual;
class FProgressive;
class FTreeVisual;
class FTreeVisual_ST;
class FTreeVisual_PM;
class CSkeletonX;
class CSkeletonWallmark;
class IRenderVisual;

namespace PS
{
class CParticleEffect;
}

namespace xray::render::common
{
#pragma pack(push, 4)
struct WallmarkLitVertex
{
    Fvector p;
    u32 color;
    Fvector2 t;
};
#pragma pack(pop)

struct GpuSlot
{
    void* ptr = nullptr;
    void (*destroy)(void*) = nullptr;

    GpuSlot() = default;
    ~GpuSlot() { reset(); }

    GpuSlot(const GpuSlot&) = delete;
    GpuSlot& operator=(const GpuSlot&) = delete;

    GpuSlot(GpuSlot&& other) noexcept : ptr(other.ptr), destroy(other.destroy)
    {
        other.ptr = nullptr;
        other.destroy = nullptr;
    }

    GpuSlot& operator=(GpuSlot&& other) noexcept
    {
        if (this != &other)
        {
            reset();
            ptr = other.ptr;
            destroy = other.destroy;
            other.ptr = nullptr;
            other.destroy = nullptr;
        }
        return *this;
    }

    void reset(void* new_ptr = nullptr, void (*new_destroy)(void*) = nullptr) noexcept
    {
        if (ptr && destroy)
            destroy(ptr);
        ptr = new_ptr;
        destroy = new_destroy;
    }

    template <typename T>
    T* as() const noexcept
    {
        return static_cast<T*>(ptr);
    }

    explicit operator bool() const noexcept
    {
        return ptr != nullptr;
    }
};

struct VisualBackendOps
{
    // Stage 1A: console / HOM / occRasterizer
    void (*console_init_cascades)() = nullptr;
    void (*console_set_max_anisotropy)(int val) = nullptr;
    void (*console_set_mip_lod_bias)(float val) = nullptr;
    void (*console_restore_quad_ib)() = nullptr;
    void (*console_dump_models)() = nullptr;
    void (*console_dump_resources)() = nullptr;
    void (*console_memory_stats)() = nullptr;
    void (*console_fog_reload)() = nullptr;
    void (*hom_debug_render)(CDB::MODEL* model) = nullptr;
    void (*occ_debug_draw_obb)(const Fmatrix& xform, const Fvector& half_size, u32 color) = nullptr;

    // Stage 1B: Base visual (iRender_Visual)
    void (*visual_load_shader_id)(GpuSlot& gpu_visual, u32 shader_id) = nullptr;
    void (*visual_set_shader_texture)(GpuSlot& gpu_visual, LPCSTR shader, LPCSTR texture, s32 skinning, bool hud) = nullptr;
    void (*visual_copy)(GpuSlot& dst, const GpuSlot& src) = nullptr;
    void (*visual_mark_hot)(const GpuSlot& gpu_visual, bool is_hot) = nullptr;
    void (*visual_mark_glowing)(const GpuSlot& gpu_visual, bool is_glowing) = nullptr;

    // Stage 1B: Mesh / Fvisual / FProgressive / ModelPool
    void (*mesh_copy)(GpuSlot& dst, const GpuSlot& src) = nullptr;
    void (*fvisual_load)(Fvisual& V, IReader* data, u32 dwFlags) = nullptr;
    void (*fvisual_render)(Fvisual& V) = nullptr;
    void (*fprogressive_render)(FProgressive& V, const FSlideWindowItem& nSWI, const FSlideWindowItem* xSWI, u32& last_lod, float LOD) = nullptr;
    void (*mesh_memory_stats)(const IRender_Mesh& mesh, u32& vb_video, u32& vb_system, u32& ib_video, u32& ib_system) = nullptr;

    // Stage 1B: Tree / LOD
    void (*tree_load)(FTreeVisual& V, u32 vb_id, u32 ib_id) = nullptr;
    void (*tree_render)(FTreeVisual& V, float LOD) = nullptr;
    void (*tree_st_render)(FTreeVisual_ST& V, float LOD) = nullptr;
    FSlideWindowItem* (*tree_pm_get_swi)(u32 swi_id) = nullptr;
    void (*tree_pm_render)(FTreeVisual_PM& V, FSlideWindowItem* pSWI, u32& last_lod, float LOD) = nullptr;
    void (*lod_load)(GpuSlot& gpu_lod) = nullptr;
    void (*lod_copy)(GpuSlot& dst, const GpuSlot& src) = nullptr;

    // Stage 1B: Skeleton / Skinning / Wallmarks
    u16 (*skeleton_max_hw_bones)() = nullptr;
    void (*skeleton_load_hw)(CSkeletonX& skel, Fvisual& V, void* verts) = nullptr;
    void (*skeleton_render)(CSkeletonX& skel, Fvisual& V, u32 vCount, u32 iOffset, u32 pCount) = nullptr;
    void (*wallmark_shader_assign)(GpuSlot& dst, const void* opaque_shader) = nullptr;
    bool (*wallmark_shader_equal)(const GpuSlot& slot, const void* opaque_shader) = nullptr;
    void (*kinematics_add_skeleton_wallmark)(CSkeletonWallmark* wm) = nullptr;
    void (*debug_draw_line)(const Fmatrix& xform, const Fvector& p0, const Fvector& p1, u32 color) = nullptr;
    void (*debug_draw_obb)(const Fmatrix& xform, const Fvector& half_size, u32 color) = nullptr;

    // Stage 1B: Particles
    void (*pedef_create_shader)(GpuSlot& gpu_def, LPCSTR shader, LPCSTR texture) = nullptr;
    void (*pedef_destroy_shader)(GpuSlot& gpu_def) = nullptr;
    void (*particle_bind_def_shader)(GpuSlot& gpu_visual, const GpuSlot& gpu_def) = nullptr;
    void (*particle_on_device_create)(GpuSlot& gpu_particle, GpuSlot& gpu_visual, const GpuSlot& gpu_def) = nullptr;
    void (*particle_on_device_destroy)(GpuSlot& gpu_particle, GpuSlot& gpu_visual) = nullptr;
    void (*particle_render)(PS::CParticleEffect& pe) = nullptr;
    IRenderVisual* (*create_particle_effect)(LPCSTR name) = nullptr;
};

void SetVisualBackendOps(const VisualBackendOps* ops) noexcept;
const VisualBackendOps& GetVisualBackendOps() noexcept;
} // namespace xray::render::common

#endif
