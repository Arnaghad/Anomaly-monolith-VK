#pragma once

#include "../xrRender_common/xrRender_backend_ops.h"

class iRender_Visual;
class FLOD;
class CSkeletonWallmark;
class CKinematics;

const xray::render::common::VisualBackendOps* r4_get_backend_ops() noexcept;

ref_shader& xrRender_visual_shader(iRender_Visual* V) noexcept;
void xrRender_visual_create_shader(iRender_Visual* V, LPCSTR shader, LPCSTR texture) noexcept;
ref_geom& xrRender_lod_geom(FLOD* L) noexcept;
ref_shader xrRender_wallmark_shader(const CSkeletonWallmark* wm) noexcept;

void xrRender_kinematics_add_wallmark(
    CKinematics* K,
    const Fmatrix* parent,
    const Fvector3& start,
    const Fvector3& dir,
    ref_shader sh,
    float size,
    float ttl = 0.f);

void xrRender_kinematics_render_wallmark(
    CKinematics* K,
    intrusive_ptr<CSkeletonWallmark> wm,
    FVF::LIT*& verts,
    u32 first_face,
    u32 faces);
