#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;

namespace
{

constexpr const char* kSteamCopAppId = "41700";

std::string trim_ascii(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return std::string(s);
}

std::string to_lower_ascii(std::string_view s)
{
    std::string out(s);
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool parse_ltx_bool_line(std::string_view line, std::string_view key, bool& out_val)
{
    const std::string trimmed = trim_ascii(line);
    if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#')
        return false;
    if (trimmed.size() < key.size() || to_lower_ascii(std::string_view(trimmed).substr(0, key.size())) != key)
        return false;
    if (trimmed.size() == key.size() || !std::isspace(static_cast<unsigned char>(trimmed[key.size()])))
        return false;
    const std::string val = to_lower_ascii(trim_ascii(std::string_view(trimmed).substr(key.size())));
    if (val == "on" || val == "1" || val == "true")
    {
        out_val = true;
        return true;
    }
    if (val == "off" || val == "0" || val == "false")
    {
        out_val = false;
        return true;
    }
    return false;
}

bool should_enable_steam_overlay(const fs::path& root_dir, int argc, char** argv)
{
    if (const char* drv = std::getenv("SDL_VIDEODRIVER"); drv && std::strcmp(drv, "dummy") == 0)
        return false;
    if (const char* app = std::getenv("SteamAppId"); app && *app)
        return true;
    if (const char* game = std::getenv("SteamGameId"); game && *game)
        return true;

    std::string ltx_name = "user.ltx";
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::strcmp(argv[i], "-ltx") == 0 && argv[i + 1] && argv[i + 1][0])
            ltx_name = argv[i + 1];
    }
    std::error_code ec;
    fs::path ltx_path = root_dir / "appdata" / ltx_name;
    if (!fs::is_regular_file(ltx_path, ec))
        ltx_path = root_dir / ltx_name;
    if (!fs::is_regular_file(ltx_path, ec))
        return false;

    std::ifstream in(ltx_path);
    if (!in)
        return false;
    bool online = true;
    bool steam = false;
    std::string line;
    while (std::getline(in, line))
    {
        parse_ltx_bool_line(line, "xrr_online", online);
        parse_ltx_bool_line(line, "xrr_steam", steam);
    }
    return online && steam;
}

std::string extract_json_library_path(const fs::path& json_path)
{
    std::ifstream in(json_path);
    if (!in)
        return {};
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string key = "\"library_path\"";
    auto pos = content.find(key);
    if (pos == std::string::npos)
        return {};
    pos = content.find(':', pos + key.size());
    if (pos == std::string::npos)
        return {};
    pos = content.find('"', pos + 1);
    if (pos == std::string::npos)
        return {};
    const auto end = content.find('"', pos + 1);
    if (end == std::string::npos || end <= pos + 1)
        return {};
    return content.substr(pos + 1, end - pos - 1);
}

std::string find_steam_overlay_so()
{
    const char* home_env = std::getenv("HOME");
    if (!home_env || !*home_env)
        return {};
    const fs::path home(home_env);
    std::error_code ec;

    const fs::path manifest = home / ".local/share/vulkan/implicit_layer.d/steamoverlay_x86_64.json";
    if (fs::is_regular_file(manifest, ec))
    {
        const std::string lib_path = extract_json_library_path(manifest);
        if (!lib_path.empty())
        {
            const fs::path sibling = fs::path(lib_path).parent_path() / "gameoverlayrenderer.so";
            if (fs::is_regular_file(sibling, ec))
                return sibling.string();
        }
    }

    const fs::path candidates[]{
        home / ".local/share/Steam/steamrt64/gameoverlayrenderer.so",
        home / ".local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
        home / ".steam/steam/steamrt64/gameoverlayrenderer.so",
        home / ".steam/steam/ubuntu12_64/gameoverlayrenderer.so",
        home / ".steam/debian-installation/steamrt64/gameoverlayrenderer.so",
        home / ".steam/debian-installation/ubuntu12_64/gameoverlayrenderer.so",
        home / ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamrt64/gameoverlayrenderer.so",
        home / ".var/app/com.valvesoftware.Steam/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
    };
    for (const auto& candidate : candidates)
    {
        if (fs::is_regular_file(candidate, ec))
            return candidate.string();
    }
    return {};
}

void bootstrap_steam_overlay_env(const fs::path& root_dir, int argc, char** argv)
{
    if (!should_enable_steam_overlay(root_dir, argc, argv))
        return;

    auto set_if_empty = [](const char* key, const char* value)
    {
        const char* cur = std::getenv(key);
        if (!cur || !*cur)
            ::setenv(key, value, 1);
    };
    set_if_empty("SteamAppId", kSteamCopAppId);
    set_if_empty("SteamGameId", kSteamCopAppId);
    set_if_empty("SteamOverlayGameId", kSteamCopAppId);

    const char* disabled = std::getenv("DISABLE_VK_LAYER_VALVE_steam_overlay_1");
    if (!disabled || std::strcmp(disabled, "1") != 0)
        ::setenv("ENABLE_VK_LAYER_VALVE_steam_overlay_1", "1", 1);

    const char* cur_preload = std::getenv("LD_PRELOAD");
    std::string preload = cur_preload ? cur_preload : "";
    if (preload.find("gameoverlayrenderer.so") == std::string::npos)
    {
        const std::string overlay_so = find_steam_overlay_so();
        if (!overlay_so.empty())
        {
            if (preload.empty())
                preload = overlay_so;
            else
                preload = overlay_so + ":" + preload;
            ::setenv("LD_PRELOAD", preload.c_str(), 1);
        }
    }

    const char* sdl_drv = std::getenv("SDL_VIDEODRIVER");
    const char* display = std::getenv("DISPLAY");
    if ((!sdl_drv || !*sdl_drv) && display && *display &&
        preload.find("gameoverlayrenderer.so") != std::string::npos)
    {
        // Steam's gameoverlayrenderer.so hooks X11 input (XNextEvent); XWayland gives full Shift+Tab & mouse capture.
        ::setenv("SDL_VIDEODRIVER", "x11", 1);
    }
    ::setenv("XRAY_STEAM_OVERLAY_BOOTSTRAPPED", "1", 1);
}

fs::path resolve_self_path(const char* argv0)
{
    std::vector<char> buf(4096, '\0');
    for (;;)
    {
        const ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
        if (len < 0)
            break;
        if (static_cast<std::size_t>(len) < buf.size() - 1)
        {
            buf[static_cast<std::size_t>(len)] = '\0';
            return fs::path(buf.data());
        }
        buf.resize(buf.size() * 2, '\0');
    }
    if (argv0 && *argv0)
        return fs::weakly_canonical(fs::path(argv0));
    return fs::current_path();
}

bool is_renderer_flag(const char* arg)
{
    if (!arg)
        return false;
    return std::strcmp(arg, "-r5") == 0 ||
           std::strcmp(arg, "-r4") == 0 ||
           std::strcmp(arg, "-r2a") == 0 ||
           std::strcmp(arg, "-r2") == 0 ||
           std::strcmp(arg, "-r1") == 0;
}

} // namespace

int main(int argc, char** argv)
{
    const fs::path self_path = resolve_self_path(argc > 0 ? argv[0] : nullptr);
    const fs::path root_dir = self_path.parent_path();

    if (::chdir(root_dir.c_str()) != 0)
    {
        std::fprintf(stderr, "AnomalyVK: failed to chdir to '%s': %s\n", root_dir.c_str(), std::strerror(errno));
        return 1;
    }

    const fs::path bin_dir = root_dir / "bin";
    const fs::path engine_path = bin_dir / "xrEngine";
    if (::access(engine_path.c_str(), X_OK) != 0)
    {
        std::fprintf(stderr, "AnomalyVK: engine binary is missing or not executable: '%s' (%s)\n",
                     engine_path.c_str(), std::strerror(errno));
        return 1;
    }

    std::string ld_library_path = bin_dir.string();
    if (const char* existing_ld = std::getenv("LD_LIBRARY_PATH"); existing_ld && *existing_ld)
    {
        ld_library_path.push_back(':');
        ld_library_path.append(existing_ld);
    }
    ::setenv("LD_LIBRARY_PATH", ld_library_path.c_str(), 1);
    bootstrap_steam_overlay_env(root_dir, argc, argv);

    bool has_renderer_flag = false;
    for (int i = 1; i < argc; ++i)
    {
        if (is_renderer_flag(argv[i]))
        {
            has_renderer_flag = true;
            break;
        }
    }

    std::string engine_str = engine_path.string();
    std::string default_r5 = "-r5";

    std::vector<char*> exec_argv;
    exec_argv.reserve(static_cast<std::size_t>(argc) + 2);
    exec_argv.push_back(engine_str.data());
    if (!has_renderer_flag)
        exec_argv.push_back(default_r5.data());
    for (int i = 1; i < argc; ++i)
        exec_argv.push_back(argv[i]);
    exec_argv.push_back(nullptr);

    ::execv(engine_str.c_str(), exec_argv.data());
    std::perror("AnomalyVK: execv failed");
    return 127;
}
