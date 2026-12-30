#pragma once

#include "effects/vk_detail_grass.h"
#include "effects/vk_environment_weather.h"
#include "effects/vk_particles_wallmarks.h"
#include "effects/vk_soft_particles.h"
#include "materials/vk_advanced_shading.h"
#include "materials/vk_material_library.h"
#include "postprocess/vk_postprocess_stack.h"
#include "postprocess/vk_taa.h"
#include "rhi/shader_compiler.h"
#include "scene/vk_scene_renderer.h"
#include "shadows/vk_lru_shadow_atlas.h"
#include "ui/vk_texture_manager.h"
#include "ui/vk_ui_renderer.h"
#include "vulkan/vk_render_thread.h"
#include "vulkan/vk_secondary_recorder.h"
#include "vulkan/vulkan_backend.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_set>

class IKinematics;

namespace particles_systems
{
class library_interface;
}

namespace xray::render::vulkan
{

struct vk_render_context
{
    static vk_render_context& instance();

    bool initialize(pal::native_surface_handle surface);
    void shutdown() noexcept;
    void reset(pal::native_surface_handle surface, u32 width, u32 height);

    bool begin_frame();
    bool end_frame_and_present();
    void begin_loading_screen();
    bool srgb_output() const noexcept;
    bool is_in_frame() const noexcept
    {
        if (render_thread.is_render_thread())
            return in_frame.load(std::memory_order_acquire);
        return async_capture_active || (!render_thread.is_busy() && in_frame.load(std::memory_order_acquire));
    }
    double flush_render_thread();
    void ensure_main_thread_gpu_access();
    bool abort_async_capture_and_begin_sync();

    struct decoded_vfs_dds
    {
        std::string key;
        dds::loaded_dds_texture dds;
        bool level_scoped = false;
    };

    struct decoded_vfs_ogf
    {
        ogf_model model;
        std::vector<decoded_vfs_dds> textures;
        std::vector<std::string> missing_textures;
        bool valid = false;
    };

    managed_texture load_vfs_dds(std::string const& name, bool level_first = false);
    std::shared_ptr<texture_sequence const> load_vfs_sequence(std::string const& name);
    static std::string canonical_vfs_dds_key(std::string const& name);
    bool decode_vfs_dds(std::string const& name, bool level_first, decoded_vfs_dds& out);
    bool is_missing_vfs_dds(std::string const& canonical_key) const;
    void mark_missing_vfs_dds(std::string const& canonical_key);
    void clear_missing_vfs_dds() noexcept;
    terrain_detail_textures load_terrain_details(std::array<std::string, 5> names);
    void clear_terrain_details() noexcept;
    static bool read_vfs_ogf(char const* name, ogf_model& model);
    gpu_ogf_model upload_vfs_ogf(char const* name);
    decoded_vfs_ogf decode_vfs_ogf(char const* name, std::unordered_set<std::string>* skip_texture_keys = nullptr);
    gpu_ogf_model upload_decoded_ogf(decoded_vfs_ogf const& decoded);
    // Record the live engine pose outside the active render pass.
    static bool has_skinned_submesh(ogf_instance const& instance) noexcept;
    static u16 transpose_ogf_bones(IKinematics& kinematics, float* out_matrices) noexcept;
    void dispatch_prepared_ogf_skinning(ogf_instance& instance, IKinematics& kinematics,
        float const* bone_matrices, u16 bone_count);
    bool try_reuse_ogf_skinning(ogf_instance& instance, IKinematics& kinematics, bool exact_bones = true,
        bool already_calculated = false);
    void prepare_ogf_skinning(ogf_instance& instance, IKinematics& kinematics, bool exact_bones = true,
        bool already_calculated = false);

    enum class frame_kind : u8
    {
        none = 0,
        loading,
        main_menu,
        pause_menu,
        world,
    };

    bool initialized = false;
    std::string last_init_error;
    std::atomic<bool> in_frame{false};
    bool async_capture_active = false;
    u32 width = 1280;
    u32 height = 720;
    std::atomic<u32> committed_width{1280};
    std::atomic<u32> committed_height{720};
    std::atomic<bool> committed_srgb_output{false};
    std::atomic<bool> swapchain_needs_reset{false};
    frame_kind current_frame_kind = frame_kind::none;
    frame_kind last_presented_frame = frame_kind::none;
    bool presented_world = false;
    bool presented_animation = false;
    bool presented_hud = false;
    u32 world_batches = 0;
    u32 world_models = 0;
    u32 world_animated = 0;
    double last_begin_frame_ms = 0.0;
    double last_end_present_ms = 0.0;

    vulkan_backend backend;
    vk_render_thread render_thread;
    rhi::shader_compiler compiler;
    vk_texture_manager textures;
    vk_ui_renderer ui;
    vk_scene_renderer scene;
    vk_secondary_recorder secondary_recorder;

    vk_material_library materials;
    vk_advanced_shading advanced_shading;
    vk_detail_grass grass;
    vk_effects_renderer effects;
    vk_particle_system particles;
    vk_soft_particles soft_particles;
    vk_wallmark_system wallmarks;
    vk_weather_cycle weather;
    vk_weather_effects_renderer weather_effects;
    vk_postprocess_stack postprocess;
    vk_taa_renderer taa;
    vk_lru_shadow_atlas shadow_atlas;

    particles_systems::library_interface const* particles_library = nullptr;
    scene_camera active_camera;
    std::vector<std::pair<std::array<std::string, 5>, terrain_detail_textures>> terrain_detail_arrays;

    std::function<bool()> should_use_async_capture;
    std::function<vk_ui_command_list*()> acquire_async_ui_list;
    std::function<void()> commit_async_frame;
    std::function<void()> abort_async_frame;

private:
    vk_render_target_pair m_loading_screen;
    mutable std::mutex m_missing_dds_mutex;
    std::unordered_set<std::string> m_missing_vfs_dds;
};

} // namespace xray::render::vulkan
