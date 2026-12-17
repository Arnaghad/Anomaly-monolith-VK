#pragma once

#include <cstddef>
#include <string>

namespace xray::pal
{

bool is_debugger_present() noexcept;
void debug_break() noexcept;
void output_debug_string(const char* text) noexcept;
std::string capture_stack_trace(std::size_t skip_frames = 1, std::size_t max_frames = 64);
bool write_crash_report(const char* report_path, const char* reason);

} // namespace xray::pal
