#pragma once

void xrRender_R5_Connect();
extern "C" bool SupportsVulkanRendering();

#ifdef _WIN32
#include <windows.h>
BOOL DllMainXrRenderR5(HANDLE hModule, DWORD reason, LPVOID reserved);
#endif
