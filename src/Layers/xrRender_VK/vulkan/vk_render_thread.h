#pragma once

#include "rhi/rhi_base.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>

namespace xray::render::vulkan
{

class vulkan_backend;

class XRAY_RENDER_VK_API vk_render_thread
{
public:
    vk_render_thread() = default;
    ~vk_render_thread();

    vk_render_thread(vk_render_thread const&) = delete;
    vk_render_thread& operator=(vk_render_thread const&) = delete;

    void start(vulkan_backend& backend);
    void stop() noexcept;

    bool is_running() const noexcept { return m_running.load(std::memory_order_acquire); }
    bool is_busy() const noexcept { return m_busy.load(std::memory_order_acquire); }
    bool is_render_thread() const noexcept;
    std::uint64_t thread_id() const noexcept { return m_thread_id.load(std::memory_order_acquire); }

    double wait_idle();
    void submit_frame(std::function<void()> job, double* out_wait_ms = nullptr);
    void check_error();

private:
    void worker_loop();

    vulkan_backend* m_backend = nullptr;
    std::thread m_thread;
    std::atomic<std::uint64_t> m_thread_id{0};
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_busy{false};

    std::mutex m_mutex;
    std::condition_variable m_work_cv;
    std::condition_variable m_done_cv;
    bool m_stop = false;
    bool m_has_job = false;
    std::uint64_t m_return_owner_tid = 0;
    std::function<void()> m_job;
    std::exception_ptr m_error;
};

} // namespace xray::render::vulkan
