#include "stdafx.h"
#pragma hdrstop

#include "xrMemory_align.h"
#include "xrMemory_pure.h"
#include <atomic>
#include <malloc.h>
#ifdef XRAY_USE_MIMALLOC
# include <mimalloc.h>
#endif

#ifndef __BORLANDC__

#define PURE_MEMORY_FILL_ZERO
#define PURE_MEMORY_ALIGNMENT (1 << 4)

#if defined(PURE_ALLOC) && !defined(XRAY_USE_MIMALLOC)
namespace
{
constexpr u32 k_slab_magic = 0x5852534Cu;
constexpr u32 k_large_magic = 0x58524C47u;
constexpr size_t k_slab_bytes = 64u * 1024u;
constexpr size_t k_num_classes = 16u;
constexpr size_t k_max_small_size = 4096u;
constexpr size_t k_class_sizes[k_num_classes] = {
	16, 32, 48, 64, 96, 128, 192, 256,
	384, 512, 768, 1024, 1536, 2048, 3072, 4096
};

struct alignas(16) FastAllocHeader
{
	u32 magic;
	u32 requested_size;
	u64 meta;
};
static_assert(sizeof(FastAllocHeader) == 16);

struct alignas(64) SlabPage
{
	SlabPage* next_in_bin;
	void* local_free;
	std::atomic<void*> remote_free;
	std::atomic<u32> owner_tid;
	u16 size_class;
	u16 capacity;
	u16 used_bump;
	u16 stride;
	SlabPage* orphan_next;
};
constexpr size_t k_slab_header_bytes = (sizeof(SlabPage) + 15u) & ~size_t(15u);

ICF u32 size_to_class(size_t sz) noexcept
{
	if (sz <= 64u)
		return static_cast<u32>((sz - 1u) >> 4u);
	if (sz <= 128u)
		return sz <= 96u ? 4u : 5u;
	if (sz <= 256u)
		return sz <= 192u ? 6u : 7u;
	if (sz <= 512u)
		return sz <= 384u ? 8u : 9u;
	if (sz <= 1024u)
		return sz <= 768u ? 10u : 11u;
	if (sz <= 2048u)
		return sz <= 1536u ? 12u : 13u;
	return sz <= 3072u ? 14u : 15u;
}

ICF u32 current_thread_id() noexcept
{
#ifdef _WIN32
	u32 tid = static_cast<u32>(GetCurrentThreadId());
	return tid ? tid : 1u;
#else
	static std::atomic<u32> s_next_tid{1u};
	thread_local u32 tl_tid = s_next_tid.fetch_add(1u, std::memory_order_relaxed);
	return tl_tid ? tl_tid : 1u;
#endif
}

struct OrphanPool
{
	std::atomic_flag lock = ATOMIC_FLAG_INIT;
	SlabPage* heads[k_num_classes] = {};

	void push(u32 cls, SlabPage* page) noexcept
	{
		while (lock.test_and_set(std::memory_order_acquire)) {}
		page->orphan_next = heads[cls];
		heads[cls] = page;
		lock.clear(std::memory_order_release);
	}

	SlabPage* pop(u32 cls) noexcept
	{
		while (lock.test_and_set(std::memory_order_acquire)) {}
		SlabPage* p = heads[cls];
		if (p)
		{
			heads[cls] = p->orphan_next;
			p->orphan_next = nullptr;
		}
		lock.clear(std::memory_order_release);
		return p;
	}
};

OrphanPool g_orphans;

SlabPage* alloc_new_slab(u32 cls, u32 tid) noexcept
{
#ifdef _WIN32
	void* mem = VirtualAlloc(nullptr, k_slab_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
	void* mem = _aligned_malloc(k_slab_bytes, 4096u);
#endif
	if (!mem)
		return nullptr;
	auto* page = static_cast<SlabPage*>(mem);
	u16 const stride = static_cast<u16>(sizeof(FastAllocHeader) + k_class_sizes[cls]);
	page->next_in_bin = nullptr;
	page->local_free = nullptr;
	page->remote_free.store(nullptr, std::memory_order_relaxed);
	page->owner_tid.store(tid, std::memory_order_relaxed);
	page->size_class = static_cast<u16>(cls);
	page->stride = stride;
	page->capacity = static_cast<u16>((k_slab_bytes - k_slab_header_bytes) / stride);
	page->used_bump = 0;
	page->orphan_next = nullptr;
	return page;
}

struct ThreadHeap
{
	struct Bin
	{
		SlabPage* active = nullptr;
		SlabPage* all = nullptr;
	};

	Bin bins[k_num_classes] = {};
	u32 tid = 0;
	bool destroyed = false;

	~ThreadHeap()
	{
		destroyed = true;
		for (u32 c = 0; c < k_num_classes; ++c)
		{
			SlabPage* cur = bins[c].all;
			while (cur)
			{
				SlabPage* nxt = cur->next_in_bin;
				cur->next_in_bin = nullptr;
				cur->owner_tid.store(0u, std::memory_order_release);
				g_orphans.push(c, cur);
				cur = nxt;
			}
			bins[c].all = nullptr;
			bins[c].active = nullptr;
		}
	}

	ICF void* pop_from_slab(SlabPage* page, size_t req_size) noexcept
	{
		if (void* p = page->local_free)
		{
			page->local_free = *reinterpret_cast<void**>(p);
			auto* hdr = reinterpret_cast<FastAllocHeader*>(p) - 1;
			hdr->requested_size = static_cast<u32>(req_size);
			return p;
		}
		if (page->used_bump < page->capacity)
		{
			u8* base = reinterpret_cast<u8*>(page) + k_slab_header_bytes;
			u8* slot = base + size_t(page->used_bump++) * page->stride;
			auto* hdr = reinterpret_cast<FastAllocHeader*>(slot);
			hdr->magic = k_slab_magic;
			hdr->requested_size = static_cast<u32>(req_size);
			hdr->meta = reinterpret_cast<u64>(page);
			return hdr + 1;
		}
		return nullptr;
	}

	void* alloc_small_slow(u32 cls, size_t req_size) noexcept
	{
		if (!tid)
			tid = current_thread_id();
		Bin& bin = bins[cls];

		// 1. Scan owned slabs for local free, bump space, or drained remote frees.
		for (SlabPage* s = bin.all; s; s = s->next_in_bin)
		{
			if (!s->local_free && s->used_bump >= s->capacity)
			{
				if (s->remote_free.load(std::memory_order_relaxed) != nullptr)
					s->local_free = s->remote_free.exchange(nullptr, std::memory_order_acquire);
			}
			if (void* p = pop_from_slab(s, req_size))
			{
				bin.active = s;
				return p;
			}
		}

		// 2. Adopt an orphaned slab from an exited thread if available.
		while (SlabPage* orphan = g_orphans.pop(cls))
		{
			orphan->owner_tid.store(tid, std::memory_order_release);
			orphan->next_in_bin = bin.all;
			bin.all = orphan;
			if (!orphan->local_free && orphan->remote_free.load(std::memory_order_relaxed) != nullptr)
				orphan->local_free = orphan->remote_free.exchange(nullptr, std::memory_order_acquire);
			if (void* p = pop_from_slab(orphan, req_size))
			{
				bin.active = orphan;
				return p;
			}
		}

		// 3. Allocate a fresh 64 KiB slab.
		SlabPage* fresh = alloc_new_slab(cls, tid);
		if (!fresh)
			return nullptr;
		fresh->next_in_bin = bin.all;
		bin.all = fresh;
		bin.active = fresh;
		return pop_from_slab(fresh, req_size);
	}
};

thread_local ThreadHeap tl_heap;

void* fast_alloc(size_t alloc_size) noexcept
{
	if (alloc_size <= k_max_small_size && !tl_heap.destroyed)
	{
		u32 const cls = size_to_class(alloc_size);
		auto& bin = tl_heap.bins[cls];
		void* p = bin.active ? tl_heap.pop_from_slab(bin.active, alloc_size) : nullptr;
		if (!p)
			p = tl_heap.alloc_small_slow(cls, alloc_size);
		if (p)
		{
#ifdef PURE_MEMORY_FILL_ZERO
			memset(p, 0, alloc_size);
#endif
			return p;
		}
	}
	auto* hdr = static_cast<FastAllocHeader*>(_aligned_malloc(alloc_size + sizeof(FastAllocHeader), 16u));
	if (!hdr)
		return nullptr;
	hdr->magic = k_large_magic;
	hdr->requested_size = 0;
	hdr->meta = alloc_size;
	void* p = hdr + 1;
#ifdef PURE_MEMORY_FILL_ZERO
	memset(p, 0, alloc_size);
#endif
	return p;
}

void fast_free(void* P) noexcept
{
	if (!P)
		return;
	auto* hdr = reinterpret_cast<FastAllocHeader*>(P) - 1;
	if (hdr->magic == k_slab_magic && (hdr->meta & 0xFFFull) == 0 && hdr->meta != 0)
	{
		auto* page = reinterpret_cast<SlabPage*>(hdr->meta);
		u32 const owner = page->owner_tid.load(std::memory_order_relaxed);
		if (!tl_heap.destroyed && owner != 0u && owner == tl_heap.tid)
		{
			*reinterpret_cast<void**>(P) = page->local_free;
			page->local_free = P;
			auto& bin = tl_heap.bins[page->size_class];
			if (!bin.active)
				bin.active = page;
			return;
		}
		void* head = page->remote_free.load(std::memory_order_relaxed);
		do
		{
			*reinterpret_cast<void**>(P) = head;
		} while (!page->remote_free.compare_exchange_weak(
			head, P, std::memory_order_release, std::memory_order_relaxed));
		return;
	}
	if (hdr->magic == k_large_magic)
	{
		_aligned_free(hdr);
		return;
	}
	_aligned_free(P);
}

void* fast_realloc(void* P, size_t alloc_size) noexcept
{
	auto* hdr = reinterpret_cast<FastAllocHeader*>(P) - 1;
	if (hdr->magic == k_slab_magic && (hdr->meta & 0xFFFull) == 0 && hdr->meta != 0)
	{
		auto* page = reinterpret_cast<SlabPage*>(hdr->meta);
		size_t const old_cap = k_class_sizes[page->size_class];
		size_t const old_req = hdr->requested_size;
		if (alloc_size <= old_cap)
		{
#ifdef PURE_MEMORY_FILL_ZERO
			if (alloc_size > old_req)
				memset(static_cast<u8*>(P) + old_req, 0, alloc_size - old_req);
#endif
			hdr->requested_size = static_cast<u32>(alloc_size);
			return P;
		}
		void* dst = fast_alloc(alloc_size);
		if (!dst)
			return nullptr;
		size_t const copy_len = old_req < alloc_size ? old_req : alloc_size;
		if (copy_len)
			memcpy(dst, P, copy_len);
		fast_free(P);
		return dst;
	}
	if (hdr->magic == k_large_magic)
	{
		size_t const old_size = static_cast<size_t>(hdr->meta);
		auto* new_hdr = static_cast<FastAllocHeader*>(_aligned_realloc(hdr, alloc_size + sizeof(FastAllocHeader), 16u));
		if (!new_hdr)
			return nullptr;
		new_hdr->magic = k_large_magic;
		new_hdr->requested_size = 0;
		new_hdr->meta = alloc_size;
		void* dst = new_hdr + 1;
#ifdef PURE_MEMORY_FILL_ZERO
		if (alloc_size > old_size)
			memset(static_cast<u8*>(dst) + old_size, 0, alloc_size - old_size);
#endif
		return dst;
	}
	return _aligned_realloc(P, alloc_size, 16u);
}
} // namespace
#endif // PURE_ALLOC && !XRAY_USE_MIMALLOC

#ifndef DEBUG_MEMORY_MANAGER
# define debug_mode 0
#endif // DEBUG_MEMORY_MANAGER

#ifdef DEBUG_MEMORY_MANAGER
XRCORE_API void* g_globalCheckAddr = NULL;
#endif // DEBUG_MEMORY_MANAGER

#ifdef DEBUG_MEMORY_MANAGER
extern void save_stack_trace();
#endif // DEBUG_MEMORY_MANAGER

MEMPOOL mem_pools[mem_pools_count];

// MSVC
ICF u8* acc_header(void* P)
{
	u8* _P = (u8*)P;
	return _P - 1;
}

ICF u32 get_header(void* P) { return (u32)*acc_header(P); }
ICF u32 get_pool(size_t size)
{
	u32 pid = u32(size / mem_pools_ebase);
	if (pid >= mem_pools_count) return mem_generic;
	else return pid;
}

#ifdef PURE_ALLOC
const bool g_use_pure_alloc = true;
#endif // PURE_ALLOC

void* xrMemory::mem_alloc(size_t size
# ifdef DEBUG_MEMORY_NAME
                          , const char* _name
# endif // DEBUG_MEMORY_NAME
)
{
	stat_calls++;

#ifdef PURE_ALLOC
	if (g_use_pure_alloc)
	{
#ifdef XRAY_USE_MIMALLOC
		void* result = mi_zalloc_aligned(size ? size : 1, PURE_MEMORY_ALIGNMENT);
#else
		const size_t alloc_size = size ? size : 1;
		void* result = fast_alloc(alloc_size);
#endif // XRAY_USE_MIMALLOC

#ifdef USE_MEMORY_MONITOR
        memory_monitor::monitor_alloc(result, size, _name);
#endif // USE_MEMORY_MONITOR
		return (result);
	}
#endif // PURE_ALLOC

#ifdef DEBUG_MEMORY_MANAGER
    if (mem_initialized) debug_cs.Enter();
#endif // DEBUG_MEMORY_MANAGER

	u32 _footer = debug_mode ? 4 : 0;
	void* _ptr = 0;

	//
	if (!mem_initialized /*|| debug_mode*/)
	{
		// generic
		// Igor: Reserve 1 byte for xrMemory header
		void* _real = xr_aligned_offset_malloc(1 + size + _footer, 16, 0x1);
		//void* _real = xr_aligned_offset_malloc (size + _footer, 16, 0x1);
		_ptr = (void*)(((u8*)_real) + 1);
		*acc_header(_ptr) = mem_generic;
	}
	else
	{
#ifdef DEBUG_MEMORY_MANAGER
        save_stack_trace();
#endif // DEBUG
		// accelerated
		// Igor: Reserve 1 byte for xrMemory header
		u32 pool = get_pool(1 + size + _footer);
		//u32 pool = get_pool (size+_footer);
		if (mem_generic == pool)
		{
			// generic
			// Igor: Reserve 1 byte for xrMemory header
			void* _real = xr_aligned_offset_malloc(1 + size + _footer, 16, 0x1);
			//void* _real = xr_aligned_offset_malloc (size + _footer,16,0x1);
			_ptr = (void*)(((u8*)_real) + 1);
			*acc_header(_ptr) = mem_generic;
		}
		else
		{
			// pooled
			// Igor: Reserve 1 byte for xrMemory header
			// Already reserved when getting pool id
			void* _real = mem_pools[pool].create();
			_ptr = (void*)(((u8*)_real) + 1);
			*acc_header(_ptr) = (u8)pool;
		}
	}

#ifdef DEBUG_MEMORY_MANAGER
    if (debug_mode) dbg_register(_ptr, size, _name);
    if (mem_initialized) debug_cs.Leave();
    //if(g_globalCheckAddr==_ptr){
	// __asm int 3;
	//}
	//if (_name && (0==strcmp(_name,"class ISpatial *")) && (size==376))
	//{
	// __asm int 3;
	//}
#endif // DEBUG_MEMORY_MANAGER
#ifdef USE_MEMORY_MONITOR
    memory_monitor::monitor_alloc(_ptr, size, _name);
#endif // USE_MEMORY_MONITOR
	memset(_ptr, 0, size);
	return _ptr;
}

void xrMemory::mem_free(void* P)
{
	stat_calls++;
#ifdef USE_MEMORY_MONITOR
    memory_monitor::monitor_free(P);
#endif // USE_MEMORY_MONITOR

#ifdef PURE_ALLOC
	if (g_use_pure_alloc)
	{
#ifdef XRAY_USE_MIMALLOC
		if (P)
		{
			if (mi_is_in_heap_region(P))
			{
				mi_free(P);
			}
			else
			{
				static volatile LONG s_non_mi_free_logged = 0;
				if (InterlockedExchange(&s_non_mi_free_logged, 1) == 0)
					OutputDebugStringA("xrMemory::mem_free: pointer outside mimalloc heap region, falling back to CRT free()\n");
				free(P);
			}
		}
#else
		if (P)
			fast_free(P);
#endif
		return;
	}
#endif // PURE_ALLOC

#ifdef DEBUG_MEMORY_MANAGER
    if (g_globalCheckAddr == P)
        __asm int 3;
#endif // DEBUG_MEMORY_MANAGER

#ifdef DEBUG_MEMORY_MANAGER
    if (mem_initialized) debug_cs.Enter();
#endif // DEBUG_MEMORY_MANAGER
	if (debug_mode) dbg_unregister(P);
	u32 pool = get_header(P);
	void* _real = (void*)(((u8*)P) - 1);
	if (mem_generic == pool)
	{
		// generic
		xr_aligned_free(_real);
	}
	else
	{
		// pooled
		VERIFY2(pool < mem_pools_count, "Memory corruption");
		mem_pools[pool].destroy(_real);
	}
#ifdef DEBUG_MEMORY_MANAGER
    if (mem_initialized) debug_cs.Leave();
#endif // DEBUG_MEMORY_MANAGER
}

extern BOOL g_bDbgFillMemory;

void* xrMemory::mem_realloc(void* P, size_t size
#ifdef DEBUG_MEMORY_NAME
                            , const char* _name
#endif // DEBUG_MEMORY_NAME
)
{
	stat_calls++;

	if (0 == P)
	{
		return mem_alloc(size
# ifdef DEBUG_MEMORY_NAME
			, _name
# endif // DEBUG_MEMORY_NAME
		);
	}

#ifdef PURE_ALLOC
	if (g_use_pure_alloc)
	{
#ifdef XRAY_USE_MIMALLOC
		void* result = nullptr;
		if (P && !mi_is_in_heap_region(P))
		{
			static volatile LONG s_non_mi_realloc_logged = 0;
			if (InterlockedExchange(&s_non_mi_realloc_logged, 1) == 0)
				OutputDebugStringA("xrMemory::mem_realloc: pointer outside mimalloc heap region, migrating from CRT\n");
			const size_t alloc_size = size ? size : 1;
			result = mi_zalloc_aligned(alloc_size, PURE_MEMORY_ALIGNMENT);
			if (result)
			{
				const size_t old_crt_size = _msize(P);
				const size_t copy_size = old_crt_size < size ? old_crt_size : size;
				if (copy_size)
					memcpy(result, P, copy_size);
				free(P);
			}
		}
		else
		{
			size_t old_size = P ? mi_usable_size(P) : 0;
#ifdef PURE_MEMORY_FILL_ZERO
			// A shrink can stay in place with old_size still covering the dropped tail.
			if (P && size && size < old_size)
				memset((u8*)P + size, 0, old_size - size);
#endif
			result = mi_realloc_aligned(P, size ? size : 1, PURE_MEMORY_ALIGNMENT);
			if (result && size > old_size)
				memset((u8*)result + old_size, 0, size - old_size);
		}
#else
		const size_t alloc_size = size ? size : 1;
		void* result = fast_realloc(P, alloc_size);
#endif // XRAY_USE_MIMALLOC

# ifdef USE_MEMORY_MONITOR
        memory_monitor::monitor_free(P);
        memory_monitor::monitor_alloc(result, size, _name);
# endif // USE_MEMORY_MONITOR
		return (result);
	}
#endif // PURE_ALLOC

#ifdef DEBUG_MEMORY_MANAGER
    if (g_globalCheckAddr == P)
        __asm int 3;
#endif // DEBUG_MEMORY_MANAGER

#ifdef DEBUG_MEMORY_MANAGER
    if (mem_initialized) debug_cs.Enter();
#endif // DEBUG_MEMORY_MANAGER
	u32 p_current = get_header(P);
	// Igor: Reserve 1 byte for xrMemory header
	u32 p_new = get_pool(1 + size + (debug_mode ? 4 : 0));
	//u32 p_new = get_pool (size+(debug_mode?4:0));
	u32 p_mode;

	if (mem_generic == p_current)
	{
		if (p_new < p_current) p_mode = 2;
		else p_mode = 0;
	}
	else p_mode = 1;

	void* _real = (void*)(((u8*)P) - 1);
	void* _ptr = NULL;
	if (0 == p_mode)
	{
		u32 _footer = debug_mode ? 4 : 0;
#ifdef DEBUG_MEMORY_MANAGER
        if (debug_mode)
        {
            g_bDbgFillMemory = false;
            dbg_unregister(P);
            g_bDbgFillMemory = true;
        }
#endif // DEBUG_MEMORY_MANAGER
		// Igor: Reserve 1 byte for xrMemory header
		void* _real2 = xr_aligned_offset_realloc(_real, 1 + size + _footer, 16, 0x1);
		//void* _real2 = xr_aligned_offset_realloc (_real,size+_footer,16,0x1);
		_ptr = (void*)(((u8*)_real2) + 1);
		*acc_header(_ptr) = mem_generic;
#ifdef DEBUG_MEMORY_MANAGER
        if (debug_mode) dbg_register(_ptr, size, _name);
#endif // DEBUG_MEMORY_MANAGER
#ifdef USE_MEMORY_MONITOR
        memory_monitor::monitor_free(P);
        memory_monitor::monitor_alloc(_ptr, size, _name);
#endif // USE_MEMORY_MONITOR
	}
	else if (1 == p_mode)
	{
		// pooled realloc
		R_ASSERT2(p_current < mem_pools_count, "Memory corruption");
		u32 s_current = mem_pools[p_current].get_element();
		u32 s_dest = (u32)size;
		void* p_old = P;

		void* p_new = mem_alloc(size
#ifdef DEBUG_MEMORY_NAME
                                , _name
#endif // DEBUG_MEMORY_NAME
		);
		// Igor: Reserve 1 byte for xrMemory header
		// Don't bother in this case?
		mem_copy(p_new, p_old, _min(s_current - 1, s_dest));
		//mem_copy (p_new,p_old,_min(s_current,s_dest));
		mem_free(p_old);
		_ptr = p_new;
	}
	else if (2 == p_mode)
	{
		// relocate into another mmgr(pooled) from real
		void* p_old = P;
		void* p_new = mem_alloc(size
# ifdef DEBUG_MEMORY_NAME
                                , _name
# endif // DEBUG_MEMORY_NAME
		);
		mem_copy(p_new, p_old, (u32)size);
		mem_free(p_old);
		_ptr = p_new;
	}

#ifdef DEBUG_MEMORY_MANAGER
    if (mem_initialized) debug_cs.Leave();

    if (g_globalCheckAddr == _ptr)
        __asm int 3;
#endif // DEBUG_MEMORY_MANAGER

	return _ptr;
}

#endif // __BORLANDC__
