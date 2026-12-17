#pragma once

#include <filesystem>
#include <string_view>

namespace xray::pal
{

bool resolve_path_case_insensitive_segments(
    const std::filesystem::path& root,
    std::string_view relative_path,
    std::filesystem::path& out_resolved
);

bool resolve_path_case_insensitive(
    const std::filesystem::path& requested,
    std::filesystem::path& out_resolved
);

void clear_case_insensitive_path_cache();

} // namespace xray::pal
