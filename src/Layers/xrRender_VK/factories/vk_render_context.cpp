#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../../xrCore/xrCore.h"
#ifndef ENGINE_API
#define ENGINE_API
#endif
#include "../../xrEngine/IRender.h"
#include "../../Include/xrRender/Kinematics.h"

#include "factories/vk_render_context.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_runtime_probe.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <memory>

namespace xray::render::vulkan
{

namespace
{
struct vfs_reader_deleter
{
    void operator()(IReader* reader) const noexcept { FS.r_close(reader); }
};
using vfs_reader = std::unique_ptr<IReader, vfs_reader_deleter>;

struct opened_vfs_dds
{
    vfs_reader reader;
    bool from_level = false;
};

std::string normalize_dds_texture_name(std::string const& name)
{
    size_t const dot = name.find_last_of('.');
    size_t const slash = name.find_last_of("\\/");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
    {
        std::string ext = name.substr(dot);
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (ext == ".tga" || ext == ".dds" || ext == ".bmp" || ext == ".ogm" || ext == ".gif")
            return name.substr(0, dot);
    }
    return name;
}

opened_vfs_dds open_vfs_dds(std::string const& name, bool level_first)
{
    if (!xr_FS)
        return {};
    std::string const normalized = normalize_dds_texture_name(name);
    string_path filename;
    auto const find_in = [&](char const* alias)
    {
        return FS.path_exist(alias) && (FS.exist(filename, alias, normalized.c_str(), ".dds")
            || FS.exist(filename, alias, normalized.c_str()));
    };
    if (level_first && find_in("$level$"))
        return {vfs_reader(FS.r_open(filename)), true};
    if (!find_in("$game_textures$"))
        return {};
    return {vfs_reader(FS.r_open(filename)), false};
}
}

vk_render_context& vk_render_context::instance()
{
    static vk_render_context ctx;
    return ctx;
}

bool vk_render_context::initialize(pal::native_surface_handle surface)
{
    shutdown();
    last_init_error.clear();
    if (!acquire_vulkan_loader(last_init_error))
        return false;
    if (!backend.initialize(surface))
    {
        auto const diag = diagnostics();
        last_init_error = diag.last_error[0] ? diag.last_error : "Vulkan backend initialization failed";
        return false;
    }
    if (xr_FS && FS.path_exist("$app_data_root$"))
    {
        string_path cache_path;
        FS.update_path(cache_path, "$app_data_root$", "shaders_cache\\r5_vk_pipeline_cache.bin");
#ifdef _WIN32
        backend.load_pipeline_cache(std::filesystem::path(cache_path));
#else
        backend.load_pipeline_cache(std::filesystem::path(xr_posix_resolve_create_path(cache_path)));
#endif
    }
    auto const init_sub = [this](char const* name, bool ok) -> bool
    {
        if (!ok)
            last_init_error = std::string("Vulkan subsystem initialization failed: ") + name;
        return ok;
    };
    if (!init_sub("textures", textures.initialize(backend))
        || !init_sub("ui", ui.initialize(backend, textures, compiler))
        || !init_sub("scene", scene.initialize(backend, textures, compiler, [this](auto const& name) { return load_vfs_sequence(name); }))
        || !init_sub("secondary_recorder", secondary_recorder.initialize(backend))
        || !init_sub("materials", materials.initialize(backend, compiler))
        || !init_sub("advanced_shading", advanced_shading.initialize(backend, textures, compiler))
        || !init_sub("grass", grass.initialize(backend, textures, compiler))
        || !init_sub("effects", effects.initialize(backend, textures, compiler))
        || !init_sub("soft_particles", soft_particles.initialize(backend, textures, compiler))
        || !init_sub("postprocess", postprocess.initialize(backend, textures, compiler))
        || !init_sub("taa", taa.initialize(backend, textures, compiler))
        || !init_sub("shadow_atlas", shadow_atlas.initialize(backend, textures, compiler)))
    {
        shutdown();
        return false;
    }

    if (auto out = backend.output())
    {
        if (out->swapchain_extent.width > 0 && out->swapchain_extent.height > 0)
        {
            width = out->swapchain_extent.width;
            height = out->swapchain_extent.height;
        }
    }
    ui.set_viewport_size(width, height);
    committed_width.store(width, std::memory_order_release);
    committed_height.store(height, std::memory_order_release);
    committed_srgb_output.store(srgb_output(), std::memory_order_release);
    swapchain_needs_reset.store(false, std::memory_order_release);
    if (strstr(Core.Params, "-parity-probe"))
    {
        try { backend.enable_performance_timestamps(); } catch (...) {}
    }
    initialized = true;
    in_frame = false;
    async_capture_active = false;
    {
        auto const diag = diagnostics();
        Msg("* R5: GPU: %s (Vulkan %u.%u.%u, VRAM %llu MiB, max MSAA %ux)",
            diag.gpu_name[0] ? diag.gpu_name : "unknown",
            VK_API_VERSION_MAJOR(diag.api_version),
            VK_API_VERSION_MINOR(diag.api_version),
            VK_API_VERSION_PATCH(diag.api_version),
            static_cast<unsigned long long>(backend.device_local_memory_bytes() / (1024ull * 1024ull)),
            backend.max_msaa_samples());
        FlushLog();
    }
    render_thread.start(backend);
    return true;
}

void vk_render_context::shutdown() noexcept
{
    async_capture_active = false;
    ui.end_recording();
    should_use_async_capture = {};
    acquire_async_ui_list = {};
    commit_async_frame = {};
    abort_async_frame = {};
    render_thread.stop();
    if (backend.vk_device() != VK_NULL_HANDLE)
        backend.wait_idle();
    m_loading_screen.destroy();
    particles_library = nullptr;
    particles.clear();
    wallmarks.clear();
    shadow_atlas.shutdown();
    taa.shutdown();
    postprocess.shutdown();
    soft_particles.shutdown();
    effects.shutdown();
    grass.shutdown();
    advanced_shading.shutdown();
    materials.shutdown();
    secondary_recorder.shutdown();
    scene.shutdown();
    clear_terrain_details();
    clear_missing_vfs_dds();
    ui.shutdown();
    textures.shutdown();
    backend.shutdown();
    initialized = false;
    in_frame = false;
    async_capture_active = false;
}

void vk_render_context::reset(pal::native_surface_handle surface, u32 w, u32 h)
{
    if (!initialized)
    {
        width = std::max(1u, w);
        height = std::max(1u, h);
        initialize(surface);
        return;
    }
    if (async_capture_active)
    {
        ui.end_recording();
        async_capture_active = false;
        if (abort_async_frame)
            abort_async_frame();
    }
    render_thread.wait_idle();
    backend.wait_idle();
    // resize_swapchain only marks the output dirty. Until begin_frame recreates
    // it, swapchain_extent still describes the previous frame. Publish the new
    // drawable size now so the engine's resolution callbacks update the HUD.
    width = std::max(1u, w);
    height = std::max(1u, h);
    backend.resize_swapchain(width, height);
    ui.set_viewport_size(width, height);
    committed_width.store(width, std::memory_order_release);
    committed_height.store(height, std::memory_order_release);
    committed_srgb_output.store(srgb_output(), std::memory_order_release);
    swapchain_needs_reset.store(false, std::memory_order_release);
    current_frame_kind = frame_kind::none;
    last_presented_frame = frame_kind::none;
    presented_world = false;
    presented_animation = false;
    presented_hud = false;
}

double vk_render_context::flush_render_thread()
{
    return render_thread.wait_idle();
}

void vk_render_context::ensure_main_thread_gpu_access()
{
    if (!render_thread.is_render_thread())
        render_thread.wait_idle();
}

bool vk_render_context::abort_async_capture_and_begin_sync()
{
    if (async_capture_active)
    {
        ui.end_recording();
        async_capture_active = false;
        if (abort_async_frame)
            abort_async_frame();
    }
    render_thread.wait_idle();
    if (!in_frame.load(std::memory_order_acquire))
        return begin_frame();
    return true;
}

bool vk_render_context::begin_frame()
{
    if (!initialized || in_frame.load(std::memory_order_acquire))
        return false;
    auto const t0 = std::chrono::steady_clock::now();
    bool const started = backend.begin_frame();
    in_frame.store(started, std::memory_order_release);
    auto const t1 = std::chrono::steady_clock::now();
    last_begin_frame_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    if (started)
    {
        if (auto out = backend.output())
        {
            if (out->swapchain_extent.width > 0 && out->swapchain_extent.height > 0)
            {
                width = out->swapchain_extent.width;
                height = out->swapchain_extent.height;
            }
            if (out->swapchain_dirty)
                swapchain_needs_reset.store(true, std::memory_order_release);
        }
        committed_width.store(width, std::memory_order_release);
        committed_height.store(height, std::memory_order_release);
        committed_srgb_output.store(srgb_output(), std::memory_order_release);
        if (!render_thread.is_render_thread())
        {
            ui.set_viewport_size(width, height);
            ui.set_linearize_colors(false);
        }
        ui.reset_frame_stats();
        current_frame_kind = frame_kind::none;
    }
    else if (auto out = backend.output(); out && out->swapchain_dirty)
    {
        swapchain_needs_reset.store(true, std::memory_order_release);
    }
    return started;
}

bool vk_render_context::end_frame_and_present()
{
    if (!initialized || !in_frame.load(std::memory_order_acquire))
        return false;
    auto const t0 = std::chrono::steady_clock::now();
    if (m_loading_screen.color_handle() != RHI_INVALID_HANDLE)
    {
        if (current_frame_kind == frame_kind::loading && srgb_output())
        {
            m_loading_screen.end_pass_for_sampling();
            backend.begin_presentation_pass();
            ui.set_linearize_colors(true);
            ui.push_scissor(0, 0, width, height);
            ui.draw_quad(m_loading_screen.color_handle(), 0.0f, 0.0f, float(width), float(height),
                0.0f, 0.0f, 1.0f, 1.0f, 0xffffffffu, ui_blend_mode::opaque);
            ui.pop_scissor();
        }
        else
            m_loading_screen.destroy();
    }
    bool ok = false;
    try
    {
        backend.end_frame();
        in_frame.store(false, std::memory_order_release);
        ok = backend.present();
    }
    catch (std::exception const& e)
    {
        in_frame.store(false, std::memory_order_release);
        Msg("! R5: Vulkan frame submit/present error: %s", e.what());
        FlushLog();
        return false;
    }
    if (auto out = backend.output(); out && out->swapchain_dirty)
        swapchain_needs_reset.store(true, std::memory_order_release);
    auto const t1 = std::chrono::steady_clock::now();
    last_end_present_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return ok;
}

void vk_render_context::begin_loading_screen()
{
    bool const srgb = srgb_output();
    // Blend the loading art and the later key prompt in SDR, as on DX11.
    if (srgb && (m_loading_screen.width() != width || m_loading_screen.height() != height))
        m_loading_screen.create(backend, width, height, false);
    bool const use_target = srgb && m_loading_screen.color_handle() != RHI_INVALID_HANDLE;
    if (use_target && current_frame_kind != frame_kind::loading)
    {
        backend.end_render_pass();
        m_loading_screen.begin_pass();
    }
    else
        backend.clear_color(0.0f, 0.0f, 0.0f, 1.0f);
    ui.set_linearize_colors(srgb && !use_target);
    current_frame_kind = frame_kind::loading;
}

bool vk_render_context::srgb_output() const noexcept
{
    auto const output = backend.output();
    return output && (output->swapchain_format == VK_FORMAT_B8G8R8A8_SRGB
        || output->swapchain_format == VK_FORMAT_R8G8B8A8_SRGB);
}

std::string vk_render_context::canonical_vfs_dds_key(std::string const& name)
{
    return vk_texture_manager::canonical_key(normalize_dds_texture_name(name));
}

bool vk_render_context::is_missing_vfs_dds(std::string const& canonical_key) const
{
    std::lock_guard<std::mutex> lock(m_missing_dds_mutex);
    return m_missing_vfs_dds.find(canonical_key) != m_missing_vfs_dds.end();
}

void vk_render_context::mark_missing_vfs_dds(std::string const& canonical_key)
{
    std::lock_guard<std::mutex> lock(m_missing_dds_mutex);
    m_missing_vfs_dds.insert(canonical_key);
}

void vk_render_context::clear_missing_vfs_dds() noexcept
{
    std::lock_guard<std::mutex> lock(m_missing_dds_mutex);
    m_missing_vfs_dds.clear();
}

bool vk_render_context::decode_vfs_dds(std::string const& name, bool level_first, decoded_vfs_dds& out)
{
    out = {};
    if (!initialized || name.empty())
        return false;

    std::string const normalized = normalize_dds_texture_name(name);
    if (normalized.empty())
        return false;
    std::string const key = vk_texture_manager::canonical_key(normalized);
    if (!level_first && is_missing_vfs_dds(key))
        return false;

    managed_texture cached;
    if (!level_first)
    {
        if (textures.find_cached(normalized, cached))
            return false;
    }
    else if (textures.find_level_scoped(normalized, cached))
    {
        return false;
    }

    auto opened = open_vfs_dds(normalized, level_first);
    if (!opened.reader || opened.reader->length() < 128)
    {
        if (!level_first)
            mark_missing_vfs_dds(key);
        return false;
    }
    if (!opened.from_level && textures.find_cached(normalized, cached))
        return false;

    dds::dds_load_options opts{};
    opts.skip_mips = textures.compute_skip_mips(key);
    if (!backend.bc_textures_enabled())
        opts.force_rgba8_on_cpu_decode = true;

    try
    {
        out.dds = dds::load_dds_from_memory(opened.reader->pointer(), static_cast<size_t>(opened.reader->length()), opts);
        out.key = normalized;
        out.level_scoped = opened.from_level;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

std::shared_ptr<texture_sequence const> vk_render_context::load_vfs_sequence(std::string const& name)
{
    string_path path;
    if (!initialized || name.empty() || !xr_FS || !FS.path_exist("$game_textures$")
        || !FS.exist(path, "$game_textures$", normalize_dds_texture_name(name).c_str(), ".seq"))
        return {};

    vfs_reader reader(FS.r_open(path));
    if (!reader || reader->eof())
        return {};

    auto sequence = std::make_shared<texture_sequence>();
    string256 line;
    reader->r_string(line, sizeof(line));
    _Trim(line);
    sequence->cycled = stricmp(line, "cycled") == 0;
    if (sequence->cycled && !reader->eof())
    {
        reader->r_string(line, sizeof(line));
        _Trim(line);
    }
    u32 fps = 0;
    auto const result = std::from_chars(line, line + std::strlen(line), fps);
    if (result.ec != std::errc{} || *result.ptr != '\0' || !fps)
        return {};

    sequence->frame_duration_ms = std::max(1u, 1000u / fps);
    while (!reader->eof())
    {
        reader->r_string(line, sizeof(line));
        _Trim(line);
        if (!*line)
            continue;
        auto const frame = load_vfs_dds(line);
        if (frame.handle != RHI_INVALID_HANDLE)
            sequence->frames.push_back(frame);
    }
    return sequence->frames.empty() ? nullptr : sequence;
}

managed_texture vk_render_context::load_vfs_dds(std::string const& name, bool level_first)
{
    if (!initialized || name.empty())
        return {};

    std::string const normalized = normalize_dds_texture_name(name);
    if (normalized.empty())
        return {};
    std::string const key = vk_texture_manager::canonical_key(normalized);
    if (!level_first && is_missing_vfs_dds(key))
        return {};

    managed_texture cached;
    if (!level_first)
    {
        if (textures.find_cached(normalized, cached))
            return cached;
    }
    else if (textures.find_level_scoped(normalized, cached))
    {
        return cached;
    }

    auto opened = open_vfs_dds(normalized, level_first);
    if (!opened.reader || opened.reader->length() < 128)
    {
        if (!level_first)
            mark_missing_vfs_dds(key);
        return {};
    }
    if (!opened.from_level && textures.find_cached(normalized, cached))
        return cached;
    ensure_main_thread_gpu_access();
    return textures.load_dds_memory(normalized, opened.reader->pointer(), static_cast<size_t>(opened.reader->length()), {}, opened.from_level);
}

namespace
{
using detail_layers = std::array<dds::loaded_dds_texture, 5>;

detail_layers read_terrain_layers(std::array<std::string, 5> const& names, bool bump, bool decode)
{
    detail_layers layers;
    for (size_t i = 0; i < layers.size(); ++i)
    {
        if (names[i].empty() || names[i] == "$null")
            continue;
        std::string const name = bump ? names[i] + "_bump" : names[i];
        auto opened = open_vfs_dds(name, false);
        if (!opened.reader)
            continue;
        try
        {
            auto image = dds::load_dds_from_memory(opened.reader->pointer(), opened.reader->length(), {.force_rgba8_on_cpu_decode = decode});
            if (image.description.type == rhi::texture_type::type_2d)
                layers[i] = std::move(image);
        }
        catch (std::exception const& error)
        {
            Msg("! R5: terrain detail '%s': %s", name.c_str(), error.what());
        }
    }
    return layers;
}

dds::loaded_dds_texture const& terrain_layer(detail_layers const& layers, size_t index, bool bump)
{
    return !bump && layers[index].mips.empty() ? layers.back() : layers[index];
}

rhi::rhi_texture_handle upload_native_terrain_layers(vulkan_backend& backend, detail_layers const& layers, bool bump)
{
    auto desc = terrain_layer(layers, 0, bump).description;
    desc.type = rhi::texture_type::type_2d_array;
    desc.array_layers = u32(layers.size());
    std::vector<rhi::texture_subresource_data> data;
    data.reserve(size_t(desc.mip_levels) * layers.size());
    for (u32 layer = 0; layer < layers.size(); ++layer)
    {
        auto const& image = terrain_layer(layers, layer, bump);
        auto const& source = image.description;
        if (image.mips.empty() || source.width != desc.width || source.height != desc.height
            || source.mip_levels != desc.mip_levels || source.pixel_format != desc.pixel_format)
            return RHI_INVALID_HANDLE;
        for (auto mip : image.subresource_views())
        {
            mip.layer = layer;
            data.push_back(mip);
        }
    }
    return backend.create_texture(desc, data);
}

rhi::rhi_texture_handle upload_terrain_layers(vulkan_backend& backend, std::array<std::string, 5> const& names, bool bump)
{
    // Keep the original DDS mip chains when the layers share a format and dimensions.
    // Anomaly terrain normally uses BC1 color and BC3 bump textures.
    bool const decode = !backend.bc_textures_enabled();
    auto layers = read_terrain_layers(names, bump, decode);
    if (auto const native = upload_native_terrain_layers(backend, layers, bump); native != RHI_INVALID_HANDLE)
        return native;
    if (!decode)
        layers = read_terrain_layers(names, bump, true);

    rhi::texture_desc desc;
    desc.type = rhi::texture_type::type_2d_array;
    desc.array_layers = u32(layers.size());
    desc.pixel_format = rhi::format::r8g8b8a8_unorm;
    bool has_layers = false;
    for (auto& layer : layers)
    {
        auto const fmt = layer.description.pixel_format;
        if (fmt != rhi::format::r8g8b8a8_unorm && fmt != rhi::format::b8g8r8a8_unorm
            && fmt != rhi::format::r8g8b8a8_srgb && fmt != rhi::format::b8g8r8a8_srgb)
            layer.mips.clear();
        if (!layer.mips.empty())
        {
            has_layers = true;
            desc.width = std::max(desc.width, layer.description.width);
            desc.height = std::max(desc.height, layer.description.height);
        }
    }
    if (!has_layers && !bump)
        return RHI_INVALID_HANDLE;
    for (u32 side = std::max(desc.width, desc.height); side > 1; side >>= 1)
        ++desc.mip_levels;

    std::vector<std::vector<u8>> pixels(layers.size() * desc.mip_levels);
    std::vector<rhi::texture_subresource_data> data;
    data.reserve(pixels.size());
    std::array<u8, 4> const neutral_color = {128, 128, 128, 128};
    std::array<u8, 4> const neutral_bump = {32, 255, 128, 128};
    auto const& neutral = bump ? neutral_bump : neutral_color;
    for (u32 layer = 0; layer < layers.size(); ++layer)
    {
        auto const& src = terrain_layer(layers, layer, bump);
        bool const bgra = src.description.pixel_format == rhi::format::b8g8r8a8_unorm
            || src.description.pixel_format == rhi::format::b8g8r8a8_srgb;
        for (u32 mip = 0; mip < desc.mip_levels; ++mip)
        {
            u32 const w = std::max(1u, desc.width >> mip);
            u32 const h = std::max(1u, desc.height >> mip);
            auto& dst = pixels[layer * desc.mip_levels + mip];
            if (src.mips.empty())
            {
                dst.resize(size_t(w) * h * 4u);
                for (size_t i = 0; i < dst.size(); i += neutral.size())
                    std::copy(neutral.begin(), neutral.end(), dst.data() + i);
            }
            else
            {
                u32 source_mip = 0;
                while (source_mip + 1 < src.description.mip_levels
                    && std::max(1u, src.description.width >> (source_mip + 1)) >= w
                    && std::max(1u, src.description.height >> (source_mip + 1)) >= h)
                    ++source_mip;
                u32 const sw = std::max(1u, src.description.width >> source_mip);
                u32 const sh = std::max(1u, src.description.height >> source_mip);
                auto const& input = src.mips[source_mip];
                if (sw == w && sh == h && !bgra)
                {
                    data.push_back({mip, layer, input.data(), input.size(), size_t(w) * 4u});
                    continue;
                }

                dst.resize(size_t(w) * h * 4u);
                for (u32 y = 0; y < h; ++y)
                {
                    float const sy = (float(y) + 0.5f) * float(sh) / float(h) - 0.5f;
                    int const y0 = int(std::floor(sy));
                    size_t const row0 = size_t((y0 + int(sh)) % int(sh)) * sw;
                    size_t const row1 = size_t((y0 + 1) % int(sh)) * sw;
                    float const fy = sy - float(y0);
                    for (u32 x = 0; x < w; ++x)
                    {
                        float const sx = (float(x) + 0.5f) * float(sw) / float(w) - 0.5f;
                        int const x0 = int(std::floor(sx));
                        size_t const col0 = size_t((x0 + int(sw)) % int(sw));
                        size_t const col1 = size_t((x0 + 1) % int(sw));
                        float const fx = sx - float(x0);
                        size_t const out = (size_t(y) * w + x) * 4u;
                        for (size_t channel = 0; channel < 4; ++channel)
                        {
                            size_t const c = (bgra && channel < 3) ? 2 - channel : channel;
                            float const top = std::lerp(float(input[(row0 + col0) * 4u + c]),
                                float(input[(row0 + col1) * 4u + c]), fx);
                            float const bottom = std::lerp(float(input[(row1 + col0) * 4u + c]),
                                float(input[(row1 + col1) * 4u + c]), fx);
                            dst[out + channel] = u8(std::lerp(top, bottom, fy) + 0.5f);
                        }
                    }
                }
            }
            data.push_back({mip, layer, dst.data(), dst.size(), size_t(w) * 4u});
        }
    }
    return backend.create_texture(desc, data);
}
}

terrain_detail_textures vk_render_context::load_terrain_details(std::array<std::string, 5> names)
{
    if (names == std::array<std::string, 5>{})
        names = {"detail\\detail_grnd_grass", "detail\\detail_grnd_asphalt",
            "detail\\detail_grnd_earth", "detail\\detail_grnd_yantar", "detail\\detail_grnd_grass"};
    for (auto const& entry : terrain_detail_arrays)
        if (entry.first == names)
            return entry.second;

    auto& [key, result] = terrain_detail_arrays.emplace_back(std::move(names), terrain_detail_textures{});
    result.color = upload_terrain_layers(backend, key, false);
    if (result.color == RHI_INVALID_HANDLE)
        return {};
    result.bump = upload_terrain_layers(backend, key, true);
    if (result.bump == RHI_INVALID_HANDLE)
    {
        backend.destroy_texture(result.color);
        result.color = RHI_INVALID_HANDLE;
        return {};
    }
    return result;
}

void vk_render_context::clear_terrain_details() noexcept
{
    for (auto const& [names, textures] : terrain_detail_arrays)
    {
        backend.destroy_texture(textures.color);
        backend.destroy_texture(textures.bump);
    }
    terrain_detail_arrays.clear();
}

bool vk_render_context::read_vfs_ogf(char const* name, ogf_model& model)
{
    string_path filename;
    if (!resolve_render_model_path(filename, name))
        return false;
    vfs_reader reader(FS.r_open(filename));
    return reader && reader->length() > 0
        && parse_ogf_v4(static_cast<u8 const*>(reader->pointer()), static_cast<size_t>(reader->length()), model);
}

vk_render_context::decoded_vfs_ogf vk_render_context::decode_vfs_ogf(
    char const* name, std::unordered_set<std::string>* skip_texture_keys)
{
    decoded_vfs_ogf result;
    if (!initialized || !read_vfs_ogf(name, result.model))
        return result;

    auto try_decode = [&](std::string const& tex_name, bool is_bump)
    {
        if (tex_name.empty())
            return;
        std::string const key = vk_texture_manager::canonical_key(normalize_dds_texture_name(tex_name));
        if (skip_texture_keys && !skip_texture_keys->insert(key).second)
            return;
        decoded_vfs_dds decoded;
        if (decode_vfs_dds(tex_name, false, decoded))
        {
            if (is_bump)
                decoded.dds.cached_cutout_alpha = 0;
            else
                (void)decoded.dds.has_cutout_alpha();
            result.textures.push_back(std::move(decoded));
        }
        else
        {
            result.missing_textures.push_back(key);
        }
    };

    for (auto const& mesh : result.model.meshes)
    {
        try_decode(mesh.texture, false);
        if (!mesh.texture.empty())
            try_decode(mesh.texture + "_bump", true);
    }
    result.valid = true;
    return result;
}

gpu_ogf_model vk_render_context::upload_decoded_ogf(decoded_vfs_ogf const& decoded)
{
    if (!initialized || !decoded.valid)
        return {};
    for (auto const& tex : decoded.textures)
    {
        try
        {
            textures.upload_decoded_dds(tex.key, tex.dds, {}, tex.level_scoped);
        }
        catch (std::exception const& error)
        {
            Msg("! R5: preloaded texture '%s': %s", tex.key.c_str(), error.what());
        }
    }
    return scene.upload_ogf(decoded.model);
}

gpu_ogf_model vk_render_context::upload_vfs_ogf(char const* name)
{
    ogf_model model;
    if (!initialized || !read_vfs_ogf(name, model))
        return {};

    for (auto const& mesh : model.meshes)
    {
        load_vfs_dds(mesh.texture);
        if (!mesh.texture.empty())
            load_vfs_dds(mesh.texture + "_bump");
    }
    return scene.upload_ogf(model);
}

bool vk_render_context::has_skinned_submesh(ogf_instance const& instance) noexcept
{
    if (!instance.model)
        return false;
    for (auto const& sm : instance.model->submeshes)
    {
        if (sm.skin_source != RHI_INVALID_HANDLE)
            return true;
    }
    return false;
}

u16 vk_render_context::transpose_ogf_bones(IKinematics& kinematics, float* out_matrices) noexcept
{
    static_assert(k_max_ogf_bones == MAX_BONES_128);
    u16 const count = std::min<u16>(kinematics.LL_BoneCount(), MAX_BONES_128);
    for (u16 i = 0; i < count; ++i)
    {
        auto const& transform = kinematics.LL_GetTransform_R(i);
        // X-Ray's Fmatrix acts on row vectors. The shader multiplies column vectors.
        for (size_t row = 0; row < 4; ++row)
            for (size_t col = 0; col < 4; ++col)
                out_matrices[size_t(i) * 16 + row * 4 + col] = transform.m[col][row];
    }
    return count;
}

void vk_render_context::dispatch_prepared_ogf_skinning(ogf_instance& instance, IKinematics& kinematics,
    float const* bone_matrices, u16 bone_count)
{
    if (!initialized || !in_frame || !instance.model)
        return;
    auto const visibility = kinematics.LL_GetBonesVisible128();
    u32 const calc_serial = kinematics.LL_GetCalcSerial();
    scene.prepare_ogf_skinning(instance, {bone_matrices, size_t(bone_count) * 16},
        visibility.low64(), visibility.high64(), calc_serial);
}

bool vk_render_context::try_reuse_ogf_skinning(ogf_instance& instance, IKinematics& kinematics, bool exact_bones,
    bool already_calculated)
{
    if (!initialized || !in_frame || !has_skinned_submesh(instance))
        return true;

    if (!already_calculated)
        kinematics.CalculateBones(exact_bones ? TRUE : FALSE);
    auto const visibility = kinematics.LL_GetBonesVisible128();
    u32 const calc_serial = kinematics.LL_GetCalcSerial();
    return scene.try_reuse_ogf_skinning(instance, calc_serial, visibility.low64(), visibility.high64());
}

void vk_render_context::prepare_ogf_skinning(ogf_instance& instance, IKinematics& kinematics, bool exact_bones,
    bool already_calculated)
{
    if (!initialized || !in_frame || !has_skinned_submesh(instance))
        return;

    if (!already_calculated)
        kinematics.CalculateBones(exact_bones ? TRUE : FALSE);
    std::array<float, k_max_ogf_bones * 16> bone_matrices;
    u16 const count = transpose_ogf_bones(kinematics, bone_matrices.data());
    dispatch_prepared_ogf_skinning(instance, kinematics, bone_matrices.data(), count);
}

} // namespace xray::render::vulkan
