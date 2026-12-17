#include "stdafx.h"

void CRenderTarget::accum_local_light(light* L, AccumulateLocalLight accumulate)
{
	RImplementation.stats.l_visible++;
	(this->*accumulate)(L, Device.mProject, 0);
	if (hud_light_layers & StencilHud)
		(this->*accumulate)(L, Device.mProjectHud, StencilHud);
	if (hud_light_layers & StencilCamAttached)
		(this->*accumulate)(L, Device.mProjectCamAttached, StencilCamAttached);

	RImplementation.rmNormal();
	RCache.set_xform_project(Device.mProject);
	if (hud_light_layers)
		set_gbuffer_projection(Device.mProject);
	RCache.set_Scissor(0);
	increment_light_marker();
	u_DBT_disable();
}

void CRenderTarget::mask_local_light(light* L, u32 element, u32 layer)
{
	// Each layer compares light volumes against depth written with the same projection.
	RCache.set_Element(s_accum_mask->E[element]);
	const u32 read_mask = 0x01 | StencilHudMask;
	RCache.set_CullMode(CULL_CW);
	RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, read_mask, StencilLightMask,
	                   D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE);
	draw_volume(L);

	RCache.set_CullMode(CULL_CCW);
	RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x01 | layer, read_mask, StencilLightMask,
	                   D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE);
	draw_volume(L);
}

void CRenderTarget::accum_point(light* L)
{
	accum_local_light(L, &CRenderTarget::accum_point);
}

void CRenderTarget::accum_point(light* L, const Fmatrix& projection, u32 layer)
{
	phase_accumulator();
	if (layer)
		RImplementation.rmNear();

	ref_shader shader = L->s_point;
	ref_shader* shader_msaa = L->s_point_msaa;
	if (!shader)
	{
		shader = s_accum_point;
		shader_msaa = s_accum_point_msaa;
	}

	// Common
	Fvector L_pos;
	float L_spec;
	//float		L_R					= L->range;
	float L_R = L->range * .95f;
	Fvector L_clr;
	L_clr.set(L->color.r, L->color.g, L->color.b);
	L_spec = u_diffuse2s(L_clr);
	Device.mView.transform_tiny(L_pos, L->position);

	// Xforms
	L->xform_calc();
	RCache.set_xform_world(L->m_xform);
	RCache.set_xform_view(Device.mView);
	RCache.set_xform_project(projection);
	enable_scissor(L);
	enable_dbt_bounds(L);

	mask_local_light(L, SE_MASK_POINT, layer);

	// nv-stencil recompression
	if (RImplementation.o.nvstencil) u_stencil_optimize();

	// *****************************	Minimize overdraw	*************************************
	// Select shader (front or back-faces), *** back, if intersect near plane
	RCache.set_ColorWriteEnable();
	RCache.set_CullMode(CULL_CW); // back
	/*
	if (bIntersect)	RCache.set_CullMode		(CULL_CW);		// back
	else			RCache.set_CullMode		(CULL_CCW);		// front
	*/

	// 2D texgens 
	Fmatrix m_Texgen;
	u_compute_texgen_screen(m_Texgen);
	Fmatrix m_Texgen_J;
	u_compute_texgen_jitter(m_Texgen_J);

	const auto draw_lit_volume = [&]()
	{
		set_gbuffer_projection(projection);
		draw_volume(L);
	};

	// Draw volume with projective texgen
	{
		// Select shader
		u32 _id = 0;
		if (L->flags.bShadow)
		{
			bool bFullSize = (L->X.S.size == u32(RImplementation.o.smapsize));
			if (L->X.S.transluent) _id = SE_L_TRANSLUENT;
			else if (bFullSize) _id = SE_L_FULLSIZE;
			else _id = SE_L_NORMAL;
		}
		else
		{
			_id = SE_L_UNSHADOWED;
			//m_Shadow				= m_Lmap;
		}
		RCache.set_Element(shader->E[_id]);

		// Constants
		RCache.set_c("Ldynamic_pos", L_pos.x, L_pos.y, L_pos.z, 1 / (L_R * L_R));
		RCache.set_c("Ldynamic_color", L_clr.x, L_clr.y, L_clr.z, L_spec);
		RCache.set_c("m_texgen", m_Texgen);

		if (!Device.m_SecondViewport.IsSVPFrame())
			RCache.set_c("sss_id", L->sss_id);
		else
			RCache.set_c("sss_id", -1);

		// Fetch4 : enable
		//		if (RImplementation.o.HW_smap_FETCH4)	{
		//. we hacked the shader to force smap on S0
		//#			define FOURCC_GET4  MAKEFOURCC('G','E','T','4') 
		//			HW.pDevice->SetSamplerState	( 0, D3DSAMP_MIPMAPLODBIAS, FOURCC_GET4 );
		//		}

		RCache.set_CullMode(CULL_CW); // back
		// Render if (light_id <= stencil && z-pass)
		if (! RImplementation.o.dx10_msaa)
		{
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, 0xff, 0x00);
			draw_lit_volume();
		}
		else // checked Holger
		{
			// per pixel
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, 0xff, 0x00);
			draw_lit_volume();

			// per sample
			if (RImplementation.o.dx10_msaa_opt)
			{
				RCache.set_Element(shader_msaa[0]->E[_id]);
				RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer | 0x80, 0xff, 0x00);
				RCache.set_CullMode(D3DCULL_CW);
				draw_lit_volume();
			}
			else // checked Holger
			{
				for (u32 i = 0; i < RImplementation.o.dx10_msaa_samples; ++i)
				{
					RCache.set_Element(shader_msaa[i]->E[_id]);
					StateManager.SetSampleMask(u32(1) << i);
					RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer | 0x80, 0xff, 0x00);
					RCache.set_CullMode(D3DCULL_CW);
					draw_lit_volume();
				}
				StateManager.SetSampleMask(0xffffffff);
			}
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, 0xff, 0x00);
		}

		// Fetch4 : disable
		//		if (RImplementation.o.HW_smap_FETCH4)	{
		//. we hacked the shader to force smap on S0
		//#			define FOURCC_GET1  MAKEFOURCC('G','E','T','1') 
		//			HW.pDevice->SetSamplerState	( 0, D3DSAMP_MIPMAPLODBIAS, FOURCC_GET1 );
		//		}
	}

	// blend-copy
	if (!RImplementation.o.fp16_blend)
	{
		if (! RImplementation.o.dx10_msaa)
			u_setrt(rt_Accumulator,NULL,NULL, HW.pBaseZB);
		else
			u_setrt(rt_Accumulator,NULL,NULL, rt_MSAADepth->pZRT);
		RCache.set_Element(s_accum_mask->E[SE_MASK_ACCUM_VOL]);
		RCache.set_CullMode(CULL_CW);
		RCache.set_c("m_texgen", m_Texgen);
		if (! RImplementation.o.dx10_msaa)
		{
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, 0xff, 0x00);
			draw_volume(L);
		}
		else // checked Holger
		{
			// per pixel
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, 0xff, 0x00);
			draw_volume(L);
			if (RImplementation.o.dx10_msaa_opt)
			{
				// per sample
				RCache.set_Element(s_accum_mask_msaa[0]->E[SE_MASK_ACCUM_VOL]);
				RCache.set_CullMode(D3DCULL_CW);
				RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer | 0x80, 0xff, 0x00);
				draw_volume(L);
			}
			else // checked Holger	
			{
				for (u32 i = 0; i < RImplementation.o.dx10_msaa_samples; ++i)
				{
					RCache.set_Element(s_accum_mask_msaa[i]->E[SE_MASK_ACCUM_VOL]);
					RCache.set_CullMode(D3DCULL_CW);
					StateManager.SetSampleMask(u32(1) << i);
					RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer | 0x80, 0xff, 0x00);
					draw_volume(L);
				}
				StateManager.SetSampleMask(0xffffffff);
			}
			RCache.set_Stencil(TRUE, D3DCMP_EQUAL, dwLightMarkerID | layer, 0xff, 0x00);
		}
	}

}
