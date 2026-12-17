#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace xray::launcher
{

enum class RendererMode
{
    DirectX8R1,
    DirectX9R2,
    DirectX10R3,
    DirectX11R4,
    VulkanR5,
};

enum class ScreenMode
{
    Borderless = 0,
    Fullscreen = 1,
    Windowed = 2,
};

struct LauncherSettings
{
    RendererMode renderer = RendererMode::VulkanR5;
    bool avx_support = true;
    ScreenMode screen_mode = ScreenMode::Fullscreen;
    int width = 2560;
    int height = 1440;
    bool debug_mode = false;
    int shadow_map_index = 4; // 0..4 -> 1536, 2048, 2560, 3072, 4096
    bool sound_fix = false;
    bool prefetch_sounds = false;
    bool r5_render_thread = true;

    // One-shot action checkboxes (not persisted as active in AnomalyLauncher.cfg)
    bool reset_gfx_settings = false;
    bool delete_shader_cache = false;
    bool restore_default_user_ltx = false;
};

enum class ChecksumStatus
{
    Ok,
    ModifiedMonolithVK,
    Mismatch,
    Missing,
};

struct ChecksumEntryResult
{
    std::string rel_path;
    ChecksumStatus status = ChecksumStatus::Ok;
};

struct ChecksumReport
{
    bool manifest_found = false;
    std::size_t total = 0;
    std::size_t ok = 0;
    std::size_t modified_monolith = 0;
    std::size_t mismatch = 0;
    std::size_t missing = 0;
    std::vector<ChecksumEntryResult> issues;
};

using ProgressFn = std::function<void(std::size_t current, std::size_t total, const std::string& rel_path)>;

int shadow_map_size_from_index(int index);
std::string target_engine_exe_name(RendererMode mode, bool avx_support = true);
bool cpu_supports_x86_64_v3();
bool effective_avx_support(bool requested_avx, bool cpu_v3_capable);

bool load_launcher_cfg(const std::filesystem::path& root, LauncherSettings& out);
bool save_launcher_cfg(const std::filesystem::path& root, const LauncherSettings& s, bool crlf = true);

std::string build_commandline(const LauncherSettings& s);
bool write_commandline_txt(const std::filesystem::path& root, const LauncherSettings& s, bool crlf = true);

bool update_user_ltx(const std::filesystem::path& root, const LauncherSettings& s);
bool clear_shader_cache(const std::filesystem::path& root, std::size_t* removed_entries = nullptr);
bool restore_default_user_ltx(const std::filesystem::path& root);

std::string compute_file_md5(const std::filesystem::path& file_path);
ChecksumReport verify_checksums_md5(const std::filesystem::path& root, ProgressFn progress_cb = {});

} // namespace xray::launcher
