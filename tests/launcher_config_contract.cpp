#include "launcher_config.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using namespace xray::launcher;

#define CHECK(cond)                                                                           \
    do                                                                                        \
    {                                                                                         \
        if (!(cond))                                                                          \
        {                                                                                     \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n";      \
            return 1;                                                                         \
        }                                                                                     \
    } while (0)

namespace
{

struct ScopedTempDir
{
    fs::path path;

    ScopedTempDir()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("monolith_launcher_test_" + std::to_string(stamp));
        fs::create_directories(path);
    }

    ~ScopedTempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string read_all(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool write_all(const fs::path& p, const std::string& content)
{
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

} // namespace

int main()
{
    ScopedTempDir tmp;

    // 1. Round-trip save & load for VulkanR5 and DirectX11R4 + CPU v3/baseline exe mapping
    {
        LauncherSettings s;
        s.renderer = RendererMode::VulkanR5;
        s.avx_support = true;
        s.screen_mode = ScreenMode::Borderless;
        s.width = 1920;
        s.height = 1080;
        s.debug_mode = true;
        s.shadow_map_index = 3;
        s.sound_fix = true;
        s.prefetch_sounds = true;
        s.r5_render_thread = false;

        CHECK(save_launcher_cfg(tmp.path, s, true));

        LauncherSettings loaded;
        CHECK(load_launcher_cfg(tmp.path, loaded));
        CHECK(loaded.renderer == RendererMode::VulkanR5);
        CHECK(loaded.avx_support == true);
        CHECK(loaded.screen_mode == ScreenMode::Borderless);
        CHECK(loaded.width == 1920);
        CHECK(loaded.height == 1080);
        CHECK(loaded.debug_mode == true);
        CHECK(loaded.shadow_map_index == 3);
        CHECK(loaded.sound_fix == true);
        CHECK(loaded.prefetch_sounds == true);
        CHECK(loaded.r5_render_thread == false);

        CHECK(build_commandline(loaded) == "-r5 -smap3072 -dbg -prefetch_sounds");
        CHECK(target_engine_exe_name(RendererMode::VulkanR5, true) == "AnomalyVK.exe");
        CHECK(target_engine_exe_name(RendererMode::VulkanR5, false) == "AnomalyVK.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX11R4, true) == "AnomalyDX11AVX.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX11R4, false) == "AnomalyDX11.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX10R3, true) == "AnomalyDX10AVX.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX10R3, false) == "AnomalyDX10.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX9R2, true) == "AnomalyDX9AVX.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX9R2, false) == "AnomalyDX9.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX8R1, true) == "AnomalyDX8AVX.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX8R1, false) == "AnomalyDX8.exe");

        CHECK(effective_avx_support(true, true) == true);
        CHECK(effective_avx_support(true, false) == false);
        CHECK(effective_avx_support(false, true) == false);
        CHECK(target_engine_exe_name(RendererMode::DirectX9R2, effective_avx_support(true, false)) == "AnomalyDX9.exe");
        CHECK(target_engine_exe_name(RendererMode::DirectX9R2, effective_avx_support(true, true)) == "AnomalyDX9AVX.exe");
    }

    // 1b. Round-trip save & load for DX8/DX9/DX10 legacy renderers + no stale -r5 in commandline.txt
    {
        for (auto mode : {RendererMode::DirectX8R1, RendererMode::DirectX9R2, RendererMode::DirectX10R3})
        {
            std::error_code ec;
            fs::remove(tmp.path / "appdata" / "user.ltx", ec);

            LauncherSettings s;
            s.renderer = mode;
            s.avx_support = false;
            s.shadow_map_index = 2;
            CHECK(save_launcher_cfg(tmp.path, s, true));
            LauncherSettings loaded;
            CHECK(load_launcher_cfg(tmp.path, loaded));
            CHECK(loaded.renderer == mode);
            CHECK(loaded.avx_support == false);
            const std::string cmd = build_commandline(loaded);
            CHECK(cmd == "-smap2560");
            CHECK(cmd.find("-r5") == std::string::npos);
            CHECK(write_commandline_txt(tmp.path, loaded, true));
            CHECK(read_all(tmp.path / "commandline.txt") == "-smap2560\r\n");

            CHECK(update_user_ltx(tmp.path, loaded));
            const std::string ltx = read_all(tmp.path / "appdata" / "user.ltx");
            if (mode == RendererMode::DirectX8R1)
                CHECK(ltx.find("renderer renderer_r1") != std::string::npos);
            else if (mode == RendererMode::DirectX9R2)
                CHECK(ltx.find("renderer renderer_r2.5") != std::string::npos);
            else
                CHECK(ltx.find("renderer renderer_r3") != std::string::npos);
        }
    }

    // 1c. DX9 preserves existing R2a/R2 sub-mode unless reset_gfx_settings is requested
    {
        CHECK(write_all(tmp.path / "appdata" / "user.ltx",
                        "bind forward kW\r\n"
                        "renderer renderer_r2a\r\n"));
        LauncherSettings s;
        s.renderer = RendererMode::DirectX9R2;
        s.reset_gfx_settings = false;
        CHECK(update_user_ltx(tmp.path, s));
        std::string ltx = read_all(tmp.path / "appdata" / "user.ltx");
        CHECK(ltx.find("renderer renderer_r2a") != std::string::npos);
        CHECK(ltx.find("bind forward kW") != std::string::npos);

        CHECK(write_all(tmp.path / "appdata" / "user.ltx",
                        "bind forward kW\r\n"
                        "renderer renderer_r2\r\n"));
        CHECK(update_user_ltx(tmp.path, s));
        ltx = read_all(tmp.path / "appdata" / "user.ltx");
        CHECK(ltx.find("renderer renderer_r2\r\n") != std::string::npos);

        // With reset_gfx_settings, DX9 returns to default renderer_r2.5
        s.reset_gfx_settings = true;
        CHECK(update_user_ltx(tmp.path, s));
        ltx = read_all(tmp.path / "appdata" / "user.ltx");
        CHECK(ltx.find("renderer renderer_r2.5") != std::string::npos);
    }

    // 2. Parse original 9-line AnomalyLauncher.cfg and re-save round-trip
    {
        CHECK(write_all(tmp.path / "AnomalyLauncher.cfg",
                        "DX11\r\nAVX\r\n0\r\n2560\r\n1440\r\nNODBG\r\n4\r\nNOSNDFIX\r\nNOSNDPREFETCH\r\n"));

        LauncherSettings loaded;
        CHECK(load_launcher_cfg(tmp.path, loaded));
        CHECK(loaded.renderer == RendererMode::DirectX11R4);
        CHECK(loaded.avx_support == true);
        CHECK(loaded.screen_mode == ScreenMode::Borderless);
        CHECK(loaded.width == 2560);
        CHECK(loaded.height == 1440);
        CHECK(loaded.debug_mode == false);
        CHECK(loaded.shadow_map_index == 4);
        CHECK(loaded.sound_fix == false);
        CHECK(loaded.prefetch_sounds == false);
        CHECK(loaded.r5_render_thread == true);

        CHECK(build_commandline(loaded) == "-r4 -smap4096");
        CHECK(write_commandline_txt(tmp.path, loaded, false));
        CHECK(read_all(tmp.path / "commandline.txt") == "-r4 -smap4096\n");
        CHECK(save_launcher_cfg(tmp.path, loaded, true));
        LauncherSettings reloaded;
        CHECK(load_launcher_cfg(tmp.path, reloaded));
        CHECK(reloaded.renderer == RendererMode::DirectX11R4);
        CHECK(reloaded.screen_mode == ScreenMode::Borderless);
    }

    // 3. Targeted user.ltx update preserves keybinds and resets r1_*..r5_* / r__* / rs_* keys
    {
        CHECK(write_all(tmp.path / "appdata" / "user.ltx",
                        "bind forward kW\r\n"
                        "renderer renderer_r4\r\n"
                        "r1_detail_textures on\r\n"
                        "r2_sun on\r\n"
                        "r3_msaa 2x\r\n"
                        "r4_hud_dyn_shadows on\r\n"
                        "r5_taa on\r\n"
                        "r__detail_radius 120\r\n"
                        "vid_mode 1280x720\r\n"
                        "rs_screenmode windowed\r\n"
                        "r5_render_thread 0\r\n"));

        LauncherSettings s;
        s.renderer = RendererMode::VulkanR5;
        s.width = 2560;
        s.height = 1440;
        s.screen_mode = ScreenMode::Borderless;
        s.r5_render_thread = true;
        s.reset_gfx_settings = false;

        CHECK(update_user_ltx(tmp.path, s));
        const std::string updated = read_all(tmp.path / "appdata" / "user.ltx");
        CHECK(updated.find("bind forward kW") != std::string::npos);
        CHECK(updated.find("r1_detail_textures on") != std::string::npos);
        CHECK(updated.find("r2_sun on") != std::string::npos);
        CHECK(updated.find("renderer renderer_r5") != std::string::npos);
        CHECK(updated.find("vid_mode 2560x1440") != std::string::npos);
        CHECK(updated.find("rs_screenmode borderless") != std::string::npos);
        CHECK(updated.find("rs_fullscreen off") != std::string::npos);
        CHECK(updated.find("rs_borderless 1") != std::string::npos);
        CHECK(updated.find("r5_render_thread 1") != std::string::npos);

        // Reset graphics settings removes r1_..r5_, r__ keys while keeping bind forward kW
        s.reset_gfx_settings = true;
        CHECK(update_user_ltx(tmp.path, s));
        const std::string reset_txt = read_all(tmp.path / "appdata" / "user.ltx");
        CHECK(reset_txt.find("bind forward kW") != std::string::npos);
        CHECK(reset_txt.find("r1_detail_textures") == std::string::npos);
        CHECK(reset_txt.find("r2_sun") == std::string::npos);
        CHECK(reset_txt.find("r3_msaa") == std::string::npos);
        CHECK(reset_txt.find("r4_hud_dyn_shadows") == std::string::npos);
        CHECK(reset_txt.find("r5_taa") == std::string::npos);
        CHECK(reset_txt.find("r__detail_radius") == std::string::npos);
        CHECK(reset_txt.find("renderer renderer_r5") != std::string::npos);
    }

    // 4. Shader cache cleanup & restore_default_user_ltx
    {
        CHECK(write_all(tmp.path / "appdata" / "shaders_cache" / "r5" / "test.spv", "dummy"));
        std::size_t removed = 0;
        CHECK(clear_shader_cache(tmp.path, &removed));
        CHECK(removed >= 1);
        CHECK(fs::exists(tmp.path / "appdata" / "shaders_cache"));
        CHECK(fs::is_empty(tmp.path / "appdata" / "shaders_cache"));

        CHECK(restore_default_user_ltx(tmp.path));
        CHECK(fs::exists(tmp.path / "appdata" / "user.ltx.old"));
        const std::string restored = read_all(tmp.path / "appdata" / "user.ltx");
        CHECK(restored.find("renderer renderer_r5") != std::string::npos);
    }

    // 5. RFC 1321 MD5 test vectors & checksums.md5 verification
    {
        CHECK(write_all(tmp.path / "empty.bin", ""));
        CHECK(compute_file_md5(tmp.path / "empty.bin") == "d41d8cd98f00b204e9800998ecf8427e");

        CHECK(write_all(tmp.path / "abc.bin", "abc"));
        CHECK(compute_file_md5(tmp.path / "abc.bin") == "900150983cd24fb0d6963f7d28e17f72");

        CHECK(write_all(tmp.path / "bin" / "AnomalyDX11.exe", "custom"));
        CHECK(write_all(tmp.path / "tools" / "checksums.md5",
                        "900150983cd24fb0d6963f7d28e17f72 *abc.bin\r\n"
                        "00000000000000000000000000000000 *bin\\AnomalyDX11.exe\r\n"
                        "11111111111111111111111111111111 *missing.db0\r\n"));

        std::size_t cb_calls = 0;
        const ChecksumReport rep = verify_checksums_md5(tmp.path, [&](std::size_t, std::size_t, const std::string&) {
            ++cb_calls;
        });
        CHECK(rep.manifest_found);
        CHECK(rep.total == 3);
        CHECK(cb_calls == 3);
        CHECK(rep.ok == 1);
        CHECK(rep.modified_monolith == 1);
        CHECK(rep.missing == 1);
        CHECK(rep.mismatch == 0);
    }

    std::cout << "[PASS] launcher_config_contract\n";
    return 0;
}
