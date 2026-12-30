// stdafx.h : include file for standard system include files,
// or project specific include files that are used frequently, but
// are changed infrequently

#pragma once

#pragma warning(disable:4995)
#include "../../xrEngine/stdafx.h"
#pragma warning(disable:4995)
#include <d3dx9.h>
#pragma warning(default:4995)
#pragma warning(disable:4714)
#pragma warning( 4 : 4018 )
#pragma warning( 4 : 4244 )
#pragma warning(disable:4237)

#include <d3d11.h>
#include <d3d11_1.h>
#include <d3d11_2.h>
#include <D3DX11core.h>
#include <d3dcompiler.h>

#define		R_R1	1
#define		R_R2	2
#define		R_R3	3
#define		R_R4	4
#define		RENDER	R_R4

#include "dx11_d3d_defs.h"

#include "../xrRenderDX10/dx10EventWrapper.h"

#include "../../xrParticles/psystem.h"

#include "dx11_HW.h"
#include "../xrRender/Shader.h"
#include "../xrRender/R_Backend.h"
#include "../xrRender/R_Backend_Runtime.h"

#include "../xrRender/ResourceManager.h"

#include "../../xrEngine/vis_common.h"
#include "../../xrEngine/IRender.h"
#include "../../xrEngine/_d3d_extensions.h"
#include "../../xrEngine/IGame_Level.h"
#include "../xrRender/blenders/Blender.h"
#include "../xrRender/blenders/Blender_CLSID.h"
#include "../../xrCDB/ISpatial.h"
#include "../../xrEngine/Fmesh.h"
#include "../xrRender_common/xrRender_backend_ops.h"
#include "../xrRender_common/xrRender_console.h"
#include "../xrRender_common/occRasterizer.h"
#include "../xrRender_common/HOM.h"
#include "../xrRender_common/Animation.h"
#include "../xrRender_common/FBasicVisual.h"
#include "../xrRender_common/FHierrarhyVisual.h"
#include "../xrRender_common/FVisual.h"
#include "../xrRender_common/FProgressive.h"
#include "../xrRender_common/FTreeVisual.h"
#include "../xrRender_common/FLOD.h"
#include "../xrRender_common/SkeletonCustom.h"
#include "../xrRender_common/SkeletonAnimated.h"
#include "../xrRender_common/SkeletonX.h"
#include "../xrRender_common/FSkinned.h"
#include "../xrRender_common/iParticleCustom.h"
#include "../xrRender_common/ParticleEffectDef.h"
#include "../xrRender_common/ParticleEffect.h"
#include "../xrRender_common/ParticleGroup.h"
#include "../xrRender_common/PSLibrary.h"
#include "../xrRender_common/ModelPool.h"
#include "r4_backend_ops.h"
#include "r4.h"

IC void jitter(CBlender_Compile& C)
{
	//	C.r_Sampler	("jitter0",	JITTER(0), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
	//	C.r_Sampler	("jitter1",	JITTER(1), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
	//	C.r_Sampler	("jitter2",	JITTER(2), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
	//	C.r_Sampler	("jitter3",	JITTER(3), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
	C.r_dx10Texture("jitter0", JITTER(0));
	C.r_dx10Texture("jitter1", JITTER(1));
	C.r_dx10Texture("jitter2", JITTER(2));
	C.r_dx10Texture("jitter3", JITTER(3));
	C.r_dx10Texture("jitter4", JITTER(4));
	C.r_dx10Texture("jitterMipped", r2_jitter_mipped);
	C.r_dx10Sampler("smp_jitter");
}

//#pragma comment( lib, "dxguid.lib" )
