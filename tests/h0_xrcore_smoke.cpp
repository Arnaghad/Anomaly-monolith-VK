#include "xrCore.h"
#include "net/xrr_content.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

// Extern globals/hooks referenced by xrCore (normally defined in xrEngine / xrGame).
enum Console_mark : int;
bool is_console_mark(Console_mark) { return false; }
void printLuaStack() {}
XRCORE_API u32 build_id = 0;
XRCORE_API LPCSTR build_date = __DATE__;
int get_modded_exes_version() { return 0; }
xr_string get_modded_exes_version_string() { return "0.0-h0"; }
LPCSTR get_modded_exes_name() { return "monolith-vk"; }

static std::string make_readonly_fsgame(const fs::path& work_dir, const fs::path& anomaly_dir)
{
    fs::create_directories(work_dir / "appdata" / "logs");
    fs::path src_fsgame = anomaly_dir / "fsgame.ltx";
    fs::path dst_fsgame = work_dir / "fsgame.ltx";

    std::ifstream in(src_fsgame);
    if (!in)
    {
        std::cerr << "Failed to open " << src_fsgame << "\n";
        return {};
    }

    std::ofstream out(dst_fsgame, std::ios::trunc);
    std::string line;
    std::string root_str = anomaly_dir.string();
#ifdef _WIN32
    std::replace(root_str.begin(), root_str.end(), '/', '\\');
    if (!root_str.empty() && root_str.back() != '\\')
        root_str.push_back('\\');
    std::string appdata_str = (work_dir / "appdata").string() + "\\";
    std::replace(appdata_str.begin(), appdata_str.end(), '/', '\\');
#else
    if (!root_str.empty() && root_str.back() != '/')
        root_str.push_back('/');
    std::string appdata_str = (work_dir / "appdata").string() + "/";
#endif

    std::string out_path = dst_fsgame.string();
    out << "$fs_root$               = false \t| false\t| " << root_str << "\n";
    while (std::getline(in, line))
    {
        if (line.rfind("$app_data_root$", 0) == 0)
        {
            out << "$app_data_root$         = true \t| false\t| " << appdata_str << "\n";
        }
        else if (line.rfind("$fs_root$", 0) == 0)
        {
            continue;
        }
        else
        {
            out << line << "\n";
        }
    }
#ifdef _WIN32
    std::replace(out_path.begin(), out_path.end(), '/', '\\');
#endif
    return out_path;
}

static bool check_xrrazom_content(CInifile& system)
{
    string_path game_path;
    FS.update_path(game_path, "$game_config$", "game.ltx");
    const CInifile game(game_path, TRUE);
    auto host = xrr::make_content_hello(system, game, 1, "Host");
    if (!host)
    {
        std::cerr << host.error() << '\n';
        return false;
    }

    auto& language = system.r_section("string_table").Data;
    language.emplace_back().first = "language";
    language.back().second = "test_locale";
    const auto peer = xrr::make_content_hello(system, game, 2, "Guest");
    language.pop_back();
    if (!peer || xrr::check_hello(*host, *peer))
    {
        std::cerr << "A display locale change affected the xrRazom handshake\n";
        return false;
    }

    auto& alife = system.r_section("alife").Data;
    alife.emplace_back().first = "process_time";
    alife.back().second = "20001";
    const auto modified = xrr::make_content_hello(system, game, 2, "Guest");
    alife.pop_back();
    if (!modified || xrr::check_hello(*host, *modified) != xrr::HelloError::config_mismatch)
    {
        std::cerr << "A gameplay change was not detected\n";
        return false;
    }

    const auto& levels = game.r_section("levels").Data;
    auto& first_level = game.r_section(levels.front().first).Data;
    const auto offset = std::ranges::find_if(first_level, [](const auto& entry)
    {
        return entry.first.equal("offset");
    });
    if (offset == first_level.end())
        return false;
    const auto old_offset = offset->second;
    offset->second = "17,18,19";
    const auto changed_world = xrr::make_content_hello(system, game, 2, "Guest");
    offset->second = old_offset;
    if (!changed_world || xrr::check_hello(*host, *changed_world) != xrr::HelloError::world_mismatch)
    {
        std::cerr << "A level offset change was not detected\n";
        return false;
    }

    const auto wire = xrr::encode_hello(*host);
    if (!wire || !xrr::decode_hello(*wire))
        return false;
    std::cout << std::hex << "xrRazom config=" << host->config_crc << " tasks=" << host->task_crc
              << " world=" << host->world_crc << '\n';
    return true;
}

int main(int argc, char** argv)
{
    const bool xrrazom_content = argc == 2 && std::string_view(argv[1]) == "--xrrazom-content";
    fs::path anomaly_dir(ANOMALY_GAME_DIR);
    fs::path work_dir(TEST_WORK_DIR);
    if (xrrazom_content)
        work_dir /= "xrrazom-content";

    if (!fs::exists(anomaly_dir / "fsgame.ltx"))
    {
        std::cerr << "Anomaly directory not found at " << anomaly_dir << "\n";
        return 1;
    }

    std::string fsgame = make_readonly_fsgame(work_dir, anomaly_dir);
    if (fsgame.empty())
        return 2;

    Core._initialize("h0_xrcore_smoke", nullptr, TRUE, fsgame.c_str());

    if (!FS.exist("$game_config$", "system.ltx"))
    {
        std::cerr << "FAIL: $game_config$\\system.ltx not found via XDB mount\n";
        Core._destroy();
        return 3;
    }

    string_path sys_path;
    FS.update_path(sys_path, "$game_config$", "system.ltx");
    CInifile ini(sys_path, TRUE, TRUE, FALSE);

    if (xrrazom_content)
    {
        const bool passed = check_xrrazom_content(ini);
        Core._destroy();
        return passed ? 0 : 5;
    }

    if (!ini.section_exist("actor") || !ini.section_exist("stalker") || !ini.section_exist("wpn_ak74"))
    {
        std::cerr << "FAIL: expected sections missing in system.ltx (count=" << ini.sections().size() << ")\n";
        Core._destroy();
        return 4;
    }

    float max_weight = ini.line_exist("actor", "max_walk_weight")
        ? ini.r_float("actor", "max_walk_weight")
        : (ini.line_exist("actor_condition", "max_walk_weight")
            ? ini.r_float("actor_condition", "max_walk_weight")
            : ini.r_float("actor", "ph_mass"));
    LPCSTR ak_inv_name = ini.r_string("wpn_ak74", "inv_name");

    std::cout << "PASS h0_xrcore_smoke: sections=" << ini.sections().size()
              << " walk_or_mass=" << max_weight
              << " wpn_ak74.inv_name=" << (ak_inv_name ? ak_inv_name : "<null>") << "\n";

    Core._destroy();
    return 0;
}
