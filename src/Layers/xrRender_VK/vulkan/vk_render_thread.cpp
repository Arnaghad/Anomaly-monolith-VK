#include "vulkan/vk_render_thread.h"
#include "vulkan/vulkan_backend.h"
#include "pal/os.h"
#include "pal/sync.h"

#include <chrono>
#include <stdexcept>
#include <utility>

namespace xray::render::vulkan
{

vk_render_thread::~vk_render_thread()
{
    stop();
}

void vk_render_thread::start(vulkan_backend& backend)
{
    stop();
    m_backend = &backend;
    m_stop = false;
    m_has_job = false;
    m_error = nullptr;
    m_return_owner_tid = 0;
    m_job = {};
    m_thread_id.store(0, std::memory_order_release);
    m_busy.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);

    m_thread = std::thread(&vk_render_thread::worker_loop, this);

    std::unique_lock<std::mutex> lock(m_mutex);
    m_done_cv.wait(lock, [this]() { return m_thread_id.load(std::memory_order_acquire) != 0 || !m_running.load(std::memory_order_acquire); });
}

void vk_render_thread::stop() noexcept
{
    if (!m_thread.joinable())
    {
        m_running.store(false, std::memory_order_release);
        m_busy.store(false, std::memory_order_release);
        m_thread_id.store(0, std::memory_order_release);
        m_backend = nullptr;
        return;
    }

    try
    {
        wait_idle();
    }
    catch (...)
    {
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }
    m_work_cv.notify_all();
    m_thread.join();

    m_running.store(false, std::memory_order_release);
    m_busy.store(false, std::memory_order_release);
    m_thread_id.store(0, std::memory_order_release);
    m_stop = false;
    m_has_job = false;
    m_job = {};
    m_error = nullptr;
    m_return_owner_tid = 0;
    m_backend = nullptr;
}

bool vk_render_thread::is_render_thread() const noexcept
{
    std::uint64_t const tid = m_thread_id.load(std::memory_order_acquire);
    return m_running.load(std::memory_order_acquire) && tid != 0 && pal::current_thread_id() == tid;
}

double vk_render_thread::wait_idle()
{
    if (!m_running.load(std::memory_order_acquire) || is_render_thread() || !m_busy.load(std::memory_order_acquire))
        return 0.0;

    std::unique_lock<std::mutex> lock(m_mutex);
    double waited_ms = 0.0;
    if (m_has_job)
    {
        auto const t0 = std::chrono::steady_clock::now();
        m_done_cv.wait(lock, [this]() { return !m_has_job; });
        waited_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return waited_ms;
}

void vk_render_thread::check_error()
{
    std::exception_ptr err;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        err = std::exchange(m_error, nullptr);
    }
    if (err)
        std::rethrow_exception(err);
}

void vk_render_thread::submit_frame(std::function<void()> job, double* out_wait_ms)
{
    if (!m_running.load(std::memory_order_acquire) || !m_backend)
        throw std::runtime_error("Render thread is not running");
    if (is_render_thread())
        throw std::runtime_error("Render thread cannot submit a frame to itself");

    double waited_ms = 0.0;
    std::exception_ptr prev_error;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_has_job)
        {
            auto const t0 = std::chrono::steady_clock::now();
            m_done_cv.wait(lock, [this]() { return !m_has_job; });
            waited_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        prev_error = std::exchange(m_error, nullptr);
        if (prev_error)
        {
            if (out_wait_ms)
                *out_wait_ms = waited_ms;
            std::rethrow_exception(prev_error);
        }
        m_return_owner_tid = pal::current_thread_id();
        m_backend->set_owner_thread(m_thread_id.load(std::memory_order_acquire));
        m_job = std::move(job);
        m_has_job = true;
        m_busy.store(true, std::memory_order_release);
    }
    if (out_wait_ms)
        *out_wait_ms = waited_ms;
    m_work_cv.notify_one();
}

void vk_render_thread::worker_loop()
{
    pal::set_current_thread_name("xrRenderVK");
    pal::pin_current_thread_to_performance_cores(true);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_thread_id.store(pal::current_thread_id(), std::memory_order_release);
    }
    m_done_cv.notify_all();

    for (;;)
    {
        std::function<void()> job;
        std::uint64_t return_tid = 0;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_work_cv.wait(lock, [this]() { return m_stop || m_has_job; });
            if (m_stop && !m_has_job)
                break;
            job = std::move(m_job);
            return_tid = m_return_owner_tid;
        }

        std::exception_ptr err;
        try
        {
            if (job)
                job();
        }
        catch (...)
        {
            err = std::current_exception();
        }
        job = {};

        // Restore Vulkan owner-thread identity before signaling completion so
        // lock-free wait_idle() callers observe the restored owner immediately.
        if (m_backend && return_tid != 0)
            m_backend->set_owner_thread(return_tid);

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (err && !m_error)
                m_error = err;
            m_has_job = false;
            m_return_owner_tid = 0;
            m_busy.store(false, std::memory_order_release);
        }
        m_done_cv.notify_all();
    }
}

} // namespace xray::render::vulkan
