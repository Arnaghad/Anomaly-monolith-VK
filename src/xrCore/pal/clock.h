#pragma once

#include <cstdint>

namespace xray::pal
{

constexpr std::uint64_t monotonic_frequency_hz() noexcept
{
    return 1'000'000'000ULL;
}

std::uint64_t monotonic_now_ns() noexcept;
std::uint64_t monotonic_now_ms() noexcept;
void sleep_ms(std::uint32_t milliseconds) noexcept;
void yield_thread() noexcept;

} // namespace xray::pal
