#ifndef	dxPixEventWrapper_included
#define	dxPixEventWrapper_included
#pragma once

#if defined(DEBUG) && !defined(USE_DX11)

#define PIX_EVENT(Name)	dxPixEventWrapper	pixEvent##Name(L"" #Name)

class dxPixEventWrapper
{
public:
	dxPixEventWrapper(LPCWSTR wszName) { D3DPERF_BeginEvent( D3DCOLOR_RGBA(127,0,0,255), wszName );}
	~dxPixEventWrapper() {D3DPERF_EndEvent();}
};
#elif !defined(USE_DX11)	//	!DEBUG && !USE_DX11

#define PIX_EVENT(Name)	{;}

#endif	//	DEBUG && !USE_DX11

#endif	//	dxPixEventWrapper_included
