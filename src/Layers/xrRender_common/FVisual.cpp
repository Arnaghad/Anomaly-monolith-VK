#include "xrRender_common_pch.h"
#pragma hdrstop

#include "../../xrEngine/Fmesh.h"
#include "FVisual.h"

Fvisual::Fvisual() : iRender_Visual()
{
	m_fast = 0;
}

Fvisual::~Fvisual()
{
	xr_delete(m_fast);
}

void Fvisual::Release()
{
	iRender_Visual::Release();
}

void Fvisual::Load(const char* N, IReader* data, u32 dwFlags)
{
	iRender_Visual::Load(N, data, dwFlags);

	iBase = iCount = 0;
	if (!(dwFlags & VLOAD_NOVERTICES))
		vBase = vCount = 0;
	dwPrimitives = 0;

	if (data->find_chunk(OGF_GCONTAINER))
	{
		data->r_u32();
		vBase = data->r_u32();
		vCount = data->r_u32();
		data->r_u32();
		iBase = data->r_u32();
		iCount = data->r_u32();
		dwPrimitives = iCount / 3;
	}
	else
	{
		if (!(dwFlags & VLOAD_NOVERTICES))
		{
			if (data->find_chunk(OGF_VCONTAINER))
			{
				data->r_u32();
				vBase = data->r_u32();
				vCount = data->r_u32();
			}
			else
			{
				R_ASSERT(data->find_chunk(OGF_VERTICES));
				data->r_u32();
				vCount = data->r_u32();
			}
		}
		if (data->find_chunk(OGF_ICONTAINER))
		{
			data->r_u32();
			iBase = data->r_u32();
			iCount = data->r_u32();
		}
		else
		{
			R_ASSERT(data->find_chunk(OGF_INDICES));
			iCount = data->r_u32();
		}
		dwPrimitives = iCount / 3;
	}

	if (auto fn = xray::render::common::GetVisualBackendOps().fvisual_load)
		fn(*this, data, dwFlags);
}

void Fvisual::Render(float)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().fvisual_render)
		fn(*this);
}

#define PCOPY(a) a = pFrom->a

void Fvisual::Copy(iRender_Visual* pSrc)
{
	iRender_Visual::Copy(pSrc);

	Fvisual* pFrom = fast_dynamic_cast<Fvisual*>(pSrc);
	const auto& ops = xray::render::common::GetVisualBackendOps();

	if (ops.mesh_copy)
		ops.mesh_copy(gpu_mesh, pFrom->gpu_mesh);

	PCOPY(vBase);
	PCOPY(vCount);
	PCOPY(iBase);
	PCOPY(iCount);
	PCOPY(dwPrimitives);

	xr_delete(m_fast);
	if (pFrom->m_fast)
	{
		m_fast = xr_new<IRender_Mesh>();
		m_fast->vBase = pFrom->m_fast->vBase;
		m_fast->vCount = pFrom->m_fast->vCount;
		m_fast->iBase = pFrom->m_fast->iBase;
		m_fast->iCount = pFrom->m_fast->iCount;
		m_fast->dwPrimitives = pFrom->m_fast->dwPrimitives;
		if (ops.mesh_copy)
			ops.mesh_copy(m_fast->gpu_mesh, pFrom->m_fast->gpu_mesh);
	}
}
