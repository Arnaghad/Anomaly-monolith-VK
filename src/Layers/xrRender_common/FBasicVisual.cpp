// iRender_Visual.cpp: implementation of the iRender_Visual class.
//
//////////////////////////////////////////////////////////////////////

#include "xrRender_common_pch.h"
#pragma hdrstop

#ifndef _EDITOR
#	include "../../xrEngine/IRender.h"
#endif // #ifndef _EDITOR

#include "FBasicVisual.h"
#include "../../xrEngine/Fmesh.h"

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

IRender_Mesh::~IRender_Mesh()
{
	gpu_mesh.reset();
}

iRender_Visual::iRender_Visual()
{
	Type = 0;
	vis.clear();
    dbg_id = 1;
    skinning = 1;
}

iRender_Visual::~iRender_Visual() {}

void iRender_Visual::Release()
{
}

//CStatTimer						tscreate;

void iRender_Visual::Load(const char* N, IReader* data, u32)
{
	dbg_name = N;
	dbg_id = 1;
	skinning = ::Render->m_skinning;
    hud = ::Render->hud_loading;

	// header
	VERIFY(data);
	ogf_header hdr;
	if (data->r_chunk_safe(OGF_HEADER, &hdr, sizeof(hdr)))
	{
		R_ASSERT2(hdr.format_version==xrOGF_FormatVersion, "Invalid visual version");
		Type = hdr.type;
		//if (hdr.shader_id)	shader	= ::Render->getShader	(hdr.shader_id);
		if (hdr.shader_id)
		{
			if (auto fn = xray::render::common::GetVisualBackendOps().visual_load_shader_id)
				fn(gpu_visual, hdr.shader_id);
		}
		vis.box.set(hdr.bb.min, hdr.bb.max);
		vis.sphere.set(hdr.bs.c, hdr.bs.r);
	}
	else
	{
		FATAL("Invalid visual");
	}

	// Shader
	if (data->find_chunk(OGF_TEXTURE))
	{
		string256 fnT, fnS;
		data->r_stringZ(fnT, sizeof(fnT));
		data->r_stringZ(fnS, sizeof(fnS));
		dbg_shader_def = fnS;
		dbg_texture_def = fnT;
		ResetShaderTexture();
	}

	hud_def = hud;

	// desc
#ifdef _EDITOR
    if (data->find_chunk(OGF_S_DESC)) 
	    desc.Load		(*data);
#endif
}

//--DSR-- HeatVision_start
void iRender_Visual::MarkAsHot(bool is_hot)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().visual_mark_hot)
		fn(gpu_visual, is_hot);
}
//--DSR-- HeatVision_end

//--DSR-- SilencerOverheat_start
void iRender_Visual::MarkAsGlowing(bool is_glowing)
{
	if (auto fn = xray::render::common::GetVisualBackendOps().visual_mark_glowing)
		fn(gpu_visual, is_glowing);
}
//--DSR-- SilencerOverheat_end

void iRender_Visual::SetShaderTexture(LPCSTR s_shader, LPCSTR s_texture)
{
	if (s_shader && strlen(s_shader))
	{
		char* shader = xr_strdup(s_shader);
		char* no_shadow = strstr(shader, "$no_shadows");

		if (no_shadow)
		{
			flags.set(IRenderVisualFlags::eNoShadow, TRUE);
			*no_shadow = 0;
		}
		else
			flags.set(IRenderVisualFlags::eNoShadow, FALSE);

		dbg_shader = shader;
		xr_delete(shader);
	}

	if (s_texture && strlen(s_texture))
	{
		dbg_texture = s_texture;
	}

	if (auto fn = xray::render::common::GetVisualBackendOps().visual_set_shader_texture)
		fn(gpu_visual, *dbg_shader, *dbg_texture, skinning, hud);

}

void iRender_Visual::ResetShaderTexture()
{
	if (!dbg_shader.equal(dbg_shader_def) || !dbg_texture.equal(dbg_texture_def))
		SetShaderTexture(*dbg_shader_def, *dbg_texture_def);
}

void iRender_Visual::SetHudShaders(bool hud_state)
{
	if (hud == hud_state)
		return;

	hud = hud_state;
	if (dbg_shader.size())
	{
		const int prev_skinning = ::Render->m_skinning;
		SetShaderTexture(nullptr, nullptr);
		::Render->m_skinning = prev_skinning;
	}
}

#define PCOPY(a)	a = pFrom->a

void iRender_Visual::Copy(iRender_Visual* pFrom)
{
	PCOPY(Type);
	if (auto fn = xray::render::common::GetVisualBackendOps().visual_copy)
		fn(gpu_visual, pFrom->gpu_visual);
	PCOPY(vis);
#ifdef _EDITOR
	PCOPY(desc);
#endif
	PCOPY(flags);
	PCOPY(dbg_id);
	PCOPY(dbg_name);
	PCOPY(dbg_shader);
	PCOPY(dbg_shader_def);
	PCOPY(dbg_texture);
	PCOPY(dbg_texture_def);
	PCOPY(skinning);
    PCOPY(hud);
	PCOPY(hud_def);
}
