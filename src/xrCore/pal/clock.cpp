#include "clock.h"

#include <chrono>
#include <thread>

namespace xray::pal
{

std::uint64_t monotonic_now_ns() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

std::uint64_t monotonic_now_ms() noexcept
{
    return monotonic_now_ns() / 1'000'000ULL;
}

void sleep_ms(std::uint32_t milliseconds) noexcept
{
    if (milliseconds == 0)
    {
        std::this_thread::yield();
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

void yield_thread() noexcept
{
    std::this_thread::yield();
}

} // namespace xray::pal
