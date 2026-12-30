#pragma once

#include "dds/dds_loader.h"
#include "rhi/rhi_types.h"
#include "vulkan/vulkan_backend.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace xray::render::vulkan
{

struct managed_texture
{
    rhi::rhi_texture_handle handle = RHI_INVALID_HANDLE;
    u32 width = 0;
    u32 height = 0;
    u32 bindless_slot = 0;
    bool is_cube = false;
    bool srgb = false;
    bool has_cutout_alpha = true;
};

struct texture_sequence
{
    std::vector<managed_texture> frames;
    u32 frame_duration_ms = 1;
    bool cycled = false;

    // R4 CTexture::apply_seq uses the continual clock and repeats both ends on reversal.
    managed_texture const& frame_at(u32 time_ms) const noexcept
    {
        auto const count = frames.size();
        auto index = (time_ms / frame_duration_ms) % (cycled ? 2 * count : count);
        if (index >= count)
            index = 2 * count - 1 - index;
        return frames[index];
    }
};

class XRAY_RENDER_VK_API vk_texture_manager
{
public:
    vk_texture_manager() = default;
    ~vk_texture_manager();

    vk_texture_manager(vk_texture_manager const&) = delete;
    vk_texture_manager& operator=(vk_texture_manager const&) = delete;

    bool initialize(vulkan_backend& backend);
    void shutdown() noexcept;

    managed_texture load_dds_file(
        std::filesystem::path const& path,
        std::string const& cache_key = {},
        dds::dds_load_options const& options = {});

    managed_texture load_dds_memory(
        std::string const& cache_key,
        void const* data,
        size_t size,
        dds::dds_load_options const& options = {},
        bool level_scoped = false);

    managed_texture upload_decoded_dds(
        std::string const& cache_key,
        dds::loaded_dds_texture const& loaded,
        dds::dds_load_options const& options = {},
        bool level_scoped = false);

    static std::string canonical_key(std::string const& key);
    u32 compute_skip_mips(std::string const& canonical_name) const noexcept;

    managed_texture create_rgba8_2d(
        std::string const& cache_key,
        u32 width,
        u32 height,
        void const* rgba_pixels,
        bool srgb = false);

    managed_texture create_cubemap_rgba8(
        std::string const& cache_key,
        u32 face_size,
        std::array<std::vector<u8>, 6> const& faces_rgba);

    void update_rgba8_2d(rhi::rhi_texture_handle handle, u32 width, u32 height, void const* rgba_pixels);
    void destroy_texture(rhi::rhi_texture_handle handle);

    bool find_cached(std::string const& cache_key, managed_texture& out_tex) const;
    bool find_level_scoped(std::string const& cache_key, managed_texture& out_tex) const;
    void evict_level_scoped() noexcept;

    void set_scene_filtering(float anisotropy, float lod_bias);
    void set_texture_lod(int texture_lod) noexcept { m_texture_lod = std::clamp(texture_lod, 0, 4); }
    int texture_lod() const noexcept { return m_texture_lod; }
    float scene_lod_bias() const noexcept { return m_scene_lod_bias; }
    rhi::rhi_texture_handle white_texture() const noexcept { return m_white_texture.handle; }
    rhi::rhi_texture_handle neutral_cubemap() const noexcept { return m_neutral_cube.handle; }
    rhi::rhi_sampler_handle linear_clamp_sampler() const noexcept { return m_linear_clamp; }
    rhi::rhi_sampler_handle linear_repeat_sampler() const noexcept { return m_linear_repeat; }
    rhi::rhi_sampler_handle scene_repeat_sampler() const noexcept { return m_scene_repeat; }
    rhi::rhi_sampler_handle scene_clamp_sampler() const noexcept { return m_scene_clamp; }
    rhi::rhi_sampler_handle terrain_sampler() const noexcept { return m_terrain_sampler; }
    rhi::rhi_sampler_handle nearest_clamp_sampler() const noexcept { return m_nearest_clamp; }

private:
    vulkan_backend* m_backend = nullptr;
    managed_texture m_white_texture;
    managed_texture m_neutral_cube;
    rhi::rhi_sampler_handle m_linear_clamp = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle m_linear_repeat = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle m_scene_repeat = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle m_scene_clamp = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle m_terrain_sampler = RHI_INVALID_HANDLE;
    rhi::rhi_sampler_handle m_nearest_clamp = RHI_INVALID_HANDLE;
    float m_scene_anisotropy = 8.0f;
    float m_scene_lod_bias = -0.5f;
    int m_texture_lod = 1;
    mutable std::recursive_mutex m_mutex;
    std::unordered_map<std::string, managed_texture> m_cache;
    std::unordered_map<std::string, rhi::rhi_texture_handle> m_level_scoped;
    std::vector<rhi::rhi_texture_handle> m_owned_textures;
};

} // namespace xray::render::vulkan
