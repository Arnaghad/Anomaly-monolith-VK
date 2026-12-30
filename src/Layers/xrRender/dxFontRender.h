#ifndef dxFontRender_included
#define dxFontRender_included
#pragma once

#include "../../Include/xrRender/FontRender.h"
#include "../../xrEngine/FontAtlas.h"

class dxFontRender : public IFontRender
{
public:
	dxFontRender();
	virtual ~dxFontRender();

	virtual void Initialize(LPCSTR cShader, LPCSTR cTexture);
	virtual void OnRender(CGameFont& owner);

private:
	FontAtlas m_atlas;
	shared_str m_texture_name;
	ref_shader pShader;
	ref_geom pGeom;
};

#endif	//	FontRender_included
