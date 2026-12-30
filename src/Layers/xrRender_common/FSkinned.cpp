#include "xrRender_common_pch.h"
#pragma hdrstop

#include "../../xrEngine/Fmesh.h"
#include "FSkinned.h"
#include "SkeletonX.h"
#include "cl_intersect.h"
#include "../../xrEngine/EnnumerateVertices.h"

void CSkeletonX_PM::Copy(iRender_Visual* V)
{
	inherited1::Copy(V);
	CSkeletonX_PM* X = (CSkeletonX_PM*)(V);
	_Copy((CSkeletonX*)X);
}

void CSkeletonX_ST::Copy(iRender_Visual* P)
{
	inherited1::Copy(P);
	CSkeletonX_ST* X = (CSkeletonX_ST*)P;
	_Copy((CSkeletonX*)X);
}

void CSkeletonX_PM::Render(float LOD)
{
	auto fn = xray::render::common::GetVisualBackendOps().skeleton_render;
	if (!fn)
		return;
	int lod_id = inherited1::last_lod;
	if (LOD >= 0.f)
	{
		clamp(LOD, 0.f, 1.f);
		lod_id = iFloor((1.f - LOD) * float(nSWI.count - 1) + 0.5f);
		inherited1::last_lod = lod_id;
	}
	VERIFY(lod_id >= 0 && lod_id < int(nSWI.count));
	FSlideWindow& SW = nSWI.sw[lod_id];
	fn(*this, *this, SW.num_verts, SW.offset, SW.num_tris);
}

void CSkeletonX_ST::Render(float)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().skeleton_render)
		fn(*this, *this, vCount, 0, dwPrimitives);
}

void CSkeletonX_PM::Release()
{
	inherited1::Release();
}

void CSkeletonX_ST::Release()
{
	inherited1::Release();
}

void CSkeletonX_PM::Load(const char* N, IReader* data, u32 dwFlags)
{
	_Load(N, data, vCount);
	void* _verts_ = data->pointer();
	inherited1::Load(N, data, dwFlags | VLOAD_NOVERTICES);
	::Render->shader_option_skinning(-1);
	_DuplicateIndices(N, data);
	vBase = 0;
	if (auto fn = xray::render::common::GetVisualBackendOps().skeleton_load_hw)
		fn(*this, *this, _verts_);
}

void CSkeletonX_ST::Load(const char* N, IReader* data, u32 dwFlags)
{
	_Load(N, data, vCount);
	void* _verts_ = data->pointer();
	inherited1::Load(N, data, dwFlags | VLOAD_NOVERTICES);
	::Render->shader_option_skinning(-1);
	_DuplicateIndices(N, data);
	vBase = 0;
	if (auto fn = xray::render::common::GetVisualBackendOps().skeleton_load_hw)
		fn(*this, *this, _verts_);
}

#ifdef DEBUG
template <typename vertex_type>
static void verify_vertex(const vertex_type& v, const Fvisual* V, const CKinematics* Parent, u32 iBase, u32 iCount,
                          const u16* indices, u32 vertex_idx, u32 idx)
{
	VERIFY(Parent);
	for (u8 i = 0; i < vertex_type::bones_count; ++i)
	{
		if (v.get_bone_id(i) >= Parent->LL_BoneCount())
		{
			Msg("v.get_bone_id(i): %d, Parent->LL_BoneCount() %d ", v.get_bone_id(i), Parent->LL_BoneCount());
			Msg("&v: %p, &V: %p, indices: %p", &v, V, indices);
			Msg(" iBase: %d, iCount: %d, V->iBase %d, V->iCount %d, V->vBase: %d, V->vCount %d, vertex_idx: %d, idx: %d",
			    iBase, iCount, V->iBase, V->iCount, V->vBase, V->vCount, vertex_idx, idx);
			Msg("Parent->dbg_name: %s ", Parent->dbg_name.c_str());
			FlushLog();
			FATAL("v.get_bone_id(i) >= Parent->LL_BoneCount()");
		}
	}
}
#endif

void CSkeletonX_ext::_CollectBoneFaces(Fvisual* V, u32 iBase, u32 iCount)
{
	u16* indices = *m_Indices;
	indices += iBase;

	if (*Vertices1W)
	{
		vertBoned1W* vertices = *Vertices1W;
		for (u32 idx = 0; idx < iCount; idx++)
		{
			vertBoned1W& v = vertices[V->vBase + indices[idx]];
#ifdef DEBUG
			verify_vertex(v, V, Parent, iBase, iCount, indices, V->vBase + indices[idx], idx);
#endif
			CBoneData& BD = Parent->LL_GetData((u16)v.matrix);
			BD.AppendFace(ChildIDX, (u16)(idx / 3));
		}
	}
	else if (*Vertices2W)
	{
		vertBoned2W* vertices = *Vertices2W;
		for (u32 idx = 0; idx < iCount; ++idx)
		{
			vertBoned2W& v = vertices[V->vBase + indices[idx]];
#ifdef DEBUG
			verify_vertex(v, V, Parent, iBase, iCount, indices, V->vBase + indices[idx], idx);
#endif
			CBoneData& BD0 = Parent->LL_GetData((u16)v.matrix0);
			BD0.AppendFace(ChildIDX, (u16)(idx / 3));
			CBoneData& BD1 = Parent->LL_GetData((u16)v.matrix1);
			BD1.AppendFace(ChildIDX, (u16)(idx / 3));
		}
	}
	else if (*Vertices3W)
	{
		vertBoned3W* vertices = *Vertices3W;
		for (u32 idx = 0; idx < iCount; ++idx)
		{
			vertBoned3W& v = vertices[V->vBase + indices[idx]];
#ifdef DEBUG
			verify_vertex(v, V, Parent, iBase, iCount, indices, V->vBase + indices[idx], idx);
#endif
			CBoneData& BD0 = Parent->LL_GetData((u16)v.m[0]);
			BD0.AppendFace(ChildIDX, (u16)(idx / 3));
			CBoneData& BD1 = Parent->LL_GetData((u16)v.m[1]);
			BD1.AppendFace(ChildIDX, (u16)(idx / 3));
			CBoneData& BD2 = Parent->LL_GetData((u16)v.m[2]);
			BD2.AppendFace(ChildIDX, (u16)(idx / 3));
		}
	}
	else if (*Vertices4W)
	{
		vertBoned4W* vertices = *Vertices4W;
		for (u32 idx = 0; idx < iCount; ++idx)
		{
			vertBoned4W& v = vertices[V->vBase + indices[idx]];
#ifdef DEBUG
			verify_vertex(v, V, Parent, iBase, iCount, indices, V->vBase + indices[idx], idx);
#endif
			CBoneData& BD0 = Parent->LL_GetData((u16)v.m[0]);
			BD0.AppendFace(ChildIDX, (u16)(idx / 3));
			CBoneData& BD1 = Parent->LL_GetData((u16)v.m[1]);
			BD1.AppendFace(ChildIDX, (u16)(idx / 3));
			CBoneData& BD2 = Parent->LL_GetData((u16)v.m[2]);
			BD2.AppendFace(ChildIDX, (u16)(idx / 3));
			CBoneData& BD3 = Parent->LL_GetData((u16)v.m[3]);
			BD3.AppendFace(ChildIDX, (u16)(idx / 3));
		}
	}
	else
	{
		R_ASSERT2(0, "not implemented yet");
	}
}

void CSkeletonX_ST::AfterLoad(CKinematics* parent, u16 child_idx)
{
	inherited2::AfterLoad(parent, child_idx);
	inherited2::_CollectBoneFaces(this, iBase, iCount);
}

void CSkeletonX_PM::AfterLoad(CKinematics* parent, u16 child_idx)
{
	inherited2::AfterLoad(parent, child_idx);
	FSlideWindow& SW = nSWI.sw[0];
	inherited2::_CollectBoneFaces(this, iBase + SW.offset, SW.num_tris * 3);
}

BOOL CSkeletonX_ext::_PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                               Fvisual*, u16 bone_id, u32 iBase, u32)
{
	VERIFY(Parent && (ChildIDX != u16(-1)));
	CBoneData& BD = Parent->LL_GetData(bone_id);
	CBoneData::FacesVec* faces = &BD.child_faces[ChildIDX];
	u16* indices = *m_Indices;

	if (*Vertices1W)
		return _PickBoneSoft1W(r, dist, start, dir, indices + iBase, *faces);
	if (*Vertices2W)
		return _PickBoneSoft2W(r, dist, start, dir, indices + iBase, *faces);
	if (*Vertices3W)
		return _PickBoneSoft3W(r, dist, start, dir, indices + iBase, *faces);

	VERIFY(!!(*Vertices4W));
	return _PickBoneSoft4W(r, dist, start, dir, indices + iBase, *faces);
}

BOOL CSkeletonX_ST::PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                             u16 bone_id)
{
	return inherited2::_PickBone(r, dist, start, dir, this, bone_id, iBase, iCount);
}

BOOL CSkeletonX_PM::PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
                             u16 bone_id)
{
	FSlideWindow& SW = nSWI.sw[0];
	return inherited2::_PickBone(r, dist, start, dir, this, bone_id, iBase + SW.offset, SW.num_tris * 3);
}

void CSkeletonX_ST::EnumBoneVertices(SEnumVerticesCallback& C, u16 bone_id)
{
	inherited2::_EnumBoneVertices(C, this, bone_id, iBase, iCount);
}

void CSkeletonX_PM::EnumBoneVertices(SEnumVerticesCallback& C, u16 bone_id)
{
	FSlideWindow& SW = nSWI.sw[0];
	inherited2::_EnumBoneVertices(C, this, bone_id, iBase + SW.offset, SW.num_tris * 3);
}

void CSkeletonX_ext::_FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                   Fvisual*, u16 bone_id, u32 iBase, u32)
{
	VERIFY(Parent && (ChildIDX != u16(-1)));
	CBoneData& BD = Parent->LL_GetData(bone_id);
	CBoneData::FacesVec* faces = &BD.child_faces[ChildIDX];
	u16* indices = *m_Indices;

	if (*Vertices1W) _FillVerticesSoft1W(view, wm, normal, size, indices + iBase, *faces);
	else if (*Vertices2W) _FillVerticesSoft2W(view, wm, normal, size, indices + iBase, *faces);
	else if (*Vertices3W) _FillVerticesSoft3W(view, wm, normal, size, indices + iBase, *faces);
	else
	{
		VERIFY(!!(*Vertices4W));
		_FillVerticesSoft4W(view, wm, normal, size, indices + iBase, *faces);
	}
}

void CSkeletonX_ST::FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                 u16 bone_id)
{
	inherited2::_FillVertices(view, wm, normal, size, this, bone_id, iBase, iCount);
}

void CSkeletonX_PM::FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
                                 u16 bone_id)
{
	FSlideWindow& SW = nSWI.sw[0];
	inherited2::_FillVertices(view, wm, normal, size, this, bone_id, iBase + SW.offset, SW.num_tris * 3);
}

template <typename vertex_buffer_type>
IC void TEnumBoneVertices(vertex_buffer_type vertices, u16* indices, CBoneData::FacesVec& faces,
                          SEnumVerticesCallback& C)
{
	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); it++)
	{
		u32 idx = (*it) * 3;
		for (u32 k = 0; k < 3; k++)
		{
			Fvector P;
			vertices[indices[idx + k]].get_pos(P);
			C(P);
		}
	}
}

void CSkeletonX_ext::_EnumBoneVertices(SEnumVerticesCallback& C, Fvisual*, u16 bone_id, u32 iBase, u32) const
{
	VERIFY(Parent && (ChildIDX != u16(-1)));
	CBoneData& BD = Parent->LL_GetData(bone_id);
	CBoneData::FacesVec* faces = &BD.child_faces[ChildIDX];
	VERIFY(*m_Indices);
	u16* indices = *m_Indices;

	if (*Vertices1W)
		TEnumBoneVertices(Vertices1W, indices + iBase, *faces, C);
	else if (*Vertices2W)
		TEnumBoneVertices(Vertices2W, indices + iBase, *faces, C);
	else if (*Vertices3W)
		TEnumBoneVertices(Vertices3W, indices + iBase, *faces, C);
	else
	{
		VERIFY(!!(*Vertices4W));
		TEnumBoneVertices(Vertices4W, indices + iBase, *faces, C);
	}
}
