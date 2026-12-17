// ModelPool.h: interface for the CModelPool class.
//////////////////////////////////////////////////////////////////////
#ifndef ModelPoolH
#define ModelPoolH
#pragma once

// refs
class iRender_Visual;

namespace PS
{
	struct SEmitter;
	class CPEDef;
	class CPGDef;
};

// defs
class ECORE_API CModelPool
{
private:
	friend class CRender;

	struct str_pred
	{
		IC bool operator()(const shared_str& x, const shared_str& y) const
		{
			return xr_strcmp(x, y) < 0;
		}
	};

	struct ModelDef
	{
		shared_str name;
		iRender_Visual* model;
		u32 refs;

		ModelDef()
		{
			refs = 0;
			model = 0;
		}
	};

	typedef xr_multimap<shared_str, iRender_Visual*, str_pred> POOL;
	typedef POOL::iterator POOL_IT;
	typedef xr_map<iRender_Visual*, shared_str> REGISTRY;
	typedef REGISTRY::iterator REGISTRY_IT;
private:
	xr_vector<ModelDef> Models; // Reference / Base
	xr_vector<iRender_Visual*> ModelsToDelete; // 
	REGISTRY Registry; // Just pairing of pointer / Name
	POOL Pool; // Unused / Inactive
	mutable xrCriticalSection m_pool_cs;
	BOOL bLogging;
	BOOL bForceDiscard;
	BOOL bAllowChildrenDuplicate;

	void Destroy();
public:
	CModelPool();
	virtual ~CModelPool();
	iRender_Visual* Instance_Create(u32 Type);
	iRender_Visual* Instance_Duplicate(iRender_Visual* V);
	iRender_Visual* Instance_Load(LPCSTR N, BOOL allow_register, bool assert = true);
	iRender_Visual* Instance_Load(LPCSTR N, IReader* data, BOOL allow_register);
	void Instance_Register(LPCSTR N, iRender_Visual* V);
	iRender_Visual* Instance_Find(LPCSTR N);

	iRender_Visual* CreatePE(PS::CPEDef* source);
	iRender_Visual* CreatePG(PS::CPGDef* source);
	iRender_Visual* Create(LPCSTR name, IReader* data = 0, bool assert = true);
	iRender_Visual* CreateChild(LPCSTR name, IReader* data);
	void Delete(iRender_Visual* & V, BOOL bDiscard = FALSE);
	void Discard(iRender_Visual* & V, BOOL b_complete);
	void DeleteInternal(iRender_Visual* & V, BOOL bDiscard = FALSE);
	void DeleteQueue();

	void Logging(BOOL bEnable) { bLogging = bEnable; }

	void Prefetch();
	void Prefetch_One(LPCSTR N, bool assert = true);
	bool Exists(LPCSTR N, bool no_prefetch = false);
	void ClearPool(BOOL b_complete);

	void dump();

	void memory_stats(u32& vb_mem_video, u32& vb_mem_system, u32& ib_mem_video, u32& ib_mem_system);
#ifdef _EDITOR
	void					OnDeviceDestroy		();
	void 					Render				(iRender_Visual* m_pVisual, const Fmatrix& mTransform, int priority, bool strictB2F, float m_fLOD);
	void 					RenderSingle		(iRender_Visual* m_pVisual, const Fmatrix& mTransform, float m_fLOD);
#endif
};
#endif //ModelPoolH
