#include "stdafx.h"
#include "stdafx.h"
#include <malloc.h>
#include <errno.h>
#ifdef _WIN32
#include <psapi.h>
#else
#include <cstdio>
#include <unistd.h>
#endif

XRCORE_API void vminfo(size_t* _free, size_t* reserved, size_t* committed)
{
	*_free = *reserved = *committed = 0;
#ifdef _WIN32
	MEMORY_BASIC_INFORMATION memory_info;
	memory_info.BaseAddress = 0;
	while (VirtualQuery(memory_info.BaseAddress, &memory_info, sizeof(memory_info)))
	{
		switch (memory_info.State)
		{
		case MEM_FREE:
			*_free += memory_info.RegionSize;
			break;
		case MEM_RESERVE:
			*reserved += memory_info.RegionSize;
			break;
		case MEM_COMMIT:
			*committed += memory_info.RegionSize;
			break;
		}
		memory_info.BaseAddress = (char*)memory_info.BaseAddress + memory_info.RegionSize;
	}
#endif
}

XRCORE_API void log_vminfo()
{
	size_t w_free, w_reserved, w_committed;
	vminfo(&w_free, &w_reserved, &w_committed);
	Msg(
		"* [win32]: free[%lld K], reserved[%lld K], committed[%lld K]",
		w_free / 1024,
		w_reserved / 1024,
		w_committed / 1024
	);
}

size_t xrMemory::mem_usage()
{
#if !defined(_WIN32)
	unsigned long total_pages = 0;
	unsigned long rss_pages = 0;
	if (FILE* f = std::fopen("/proc/self/statm", "r"))
	{
		if (std::fscanf(f, "%lu %lu", &total_pages, &rss_pages) != 2)
			rss_pages = 0;
		std::fclose(f);
	}
	long page_sz = ::sysconf(_SC_PAGESIZE);
	return (page_sz > 0) ? static_cast<size_t>(rss_pages) * static_cast<size_t>(page_sz) : 0;
#elif defined(XRAY_USE_MIMALLOC) || (defined(__GNUC__) && !defined(_MSC_VER))
	PROCESS_MEMORY_COUNTERS pmc = {};
	if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
		return pmc.WorkingSetSize;
	return 0;
#else
	_HEAPINFO hinfo = {};
	int status;
	size_t bytesUsed = 0;
	while ((status = _heapwalk(&hinfo)) == _HEAPOK)
	{
		if (hinfo._useflag == _USEDENTRY)
			bytesUsed += hinfo._size;
	}
	switch (status)
	{
	case _HEAPEMPTY:
		break;
	case _HEAPEND:
		break;
	case _HEAPBADPTR:
		FATAL("bad pointer to heap");
		break;
	case _HEAPBADBEGIN:
		FATAL("bad start of heap");
		break;
	case _HEAPBADNODE:
		FATAL("bad node in heap");
		break;
	}
	return bytesUsed;
#endif
}
