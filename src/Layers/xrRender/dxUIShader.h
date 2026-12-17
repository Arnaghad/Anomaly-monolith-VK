#ifndef	dxUIShader_included
#define	dxUIShader_included
#pragma once

#include "../../Include/xrRender/UIShader.h"

extern xr_unordered_map<std::string, ref_shader> g_UIShadersCache;

class dxUIShader : public IUIShader
{
	friend class dxUIRender;
	friend class dxDebugRender;
	friend class dxWallMarkArray;
	friend class CRender;
public:
	virtual ~dxUIShader() { ; }
	virtual void Copy(IUIShader& _in);
    virtual void create(LPCSTR sh, LPCSTR tex = nullptr, bool no_cache = false);
	virtual bool inited() { return hShader; }
	LPCSTR texture_name() const noexcept override { return *m_texture_name; }
    //virtual void destroy();
private:
	ref_shader hShader;
	shared_str m_texture_name;
};

#endif	//	dxUIShader_included
