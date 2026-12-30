#ifndef SkeletonXH
#define SkeletonXH
#pragma once

#include "SkeletonCustom.h"
#include "SkeletonXVertRender.h"
#include "cl_intersect.h"

class CKinematics;
class Fvisual;
struct SEnumVerticesCallback;

class CSkeletonX
{
public:
	enum { RM_SKINNING_SOFT, RM_SINGLE, RM_SKINNING_1B, RM_SKINNING_2B, RM_SKINNING_3B, RM_SKINNING_4B };

protected:
	CKinematics* Parent;
	ref_smem<vertBoned1W> Vertices1W;
	ref_smem<vertBoned2W> Vertices2W;
	ref_smem<vertBoned3W> Vertices3W;
	ref_smem<vertBoned4W> Vertices4W;
	ref_smem<u16> BonesUsed;

	u16 RenderMode;
	u16 ChildIDX;

	union
	{
		struct
		{
			u32 cache_DiscardID;
			u32 cache_vCount;
			u32 cache_vOffset;
		};

		u32 RMS_boneid;
		u32 RMS_bonecount;
	};

	void _Copy(CSkeletonX* V);
	void _Load(const char* N, IReader* data, u32& dwVertCount);
	virtual void _CollectBoneFaces(Fvisual* V, u32 iBase, u32 iCount) = 0;

	void _FillVerticesSoft1W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
	                         u16* indices, CBoneData::FacesVec& faces);
	void _FillVerticesSoft2W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
	                         u16* indices, CBoneData::FacesVec& faces);
	void _FillVerticesSoft3W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
	                         u16* indices, CBoneData::FacesVec& faces);
	void _FillVerticesSoft4W(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
	                         u16* indices, CBoneData::FacesVec& faces);

	virtual void _FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
	                           Fvisual* V, u16 bone_id, u32 iBase, u32 iCount) = 0;

	BOOL _PickBoneSoft1W(IKinematics::pick_result& r, float range, const Fvector& S, const Fvector& D, u16* indices,
	                     CBoneData::FacesVec& faces);
	BOOL _PickBoneSoft2W(IKinematics::pick_result& r, float range, const Fvector& S, const Fvector& D, u16* indices,
	                     CBoneData::FacesVec& faces);
	BOOL _PickBoneSoft3W(IKinematics::pick_result& r, float range, const Fvector& S, const Fvector& D, u16* indices,
	                     CBoneData::FacesVec& faces);
	BOOL _PickBoneSoft4W(IKinematics::pick_result& r, float range, const Fvector& S, const Fvector& D, u16* indices,
	                     CBoneData::FacesVec& faces);

	virtual BOOL _PickBone(IKinematics::pick_result& r, float range, const Fvector& S, const Fvector& D, Fvisual* V,
	                       u16 bone_id, u32 iBase, u32 iCount) = 0;

	void _DuplicateIndices(const char* N, IReader* data);
	ref_smem<u16> m_Indices;

public:
	CKinematics* GetParent() const noexcept { return Parent; }
	u16 GetRenderMode() const noexcept { return RenderMode; }
	u32 GetRMSBoneId() const noexcept { return RMS_boneid; }
	u32 GetRMSBoneCount() const noexcept { return RMS_bonecount; }
	ref_smem<vertBoned1W>& Vertices1WRef() noexcept { return Vertices1W; }
	ref_smem<vertBoned2W>& Vertices2WRef() noexcept { return Vertices2W; }
	ref_smem<vertBoned3W>& Vertices3WRef() noexcept { return Vertices3W; }
	ref_smem<vertBoned4W>& Vertices4WRef() noexcept { return Vertices4W; }
	u32& CacheDiscardID() noexcept { return cache_DiscardID; }
	u32& CacheVCount() noexcept { return cache_vCount; }
	u32& CacheVOffset() noexcept { return cache_vOffset; }

	BOOL has_visible_bones();

	BOOL has_bone_id(u16 bone_id)
	{
		for (u32 it = 0; it < BonesUsed.size(); it++)
			if (BonesUsed[it] == bone_id)
				return TRUE;
		return FALSE;
	}

	CSkeletonX()
	{
		Parent = 0;
		ChildIDX = u16(-1);
		cache_DiscardID = 0;
		cache_vCount = 0;
		cache_vOffset = 0;
		RenderMode = RM_SKINNING_SOFT;
	}

	virtual void SetParent(CKinematics* K) { Parent = K; }
	virtual void AfterLoad(CKinematics* parent, u16 child_idx) = 0;
	virtual void EnumBoneVertices(SEnumVerticesCallback& C, u16 bone_id) = 0;
	virtual BOOL PickBone(IKinematics::pick_result& r, float dist, const Fvector& start, const Fvector& dir,
	                      u16 bone_id) = 0;
	virtual void FillVertices(const Fmatrix& view, CSkeletonWallmark& wm, const Fvector& normal, float size,
	                          u16 bone_id) = 0;
};

template <typename T_vertex, typename T_buffer>
BOOL pick_bone(T_buffer vertices, CKinematics* Parent, IKinematics::pick_result& r, float dist, const Fvector& S,
               const Fvector& D, u16* indices, CBoneData::FacesVec& faces)
{
	for (CBoneData::FacesVecIt it = faces.begin(); it != faces.end(); it++)
	{
		u32 idx = (*it) * 3;
		for (u32 k = 0; k < 3; k++)
		{
			T_vertex& vert = vertices[indices[idx + k]];
			get_pos_bones(vert, r.tri[k], Parent);
		}
		float u, v;
		r.dist = flt_max;
		if (CDB::TestRayTri(S, D, r.tri, u, v, r.dist, true) && (r.dist < dist))
		{
			r.normal.mknormal(r.tri[0], r.tri[1], r.tri[2]);
			return TRUE;
		};
	}
	return FALSE;
}

#endif
