#include "StdAfx.h"
#pragma hdrstop

#include "xrCDB.h"
#include "Frustum.h"
#ifdef XRAY_COLLISION_USE_BULLET_BVH
#include "../xrPhysics/bullet/bullet_cdb_bvh.h"
#endif

using namespace CDB;
using namespace Opcode;

template <bool bClass3, bool bFirst>
class frustum_collider
{
public:
	COLLIDER* dest;
	TRI* tris;
	Fvector* verts;

	const CFrustum* F;

	IC void _init(COLLIDER* CL, Fvector* V, TRI* T, const CFrustum* _F)
	{
		dest = CL;
		tris = T;
		verts = V;
		F = _F;
	}

	IC EFC_Visible _box(Fvector& C, Fvector& E, u32& mask)
	{
		Fvector mM[2];
		mM[0].sub(C, E);
		mM[1].add(C, E);
		return F->testAABB(&mM[0].x, mask);
	}

	void _prim(DWORD prim)
	{
		if (bClass3)
		{
			sPoly src, dst;
			src.resize(3);
			src[0] = verts[tris[prim].verts[0]];
			src[1] = verts[tris[prim].verts[1]];
			src[2] = verts[tris[prim].verts[2]];
			if (F->ClipPoly(src, dst))
			{
				RESULT& R = dest->r_add();
				R.id = prim;
				R.verts[0] = verts[tris[prim].verts[0]];
				R.verts[1] = verts[tris[prim].verts[1]];
				R.verts[2] = verts[tris[prim].verts[2]];
				R.dummy = tris[prim].dummy;
			}
		}
		else
		{
			RESULT& R = dest->r_add();
			R.id = prim;
			R.verts[0] = verts[tris[prim].verts[0]];
			R.verts[1] = verts[tris[prim].verts[1]];
			R.verts[2] = verts[tris[prim].verts[2]];
			R.dummy = tris[prim].dummy;
		}
	}

	void _stab(const AABBNoLeafNode* node, u32 mask)
	{
		// Actual frustum/aabb test
		EFC_Visible result = _box((Fvector&)node->mAABB.mCenter, (Fvector&)node->mAABB.mExtents, mask);
		if (fcvNone == result) return;

		// 1st chield
		if (node->HasLeaf()) _prim(node->GetPrimitive());
		else _stab(node->GetPos(), mask);

		// Early exit for "only first"
		if (bFirst && dest->r_count()) return;

		// 2nd chield
		if (node->HasLeaf2()) _prim(node->GetPrimitive2());
		else _stab(node->GetNeg(), mask);
	}
};

void COLLIDER::frustum_query(const MODEL* m_def, const CFrustum& F)
{
	m_def->syncronize();
	r_clear();

#ifdef XRAY_COLLISION_USE_BULLET_BVH
	if (!m_def->bullet_bvh) return;
	uint32_t opts = 0;
	if (frustum_mode & OPT_ONLYFIRST) opts |= xray::physics::bullet::kCdbOptOnlyFirst;
	if (frustum_mode & OPT_FULL_TEST) opts |= xray::physics::bullet::kCdbOptFullTest;

	xray::physics::bullet::CdbPlane planes[FRUSTUM_MAXPLANES];
	const int p_count = (F.p_count < FRUSTUM_MAXPLANES) ? F.p_count : FRUSTUM_MAXPLANES;
	for (int i = 0; i < p_count; ++i)
	{
		planes[i].nx = F.planes[i].n.x;
		planes[i].ny = F.planes[i].n.y;
		planes[i].nz = F.planes[i].n.z;
		planes[i].d  = F.planes[i].d;
	}

	std::vector<xray::physics::bullet::CdbHitResult> hits;
	m_def->bullet_bvh->frustum_query(planes, static_cast<uint32_t>(p_count), opts, hits);
	for (const auto& h : hits)
	{
		RESULT& R = r_add();
		R.id = h.id;
		R.verts[0].set(h.verts[0].x, h.verts[0].y, h.verts[0].z);
		R.verts[1].set(h.verts[1].x, h.verts[1].y, h.verts[1].z);
		R.verts[2].set(h.verts[2].x, h.verts[2].y, h.verts[2].z);
		R.dummy = h.dummy;
	}
	return;
#endif

	// Get nodes
	const AABBNoLeafTree* T = (const AABBNoLeafTree*)m_def->tree->GetTree();
	const AABBNoLeafNode* N = T->GetNodes();
	const DWORD mask = F.getMask();

	// Binary dispatcher
	if (frustum_mode & OPT_FULL_TEST)
	{
		if (frustum_mode & OPT_ONLYFIRST)
		{
			frustum_collider<true, true> BC;
			BC._init(this, m_def->verts, m_def->tris, &F);
			BC._stab(N, mask);
		}
		else
		{
			frustum_collider<true, false> BC;
			BC._init(this, m_def->verts, m_def->tris, &F);
			BC._stab(N, mask);
		}
	}
	else
	{
		if (frustum_mode & OPT_ONLYFIRST)
		{
			frustum_collider<false, true> BC;
			BC._init(this, m_def->verts, m_def->tris, &F);
			BC._stab(N, mask);
		}
		else
		{
			frustum_collider<false, false> BC;
			BC._init(this, m_def->verts, m_def->tris, &F);
			BC._stab(N, mask);
		}
	}
}
