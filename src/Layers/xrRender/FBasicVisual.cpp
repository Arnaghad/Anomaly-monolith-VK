// iRender_Visual.cpp: implementation of the iRender_Visual class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#pragma hdrstop

#ifndef _EDITOR
#	include "../../xrEngine/IRender.h"
#endif // #ifndef _EDITOR

#include "FBasicVisual.h"
#include "../../xrEngine/Fmesh.h"
#ifndef XRAY_NATIVE_R5
#include "dxRenderDeviceRender.h"

#endif

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

IRender_Mesh::~IRender_Mesh()
{
#ifndef XRAY_NATIVE_R5
	_RELEASE(p_rm_Vertices);
	_RELEASE(p_rm_Indices);
#endif
}

iRender_Visual::iRender_Visual()
{
	Type = 0;
#ifndef XRAY_NATIVE_R5
	shader = 0;
#endif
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
#ifndef XRAY_NATIVE_R5
		if (hdr.shader_id && HW.pDevice) shader = ::RImplementation.getShader(hdr.shader_id);
#endif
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

#ifndef XRAY_NATIVE_R5
//--DSR-- HeatVision_start
CTexture* iRender_Visual::GetTexture()
{
	Shader* pSh = shader._get();
	if (pSh == 0) 
		return 0;

	ShaderElement* pShE = pSh->E[0]._get();
	if (pShE == 0 || pShE->passes.empty()) 
		return 0;

	SPass* pPass = pShE->passes[0]._get();
	if (pPass == 0)
		return 0;

	STextureList* pTexList = pPass->T._get();
	if (pTexList == 0 || pTexList->empty()) 
		return 0;

	return pTexList->at(0).second._get();
}

void iRender_Visual::MarkAsHot(bool is_hot) 
{
	auto texture = GetTexture();
	if (texture)
		texture->m_is_hot = is_hot;
}
//--DSR-- HeatVision_end

//--DSR-- SilencerOverheat_start
void iRender_Visual::MarkAsGlowing(bool is_glowing)
{
	auto texture = GetTexture();
	if (texture)
		texture->m_is_glowing = is_glowing;
}
//--DSR-- SilencerOverheat_end

#endif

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

#ifndef XRAY_NATIVE_R5
	::Render->m_skinning = skinning;
    bool prev_hud = ::Render->hud_loading;
    ::Render->hud_loading = hud;
    if (HW.pDevice)
    {
        if (shader) DEV->PinShader(shader);
        shader.create(*dbg_shader, *dbg_texture);
    }
    ::Render->hud_loading = prev_hud;
#endif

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
#ifndef XRAY_NATIVE_R5
	if (dbg_shader.size())
	{
		const int prev_skinning = ::Render->m_skinning;
		SetShaderTexture(nullptr, nullptr);
		::Render->m_skinning = prev_skinning;
	}
#endif
}

#define PCOPY(a)	a = pFrom->a

void iRender_Visual::Copy(iRender_Visual* pFrom)
{
	PCOPY(Type);
#ifndef XRAY_NATIVE_R5
	PCOPY(shader);
#endif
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
