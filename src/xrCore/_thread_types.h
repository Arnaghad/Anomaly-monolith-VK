#pragma once

#include <atomic>
#include <algorithm>
#include <iterator>

#ifdef _MSC_VER
#include <ppl.h>
#include <concurrent_unordered_map.h>
#include <concurrent_vector.h>

// Atomic types
using xr_atomic_u32 = std::atomic_uint32_t;
using xr_atomic_s32 = std::atomic_int;
using xr_atomic_bool = std::atomic_bool;

// Tasks Redefinition
using xr_task_group = concurrency::task_group;

template <typename T, typename U>
using xr_concurrent_unordered_map = concurrency::concurrent_unordered_map<T, U>;

template <typename T, typename allocator = xalloc<T>>
using xr_concurrent_vector = concurrency::concurrent_vector<T, allocator>;

template<typename BlockRangeType, typename Body>
inline void xr_parallel_for(BlockRangeType Begin, BlockRangeType End, Body Functor)
{
	concurrency::parallel_for(Begin, End, Functor);
}

template<typename Index, typename Body>
inline void xr_parallel_foreach(Index Begin, Index End, Body Functor)
{
	concurrency::parallel_for_each(Begin, End, Functor);
}

// PPL behaviour - fallback to std::sort if chunk size < 2048 and cores < 2
template<typename Data, typename Body>
inline void xr_parallel_sort(Data& data, Body functor)
{
	concurrency::parallel_sort(std::begin(data), std::end(data), functor);
}
#else
#include <future>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

// Atomic types
using xr_atomic_u32 = std::atomic_uint32_t;
using xr_atomic_s32 = std::atomic_int;
using xr_atomic_bool = std::atomic_bool;

class xr_task_group
{
	std::mutex m_mtx;
	std::vector<std::future<void>> m_tasks;
public:
	template <typename Fn>
	void run(Fn&& fn)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		m_tasks.emplace_back(std::async(std::launch::async, std::forward<Fn>(fn)));
	}
	void wait()
	{
		std::vector<std::future<void>> local;
		{
			std::lock_guard<std::mutex> lock(m_mtx);
			local.swap(m_tasks);
		}
		for (auto& f : local)
			if (f.valid()) f.wait();
	}
	~xr_task_group() { wait(); }
};

template <typename K, typename V>
class xr_concurrent_unordered_map
{
	mutable std::mutex m_mtx;
	std::unordered_map<K, V> m_map;
public:
	using iterator = typename std::unordered_map<K, V>::iterator;
	using const_iterator = typename std::unordered_map<K, V>::const_iterator;
	std::pair<iterator, bool> insert(const std::pair<const K, V>& val)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		return m_map.insert(val);
	}
	template <typename... Args>
	std::pair<iterator, bool> emplace(Args&&... args)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		return m_map.emplace(std::forward<Args>(args)...);
	}
	V& operator[](const K& key)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		return m_map[key];
	}
	iterator find(const K& key)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		return m_map.find(key);
	}
	iterator begin() { return m_map.begin(); }
	iterator end() { return m_map.end(); }
	const_iterator begin() const { return m_map.begin(); }
	const_iterator end() const { return m_map.end(); }
	void clear()
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		m_map.clear();
	}
	size_t size() const
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		return m_map.size();
	}
};

template <typename T, typename allocator = xalloc<T>>
class xr_concurrent_vector
{
	mutable std::mutex m_mtx;
	std::vector<T, allocator> m_vec;
public:
	using iterator = typename std::vector<T, allocator>::iterator;
	using const_iterator = typename std::vector<T, allocator>::const_iterator;
	iterator push_back(const T& v)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		m_vec.push_back(v);
		return std::prev(m_vec.end());
	}
	template <typename... Args>
	iterator emplace_back(Args&&... args)
	{
		std::lock_guard<std::mutex> lock(m_mtx);
		m_vec.emplace_back(std::forward<Args>(args)...);
		return std::prev(m_vec.end());
	}
	T& operator[](size_t idx) { return m_vec[idx]; }
	const T& operator[](size_t idx) const { return m_vec[idx]; }
	iterator begin() { return m_vec.begin(); }
	iterator end() { return m_vec.end(); }
	const_iterator begin() const { return m_vec.begin(); }
	const_iterator end() const { return m_vec.end(); }
	bool empty() const { std::lock_guard<std::mutex> lock(m_mtx); return m_vec.empty(); }
	size_t size() const { std::lock_guard<std::mutex> lock(m_mtx); return m_vec.size(); }
	void clear() { std::lock_guard<std::mutex> lock(m_mtx); m_vec.clear(); }
	void reserve(size_t n) { std::lock_guard<std::mutex> lock(m_mtx); m_vec.reserve(n); }
};

template<typename BlockRangeType, typename Body>
inline void xr_parallel_for(BlockRangeType Begin, BlockRangeType End, Body Functor)
{
	for (BlockRangeType i = Begin; i < End; ++i)
		Functor(i);
}

template<typename Index, typename Body>
inline void xr_parallel_foreach(Index Begin, Index End, Body Functor)
{
	for (Index it = Begin; it != End; ++it)
		Functor(*it);
}

template<typename Data, typename Body>
inline void xr_parallel_sort(Data& data, Body functor)
{
	std::sort(std::begin(data), std::end(data), functor);
}
#endif

template<typename Data, typename Body>
inline void xr_sort(Data& data, Body functor)
{
	std::sort(std::begin(data), std::end(data), functor);
}

template<typename Data, typename Body>
inline void xr_stable_sort(Data& data, Body functor)
{
	std::stable_sort(std::begin(data), std::end(data), functor);
}
