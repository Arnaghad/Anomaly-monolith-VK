#include "ximacfg.h"

#if defined(CXIMAGE_AS_SHARED_LIBRARY) || !defined(_WIN32)
#include "xrCore/xrCore.h"

void*	cxalloc(size_t size)
{
	return xr_malloc(size);
}

void	cxfree(void* ptr)
{
	return xr_free(ptr);
}

void*	cxrealloc(void* ptr, size_t size)
{
	return xr_realloc(ptr, size);
}

#endif //#if defined(CXIMAGE_AS_SHARED_LIBRARY) || !defined(_WIN32)
#include "xrCore/xrCore.h"
