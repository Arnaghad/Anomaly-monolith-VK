//---------------------------------------------------------------------------
#ifndef SkeletonCustomH
#define SkeletonCustomH

#include		"FHierrarhyVisual.h"
#include		"../../xrEngine/bone.h"
#include		"../../Include/xrRender/Kinematics.h"
#include "../../xrEngine/IRenderable.h"
#include <atomic>
#include <optional>

// refs
class CKinematics;
class CSkeletonX;
class CInifile;
class CBoneData;
struct SEnumVerticesCallback;

class IRenderable;

#pragma warning(push)
#pragma warning(disable:4275)
class CSkeletonWallmark : public intrusive_base // 4+4+4+12+4+16+16 = 60 + 4 = 64 + 4 = 68
{
#pragma warning(pop)
	CKinematics* m_Parent; // 4
	const Fmatrix* m_XForm; // 4
#ifndef XRAY_NATIVE_R5
	ref_shader m_Shader; // 4
#endif
	Fvector3 m_ContactPoint; // 12		model space
	float m_fTimeStart; // 4
	float m_fTimeEnd; // 4
public:
#ifdef DEBUG
	u32					used_in_render;	
#endif
	Fsphere m_LocalBounds; // 16		model space
	struct WMFace
	{
		Fvector3 vert [3];
		Fvector2 uv [3];
		u16 bone_id[3][4];
		float weight[3][3];
	};

	DEFINE_VECTOR(WMFace, WMFacesVec, WMFacesVecIt);
	WMFacesVec m_Faces; // 16 
public:
	Fsphere m_Bounds; // 16		world space
public:
#ifndef XRAY_NATIVE_R5
	CSkeletonWallmark(CKinematics* p, const Fmatrix* m, ref_shader s, const Fvector& cp, float ts, float te):
		m_Parent(p), m_XForm(m), m_Shader(s), m_fTimeStart(ts), m_ContactPoint(cp), m_fTimeEnd(te)
	{
#ifdef DEBUG
						used_in_render = u32(-1);
#endif
	}

#endif

	~CSkeletonWallmark()
#ifdef DEBUG
							;
#else
	{
	}
#endif

	IC CKinematics* Parent() { return m_Parent; }
	IC u32 VCount() { return m_Faces.size() * 3; }
#ifndef XRAY_NATIVE_R5
	IC bool Similar(ref_shader& sh, const Fvector& cp, float eps)
	{
		return (m_Shader == sh) && m_ContactPoint.similar(cp, eps);
	}

#endif

	IC float TimeStart() { return m_fTimeStart; }
	IC float TimeEnd() { return m_fTimeEnd; }
	IC const Fmatrix* XFORM() { return m_XForm; }
	IC const Fvector3& ContactPoint() { return m_ContactPoint; }
#ifndef XRAY_NATIVE_R5
	IC ref_shader Shader() { return m_Shader; }
#endif
};

DEFINE_VECTOR(intrusive_ptr<CSkeletonWallmark>, SkeletonWMVec, SkeletonWMVecIt);

// sanity check
#ifdef DEBUG
	struct dbg_marker{
		BOOL*			lock;
		dbg_marker		(BOOL* b)	{lock=b; VERIFY(*lock==FALSE); *lock=TRUE;}
		~dbg_marker		()			{*lock=FALSE;}
	};
#	define _DBG_SINGLE_USE_MARKER	dbg_marker	_dbg_marker(&dbg_single_use_marker)
#else
#	define _DBG_SINGLE_USE_MARKER
#endif

class CKinematics : public FHierrarhyVisual, public IKinematics
{
	typedef FHierrarhyVisual inherited;
	friend class CBoneData;
	friend class CSkeletonX;
public:
#ifdef DEBUG
	BOOL						dbg_single_use_marker;
#endif
	void Bone_Calculate(CBoneData* bd, Fmatrix* parent);
	void CLBone(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent, u8 mask_channel = (1 << 0));

	void BoneChain_Calculate(const CBoneData* bd, CBoneInstance& bi, u8 channel_mask, bool ignore_callbacks);
	void Bone_GetAnimPos(Fmatrix& pos, u16 id, u8 channel_mask, bool ignore_callbacks);


	virtual void BuildBoneMatrix(const CBoneData* bd, CBoneInstance& bi, const Fmatrix* parent,
	                             u8 mask_channel = (1 << 0));

	virtual void OnCalculateBones()
	{
	}

public:
	iRender_Visual* m_lod;

#ifdef OPTIMIZE_CALCULATE_BONES
	IC bool canBeOptimized()
	{
		return spatialParent && spatialParent->canOptimizeCalculateBones();
	}
#endif

protected:
	SkeletonWMVec wallmarks;
	u32 wm_frame;
	u32 CurrentFrame;
	Fmatrix	Matrix_Prev;
	Fmatrix Matrix_Temp;

	// Globals
	CInifile* pUserData;
	CBoneInstance* bone_instances; // bone instances
	vecBones* bones; // all bones	(shared)
	u16 iRoot; // Root bone index

	// Fast search
	accel* bone_map_N; // bones  associations	(shared)	- sorted by name
	accel* bone_map_P; // bones  associations	(shared)	- sorted by name-pointer

	BOOL Update_Visibility;
	std::atomic<u32> UCalc_Time{0};
	std::atomic<u32> UCalc_Serial{0};
	s32 UCalc_Visibox;
	bool UCalc_ThisFrame;

	xrCriticalSection UCalc_Mutex;
	xrCriticalSection UCalc_Mutex2;

	BoneVisMask128 visimask;
	BoneVisMask128 hidden_bones;

	CSkeletonX* LL_GetChild(u32 idx);

	// internal functions
	virtual CBoneData* CreateBoneData(u16 ID) { return xr_new<CBoneData>(ID); }
	virtual void IBoneInstances_Create();
	virtual void IBoneInstances_Destroy();
	void Visibility_Invalidate() { Update_Visibility = TRUE; };
	void Visibility_Update();

	//--DSR-- SilencerOverheat_start
	virtual IRenderVisual* GetVisualByBone(u16 bone_id);
	virtual IRenderVisual* GetVisualByBone(LPCSTR bone_name);
	//--DSR-- SilencerOverheat_end

	void LL_Validate();
public:
	UpdateCallback Update_Callback;
	void* Update_Callback_Param;
public:
	// wallmarks

#ifndef XRAY_NATIVE_R5
	void AddWallmark(const Fmatrix* parent, const Fvector3& start, const Fvector3& dir, ref_shader shader, float size, float ttl = 0.f);
#endif
	void CalculateWallmarks();

#ifndef XRAY_NATIVE_R5
	void RenderWallmark(intrusive_ptr<CSkeletonWallmark> wm, FVF::LIT* & verts, u32 first_face, u32 faces);
#endif
	void ClearWallmarks();
public:

	bool PickBone(const Fmatrix& parent_xform, IKinematics::pick_result& r, float dist, const Fvector& start,
	              const Fvector& dir, u16 bone_id);
	virtual void EnumBoneVertices(SEnumVerticesCallback& C, u16 bone_id);
public:
	CKinematics();
	virtual ~CKinematics();

	// Low level interface
	u16 _BCL LL_BoneID(LPCSTR B);
	u16 _BCL LL_BoneID(const shared_str& B);
	LPCSTR _BCL LL_BoneName_dbg(u16 ID);

	CInifile* _BCL LL_UserData() { return pUserData; }
	accel* LL_Bones() { return bone_map_N; }
	ICF CBoneInstance& _BCL LL_GetBoneInstance(u16 bone_id)
	{
		VERIFY(bone_id<LL_BoneCount());
		VERIFY(bone_instances);
		return bone_instances[bone_id];
	}

	ICF const CBoneInstance& _BCL LL_GetBoneInstance(u16 bone_id) const
	{
		VERIFY(bone_id<LL_BoneCount());
		VERIFY(bone_instances);
		return bone_instances[bone_id];
	}

	CBoneData& _BCL LL_GetData(u16 bone_id)
	{
		VERIFY(bone_id<LL_BoneCount());
		VERIFY(bones);
		CBoneData& bd = *((*bones)[bone_id]);
		return bd;
	}

	virtual const IBoneData&_BCL GetBoneData(u16 bone_id) const
	{
		VERIFY(bone_id<LL_BoneCount());
		VERIFY(bones);
		CBoneData& bd = *((*bones)[bone_id]);
		return bd;
	}

	CBoneData* _BCL LL_GetBoneData(u16 bone_id)
	{
		VERIFY(bone_id<LL_BoneCount());
		VERIFY(bones);
		u32 sz = sizeof(vecBones);
		u32 sz1 = sizeof(((*bones)[bone_id])->children);
		Msg("sz: %d", sz);
		Msg("sz1: %d", sz1);
		CBoneData* bd = ((*bones)[bone_id]);
		return bd;
	}

	u16 _BCL LL_BoneCount() const { return u16(bones->size()); }

	u16 LL_VisibleBoneCount()
	{
		return visimask.count_visible(LL_BoneCount());
	}

	ICF Fmatrix& _BCL LL_GetTransform(u16 bone_id) { return LL_GetBoneVisible(bone_id) ? LL_GetBoneInstance(bone_id).mTransform : LL_GetBoneInstance(bone_id).mTransformHidden; }
	ICF const Fmatrix& _BCL LL_GetTransform(u16 bone_id) const { return LL_GetBoneVisible(bone_id) ? LL_GetBoneInstance(bone_id).mTransform : LL_GetBoneInstance(bone_id).mTransformHidden; }
	ICF Fmatrix& LL_GetTransform_R(u16 bone_id) { return LL_GetBoneInstance(bone_id).mRenderTransform; }
	// rendering only
	Fobb& LL_GetBox(u16 bone_id)
	{
		VERIFY(bone_id<LL_BoneCount());
		return (*bones)[bone_id]->obb;
	}

	const Fbox& _BCL GetBox() const { return vis.box; }
	void LL_GetBindTransform(xr_vector<Fmatrix>& matrices);
	int LL_GetBoneGroups(xr_vector<xr_vector<u16>>& groups);

	u16 _BCL LL_GetBoneRoot() { return iRoot; }

	void LL_SetBoneRoot(u16 bone_id)
	{
		VERIFY(bone_id<LL_BoneCount());
		iRoot = bone_id;
	}

	BOOL _BCL LL_GetBoneVisible(u16 bone_id)
	{
		VERIFY(bone_id<LL_BoneCount());
		return visimask.is(bone_id) ? TRUE : FALSE;
	}

	const BOOL _BCL LL_GetBoneVisible(u16 bone_id) const
	{
		VERIFY(bone_id < LL_BoneCount());
		return visimask.is(bone_id) ? TRUE : FALSE;
	}

	void LL_SetBoneVisible(u16 bone_id, BOOL val, BOOL bRecursive);
	u64 _BCL LL_GetBonesVisible() { return visimask.low64(); }
	void LL_SetBonesVisible(u64 mask);
	BoneVisMask128 _BCL LL_GetBonesVisible128() override { return visimask; }
	void LL_SetBonesVisible128(BoneVisMask128 const& mask) override;

	// Main functionality
	virtual void CalculateBones(BOOL bForceExact = FALSE); // Recalculate skeleton
	void CalculateBones_Invalidate();
	bool NeedsCalculateBones() const override;
	bool CanCalculateBonesParallel() override;
	u32 LL_GetCalcSerial() const override { return UCalc_Serial.load(std::memory_order_acquire); }
	bool CopyBonesFrom(IKinematics* from);

	void Callback(UpdateCallback C, void* Param)
	{
		Update_Callback = C;
		Update_Callback_Param = Param;
	}

	//	Callback: data manipulation
	virtual void SetUpdateCallback(UpdateCallback pCallback) { Update_Callback = pCallback; }
	virtual void SetUpdateCallbackParam(void* pCallbackParam) { Update_Callback_Param = pCallbackParam; }

	virtual UpdateCallback GetUpdateCallback() { return Update_Callback; }
	virtual void* GetUpdateCallbackParam() { return Update_Callback_Param; }

	virtual bool NeedUCalc() { return UCalc_ThisFrame; }

	// debug
#ifdef DEBUG
	void							DebugRender			(Fmatrix& XFORM);
#endif
protected:
	virtual shared_str		_BCL	getDebugName()	{ return dbg_name; }
public:

	// General "Visual" stuff
	virtual void Copy(iRender_Visual* pFrom);
	virtual void Load(const char* N, IReader* data, u32 dwFlags);
	virtual void Spawn();
	virtual void Depart();
	virtual void Release();

	virtual IKinematicsAnimated* dcast_PKinematicsAnimated() { return 0; }
	virtual IRenderVisual* _BCL dcast_RenderVisual() { return this; }
	virtual IKinematics* _BCL dcast_PKinematics() { return this; }
	//	virtual	CKinematics*		dcast_PKinematics	()				{ return this;	}

	virtual u32 mem_usage(bool bInstance)
	{
		u32 sz = sizeof(*this);
		sz += bone_instances ? bone_instances->mem_usage() : 0;
		if (!bInstance)
		{
			//			sz					+= pUserData?pUserData->mem_usage():0;
			for (vecBonesIt b_it = bones->begin(); b_it != bones->end(); ++b_it)
				sz += sizeof(vecBones::value_type) + (*b_it)->mem_usage();
		}
		return sz;
	}

private:
	bool m_is_original_lod;
};

IC CKinematics* PCKinematics(iRender_Visual* V) { return V ? (CKinematics*)V->dcast_PKinematics() : 0; }

#ifndef XRAY_NATIVE_R5
IC ref_shader xrRender_wallmark_shader(const CSkeletonWallmark* wm) { return const_cast<CSkeletonWallmark*>(wm)->Shader(); }
IC void xrRender_kinematics_add_wallmark(CKinematics* K, const Fmatrix* parent, const Fvector3& start, const Fvector3& dir, ref_shader sh, float size, float ttl = 0.f)
{
	K->AddWallmark(parent, start, dir, sh, size, ttl);
}
IC void xrRender_kinematics_render_wallmark(CKinematics* K, intrusive_ptr<CSkeletonWallmark> wm, FVF::LIT*& verts, u32 first_face, u32 faces)
{
	K->RenderWallmark(wm, verts, first_face, faces);
}
#endif
//---------------------------------------------------------------------------
#endif
