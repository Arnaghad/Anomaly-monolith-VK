#include "ui/vk_texture_manager.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace xray::render::vulkan
{

vk_texture_manager::~vk_texture_manager()
{
    shutdown();
}

std::string vk_texture_manager::canonical_key(std::string const& key)
{
    std::string out = key;
    for (char& ch : out)
    {
        if (ch == '\\')
            ch = '/';
        else
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool vk_texture_manager::initialize(vulkan_backend& backend)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    shutdown();
    m_backend = &backend;

    rhi::sampler_desc s_clamp;
    s_clamp.min_filter = rhi::sampler_filter::linear;
    s_clamp.mag_filter = rhi::sampler_filter::linear;
    s_clamp.mip_filter = rhi::sampler_filter::linear;
    s_clamp.address_u = rhi::sampler_address::clamp;
    s_clamp.address_v = rhi::sampler_address::clamp;
    m_linear_clamp = m_backend->create_sampler(s_clamp);

    rhi::sampler_desc s_repeat = s_clamp;
    s_repeat.address_u = rhi::sampler_address::repeat;
    s_repeat.address_v = rhi::sampler_address::repeat;
    m_linear_repeat = m_backend->create_sampler(s_repeat);

    m_scene_anisotropy = 8.0f;
    m_scene_lod_bias = -0.5f;
    auto s_scene_repeat = s_repeat;
    s_scene_repeat.anisotropy = m_scene_anisotropy;
    s_scene_repeat.lod_bias = m_scene_lod_bias;
    m_scene_repeat = m_backend->create_sampler(s_scene_repeat);

    auto s_scene_clamp = s_clamp;
    s_scene_clamp.anisotropy = m_scene_anisotropy;
    s_scene_clamp.lod_bias = m_scene_lod_bias;
    m_scene_clamp = m_backend->create_sampler(s_scene_clamp);

    auto terrain = s_scene_repeat;
    m_terrain_sampler = m_backend->create_sampler(terrain);

    rhi::sampler_desc s_nearest = s_clamp;
    s_nearest.min_filter = rhi::sampler_filter::nearest;
    s_nearest.mag_filter = rhi::sampler_filter::nearest;
    s_nearest.mip_filter = rhi::sampler_filter::nearest;
    m_nearest_clamp = m_backend->create_sampler(s_nearest);

    u8 const white_px[4] = {255, 255, 255, 255};
    m_white_texture = create_rgba8_2d("__builtin_white__", 1, 1, white_px, false);

    std::array<std::vector<u8>, 6> cube_faces;
    for (auto& f : cube_faces)
        f = {128, 150, 190, 255};
    m_neutral_cube = create_cubemap_rgba8("__builtin_neutral_cube__", 1, cube_faces);

    return m_linear_clamp != RHI_INVALID_HANDLE
        && m_linear_repeat != RHI_INVALID_HANDLE
        && m_scene_repeat != RHI_INVALID_HANDLE
        && m_scene_clamp != RHI_INVALID_HANDLE
        && m_terrain_sampler != RHI_INVALID_HANDLE
        && m_nearest_clamp != RHI_INVALID_HANDLE
        && m_white_texture.handle != RHI_INVALID_HANDLE
        && m_neutral_cube.handle != RHI_INVALID_HANDLE;
}

void vk_texture_manager::set_scene_filtering(float anisotropy, float lod_bias)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend)
        return;
    float const aniso = std::clamp(anisotropy, 1.0f, 16.0f);
    float const bias = std::clamp(lod_bias, -2.0f, 2.0f);
    if (std::abs(aniso - m_scene_anisotropy) < 0.01f && std::abs(bias - m_scene_lod_bias) < 0.01f)
        return;

    rhi::sampler_desc desc;
    desc.min_filter = rhi::sampler_filter::linear;
    desc.mag_filter = rhi::sampler_filter::linear;
    desc.mip_filter = rhi::sampler_filter::linear;
    desc.anisotropy = aniso;
    desc.lod_bias = bias;

    desc.address_u = rhi::sampler_address::repeat;
    desc.address_v = rhi::sampler_address::repeat;
    auto const new_repeat = m_backend->create_sampler(desc);
    auto const new_terrain = m_backend->create_sampler(desc);

    desc.address_u = rhi::sampler_address::clamp;
    desc.address_v = rhi::sampler_address::clamp;
    auto const new_clamp = m_backend->create_sampler(desc);

    if (new_repeat != RHI_INVALID_HANDLE && new_clamp != RHI_INVALID_HANDLE && new_terrain != RHI_INVALID_HANDLE)
    {
        if (m_scene_repeat != RHI_INVALID_HANDLE)
            m_backend->destroy_sampler(m_scene_repeat);
        if (m_scene_clamp != RHI_INVALID_HANDLE)
            m_backend->destroy_sampler(m_scene_clamp);
        if (m_terrain_sampler != RHI_INVALID_HANDLE)
            m_backend->destroy_sampler(m_terrain_sampler);
        m_scene_repeat = new_repeat;
        m_scene_clamp = new_clamp;
        m_terrain_sampler = new_terrain;
        m_scene_anisotropy = aniso;
        m_scene_lod_bias = bias;
    }
    else
    {
        if (new_repeat != RHI_INVALID_HANDLE)
            m_backend->destroy_sampler(new_repeat);
        if (new_clamp != RHI_INVALID_HANDLE)
            m_backend->destroy_sampler(new_clamp);
        if (new_terrain != RHI_INVALID_HANDLE)
            m_backend->destroy_sampler(new_terrain);
    }
}

void vk_texture_manager::shutdown() noexcept
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend)
        return;

    for (auto h : m_owned_textures)
    {
        if (h != RHI_INVALID_HANDLE)
            m_backend->destroy_texture(h);
    }
    m_owned_textures.clear();
    m_cache.clear();
    m_level_scoped.clear();

    if (m_linear_clamp != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_linear_clamp);
    if (m_linear_repeat != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_linear_repeat);
    if (m_scene_repeat != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_scene_repeat);
    if (m_scene_clamp != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_scene_clamp);
    if (m_terrain_sampler != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_terrain_sampler);
    if (m_nearest_clamp != RHI_INVALID_HANDLE)
        m_backend->destroy_sampler(m_nearest_clamp);

    m_linear_clamp = RHI_INVALID_HANDLE;
    m_linear_repeat = RHI_INVALID_HANDLE;
    m_scene_repeat = RHI_INVALID_HANDLE;
    m_scene_clamp = RHI_INVALID_HANDLE;
    m_terrain_sampler = RHI_INVALID_HANDLE;
    m_nearest_clamp = RHI_INVALID_HANDLE;
    m_white_texture = {};
    m_neutral_cube = {};
    m_backend = nullptr;
}

u32 vk_texture_manager::compute_skip_mips(std::string const& canonical_name) const noexcept
{
    // Match DX11 get_texture_load_lod() curve: 0..1 = full res, 2..3 = skip 1 mip, 4 = skip 2 mips.
    if (m_texture_lod < 2)
        return 0u;
    // Never downscale UI, fonts, skies, lightmaps, maps, or FX sprites.
    if (canonical_name.starts_with("ui/") || canonical_name.starts_with("font/") || canonical_name.starts_with("sky/")
        || canonical_name.starts_with("fx/") || canonical_name.starts_with("intro/") || canonical_name.starts_with("map/")
        || canonical_name.find("lmap#") != std::string::npos || canonical_name.find("ui_") != std::string::npos)
        return 0u;
    return (m_texture_lod < 4) ? 1u : 2u;
}

managed_texture vk_texture_manager::load_dds_file(
    std::filesystem::path const& path,
    std::string const& cache_key,
    dds::dds_load_options const& options)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend)
        throw std::runtime_error("vk_texture_manager not initialized");

    std::string const key = canonical_key(cache_key.empty() ? path.generic_string() : cache_key);
    if (auto it = m_cache.find(key); it != m_cache.end())
        return it->second;

    dds::dds_load_options opts = options;
    if (opts.skip_mips == 0u)
        opts.skip_mips = compute_skip_mips(key);
    if (!m_backend->bc_textures_enabled())
        opts.force_rgba8_on_cpu_decode = true;

    auto loaded = dds::load_dds_from_file(path, opts);
    auto views = loaded.subresource_views();
    rhi::rhi_texture_handle h = m_backend->create_texture(loaded.description, views);
    if (h == RHI_INVALID_HANDLE)
        throw std::runtime_error("Failed uploading DDS file to Vulkan texture: " + path.string());

    managed_texture tex;
    tex.handle = h;
    tex.width = loaded.description.width;
    tex.height = loaded.description.height;
    tex.is_cube = (loaded.description.type == rhi::texture_type::type_cube);
    tex.srgb = opts.srgb;
    tex.has_cutout_alpha = loaded.has_cutout_alpha();
    if (m_backend->supports_bindless())
        tex.bindless_slot = m_backend->register_bindless_texture(h);

    m_owned_textures.push_back(h);
    if (!key.empty())
        m_cache.emplace(key, tex);
    return tex;
}

managed_texture vk_texture_manager::load_dds_memory(
    std::string const& cache_key,
    void const* data,
    size_t size,
    dds::dds_load_options const& options,
    bool level_scoped)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend)
        throw std::runtime_error("vk_texture_manager not initialized");

    std::string const key = canonical_key(cache_key);
    if (!key.empty())
    {
        if (level_scoped)
        {
            if (m_level_scoped.find(key) != m_level_scoped.end())
            {
                if (auto it = m_cache.find(key); it != m_cache.end())
                    return it->second;
            }
        }
        else if (auto it = m_cache.find(key); it != m_cache.end())
        {
            return it->second;
        }
    }

    dds::dds_load_options opts = options;
    if (opts.skip_mips == 0u)
        opts.skip_mips = compute_skip_mips(key);
    if (!m_backend->bc_textures_enabled())
        opts.force_rgba8_on_cpu_decode = true;

    auto loaded = dds::load_dds_from_memory(data, size, opts);
    return upload_decoded_dds(key, loaded, opts, level_scoped);
}

managed_texture vk_texture_manager::upload_decoded_dds(
    std::string const& cache_key,
    dds::loaded_dds_texture const& loaded,
    dds::dds_load_options const& options,
    bool level_scoped)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend)
        throw std::runtime_error("vk_texture_manager not initialized");

    std::string const key = canonical_key(cache_key);
    if (!key.empty())
    {
        if (level_scoped)
        {
            if (m_level_scoped.find(key) != m_level_scoped.end())
            {
                if (auto it = m_cache.find(key); it != m_cache.end())
                    return it->second;
            }
        }
        else if (auto it = m_cache.find(key); it != m_cache.end())
        {
            return it->second;
        }
    }

    auto views = loaded.subresource_views();
    rhi::rhi_texture_handle h = m_backend->create_texture(loaded.description, views);
    if (h == RHI_INVALID_HANDLE)
        throw std::runtime_error("Failed uploading decoded DDS to Vulkan texture");

    managed_texture tex;
    tex.handle = h;
    tex.width = loaded.description.width;
    tex.height = loaded.description.height;
    tex.is_cube = (loaded.description.type == rhi::texture_type::type_cube);
    tex.srgb = options.srgb;
    bool const is_bump_key = key.ends_with("_bump") || key.ends_with("_bump#");
    tex.has_cutout_alpha = is_bump_key ? false : loaded.has_cutout_alpha();
    if (m_backend->supports_bindless())
        tex.bindless_slot = m_backend->register_bindless_texture(h);

    m_owned_textures.push_back(h);
    if (!key.empty())
    {
        m_cache[key] = tex;
        if (level_scoped)
            m_level_scoped[key] = h;
    }
    return tex;
}

managed_texture vk_texture_manager::create_rgba8_2d(
    std::string const& cache_key,
    u32 width,
    u32 height,
    void const* rgba_pixels,
    bool srgb)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend || !width || !height || !rgba_pixels)
        throw std::runtime_error("Invalid parameters for create_rgba8_2d");

    std::string const key = canonical_key(cache_key);
    if (!key.empty())
    {
        if (auto it = m_cache.find(key); it != m_cache.end())
            return it->second;
    }

    rhi::texture_desc desc;
    desc.type = rhi::texture_type::type_2d;
    desc.width = width;
    desc.height = height;
    desc.mip_levels = 1;
    desc.array_layers = 1;
    desc.pixel_format = srgb ? rhi::format::r8g8b8a8_srgb : rhi::format::r8g8b8a8_unorm;
    desc.usage = rhi::texture_usage::sampled;

    rhi::texture_subresource_data sub = {0, 0, rgba_pixels, size_t(width) * height * 4u, size_t(width) * 4u};
    rhi::rhi_texture_handle h = m_backend->create_texture(desc, {sub});
    if (h == RHI_INVALID_HANDLE)
        throw std::runtime_error("Failed creating RGBA8 2D texture");

    managed_texture tex;
    tex.handle = h;
    tex.width = width;
    tex.height = height;
    tex.is_cube = false;
    tex.srgb = srgb;
    tex.has_cutout_alpha = false;
    auto const* pixels = static_cast<u8 const*>(rgba_pixels);
    for (size_t alpha = 3; alpha < sub.size; alpha += 4)
    {
        if (pixels[alpha] < 115)
        {
            tex.has_cutout_alpha = true;
            break;
        }
    }
    if (m_backend->supports_bindless())
        tex.bindless_slot = m_backend->register_bindless_texture(h);

    m_owned_textures.push_back(h);
    if (!key.empty())
        m_cache.emplace(key, tex);
    return tex;
}

managed_texture vk_texture_manager::create_cubemap_rgba8(
    std::string const& cache_key,
    u32 face_size,
    std::array<std::vector<u8>, 6> const& faces_rgba)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend || !face_size)
        throw std::runtime_error("Invalid cubemap dimensions");

    std::string const key = canonical_key(cache_key);
    if (!key.empty())
    {
        if (auto it = m_cache.find(key); it != m_cache.end())
            return it->second;
    }

    size_t const expected_bytes = size_t(face_size) * face_size * 4u;
    std::vector<rhi::texture_subresource_data> subs;
    subs.reserve(6);
    for (size_t f = 0; f < 6; ++f)
    {
        if (faces_rgba[f].size() < expected_bytes)
            throw std::runtime_error("Cubemap face buffer smaller than required face_size^2 * 4");
        subs.push_back({0, static_cast<u32>(f), faces_rgba[f].data(), expected_bytes, size_t(face_size) * 4u});
    }

    rhi::texture_desc desc;
    desc.type = rhi::texture_type::type_cube;
    desc.width = face_size;
    desc.height = face_size;
    desc.mip_levels = 1;
    desc.array_layers = 6;
    desc.pixel_format = rhi::format::r8g8b8a8_unorm;
    desc.usage = rhi::texture_usage::sampled;

    rhi::rhi_texture_handle h = m_backend->create_texture(desc, subs);
    if (h == RHI_INVALID_HANDLE)
        throw std::runtime_error("Failed creating RGBA8 cubemap texture");

    managed_texture tex;
    tex.handle = h;
    tex.width = face_size;
    tex.height = face_size;
    tex.is_cube = true;
    if (m_backend->supports_bindless())
        tex.bindless_slot = m_backend->register_bindless_texture(h);

    m_owned_textures.push_back(h);
    if (!key.empty())
        m_cache.emplace(key, tex);
    return tex;
}

void vk_texture_manager::update_rgba8_2d(rhi::rhi_texture_handle handle, u32 width, u32 height, void const* rgba_pixels)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend || handle == RHI_INVALID_HANDLE || !rgba_pixels)
        throw std::runtime_error("Invalid update_rgba8_2d call");
    rhi::texture_subresource_data sub = {0, 0, rgba_pixels, size_t(width) * height * 4u, size_t(width) * 4u};
    m_backend->update_texture(handle, {sub});
}

void vk_texture_manager::destroy_texture(rhi::rhi_texture_handle handle)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_backend || handle == RHI_INVALID_HANDLE)
        return;

    for (auto it = m_cache.begin(); it != m_cache.end();)
    {
        if (it->second.handle == handle)
            it = m_cache.erase(it);
        else
            ++it;
    }
    for (auto it = m_level_scoped.begin(); it != m_level_scoped.end();)
    {
        if (it->second == handle)
            it = m_level_scoped.erase(it);
        else
            ++it;
    }
    for (auto it = m_owned_textures.begin(); it != m_owned_textures.end(); ++it)
    {
        if (*it == handle)
        {
            m_owned_textures.erase(it);
            break;
        }
    }
    m_backend->destroy_texture(handle);
}

bool vk_texture_manager::find_cached(std::string const& cache_key, managed_texture& out_tex) const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    auto it = m_cache.find(canonical_key(cache_key));
    if (it == m_cache.end())
        return false;
    out_tex = it->second;
    return true;
}

bool vk_texture_manager::find_level_scoped(std::string const& cache_key, managed_texture& out_tex) const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    std::string const key = canonical_key(cache_key);
    auto lit = m_level_scoped.find(key);
    if (lit == m_level_scoped.end())
        return false;
    auto it = m_cache.find(key);
    if (it == m_cache.end() || it->second.handle != lit->second)
        return false;
    out_tex = it->second;
    return true;
}

void vk_texture_manager::evict_level_scoped() noexcept
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_level_scoped.empty())
        return;

    std::vector<rhi::rhi_texture_handle> handles;
    handles.reserve(m_level_scoped.size());
    for (auto const& [key, handle] : m_level_scoped)
    {
        if (auto it = m_cache.find(key); it != m_cache.end() && it->second.handle == handle)
            m_cache.erase(it);
        if (handle != RHI_INVALID_HANDLE)
            handles.push_back(handle);
    }
    m_level_scoped.clear();

    if (!m_backend)
        return;
    for (auto handle : handles)
    {
        auto it = std::find(m_owned_textures.begin(), m_owned_textures.end(), handle);
        if (it != m_owned_textures.end())
            m_owned_textures.erase(it);
        m_backend->destroy_texture(handle);
    }
}

} // namespace xray::render::vulkan
