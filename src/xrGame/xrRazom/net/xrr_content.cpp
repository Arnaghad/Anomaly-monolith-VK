#include "xrCore.h"
#include "xrr_content.h"

#include <algorithm>

namespace xrr
{
namespace
{
class ContentCrc
{
public:
    void text(std::string_view value)
    {
        crc_ = crc32_ieee(value.data(), static_cast<u32>(value.size()), crc_);
        const char separator = '\0';
        crc_ = crc32_ieee(&separator, 1, crc_);
    }

    void checksum(u32 value)
    {
        const u8 bytes[]{u8(value), u8(value >> 8), u8(value >> 16), u8(value >> 24)};
        crc_ = crc32_ieee(bytes, sizeof(bytes), crc_);
    }

    u32 value() const { return crc_; }

private:
    u32 crc_ = 0;
};

std::string_view text_or_empty(const shared_str& value)
{
    const auto* text = value.c_str();
    return text ? text : "";
}

u32 fingerprint_ini(const CInifile& ini, bool filter_language = false)
{
    ContentCrc crc;
    for (const auto& section : ini.sections())
    {
        const auto name = text_or_empty(section.Name);
        if (filter_language && name == "string_table")
            continue;
        crc.text(name);
        crc.checksum(static_cast<u32>(section.Data.size()));
        for (const auto& entry : section.Data)
        {
            crc.text(text_or_empty(entry.first));
            crc.text(text_or_empty(entry.second));
        }
    }
    return crc.value();
}

std::optional<u32> fingerprint_file(const char* alias, const char* name)
{
    IReader* reader = FS.r_open(alias, name);
    if (!reader)
        return std::nullopt;
    const int size = reader->length();
    const auto result = size > 0 ? std::optional{crc32_ieee(reader->pointer(), static_cast<u32>(size))} : std::nullopt;
    FS.r_close(reader);
    return result;
}

std::string logical_path(std::string_view path)
{
    std::string result(path);
    std::ranges::replace(result, '\\', '/');
    return result;
}

std::expected<u32, std::string> fingerprint_world(const CInifile& game)
{
    if (!FS.path_exist("$game_spawn$") || !game.section_exist("levels"))
        return std::unexpected("Missing $game_spawn$ path or game.ltx [levels]");

    const auto base = fingerprint_file("$game_spawn$", "all.spawn");
    if (!base)
        return std::unexpected("Cannot read $game_spawn$/all.spawn");

    ContentCrc world;
    world.text("all.spawn");
    world.checksum(*base);

    string_path overlay_path;
    FS.update_path(overlay_path, "$game_config$", "spawn_overlays.ltx");
    if (FS.exist(overlay_path))
    {
        world.text("spawn_overlays.ltx");
        world.checksum(fingerprint_ini(CInifile(overlay_path, TRUE)));
    }

    FS_FileSet files;
    FS.file_list(files, "$game_spawn$", FS_ListFiles, "*.spawn,*.game");
    std::vector<ConfigFile> fragments;
    for (const auto& file : files)
    {
        if (file.name == "all.spawn")
            continue;
        const auto crc = fingerprint_file("$game_spawn$", file.name.c_str());
        if (!crc)
            return std::unexpected("Cannot read spawn fragment " + logical_path(file.name.c_str()));
        fragments.push_back({logical_path(file.name.c_str()), *crc});
    }
    std::ranges::sort(fragments, {}, &ConfigFile::name);
    for (const auto& [name, crc] : fragments)
    {
        world.text(name);
        world.checksum(crc);
    }

    world.text("game.ltx");
    for (const auto& level : game.r_section("levels").Data)
    {
        const auto* section = level.first.c_str();
        if (!section)
            continue;
        world.text(section);
        if (game.section_exist(section))
        {
            for (const auto* key : {"name", "id", "offset"})
            {
                world.text(key);
                const auto* value = game.line_exist(section, key) ? game.r_string(section, key) : nullptr;
                world.text(value ? value : "");
            }
        }
    }
    return world.value();
}
}

std::expected<Hello, std::string> make_content_hello(const CInifile& system, const CInifile& game,
    std::uint64_t player_id, std::string_view nickname)
{
    auto world = fingerprint_world(game);
    if (!world)
        return std::unexpected(std::move(world.error()));

    string_path task_path;
    FS.update_path(task_path, "$game_config$", "misc\\task\\task_manager.ltx");
    if (!FS.exist(task_path))
        return std::unexpected("Cannot read misc/task/task_manager.ltx");

    ContentCrc tasks;
    const CInifile task_ini(task_path, TRUE);
    for (const auto& section : task_ini.sections())
        tasks.text(text_or_empty(section.Name));

    std::vector<ConfigFile> config_files{{"system.ltx", fingerprint_ini(system, true)}};
    string_path rewrites_path;
    FS.update_path(rewrites_path, "$game_config$", "xrr_rewrites\\");
    FS_FileSet rewrites;
    FS.file_list(rewrites, rewrites_path, FS_ListFiles | FS_RootOnly, "*.ltx");
    for (const auto& file : rewrites)
    {
        const auto relative = xr_string("xrr_rewrites\\") + file.name;
        string_path ini_path;
        FS.update_path(ini_path, "$game_config$", relative.c_str());
        if (!FS.exist(ini_path))
            return std::unexpected("Cannot read " + logical_path(relative.c_str()));
        config_files.push_back({logical_path(relative.c_str()), fingerprint_ini(CInifile(ini_path, TRUE))});
    }

    std::ranges::sort(config_files, {}, &ConfigFile::name);
    ContentCrc config;
    for (const auto& [name, crc] : config_files)
    {
        config.text(name);
        config.checksum(crc);
    }

    return Hello{
        .build = std::string(build_version()),
        .player_id = player_id,
        .nickname = std::string(nickname),
        .config_crc = config.value(),
        .task_crc = tasks.value(),
        .world_crc = *world,
        .config_files = std::move(config_files),
    };
}
}
