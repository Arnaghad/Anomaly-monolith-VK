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
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

// Atomic types
using xr_atomic_u32 = std::atomic_uint32_t;
using xr_atomic_s32 = std::atomic_int;
using xr_atomic_bool = std::atomic_bool;

namespace xr_detail {

class BoundedThreadPool
{
public:
	static BoundedThreadPool& instance()
	{
		static BoundedThreadPool pool;
		return pool;
	}

	uint32_t worker_count() const noexcept { return m_worker_count; }

	void enqueue(std::function<void()> task)
	{
		bool run_inline = false;
		{
			std::lock_guard<std::mutex> lock(m_mtx);
			if (m_stopping)
			{
				run_inline = true;
			}
			else
			{
				m_queue.emplace_back(std::move(task));
			}
		}
		if (run_inline)
		{
			task();
			return;
		}
		m_cv.notify_one();
	}

	// Helps drain a single queued task from the calling thread to prevent
	// deadlocks when wait() is called recursively from inside a worker.
	bool try_run_one()
	{
		std::function<void()> task;
		{
			std::lock_guard<std::mutex> lock(m_mtx);
			if (m_queue.empty()) return false;
			task = std::move(m_queue.front());
			m_queue.pop_front();
		}
		task();
		return true;
	}

private:
	BoundedThreadPool()
	{
		const unsigned hc = std::thread::hardware_concurrency();
		const unsigned desired = (hc > 2) ? (hc - 1) : 2u;
		m_worker_count = std::clamp(desired, 2u, 16u);
		m_workers.reserve(m_worker_count);
		for (uint32_t i = 0; i < m_worker_count; ++i)
		{
			m_workers.emplace_back([this]() { worker_loop(); });
		}
	}

	~BoundedThreadPool()
	{
		{
			std::lock_guard<std::mutex> lock(m_mtx);
			m_stopping = true;
		}
		m_cv.notify_all();
		for (auto& w : m_workers)
		{
			if (w.joinable()) w.join();
		}
	}

	void worker_loop()
	{
		for (;;)
		{
			std::function<void()> task;
			{
				std::unique_lock<std::mutex> lock(m_mtx);
				m_cv.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
				if (m_stopping && m_queue.empty()) return;
				task = std::move(m_queue.front());
				m_queue.pop_front();
			}
			try
			{
				task();
			}
			catch (...)
			{
			}
		}
	}

	uint32_t m_worker_count = 2;
	std::mutex m_mtx;
	std::condition_variable m_cv;
	std::deque<std::function<void()>> m_queue;
	std::vector<std::thread> m_workers;
	bool m_stopping = false;
};

} // namespace xr_detail

class xr_task_group
{
	struct State
	{
		std::atomic<uint32_t> pending{0};
		std::mutex done_mtx;
		std::condition_variable done_cv;
		std::exception_ptr first_exception;
	};
	std::shared_ptr<State> m_state = std::make_shared<State>();

	void wait_noexcept() noexcept
	{
		auto& pool = xr_detail::BoundedThreadPool::instance();
		while (m_state->pending.load(std::memory_order_acquire) != 0)
		{
			if (!pool.try_run_one())
			{
				std::unique_lock<std::mutex> lk(m_state->done_mtx);
				m_state->done_cv.wait_for(lk, std::chrono::microseconds(250), [this]() {
					return m_state->pending.load(std::memory_order_acquire) == 0;
				});
			}
		}
	}

public:
	xr_task_group() = default;
	xr_task_group(const xr_task_group&) = delete;
	xr_task_group& operator=(const xr_task_group&) = delete;

	template <typename Fn>
	void run(Fn&& fn)
	{
		auto state = m_state;
		state->pending.fetch_add(1, std::memory_order_relaxed);
		xr_detail::BoundedThreadPool::instance().enqueue(
			[state, func = std::forward<Fn>(fn)]() mutable {
				struct Guard {
					std::shared_ptr<State> s;
					~Guard() {
						if (s->pending.fetch_sub(1, std::memory_order_acq_rel) == 1)
						{
							std::lock_guard<std::mutex> lk(s->done_mtx);
							s->done_cv.notify_all();
						}
					}
				} guard{state};
				try
				{
					func();
				}
				catch (...)
				{
					std::lock_guard<std::mutex> lk(state->done_mtx);
					if (!state->first_exception)
						state->first_exception = std::current_exception();
				}
			});
	}

	void wait()
	{
		wait_noexcept();
		std::exception_ptr ex;
		{
			std::lock_guard<std::mutex> lk(m_state->done_mtx);
			ex = std::move(m_state->first_exception);
			m_state->first_exception = nullptr;
		}
		if (ex)
			std::rethrow_exception(ex);
	}

	~xr_task_group() { wait_noexcept(); }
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
	if (End <= Begin) return;
	const size_t total = static_cast<size_t>(End - Begin);
	const uint32_t workers = xr_detail::BoundedThreadPool::instance().worker_count();
	if (total < 16 || workers <= 1)
	{
		for (BlockRangeType i = Begin; i < End; ++i)
			Functor(i);
		return;
	}
	const size_t chunks = std::min<size_t>(total, static_cast<size_t>(workers) + 1);
	const size_t chunk_size = (total + chunks - 1) / chunks;
	xr_task_group group;
	for (size_t c = 1; c < chunks; ++c)
	{
		const size_t start_off = c * chunk_size;
		if (start_off >= total) break;
		const size_t end_off = std::min(total, start_off + chunk_size);
		group.run([Begin, start_off, end_off, &Functor]() {
			for (size_t k = start_off; k < end_off; ++k)
				Functor(static_cast<BlockRangeType>(Begin + static_cast<BlockRangeType>(k)));
		});
	}
	const size_t first_end = std::min(total, chunk_size);
	for (size_t k = 0; k < first_end; ++k)
		Functor(static_cast<BlockRangeType>(Begin + static_cast<BlockRangeType>(k)));
	group.wait();
}

template<typename Index, typename Body>
inline void xr_parallel_foreach(Index Begin, Index End, Body Functor)
{
	const auto count = std::distance(Begin, End);
	if (count <= 0) return;
	if constexpr (std::is_base_of_v<std::random_access_iterator_tag,
	                                typename std::iterator_traits<Index>::iterator_category>)
	{
		xr_parallel_for(static_cast<ptrdiff_t>(0), static_cast<ptrdiff_t>(count), [&](ptrdiff_t i) {
			Functor(*(Begin + i));
		});
	}
	else
	{
		for (Index it = Begin; it != End; ++it)
			Functor(*it);
	}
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
