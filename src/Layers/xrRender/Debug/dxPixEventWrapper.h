#ifndef	dxPixEventWrapper_included
#define	dxPixEventWrapper_included
#pragma once

#if defined(DEBUG) && (RENDER != R_R4)

#define PIX_EVENT(Name)	dxPixEventWrapper	pixEvent##Name(L"" #Name)

class dxPixEventWrapper
{
public:
	dxPixEventWrapper(LPCWSTR wszName) { D3DPERF_BeginEvent( D3DCOLOR_RGBA(127,0,0,255), wszName );}
	~dxPixEventWrapper() {D3DPERF_EndEvent();}
};
#elif (RENDER != R_R4)	//	!DEBUG && !R_R4

#define PIX_EVENT(Name)	{;}

#endif	//	DEBUG && !R_R4

#endif	//	dxPixEventWrapper_included
