#include "xrRender_common_pch.h"
#include "../../xrEngine/Fmesh.h"
#include "FLOD.h"

void FLOD::Load(LPCSTR N, IReader* data, u32 dwFlags)
{
	inherited::Load(N, data, dwFlags);

	R_ASSERT(data->find_chunk(OGF_LODDEF2));
	for (int f = 0; f < 8; f++)
	{
		data->r(facets[f].v, sizeof(facets[f].v));
		_vertex* v = facets[f].v;

		Fvector nrm, T;
		nrm.set(0, 0, 0);
		T.mknormal(v[0].v, v[1].v, v[2].v);
		nrm.add(T);
		T.mknormal(v[1].v, v[2].v, v[3].v);
		nrm.add(T);
		T.mknormal(v[2].v, v[3].v, v[0].v);
		nrm.add(T);
		T.mknormal(v[3].v, v[0].v, v[1].v);
		nrm.add(T);
		nrm.div(4.f);
		facets[f].N.normalize(nrm);
		facets[f].N.invert();
	}

	if (auto fn = xray::render::common::GetVisualBackendOps().lod_load)
		fn(gpu_lod);

	Fvector3 S;
	vis.box.getradius(S);
	float r = vis.sphere.R;
	std::sort(&S.x, &S.x + 3);
	float a = S.y;
	float Sf = 4.f * (0.5f * (r * r * asin(a / r) + a * _sqrt(r * r - a * a)));
	float Ss = M_PI * r * r;
	lod_factor = Sf / Ss;
}

void FLOD::Copy(iRender_Visual* pFrom)
{
	inherited::Copy(pFrom);

	FLOD* F = (FLOD*)pFrom;
	if (auto fn = xray::render::common::GetVisualBackendOps().lod_copy)
		fn(gpu_lod, F->gpu_lod);
	lod_factor = F->lod_factor;
	CopyMemory(facets, F->facets, sizeof(facets));
}

void FLOD::Render(float)
{
}
