#pragma once

#include "xrCore/xrCore.h"
#include "effects/vk_detail_grass.h"
#include "effects/grass_window.h"
#include "scene/vk_scene_renderer.h"
#include "shadows/vk_lru_shadow_atlas.h"
#include "shadows/vk_sun_shadow_grid.h"
#include "vulkan/vk_secondary_recorder.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class CFrustum;
class IKinematics;
class IReader;
class IRenderVisual;

namespace xray::render::vulkan
{
struct vk_render_context;

struct vk_ogf_snapshot_entry
{
    uintptr_t visual_key = 0;
    u32 name_offset = 0;
    u32 name_len = 0;
    float world[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };
    float hemi_factor = -1.0f;
    float sun_factor = -1.0f;
    bool has_hemi_cube = false;
    float hemi_cube[6] = {};
    IRenderable const* owner = nullptr;
    float sky_bounce = 0.0f;
    bool has_pose = false;
    u32 calc_serial = 0;
    u64 vis_lo = 0;
    u64 vis_hi = 0;
    u32 bone_float_offset = 0;
    u16 bone_count = 0;
};

struct vk_scene_snapshot
{
    bool require_world_models = false;
    std::vector<u32> visible_level_batches;
    std::vector<char> name_arena;
    std::vector<vk_ogf_snapshot_entry> world_entries;
    std::vector<vk_ogf_snapshot_entry> shadow_only_entries;
    std::vector<vk_ogf_snapshot_entry> hud_entries;
    std::vector<vk_ogf_snapshot_entry> cam_entries;
    std::vector<float> bone_floats;

    std::string sky0;
    std::string sky1;
    std::string env0;
    std::string env1;
    std::string clouds0;
    std::string clouds1;

    float cam_pos[3] = {};
    float time_sec = 0.0f;
    float wind_strength = 0.25f;
    float grass_radius = 60.0f;
    float grass_view_proj[16] = {};
    bool has_grass_view_proj = false;
    bool grass_window_updated = false;
    bool grass_any_visible = false;
    float grass_effective_radius = 0.0f;
    float grass_cell_grid[4] = {};
    u32 grass_cell_mask[8] = {};
    std::vector<grass_instance_desc> grass_active_instances;

    double cull_ms = 0.0;
    double grass_cpu_ms = 0.0;
    double skin_cpu_ms = 0.0;

    void clear() noexcept
    {
        require_world_models = false;
        visible_level_batches.clear();
        name_arena.clear();
        world_entries.clear();
        shadow_only_entries.clear();
        hud_entries.clear();
        cam_entries.clear();
        bone_floats.clear();
        sky0.clear();
        sky1.clear();
        env0.clear();
        env1.clear();
        clouds0.clear();
        clouds1.clear();
        has_grass_view_proj = false;
        grass_window_updated = false;
        grass_any_visible = false;
        grass_effective_radius = 0.0f;
        std::memset(grass_cell_grid, 0, sizeof(grass_cell_grid));
        std::memset(grass_cell_mask, 0, sizeof(grass_cell_mask));
        grass_active_instances.clear();
        cull_ms = grass_cpu_ms = skin_cpu_ms = 0.0;
    }
};

struct vk_ui3d_snapshot_batch
{
    float view[16] = {};
    float proj[16] = {};
    scene_lighting lighting;
    std::vector<char> name_arena;
    std::vector<vk_ogf_snapshot_entry> entries;
    std::vector<float> bone_floats;
};

class vk_game_scene
{
public:
    explicit vk_game_scene(vk_render_context& context);
    ~vk_game_scene();
    vk_game_scene(vk_game_scene const&) = delete;
    vk_game_scene& operator=(vk_game_scene const&) = delete;

    static level_data read_level(IReader& reader);
    u32 upload_level(level_data const& input, shared_str const& level_name);
    void set_level_details(grass_level_data&& details);
    void unload();

    void enqueue_model_preload(char const* name);
    void enqueue_model_preload_priority(char const* name);
    u32 drain_preloaded_models(double budget_ms = 2.5);

    void clear_submissions();
    void clear_shadow_submissions();
    void submit(IRenderVisual& visual, Fmatrix const& world, float hemi_factor = -1.0f, float sun_factor = -1.0f,
        float const* hemi_cube = nullptr, IRenderable const* owner = nullptr, float sky_bounce = 0.f);
    void submit_shadow_caster(IRenderVisual& visual, Fmatrix const& world, IRenderable const* owner = nullptr);
    void submit_hud(IRenderVisual& visual, Fmatrix const& world, bool cam_attached, float hemi_factor = -1.0f,
        float sun_factor = -1.0f, float const* hemi_cube = nullptr, float sky_bounce = 0.f);
    void submit_ui3d(IRenderVisual& visual, Fmatrix const& world);
    void clear_ui3d_submissions();

    // Standalone begin+world render (used by legacy/test callers).
    bool begin_frame(scene_camera const& camera, scene_lighting const& lighting,
        CFrustum const& frustum, char const* sky0, char const* sky1);

    using grass_snap_fn = std::function<bool(float x, float z, float y_base, float y_height, float& out_y)>;
    using occ_visible_fn = std::function<bool(float const min[3], float const max[3])>;

    void prepare_frame(CFrustum const& frustum, char const* sky0, char const* sky1,
        float const cam_pos[3], float time_sec, float wind_strength, grass_snap_fn const& snap_y = {},
        float grass_spacing = 0.6f, float grass_height = 1.0f,
        char const* env0 = nullptr, char const* env1 = nullptr,
        char const* clouds0 = nullptr, char const* clouds1 = nullptr,
        occ_visible_fn const& occ_visible = {},
        float const* grass_view_proj = nullptr,
        float grass_radius = 60.0f);

    void capture_scene_snapshot(vk_scene_snapshot& out,
        CFrustum const& frustum, char const* sky0, char const* sky1,
        float const cam_pos[3], float time_sec, float wind_strength, grass_snap_fn const& snap_y,
        float grass_spacing, float grass_height,
        char const* env0, char const* env1,
        char const* clouds0, char const* clouds1,
        occ_visible_fn const& occ_visible,
        float const* grass_view_proj,
        float grass_radius,
        int opt_static);
    void prepare_frame_from_snapshot(vk_scene_snapshot const& snap);
    void sync_uploaded_models_from_render_thread();
    void invalidate_capture_skin_cache() noexcept;
    void erase_capture_skin_visual(uintptr_t visual_key) noexcept;

    void capture_ui3d_snapshot(vk_ui3d_snapshot_batch& out,
        float const view[16], float const proj_3d_icons[16], scene_lighting const& lighting);
    void prepare_ui3d_snapshot_skinning(vk_ui3d_snapshot_batch const& batch, std::vector<ogf_instance>& out_instances);
    void render_ui3d_snapshot(vk_ui3d_snapshot_batch const& batch, std::vector<ogf_instance> const& instances);
    void set_optimize_static(int opt_static) noexcept { m_opt_static = std::clamp(opt_static, 0, 4); }
    void apply_environment(scene_lighting& lighting) const noexcept;
    u32 render_sun_shadow(scene_camera const& camera, scene_lighting& lighting, float near_extent = 20.0f,
        bool sun_enabled = true, IRenderable const* actor_ignore = nullptr);
    u32 render_local_shadows(scene_lighting& lighting, IRenderable const* actor_ignore = nullptr);
    u32 render_world_secondary(scene_camera const& camera, scene_lighting const& lighting);
    u32 render_world_inline(scene_camera const& camera, scene_lighting const& lighting);
    void render_world_extras(scene_camera const& camera, scene_lighting const& lighting);
    u32 render_soft_water(scene_camera const& camera, scene_lighting const& lighting,
        rhi::rhi_texture_handle scene_depth_tex, float time_sec, u32 viewport_w, u32 viewport_h);
    bool has_visible_water() const noexcept;
    bool has_visible_grass() const noexcept;
    bool has_hud_overlays() const noexcept { return !m_hud.instances.empty() || !m_cam.instances.empty(); }
    void render_world_only(scene_camera const& camera, scene_lighting const& lighting);
    void render_hud_overlays(float const view[16], float const proj_hud[16], float const proj_cam[16],
        scene_lighting const& hud_lighting);
    managed_texture load_texture(char const* name, bool local = false);

    // Renders world, HUD weapons, and cam-attached meshes inside an already begun frame,
    // leaving the presentation pass open for 2D HUD/UI overlays.
    void render_world_and_hud(scene_camera const& camera, scene_lighting const& lighting,
        CFrustum const& frustum, char const* sky0, char const* sky1,
        float const view[16], float const proj_hud[16], float const proj_cam[16],
        scene_lighting const* hud_lighting = nullptr);

    // Renders 3D UI preview items (CUI3dStatic) into the active presentation pass.
    void render_ui3d_direct(float const view[16], float const proj_3d_icons[16],
        scene_lighting const& lighting);

    struct frame_counts { u32 batches, models, animated, grass_instances; };
    frame_counts counts() const;
    gpu_level_scene const& level_summary() const noexcept { return m_level; }
    grass_level_data const& grass_summary() const noexcept { return m_grass_level; }

private:
    struct grass_cell_bound
    {
        float bounds[6] = {};
        bool valid = false;
    };

    struct submission
    {
        IRenderVisual* visual;
        Fmatrix world;
        float hemi_factor = -1.0f;
        float sun_factor = -1.0f;
        bool has_hemi_cube = false;
        float hemi_cube[6] = {};
        IRenderable const* owner = nullptr;
        float sky_bounce = 0.f;
    };

    struct instance_queue
    {
        std::vector<submission> submissions;
        std::vector<ogf_instance> instances;
        std::vector<ogf_instance> previous_instances;
        std::unordered_map<uintptr_t, size_t> instance_slots;
        std::unordered_map<uintptr_t, size_t> previous_slots;
        std::vector<IKinematics*> poses;
        std::vector<u8> skin_reused;
        std::vector<u32> snapshot_entry_indices;

        void clear() noexcept;
        u32 update(vk_render_context& ctx, std::unordered_map<std::string, gpu_ogf_model>& models,
            std::function<bool(std::string const&, gpu_ogf_model&)> const& try_take_preloaded = {},
            std::function<int(std::string const&, gpu_ogf_model&)> const& step_async_ready = {},
            std::function<void(std::string const&)> const& request_async = {});
        u32 update_from_snapshot(vk_render_context& ctx, std::unordered_map<std::string, gpu_ogf_model>& models,
            std::vector<vk_ogf_snapshot_entry> const& entries, std::vector<char> const& name_arena,
            std::vector<std::string>* out_newly_uploaded,
            std::function<bool(std::string const&, gpu_ogf_model&)> const& try_take_preloaded = {},
            std::function<int(std::string const&, gpu_ogf_model&)> const& step_async_ready = {},
            std::function<void(std::string const&)> const& request_async = {});
        bool has_poses() const noexcept;
        void reserve_reused_skinning(vk_render_context& ctx, bool exact_bones = true, bool already_calculated = false);
        void prepare_skinning(vk_render_context& ctx, bool exact_bones = true, bool reserved = false,
            bool manage_batch = true);
    };

    enum class ready_model_status : u8 { not_ready, in_progress, uploaded };

    managed_texture texture(char const* name, bool local = false);
    void cull_level_into(CFrustum const& frustum, occ_visible_fn const& occ_visible, float const* cam_pos,
        int opt_static,
        std::vector<std::pair<float, u32>>& opaque_indices,
        std::vector<u32>& other_indices,
        std::vector<std::vector<std::pair<float, u32>>>& worker_opaque,
        std::vector<std::vector<u32>>& worker_other,
        std::vector<u32>& out_batch_indices);
    void cull_level(CFrustum const& frustum, occ_visible_fn const& occ_visible = {}, float const* cam_pos = nullptr);
    void update_grass_window(float const cam_pos[3], grass_snap_fn const& snap_y, float spacing, float height_scale, float radius);
    float compute_grass_window_instances(float const cam_pos[3], grass_snap_fn const& snap_y,
        float spacing, float height_scale, float clamped_radius,
        std::array<grass_cell_bound, 256>& out_cells,
        float (&out_cell_grid)[4],
        std::vector<grass_instance_desc>& out_active);
    u32 compute_visible_grass_cells(CFrustum const& frustum, occ_visible_fn const& occ_visible,
        float const cam_pos[3], std::array<grass_cell_bound, 256> const& cells, u32 (&out_mask)[8]) const;
    void start_preload_worker();
    void stop_preload_worker() noexcept;
    void enqueue_texture_preload(std::string const& raw_name);
    ready_model_status step_ready_model_upload(std::string const& name, gpu_ogf_model& out_model, bool& did_gpu_work);
    bool try_upload_ready_model(std::string const& name, gpu_ogf_model& out_model);
    gpu_ogf_model upload_ogf_with_preloaded_textures(ogf_model const& model);

    vk_render_context& m_context;
    gpu_level_scene m_level;
    shared_str m_bar_guard_door;
    gpu_level_scene m_visible;
    std::unordered_map<std::string, gpu_ogf_model> m_models;
    std::unordered_set<std::string> m_unavailable_textures;
    managed_texture m_sky0;
    managed_texture m_sky1;
    managed_texture m_env0;
    managed_texture m_env1;
    managed_texture m_clouds0;
    managed_texture m_clouds1;
    grass_level_data m_grass_level;
    grass_window m_grass_window;
    bool m_has_grass = false;
    struct grass_snap_cache_entry
    {
        int32_t qx = 0;
        int32_t qz = 0;
        int32_t qy = 0;
        int32_t qh = 0;
        float snapped_y = 0.0f;
        u8 state = 0; // 0 = empty, 1 = hit, 2 = miss
    };
    static constexpr size_t k_grass_snap_cache_size = 1u << 17; // 131,072 entries (~3 MiB)
    std::vector<grass_snap_cache_entry> m_grass_snap_cache;
    std::array<grass_cell_bound, 256> m_grass_cells = {};
    float m_grass_cell_grid[4] = {};
    bool m_grass_any_visible = false;
    int m_opt_static = 0;
    instance_queue m_world;
    instance_queue m_shadow_only;
    instance_queue m_hud;
    instance_queue m_cam;
    instance_queue m_ui3d;
    std::vector<vk_shadow_caster_draw> m_shadow_casters;
    std::vector<vk_shadow_caster_draw> m_shadow_casters_far;
    std::vector<vk_shadow_caster_draw> m_shadow_casters_far_dyn;
    std::array<std::vector<secondary_draw_cmd>, vk_secondary_recorder::BUCKET_COUNT> m_buckets;
    std::vector<VkCommandBuffer> m_recorded_cmds;

    std::mutex m_preload_mutex;
    std::condition_variable m_preload_cv;
    std::thread m_preload_thread;
    bool m_preload_stop = false;
    std::atomic<bool> m_has_ready_models{false};
    std::unordered_set<std::string> m_enqueued_models;
    std::deque<std::string> m_pending_models;
    std::unordered_set<std::string> m_enqueued_textures;
    std::deque<std::string> m_pending_textures;
    struct preloaded_entry;
    struct preloaded_tex_entry;
    std::unordered_map<std::string, std::unique_ptr<preloaded_entry>> m_ready_models;
    std::unordered_map<std::string, std::unique_ptr<preloaded_tex_entry>> m_ready_textures;
    std::vector<std::unique_ptr<preloaded_tex_entry>> m_retired_ready_textures;
    std::vector<std::string> m_ready_missing_textures;
    std::vector<std::string> m_ready_failed_models;
    std::deque<std::string> m_ready_order;
    u32 m_drain_tick = 0;

    struct level_cull_bound
    {
        float bounds[6] = {};
        float cx = 0.0f, cy = 0.0f, cz = 0.0f;
        float diag = 0.0f;
        u32 batch_idx = 0;
        u8 valid_aabb = 0;
        u8 is_opaque_non_decal = 0;
    };
    struct level_cull_cluster
    {
        float bounds[6] = {};
        u32 start = 0;
        u32 count = 0;
        u8 valid_aabb = 0;
    };
    std::vector<level_cull_bound> m_cull_bounds;
    std::vector<level_cull_cluster> m_cull_clusters;
    std::vector<std::pair<float, u32>> m_cull_opaque_indices;
    std::vector<u32> m_cull_other_indices;
    std::vector<std::vector<std::pair<float, u32>>> m_cull_worker_opaque;
    std::vector<std::vector<u32>> m_cull_worker_other;

    struct bone_calc_task
    {
        IKinematics* kinematics = nullptr;
        bool exact = true;
    };
    struct skin_transpose_task
    {
        ogf_instance* instance = nullptr;
        IKinematics* kinematics = nullptr;
        u32 snapshot_target = 0; // 0=world, 1=shadow_only, 2=hud, 3=cam
        u32 entry_index = 0;
        u16 bone_count = 0;
    };
    std::vector<bone_calc_task> m_bone_parallel_tasks;
    std::vector<bone_calc_task> m_bone_serial_tasks;
    std::vector<IKinematics*> m_bone_seen;
    std::vector<skin_transpose_task> m_skin_transpose_tasks;
    std::vector<std::array<float, k_max_ogf_bones * 16>> m_skin_bone_scratch;

    // Main-thread-private snapshot capture state (isolated from Render Thread execution state)
    std::vector<u32> m_capture_batch_indices;
    std::vector<std::pair<float, u32>> m_capture_cull_opaque;
    std::vector<u32> m_capture_cull_other;
    std::vector<std::vector<std::pair<float, u32>>> m_capture_worker_opaque;
    std::vector<std::vector<u32>> m_capture_worker_other;

    grass_window m_capture_grass_window;
    std::array<grass_cell_bound, 256> m_capture_grass_cells = {};
    float m_capture_grass_cell_grid[4] = {};

    struct capture_skin_state
    {
        u64 name_hash = 0;
        u32 calc_serial = 0;
        u64 vis_lo = 0;
        u64 vis_hi = 0;
        u32 last_seen_gen = 0;
        u8 last_target_id = 0xff;
    };
    std::unordered_map<uintptr_t, capture_skin_state> m_capture_skin_cache;
    std::unordered_set<std::string> m_known_uploaded_models;
    std::vector<std::string> m_newly_uploaded_models;
    u32 m_capture_gen = 1;

    sun_shadow_grid m_sun_grid;
    bool m_sun_far_valid = false;
    rhi::rhi_texture_handle m_sun_far_atlas = RHI_INVALID_HANDLE;
    float m_sun_far_center[3] = {};
    float m_sun_far_dir[3] = {};
    float m_sun_far_half = 0.0f;
    float m_sun_far_view1[16] = {};
    float m_sun_far_proj1[16] = {};
    float m_sun_far_vp1[16] = {};
    rhi::rhi_texture_handle m_sun_far_static_cache = RHI_INVALID_HANDLE;
    u32 m_sun_far_static_cache_size = 0;
    u32 m_sun_far_tile_size = 0;
    bool m_sun_far_small_aref = false;
    bool m_sun_far_optimized = false;
    std::chrono::steady_clock::time_point m_sun_far_updated_at{};

public:
    struct prep_profile
    {
        double drain_ms = 0.0;
        double cull_ms = 0.0;
        double sky_ms = 0.0;
        double update_ms = 0.0;
        double skin_ms = 0.0;
        double grass_ms = 0.0;
        char upload_tag[48] = {};
        u32 upload_kb = 0;
        double upload_ms = 0.0;
    };
    prep_profile const& last_prep_profile() const noexcept { return m_prep_profile; }

private:
    prep_profile m_prep_profile = {};
};
}
