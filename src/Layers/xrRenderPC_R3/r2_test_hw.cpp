#include "stdafx.h"

BOOL xrRender_test_hw()
{
	CHW _HW;
	HRESULT hr = E_FAIL;
	_HW.CreateD3D();
	if (_HW.m_pAdapter)
		hr = _HW.m_pAdapter->CheckInterfaceSupport(__uuidof(ID3D10Device), 0);
	_HW.DestroyD3D();

	return SUCCEEDED(hr);
}
