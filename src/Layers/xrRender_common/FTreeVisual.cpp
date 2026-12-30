#include "xrRender_common_pch.h"
#pragma hdrstop

#include "../../xrEngine/Fmesh.h"
#include "FTreeVisual.h"

FTreeVisual::FTreeVisual(void)
{
}

FTreeVisual::~FTreeVisual(void)
{
}

void FTreeVisual::Release()
{
	iRender_Visual::Release();
}

void FTreeVisual::Load(const char* N, IReader* data, u32 dwFlags)
{
	iRender_Visual::Load(N, data, dwFlags);

	u32 vb_id = 0;
	u32 ib_id = 0;

	R_ASSERT(data->find_chunk(OGF_GCONTAINER));
	{
		vb_id = data->r_u32();
		vBase = data->r_u32();
		vCount = data->r_u32();

		ib_id = data->r_u32();
		iBase = data->r_u32();
		iCount = data->r_u32();
		dwPrimitives = iCount / 3;
	}

	R_ASSERT(data->find_chunk(OGF_TREEDEF2));
	{
		data->r(&xform, sizeof(xform));
		data->r(&c_scale, sizeof(c_scale));
		c_scale.rgb.mul(.5f);
		c_scale.hemi *= .5f;
		c_scale.sun *= .5f;
		data->r(&c_bias, sizeof(c_bias));
		c_bias.rgb.mul(.5f);
		c_bias.hemi *= .5f;
		c_bias.sun *= .5f;
	}

	if (auto fn = xray::render::common::GetVisualBackendOps().tree_load)
		fn(*this, vb_id, ib_id);
}

void FTreeVisual::Render(float LOD)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().tree_render)
		fn(*this, LOD);
}

#define PCOPY(a) a = pFrom->a

void FTreeVisual::Copy(iRender_Visual* pSrc)
{
	iRender_Visual::Copy(pSrc);

	FTreeVisual* pFrom = fast_dynamic_cast<FTreeVisual*>(pSrc);

	if (auto fn = xray::render::common::GetVisualBackendOps().mesh_copy)
		fn(gpu_mesh, pFrom->gpu_mesh);

	PCOPY(vBase);
	PCOPY(vCount);
	PCOPY(iBase);
	PCOPY(iCount);
	PCOPY(dwPrimitives);

	PCOPY(xform);
	PCOPY(c_scale);
	PCOPY(c_bias);
}

//-----------------------------------------------------------------------------------
// Stripified Tree
//-----------------------------------------------------------------------------------
FTreeVisual_ST::FTreeVisual_ST(void)
{
}

FTreeVisual_ST::~FTreeVisual_ST(void)
{
}

void FTreeVisual_ST::Release()
{
	inherited::Release();
}

void FTreeVisual_ST::Load(const char* N, IReader* data, u32 dwFlags)
{
	inherited::Load(N, data, dwFlags);
}

void FTreeVisual_ST::Render(float LOD)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().tree_st_render)
		fn(*this, LOD);
}

void FTreeVisual_ST::Copy(iRender_Visual* pSrc)
{
	inherited::Copy(pSrc);
}

//-----------------------------------------------------------------------------------
// Progressive Tree
//-----------------------------------------------------------------------------------
FTreeVisual_PM::FTreeVisual_PM(void)
{
	pSWI = 0;
	last_lod = 0;
}

FTreeVisual_PM::~FTreeVisual_PM(void)
{
}

void FTreeVisual_PM::Release()
{
	inherited::Release();
}

void FTreeVisual_PM::Load(const char* N, IReader* data, u32 dwFlags)
{
	inherited::Load(N, data, dwFlags);
	if (auto fn = xray::render::common::GetVisualBackendOps().tree_pm_get_swi)
	{
		R_ASSERT(data->find_chunk(OGF_SWICONTAINER));
		u32 ID = data->r_u32();
		pSWI = fn(ID);
	}
}

void FTreeVisual_PM::Render(float LOD)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().tree_pm_render)
		fn(*this, pSWI, last_lod, LOD);
}

void FTreeVisual_PM::Copy(iRender_Visual* pSrc)
{
	inherited::Copy(pSrc);
	FTreeVisual_PM* pFrom = fast_dynamic_cast<FTreeVisual_PM*>(pSrc);
	PCOPY(pSWI);
}
