#pragma once

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace xrr::overlay_detail
{
inline bool is_empty_or_zero(std::string_view value)
{
    return value.empty() || value == "0";
}

inline std::string extract_vulkan_layer_library_path(std::string_view json_content)
{
    const std::string_view key = "\"library_path\"";
    auto pos = json_content.find(key);
    if (pos == std::string_view::npos)
        return {};
    pos = json_content.find(':', pos + key.size());
    if (pos == std::string_view::npos)
        return {};
    pos = json_content.find('"', pos + 1);
    if (pos == std::string_view::npos)
        return {};
    ++pos;

    std::string result;
    while (pos < json_content.size())
    {
        const char ch = json_content[pos++];
        if (ch == '"')
            return result;
        if (ch == '\\' && pos < json_content.size())
        {
            const char esc = json_content[pos++];
            if (esc == '/' || esc == '\\' || esc == '"')
                result.push_back(esc);
            else
            {
                result.push_back('\\');
                result.push_back(esc);
            }
            continue;
        }
        result.push_back(ch);
    }
    return {};
}

inline std::string posix_dirname(std::string_view path)
{
    while (path.size() > 1 && path.back() == '/')
        path.remove_suffix(1);
    const auto slash = path.rfind('/');
    if (slash == std::string_view::npos)
        return {};
    if (slash == 0)
        return "/";
    return std::string(path.substr(0, slash));
}

inline std::string prepend_colon_entry_if_missing(
    std::string_view existing,
    std::string_view entry,
    std::string_view needle)
{
    if (entry.empty())
        return std::string(existing);
    if (!needle.empty() && existing.find(needle) != std::string_view::npos)
        return std::string(existing);
    if (existing.empty())
        return std::string(entry);
    std::string out;
    out.reserve(entry.size() + 1 + existing.size());
    out.append(entry);
    out.push_back(':');
    out.append(existing);
    return out;
}

inline bool has_colon_entry(std::string_view existing, std::string_view entry)
{
    if (entry.empty())
        return false;
    std::size_t start = 0;
    while (start <= existing.size())
    {
        const std::size_t sep = existing.find(':', start);
        const std::size_t len = (sep == std::string_view::npos) ? (existing.size() - start) : (sep - start);
        if (existing.substr(start, len) == entry)
            return true;
        if (sep == std::string_view::npos)
            break;
        start = sep + 1;
    }
    return false;
}

inline std::string append_colon_entry_if_missing(
    std::string_view existing,
    std::string_view entry)
{
    if (entry.empty())
        return std::string(existing);
    if (has_colon_entry(existing, entry))
        return std::string(existing);
    if (existing.empty())
        return std::string(entry);
    std::string out;
    out.reserve(existing.size() + 1 + entry.size());
    out.append(existing);
    if (out.back() != ':')
        out.push_back(':');
    out.append(entry);
    return out;
}

inline std::string posix_path_to_wine_z_path(std::string_view posix_path)
{
    if (posix_path.empty())
        return {};
    std::string out;
    out.reserve(posix_path.size() + 2);
    if (posix_path.front() == '/')
        out.append("Z:");
    for (char ch : posix_path)
        out.push_back(ch == '/' ? '\\' : ch);
    return out;
}

struct SteamEnvUpdates
{
    std::optional<std::string> steam_app_id;
    std::optional<std::string> steam_game_id;
    std::optional<std::string> steam_overlay_game_id;
};

inline SteamEnvUpdates resolve_steam_env_values(
    std::string_view app_id,
    bool set_app_id,
    std::string_view cur_app,
    std::string_view cur_game,
    std::string_view cur_overlay)
{
    SteamEnvUpdates out;
    if (set_app_id && is_empty_or_zero(cur_app) && !app_id.empty())
        out.steam_app_id = std::string(app_id);

    std::string effective_game_id = is_empty_or_zero(cur_game) ? std::string{} : std::string(cur_game);
    if (effective_game_id.empty() && !app_id.empty())
    {
        effective_game_id = std::string(app_id);
        out.steam_game_id = effective_game_id;
    }

    if (is_empty_or_zero(cur_overlay))
    {
        if (!effective_game_id.empty())
            out.steam_overlay_game_id = effective_game_id;
        else if (!app_id.empty())
            out.steam_overlay_game_id = std::string(app_id);
    }
    return out;
}
} // namespace xrr::overlay_detail

#ifdef _WIN32
namespace xrr::wine_overlay
{
using WineSetUnixEnvFn = long(__cdecl*)(const char* var, const char* val);
using WineGetUnixEnvFn = long(__cdecl*)(const char* var, char* buf, unsigned int size);

inline constexpr long wine_status_success = 0L;
inline constexpr long wine_status_buffer_too_small = static_cast<long>(0xC0000023u);

struct WineEnvProcs
{
    bool is_wine = false;
    WineSetUnixEnvFn set_unix_env = nullptr;
    WineGetUnixEnvFn get_unix_env = nullptr;
};

inline const WineEnvProcs& wine_env_procs()
{
    static const WineEnvProcs procs = []() -> WineEnvProcs
    {
        WineEnvProcs p;
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll)
            return p;
        p.is_wine = GetProcAddress(ntdll, "wine_get_version") != nullptr;
        if (p.is_wine)
        {
            p.set_unix_env = reinterpret_cast<WineSetUnixEnvFn>(GetProcAddress(ntdll, "__wine_set_unix_env"));
            p.get_unix_env = reinterpret_cast<WineGetUnixEnvFn>(GetProcAddress(ntdll, "__wine_get_unix_env"));
        }
        return p;
    }();
    return procs;
}

inline bool is_running_under_wine()
{
    return wine_env_procs().is_wine;
}

inline std::string get_win_env(const char* name)
{
    if (!name || !*name)
        return {};
    DWORD needed = GetEnvironmentVariableA(name, nullptr, 0);
    if (needed == 0)
        return {};
    std::string buf(needed, '\0');
    DWORD written = GetEnvironmentVariableA(name, buf.data(), needed);
    if (written == 0 || written >= needed)
        return {};
    buf.resize(written);
    return buf;
}

inline std::string get_unix_env(const char* name)
{
    if (!name || !*name)
        return {};
    const auto& procs = wine_env_procs();
    if (!procs.is_wine || !procs.get_unix_env)
        return get_win_env(name);

    std::string buf(4096, '\0');
    long st = procs.get_unix_env(name, buf.data(), static_cast<unsigned int>(buf.size()));
    if (st == wine_status_buffer_too_small)
    {
        buf.assign(32768, '\0');
        st = procs.get_unix_env(name, buf.data(), static_cast<unsigned int>(buf.size()));
    }
    if (st != wine_status_success)
        return {};
    const std::size_t n = buf.find('\0');
    if (n != std::string::npos)
        buf.resize(n);
    return buf;
}

inline std::string get_env_prefer_unix(const char* name)
{
    const auto& procs = wine_env_procs();
    if (procs.is_wine && procs.get_unix_env)
    {
        std::string u = get_unix_env(name);
        if (!u.empty())
            return u;
    }
    return get_win_env(name);
}

inline void set_env_win_and_unix(const char* name, const char* val)
{
    if (!name || !*name)
        return;
    SetEnvironmentVariableA(name, val);
    _putenv_s(name, val ? val : "");
    const auto& procs = wine_env_procs();
    if (procs.is_wine && procs.set_unix_env)
        procs.set_unix_env(name, val);
}

inline bool has_linux_overlay_preloaded()
{
    if (!is_running_under_wine())
        return false;
    const std::string ld_preload = get_unix_env("LD_PRELOAD");
    if (ld_preload.find("gameoverlayrenderer.so") != std::string::npos)
        return true;
    const std::string wine_preload = get_unix_env("WINE_LD_PRELOAD");
    if (wine_preload.find("gameoverlayrenderer.so") != std::string::npos)
        return true;
    return false;
}

inline std::wstring utf8_to_wide_local(std::string_view utf8)
{
    if (utf8.empty())
        return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

inline bool wine_unix_file_exists(std::string_view posix_path)
{
    if (posix_path.empty())
        return false;
    const std::wstring wpath = utf8_to_wide_local(overlay_detail::posix_path_to_wine_z_path(posix_path));
    if (wpath.empty())
        return false;
    const DWORD attr = GetFileAttributesW(wpath.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

inline std::string read_wine_unix_file(std::string_view posix_path)
{
    if (posix_path.empty())
        return {};
    const std::wstring wpath = utf8_to_wide_local(overlay_detail::posix_path_to_wine_z_path(posix_path));
    if (wpath.empty())
        return {};
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    LARGE_INTEGER sz{};
    std::string out;
    if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 1024 * 1024)
    {
        out.resize(static_cast<std::size_t>(sz.QuadPart));
        DWORD read_bytes = 0;
        if (!ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read_bytes, nullptr))
            out.clear();
        else
            out.resize(read_bytes);
    }
    CloseHandle(h);
    return out;
}

inline std::string find_linux_overlay_so(std::string* out_manifest_dir = nullptr)
{
    if (out_manifest_dir)
        out_manifest_dir->clear();

    const std::string xdg_data_home = get_env_prefer_unix("XDG_DATA_HOME");
    const std::string home = get_env_prefer_unix("HOME");
    const std::string steam_compat_install = get_env_prefer_unix("STEAM_COMPAT_CLIENT_INSTALL_PATH");

    std::vector<std::string> manifest_candidates;
    if (!xdg_data_home.empty())
        manifest_candidates.push_back(xdg_data_home + "/vulkan/implicit_layer.d/steamoverlay_x86_64.json");
    if (!home.empty())
        manifest_candidates.push_back(home + "/.local/share/vulkan/implicit_layer.d/steamoverlay_x86_64.json");

    for (const auto& manifest : manifest_candidates)
    {
        if (!wine_unix_file_exists(manifest))
            continue;
        if (out_manifest_dir && out_manifest_dir->empty())
            *out_manifest_dir = overlay_detail::posix_dirname(manifest);

        const std::string json = read_wine_unix_file(manifest);
        const std::string lib_path = overlay_detail::extract_vulkan_layer_library_path(json);
        const std::string dir = overlay_detail::posix_dirname(lib_path);
        if (!dir.empty())
        {
            const std::string sibling = dir + "/gameoverlayrenderer.so";
            if (wine_unix_file_exists(sibling))
                return sibling;
        }
    }

    std::vector<std::string> so_candidates;
    if (!steam_compat_install.empty())
    {
        so_candidates.push_back(steam_compat_install + "/steamrt64/gameoverlayrenderer.so");
        so_candidates.push_back(steam_compat_install + "/ubuntu12_64/gameoverlayrenderer.so");
    }
    if (!home.empty())
    {
        so_candidates.push_back(home + "/.local/share/Steam/steamrt64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.steam/steam/steamrt64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.steam/steam/ubuntu12_64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.steam/debian-installation/steamrt64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.steam/debian-installation/ubuntu12_64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamrt64/gameoverlayrenderer.so");
        so_candidates.push_back(home + "/.var/app/com.valvesoftware.Steam/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so");
    }

    for (const auto& candidate : so_candidates)
    {
        if (wine_unix_file_exists(candidate))
            return candidate;
    }
    return {};
}

inline void ensure_vulkan_implicit_layer_path(std::string_view manifest_dir)
{
    if (manifest_dir.empty())
        return;
    const auto& procs = wine_env_procs();
    if (!procs.is_wine || !procs.set_unix_env)
        return;
    const std::string cur_implicit = get_unix_env("VK_IMPLICIT_LAYER_PATH");
    if (cur_implicit.empty())
        return;
    const std::string updated = overlay_detail::append_colon_entry_if_missing(cur_implicit, manifest_dir);
    if (updated != cur_implicit)
        procs.set_unix_env("VK_IMPLICIT_LAYER_PATH", updated.c_str());
}

inline bool prepare_env_for_steam_overlay(
    std::uint32_t app_id,
    bool set_app_id,
    bool inject_ld_preload_for_child)
{
    const std::string app_str = std::to_string(app_id);
    const std::string cur_app = get_env_prefer_unix("SteamAppId");
    const std::string cur_game = get_env_prefer_unix("SteamGameId");
    const std::string cur_overlay = get_env_prefer_unix("SteamOverlayGameId");

    const auto updates = overlay_detail::resolve_steam_env_values(
        app_str, set_app_id, cur_app, cur_game, cur_overlay);
    if (updates.steam_app_id)
        set_env_win_and_unix("SteamAppId", updates.steam_app_id->c_str());
    if (updates.steam_game_id)
        set_env_win_and_unix("SteamGameId", updates.steam_game_id->c_str());
    if (updates.steam_overlay_game_id)
        set_env_win_and_unix("SteamOverlayGameId", updates.steam_overlay_game_id->c_str());

    if (get_env_prefer_unix("DISABLE_VK_LAYER_VALVE_steam_overlay_1") != "1")
        set_env_win_and_unix("ENABLE_VK_LAYER_VALVE_steam_overlay_1", "1");

    const auto& procs = wine_env_procs();
    if (!procs.is_wine || !procs.set_unix_env)
        return false;

    std::string manifest_dir;
    const std::string overlay_so = find_linux_overlay_so(&manifest_dir);
    ensure_vulkan_implicit_layer_path(manifest_dir);

    if (inject_ld_preload_for_child && !has_linux_overlay_preloaded() && !overlay_so.empty())
    {
        const std::string cur_preload = get_unix_env("LD_PRELOAD");
        const std::string new_preload = overlay_detail::prepend_colon_entry_if_missing(
            cur_preload, overlay_so, "gameoverlayrenderer.so");
        procs.set_unix_env("LD_PRELOAD", new_preload.c_str());

        const std::string display = get_unix_env("DISPLAY");
        const std::string wine_drv = get_unix_env("WINE_GRAPHICS_DRIVER");
        const std::string wayland_layer = get_unix_env("WINE_WAYLAND_STEAM_OVERLAY_LAYER");
        if (!display.empty() && wine_drv == "wayland" && wayland_layer != "1")
            procs.set_unix_env("WINE_GRAPHICS_DRIVER", "x11");

        return true;
    }
    return false;
}
} // namespace xrr::wine_overlay
#endif
