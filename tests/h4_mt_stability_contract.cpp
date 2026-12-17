#include <atomic>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

template <typename T>
using xalloc = std::allocator<T>;

#include "_thread_types.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_platform_surface.h"

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h4_mt_stability_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void test_bounded_pool_and_nested_waits()
{
    auto& pool = xr_detail::BoundedThreadPool::instance();
    u32 const workers = pool.worker_count();
    check(workers >= 2 && workers <= 16, "BoundedThreadPool worker_count must be in [2, 16]");

    // 1. High task count burst: verify zero thread explosion and exact execution count.
    {
        constexpr int k_tasks = 4000;
        std::atomic<int> sum{0};
        std::mutex id_mtx;
        std::set<std::thread::id> seen_threads;

        xr_task_group group;
        for (int i = 1; i <= k_tasks; ++i)
        {
            group.run([i, &sum, &id_mtx, &seen_threads]()
            {
                sum.fetch_add(i, std::memory_order_relaxed);
                if ((i & 63) == 0)
                {
                    std::lock_guard<std::mutex> lk(id_mtx);
                    seen_threads.insert(std::this_thread::get_id());
                }
            });
        }
        group.wait();

        int const expected = k_tasks * (k_tasks + 1) / 2;
        check(sum.load() == expected, "All 4000 tasks in xr_task_group must execute exactly once");
        check(seen_threads.size() <= static_cast<size_t>(workers) + 1u,
            "BoundedThreadPool must not spawn unbounded threads");
    }

    // 2. Deeply nested reentrant xr_task_group::wait() (more outer tasks than workers) must never deadlock.
    {
        constexpr int k_outer = 48;
        constexpr int k_mid = 8;
        constexpr int k_inner = 4;
        std::atomic<int> executed{0};

        xr_task_group outer;
        for (int o = 0; o < k_outer; ++o)
        {
            outer.run([&executed]()
            {
                xr_task_group mid;
                for (int m = 0; m < k_mid; ++m)
                {
                    mid.run([&executed]()
                    {
                        xr_task_group inner;
                        for (int k = 0; k < k_inner; ++k)
                        {
                            inner.run([&executed]()
                            {
                                executed.fetch_add(1, std::memory_order_relaxed);
                            });
                        }
                        inner.wait();
                    });
                }
                mid.wait();
            });
        }
        outer.wait();

        check(executed.load() == k_outer * k_mid * k_inner,
            "Nested 3-level xr_task_group::wait() must complete without deadlock");
    }

    // 3. xr_parallel_for and xr_parallel_foreach correctness.
    {
        constexpr size_t k_n = 8192;
        std::vector<int> values(k_n, 0);
        xr_parallel_for(size_t(0), k_n, [&](size_t idx)
        {
            values[idx] = static_cast<int>(idx * 3u + 1u);
        });
        for (size_t i = 0; i < k_n; ++i)
            check(values[i] == static_cast<int>(i * 3u + 1u), "xr_parallel_for value mismatch");

        xr_parallel_foreach(values.begin(), values.end(), [](int& v)
        {
            v += 7;
        });
        for (size_t i = 0; i < k_n; ++i)
            check(values[i] == static_cast<int>(i * 3u + 8u), "xr_parallel_foreach value mismatch");
    }

    // 4. Exception propagation out of xr_task_group::wait() across both worker and caller threads.
    for (int iter = 0; iter < 20; ++iter)
    {
        bool caught = false;
        try
        {
            xr_task_group group;
            for (int j = 0; j < 4; ++j)
                group.run([]() {});
            group.run([]() { throw std::runtime_error("h4_mt_expected_error"); });
            group.wait();
        }
        catch (std::runtime_error const& e)
        {
            caught = (std::string(e.what()) == "h4_mt_expected_error");
        }
        check(caught, "xr_task_group::wait() must propagate task exceptions");
    }
}

void test_concurrent_texture_manager()
{
    auto surface = xray::pal::native_surface_handle::from_offscreen(401);
    vulkan::surface_adapter::set_surface_extent(surface, 128, 128);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    std::array<u8, 16> const rgba = {
        255, 64, 32, 255,  32, 255, 64, 255,
        64, 32, 255, 255,  255, 255, 255, 255
    };

    // Pre-seed shared keys
    std::array<vulkan::managed_texture, 4> seeded;
    for (size_t i = 0; i < seeded.size(); ++i)
    {
        seeded[i] = textures.create_rgba8_2d("shared/tex_" + std::to_string(i), 2, 2, rgba.data(), false);
        check(seeded[i].handle != RHI_INVALID_HANDLE, "Seeded shared texture valid");
    }

    constexpr int k_threads = 8;
    constexpr int k_iters = 40;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(k_threads);

    for (int t = 0; t < k_threads; ++t)
    {
        threads.emplace_back([t, &textures, &seeded, &rgba, &failures]()
        {
            try
            {
                for (int i = 0; i < k_iters; ++i)
                {
                    // Concurrent cache hits on shared keys (mixed slashes/case)
                    size_t const shared_idx = static_cast<size_t>((t + i) % 4);
                    std::string const key = (i & 1)
                        ? ("SHARED\\Tex_" + std::to_string(shared_idx))
                        : ("shared/tex_" + std::to_string(shared_idx));
                    vulkan::managed_texture found;
                    if (!textures.find_cached(key, found) || found.handle != seeded[shared_idx].handle)
                    {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }

                    // Concurrent create on shared key (idempotent cache return)
                    auto same = textures.create_rgba8_2d(key, 2, 2, rgba.data(), false);
                    if (same.handle != seeded[shared_idx].handle)
                    {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        return;
                    }

                    // Concurrent create + lookup + destroy of thread-local textures
                    if ((i & 7) == 0)
                    {
                        std::string const uniq = "worker_" + std::to_string(t) + "/tmp_" + std::to_string(i);
                        auto created = textures.create_rgba8_2d(uniq, 2, 2, rgba.data(), false);
                        if (created.handle == RHI_INVALID_HANDLE)
                        {
                            failures.fetch_add(1, std::memory_order_relaxed);
                            return;
                        }
                        vulkan::managed_texture lookup;
                        if (!textures.find_cached(uniq, lookup) || lookup.handle != created.handle)
                        {
                            failures.fetch_add(1, std::memory_order_relaxed);
                            return;
                        }
                        textures.destroy_texture(created.handle);
                    }
                }
            }
            catch (...)
            {
                failures.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    for (auto& th : threads)
        th.join();

    check(failures.load() == 0, "Concurrent vk_texture_manager access must have zero races or failures");

    textures.shutdown();
    backend.shutdown();
}

} // namespace

int main()
{
    test_bounded_pool_and_nested_waits();
    test_concurrent_texture_manager();
    std::printf("[PASS] h4_mt_stability_contract\n");
    return 0;
}
