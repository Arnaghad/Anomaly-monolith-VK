#pragma once

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif // _WIN32_WINNT

#define WIN32_LEAN_AND_MEAN

#ifdef _WIN32
#include <windows.h>
#endif
#include <stdio.h>

#pragma warning(disable:4995)
#ifdef _WIN32
#include <intrin.h>
#endif
#pragma warning(default:4995)

#define ENGINE_API
#define ECORE_API

#ifdef _EDITOR
#	include "SkeletonX.h"
#	include "SkeletonCustom.h"
#else // _EDITOR
#include "../xrCore/xrCore.h"
#include "../Layers/xrRender/SkeletonXVertRender.h"
#include "../xrEngine/bone.h"
#define RENDER 1
#include "../xrEngine/IRender.h"
#include "../xrEngine/device.h"
#include "../Layers/xrRender/light.h"
#endif // _EDITOR

#include "xrCPU_Pipe.h"
#include "ttapi.h"
