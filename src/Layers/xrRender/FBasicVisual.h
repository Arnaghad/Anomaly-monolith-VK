#ifndef FBasicVisualH
#define FBasicVisualH
#pragma once

#include "../../xrEngine/vis_common.h"

#include "../../Include/xrRender/RenderVisual.h"

#define VLOAD_NOVERTICES		(1<<0)

// The class itself
class CKinematicsAnimated;
class CKinematics;
class IParticleCustom;

struct IRender_Mesh
{
	// format
#ifndef XRAY_NATIVE_R5
	ref_geom rm_geom;
#endif

	// verts
#ifndef XRAY_NATIVE_R5
	ID3DVertexBuffer* p_rm_Vertices;
#endif
	u32 vBase;
	u32 vCount;

	// indices
#ifndef XRAY_NATIVE_R5
	ID3DIndexBuffer* p_rm_Indices;
#endif
	u32 iBase;
	u32 iCount;
	u32 dwPrimitives;

	IRender_Mesh()
	{
#ifndef XRAY_NATIVE_R5
		p_rm_Vertices = 0;
		p_rm_Indices = 0;
#endif
	}

	virtual ~IRender_Mesh();
private:
	IRender_Mesh(const IRender_Mesh& other);
	void operator=(const IRender_Mesh& other);
};

// The class itself
class ECORE_API iRender_Visual : public IRenderVisual
{
public:
#ifdef _EDITOR
    ogf_desc					desc		;
#endif
	u32							dbg_id		;
	shared_str					dbg_name	;
	shared_str					dbg_shader	;
	shared_str					dbg_texture	;
	shared_str					dbg_shader_def	;
	shared_str					dbg_texture_def	;
	virtual void				setID(u32 id) { dbg_id = id; }
	virtual u32 _BCL			getID() { return dbg_id; }
	virtual shared_str	_BCL	getDebugName() { return dbg_name; }
	virtual LPCSTR _BCL			getDebugShader() { return *dbg_shader; }
	virtual LPCSTR _BCL			getDebugTexture() { return *dbg_texture; }
	virtual LPCSTR _BCL			getDebugShaderDef() { return *dbg_shader_def; }
	virtual LPCSTR _BCL			getDebugTextureDef() { return *dbg_texture_def; }
public:
	// Common data for rendering
	u32 Type; // visual's type
	vis_data vis; // visibility-data
#ifndef XRAY_NATIVE_R5
	ref_shader shader; // pipe state, shared
#endif
	s32 skinning;
    bool hud;
    bool hud_def = false;

	virtual void Render(float LOD)
	{
	}; // LOD - Level Of Detail  [0..1], Ignored
	virtual void Load(const char* N, IReader* data, u32 dwFlags);
	virtual void Release(); // Shared memory release
	virtual void Copy(iRender_Visual* from);

	virtual void Spawn()
	{
	};

	virtual void Depart()
	{
	};

	//	virtual	CKinematics*		dcast_PKinematics			()				{ return 0;	}
	//	virtual	CKinematicsAnimated*dcast_PKinematicsAnimated	()				{ return 0;	}
	//	virtual IParticleCustom*	dcast_ParticleCustom		()				{ return 0;	}

	virtual void SetShaderTexture(LPCSTR shader, LPCSTR texture);
	virtual void ResetShaderTexture();
	virtual void SetHudShaders(bool hud);

	virtual vis_data& _BCL getVisData() { return vis; }
	virtual u32 getType() { return Type; }
	
#ifndef XRAY_NATIVE_R5
	CTexture* GetTexture();							//--DSR--
	virtual void MarkAsHot(bool is_hot);			//--DSR-- HeatVision
	virtual void MarkAsGlowing(bool is_glowing);	//--DSR-- SilencerOverheat
#endif

	iRender_Visual();
	virtual ~iRender_Visual();
};

#ifndef XRAY_NATIVE_R5
IC ref_shader& xrRender_visual_shader(iRender_Visual* V) { return V->shader; }
IC void xrRender_visual_create_shader(iRender_Visual* V, LPCSTR shader, LPCSTR texture) { V->shader.create(shader, texture); }
#endif

#endif // !FBasicVisualH
