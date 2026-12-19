#pragma once

#include "../../xrEngine/stdafx.h"
#include "../../xrEngine/IRender.h"
#include "../../xrEngine/IGame_Level.h"
#include "../../xrEngine/IGame_Persistent.h"
#include "../../xrCDB/ISpatial.h"
#include "../../xrEngine/vis_common.h"
#include "../../xrParticles/psystem.h"
#include "../xrRender/xrRender_console.h"
#ifdef USE_DX11
// The combined Windows executable shares the visual and particle layouts with DX11.
#include <d3d11.h>
#include <d3dcompiler.h>
#include "../xrRender/xrD3DDefs.h"
#include "../xrRender/Shader.h"
#endif
#include "../xrRender/FBasicVisual.h"

// The shared renderer sources use these values to select asset layouts and
// settings. The native R5 renderer reads the same assets as R4.
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_R4
