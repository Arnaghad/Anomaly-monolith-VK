#pragma once

#include "rhi/rhi_enums.h"
#include "rhi/rhi_types.h"
#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "vulkan/vulkan_backend.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace xray::render::vulkan
{

struct ui_vertex
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float u = 0.0f, v = 0.0f;
};
static_assert(sizeof(ui_vertex) == 36);

struct ui_glyph_quad
{
    float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
    u32 abgr = 0xffffffffu;
};

struct vk_imgui_vertex
{
    float x = 0.0f, y = 0.0f;
    float u = 0.0f, v = 0.0f;
    u32 abgr = 0xffffffffu;
};
static_assert(sizeof(vk_imgui_vertex) == 20);

struct vk_imgui_cmd
{
    u32 elem_count = 0;
    u32 idx_offset = 0;
    int32_t vtx_offset = 0;
    float clip_rect[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // left, top, right, bottom
    rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE;
};

struct vk_imgui_draw_list
{
    std::vector<vk_imgui_vertex> vertices;
    std::vector<u16> indices;
    std::vector<vk_imgui_cmd> commands;
};

enum class ui_blend_mode : u8
{
    alpha = 0,
    opaque,
    additive
};

struct vk_ui_scissor_rect
{
    u32 x = 0, y = 0, w = 0, h = 0;
};

struct vk_ui_recorded_imgui_batch
{
    std::vector<vk_imgui_draw_list> lists;
    float display_pos_x = 0.0f;
    float display_pos_y = 0.0f;
    float display_width = 0.0f;
    float display_height = 0.0f;
};

struct vk_ui_recorded_draw
{
    enum class kind : u8
    {
        vertices = 0,
        imgui = 1,
        ui3d_marker = 2
    };

    kind draw_kind = kind::vertices;
    rhi::rhi_texture_handle texture = RHI_INVALID_HANDLE;
    rhi::topology topo = rhi::topology::triangle_list;
    u32 first_vertex = 0;
    u32 vertex_count = 0;
    u32 batch_index = 0;
    ui_blend_mode blend = ui_blend_mode::alpha;
    float alpha_ref = 0.0f;
    bool alpha_mask = false;
    bool linearize_colors = false;
    u32 viewport_w = 1280;
    u32 viewport_h = 720;
    vk_ui_scissor_rect scissor = {};
};

struct vk_ui_command_list
{
    std::vector<ui_vertex> vertices;
    std::vector<vk_ui_recorded_imgui_batch> imgui_batches;
    std::vector<vk_ui_recorded_draw> draws;

    void clear() noexcept
    {
        vertices.clear();
        imgui_batches.clear();
        draws.clear();
    }
};

class XRAY_RENDER_VK_API vk_ui_renderer
{
public:
    vk_ui_renderer() = default;
    ~vk_ui_renderer();

    vk_ui_renderer(vk_ui_renderer const&) = delete;
    vk_ui_renderer& operator=(vk_ui_renderer const&) = delete;

    bool initialize(vulkan_backend& backend, vk_texture_manager& textures, rhi::shader_compiler& compiler);
    void shutdown() noexcept;

    bool is_initialized() const noexcept { return m_initialized; }

    void set_viewport_size(u32 width, u32 height);
    u32 viewport_width() const noexcept;
    u32 viewport_height() const noexcept;
    void set_linearize_colors(bool enabled) noexcept;
    bool linearize_colors() const noexcept;

    void begin_recording(vk_ui_command_list* target, u32 viewport_w, u32 viewport_h, bool linearize_colors);
    void end_recording() noexcept;
    bool is_recording() const noexcept { return m_record_target != nullptr; }
    void record_ui3d_marker(u32 batch_index);
    void replay(vk_ui_command_list const& list, std::function<void(u32)> const& on_ui3d_marker = {});

    void push_scissor(u32 x, u32 y, u32 width, u32 height);
    void pop_scissor();

    void draw_quad(
        rhi::rhi_texture_handle texture,
        float x0, float y0, float x1, float y1,
        float u0, float v0, float u1, float v1,
        u32 abgr = 0xffffffffu,
        ui_blend_mode blend = ui_blend_mode::alpha,
        float alpha_ref = 0.0f);

    void draw_vertices(
        rhi::rhi_texture_handle texture,
        rhi::topology topo,
        ui_vertex const* verts,
        size_t vertex_count,
        ui_blend_mode blend = ui_blend_mode::alpha,
        float alpha_ref = 0.0f,
        bool alpha_mask = false);

    void draw_glyph_quads(
        rhi::rhi_texture_handle font_atlas,
        ui_glyph_quad const* quads,
        size_t quad_count,
        ui_blend_mode blend = ui_blend_mode::alpha);

    void render_imgui_lists(
        std::vector<vk_imgui_draw_list> const& lists,
        float display_pos_x = 0.0f,
        float display_pos_y = 0.0f,
        float display_width = 0.0f,
        float display_height = 0.0f);

    struct stats
    {
        u32 draw_calls = 0;
        u32 vertices_submitted = 0;
    };
    void reset_frame_stats() noexcept
    {
        m_stats_draw_calls.store(0u, std::memory_order_relaxed);
        m_stats_vertices.store(0u, std::memory_order_relaxed);
    }
    stats frame_stats() const noexcept
    {
        return {m_stats_draw_calls.load(std::memory_order_relaxed),
            m_stats_vertices.load(std::memory_order_relaxed)};
    }

    static void unpack_abgr(u32 abgr, float& r, float& g, float& b, float& a) noexcept;

private:
    using scissor_rect = vk_ui_scissor_rect;

    void apply_2d_states_explicit(ui_blend_mode blend, rhi::topology topo, bool use_imgui_layout, u32 viewport_w, u32 viewport_h);
    void update_frame_ortho(float left, float top, float right, float bottom);
    void update_object_params_explicit(rhi::rhi_texture_handle tex, float alpha_ref, bool alpha_mask, bool linearize_colors);
    void draw_vertices_explicit(
        rhi::rhi_texture_handle texture,
        rhi::topology topo,
        ui_vertex const* verts,
        size_t vertex_count,
        ui_blend_mode blend,
        float alpha_ref,
        bool alpha_mask,
        u32 viewport_w,
        u32 viewport_h,
        bool linearize_colors,
        scissor_rect const& scissor);
    void render_imgui_lists_explicit(
        std::vector<vk_imgui_draw_list> const& lists,
        float display_pos_x,
        float display_pos_y,
        float display_width,
        float display_height,
        u32 viewport_w,
        u32 viewport_h,
        bool linearize_colors);

    vulkan_backend* m_backend = nullptr;
    vk_texture_manager* m_textures = nullptr;

    rhi::rhi_shader_handle m_ui_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_ui_ps = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_imgui_vs = RHI_INVALID_HANDLE;
    rhi::rhi_shader_handle m_imgui_ps = RHI_INVALID_HANDLE;

    rhi::rhi_buffer_handle m_frame_cb = RHI_INVALID_HANDLE;
    rhi::rhi_buffer_handle m_object_cb = RHI_INVALID_HANDLE;

    rhi::vertex_input_layout m_ui_layout;
    rhi::vertex_input_layout m_imgui_layout;

    // Live / Render-thread-only execution state
    u32 m_viewport_width = 1280;
    u32 m_viewport_height = 720;
    std::vector<scissor_rect> m_scissor_stack;
    std::atomic<u32> m_stats_draw_calls{0};
    std::atomic<u32> m_stats_vertices{0};
    bool m_linearize_colors = false;

    // Main-thread-only deferred UI recording state
    vk_ui_command_list* m_record_target = nullptr;
    u32 m_record_viewport_w = 1280;
    u32 m_record_viewport_h = 720;
    bool m_record_linearize = false;
    std::vector<scissor_rect> m_record_scissor_stack;

    bool m_initialized = false;
};

class XRAY_RENDER_VK_API vk_video_surface
{
public:
    vk_video_surface() = default;
    ~vk_video_surface();

    vk_video_surface(vk_video_surface const&) = delete;
    vk_video_surface& operator=(vk_video_surface const&) = delete;

    void create(vk_texture_manager& textures, u32 width, u32 height);
    void destroy() noexcept;

    void upload_rgba8(void const* rgba_pixels);
    void upload_yuv420(
        u8 const* y_plane, u8 const* u_plane, u8 const* v_plane,
        u32 y_stride, u32 uv_stride);

    void draw(vk_ui_renderer& ui, float x, float y, float w, float h, u32 abgr = 0xffffffffu) const;

    rhi::rhi_texture_handle texture_handle() const noexcept { return m_texture.handle; }
    u32 width() const noexcept { return m_width; }
    u32 height() const noexcept { return m_height; }

private:
    vk_texture_manager* m_textures = nullptr;
    managed_texture m_texture;
    u32 m_width = 0;
    u32 m_height = 0;
    std::vector<u8> m_rgba_scratch;
};

class XRAY_RENDER_VK_API vk_loading_screen
{
public:
    static void render(
        vk_ui_renderer& ui,
        rhi::rhi_texture_handle background_tex,
        rhi::rhi_texture_handle logo_tex,
        float progress_0_to_1,
        u32 bar_abgr = 0xff33aaeeu,
        ui_glyph_quad const* status_glyphs = nullptr,
        size_t status_glyph_count = 0,
        rhi::rhi_texture_handle font_atlas = RHI_INVALID_HANDLE);
};

} // namespace xray::render::vulkan
