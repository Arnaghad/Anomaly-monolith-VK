#include "case_insensitive_path.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace xray::pal
{

namespace
{

std::mutex& cache_mutex()
{
    static std::mutex s_mutex;
    return s_mutex;
}

std::unordered_map<std::string, std::string>& resolved_path_cache()
{
    static std::unordered_map<std::string, std::string> s_cache;
    return s_cache;
}

std::string to_ascii_lower(std::string_view text)
{
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool ascii_iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

std::string path_to_utf8(const std::filesystem::path& p)
{
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path utf8_to_path(const std::string& s)
{
#if defined(__cpp_char8_t)
    return std::filesystem::path(reinterpret_cast<const char8_t*>(s.c_str()));
#else
    return std::filesystem::u8path(s);
#endif
}

std::string normalize_cache_key(const std::filesystem::path& dir, std::string_view leaf_lower)
{
    std::string key = to_ascii_lower(path_to_utf8(dir));
    std::replace(key.begin(), key.end(), '\\', '/');
    while (key.size() > 1 && key.back() == '/')
        key.pop_back();
    if (!key.empty() && key.back() != '/')
        key.push_back('/');
    key.append(leaf_lower);
    return key;
}

bool resolve_single_segment(
    const std::filesystem::path& current_dir,
    std::string_view segment,
    std::filesystem::path& out_next
)
{
    const std::string segment_lower = to_ascii_lower(segment);
    const std::string key = normalize_cache_key(current_dir, segment_lower);

    {
        std::lock_guard<std::mutex> lock(cache_mutex());
        const auto& cache = resolved_path_cache();
        if (const auto it = cache.find(key); it != cache.end())
        {
            std::filesystem::path cached = utf8_to_path(it->second);
            std::error_code ec;
            if (std::filesystem::exists(cached, ec))
            {
                out_next = std::move(cached);
                return true;
            }
        }
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(current_dir, ec))
        return false;

    for (const auto& entry : std::filesystem::directory_iterator(
             current_dir, std::filesystem::directory_options::skip_permission_denied, ec))
    {
        const std::string entry_name = path_to_utf8(entry.path().filename());
        if (ascii_iequals(entry_name, segment))
        {
            out_next = entry.path();
            const std::string resolved_utf8 = path_to_utf8(out_next);
            std::lock_guard<std::mutex> lock(cache_mutex());
            resolved_path_cache()[key] = resolved_utf8;
            return true;
        }
    }

    return false;
}

bool resolve_segments_backtracking(
    const std::filesystem::path& current,
    const std::vector<std::string>& segments_rev,
    std::size_t depth,
    std::filesystem::path& out_resolved
)
{
    if (depth == 0)
    {
        std::error_code ec;
        if (std::filesystem::exists(current, ec))
        {
            out_resolved = current;
            return true;
        }
        return false;
    }

    const std::string& seg = segments_rev[depth - 1];
    std::error_code ec;
    if (!std::filesystem::is_directory(current, ec))
        return false;

    for (const auto& entry : std::filesystem::directory_iterator(
             current, std::filesystem::directory_options::skip_permission_denied, ec))
    {
        const std::string entry_name = path_to_utf8(entry.path().filename());
        if (!ascii_iequals(entry_name, seg))
            continue;

        if (resolve_segments_backtracking(entry.path(), segments_rev, depth - 1, out_resolved))
            return true;
    }

    return false;
}

bool split_segments(std::string_view relative_path, std::vector<std::string>& out_segments)
{
    out_segments.clear();
    std::size_t start = 0;
    while (start < relative_path.size())
    {
        const std::size_t next = relative_path.find_first_of("/\\", start);
        const std::string_view token = (next == std::string_view::npos)
            ? relative_path.substr(start)
            : relative_path.substr(start, next - start);

        if (!token.empty() && token != ".")
        {
            if (token == "..")
            {
                return false;
            }
            out_segments.emplace_back(token);
        }

        if (next == std::string_view::npos)
            break;
        start = next + 1;
    }
    return !out_segments.empty();
}

} // namespace

bool resolve_path_case_insensitive_segments(
    const std::filesystem::path& root,
    std::string_view relative_path,
    std::filesystem::path& out_resolved
)
{
    std::error_code ec;
    if (!std::filesystem::exists(root, ec))
        return false;

    if (relative_path.empty())
    {
        out_resolved = root;
        return true;
    }

    std::vector<std::string> segments;
    if (!split_segments(relative_path, segments))
        return false;

    std::filesystem::path current = root;
    for (const auto& segment : segments)
    {
        std::filesystem::path next_path;
        if (!resolve_single_segment(current, segment, next_path))
            return false;
        current = std::move(next_path);
    }

    out_resolved = std::move(current);
    return true;
}

bool resolve_path_case_insensitive(
    const std::filesystem::path& requested,
    std::filesystem::path& out_resolved
)
{
    if (requested.empty())
        return false;

    std::string req_utf8 = path_to_utf8(requested);
    std::replace(req_utf8.begin(), req_utf8.end(), '\\', '/');
    const std::filesystem::path normalized_req = utf8_to_path(req_utf8);

    std::error_code ec;
    if (std::filesystem::exists(normalized_req, ec))
    {
        out_resolved = normalized_req;
        return true;
    }

    std::filesystem::path probe = normalized_req.lexically_normal();
    std::vector<std::string> trailing_segments;

    while (!probe.empty())
    {
        if (std::filesystem::exists(probe, ec))
            break;

        const std::string filename = path_to_utf8(probe.filename());
        if (!filename.empty() && filename != ".")
            trailing_segments.push_back(filename);

        const auto parent = probe.parent_path();
        if (parent == probe)
            break;
        probe = parent;
    }

    if (probe.empty() || !std::filesystem::exists(probe, ec))
        return false;

    std::filesystem::path current = probe;
    bool fast_ok = true;
    for (auto it = trailing_segments.rbegin(); it != trailing_segments.rend(); ++it)
    {
        std::filesystem::path next_path;
        if (!resolve_single_segment(current, *it, next_path))
        {
            fast_ok = false;
            break;
        }
        current = std::move(next_path);
    }

    if (fast_ok)
    {
        out_resolved = std::move(current);
        return true;
    }

    if (resolve_segments_backtracking(probe, trailing_segments, trailing_segments.size(), out_resolved))
        return true;

    while (!probe.empty())
    {
        const std::string filename = path_to_utf8(probe.filename());
        const auto parent = probe.parent_path();
        if (parent == probe)
            break;

        if (!filename.empty() && filename != ".")
            trailing_segments.push_back(filename);

        const std::filesystem::path search_dir = parent.empty() ? std::filesystem::path(".") : parent;
        if (resolve_segments_backtracking(search_dir, trailing_segments, trailing_segments.size(), out_resolved))
            return true;

        if (parent.empty())
            break;
        probe = parent;
    }

    return false;
}

void clear_case_insensitive_path_cache()
{
    std::lock_guard<std::mutex> lock(cache_mutex());
    resolved_path_cache().clear();
}

} // namespace xray::pal
