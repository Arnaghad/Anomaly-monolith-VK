#include "postprocess/vk_postprocess_stack.h"
#include "rhi/rhi_enums.h"
#include "rhi/rhi_types.h"
#include "rhi/shader_compiler.h"
#include "ui/vk_texture_manager.h"
#include "ui/vk_ui_renderer.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"
#include "../src/Include/xrRender/LoadingScreenLayout.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h2_vk_ui_imgui_video_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void read_rgb(vulkan::vulkan_backend::captured_frame const& frame, u32 x, u32 y, u8& r, u8& g, u8& b)
{
    size_t const idx = (size_t(y) * frame.width + x) * 4u;
    b = frame.bgra[idx + 0];
    g = frame.bgra[idx + 1];
    r = frame.bgra[idx + 2];
}

} // namespace

int main()
{
    auto const standard = anomaly_loading_screen_layout(1024.0f, 768.0f);
    check(!standard.widescreen && standard.background.uv.bottom == 0.75f
            && standard.background.bounds.left == 0.0f && standard.background.bounds.right == 1024.0f
            && standard.background.bounds.top == 0.0f && standard.background.bounds.bottom == 768.0f,
        "4:3 loading background covers the screen and excludes progress rows of the atlas");
    auto const check_widescreen_layout = [](float width, float height)
    {
        auto const wide = anomaly_loading_screen_layout(width, height);
        auto const& left = wide.left_panel.bounds;
        auto const& center = wide.background.bounds;
        auto const& right = wide.right_panel.bounds;
        check(wide.widescreen && left.left == 0.0f && left.right == center.left
                && center.right == right.left && right.right == width
                && left.top == 0.0f && center.top == 0.0f && right.top == 0.0f
                && left.bottom == height && center.bottom == height && right.bottom == height,
            "widescreen loading artwork covers the screen without gaps");
    };
    check_widescreen_layout(1680.0f, 1050.0f);
    check_widescreen_layout(2560.0f, 1440.0f);
    check(loading_screen_progress_alpha(20, 40, 13, 17) > loading_screen_progress_alpha(20, 40, 3, 17),
        "loading stages advance the same atlas progress bar on both renderers");

    auto surface = xray::pal::native_surface_handle::from_offscreen(101);
    vulkan::surface_adapter::set_surface_extent(surface, 256, 256);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize");

    rhi::shader_compiler compiler;
    vulkan::vk_texture_manager textures;
    check(textures.initialize(backend), "vk_texture_manager::initialize");

    vulkan::vk_ui_renderer ui;
    check(ui.initialize(backend, textures, compiler), "vk_ui_renderer::initialize");
    ui.set_viewport_size(256, 256);

    // 1. Optional real Anomaly UI DDS texture check
    std::filesystem::path const real_ui_dds = XRAY_ANOMALY_DATA_ROOT "/gamedata/textures/ui/cursor_cross.dds";
    vulkan::managed_texture cursor_tex;
    if (std::filesystem::exists(real_ui_dds))
    {
        cursor_tex = textures.load_dds_file(real_ui_dds, "ui/cursor_cross");
        check(cursor_tex.handle != RHI_INVALID_HANDLE && cursor_tex.width > 0, "load real Anomaly cursor_cross.dds");
    }

    // 2. Solid 4x4 white/tinted texture for UI quad + procedural 16x16 font atlas
    std::vector<u8> font_rgba(16 * 16 * 4, 255);
    auto font_tex = textures.create_rgba8_2d("test_font_atlas", 16, 16, font_rgba.data(), false);
    check(font_tex.handle != RHI_INVALID_HANDLE, "create font atlas texture");
    u8 const edge_pixels[] = {0, 0, 0, 255, 255, 255, 255, 255};
    auto edge = textures.create_rgba8_2d("test_ui_edge", 2, 1, edge_pixels, false);
    check(edge.handle != RHI_INVALID_HANDLE, "create UI edge texture");

    vulkan::vk_video_surface video;
    video.create(textures, 32, 32);
    check(video.texture_handle() != RHI_INVALID_HANDLE, "create vk_video_surface");

    // Upload YUV420 frame #1 -> strong pure blue (Y=41, U=240, V=110 -> ~R=0,G=0,B=255)
    std::vector<u8> y_plane(32 * 32, 41);
    std::vector<u8> u_plane(16 * 16, 240);
    std::vector<u8> v_plane(16 * 16, 110);
    video.upload_yuv420(y_plane.data(), u_plane.data(), v_plane.data(), 32, 16);

    // Frame #1: UI quad with scissor + Font glyph + Video surface + ImGui list + Loading bar
    backend.clear_render_target(rhi::format::b8g8r8a8_unorm, 0.0f, 0.0f, 0.0f, 1.0f);
    check(backend.begin_frame(), "begin_frame #1");
    ui.reset_frame_stats();

    // Scissored red quad covering [10..90, 10..60], clipped to [10..50, 10..60]
    ui.push_scissor(10, 10, 40, 50);
    ui.draw_quad(RHI_INVALID_HANDLE, 10.0f, 10.0f, 90.0f, 60.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xff0000ffu, vulkan::ui_blend_mode::opaque);
    ui.pop_scissor();

    // Video frame quad at [10..70, 70..130] (blue in frame 1)
    video.draw(ui, 10.0f, 70.0f, 60.0f, 60.0f);

    // Font glyph quad at [100..150, 10..60] in yellow
    vulkan::ui_glyph_quad glyph = {100.0f, 10.0f, 150.0f, 60.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xff00ffffu};
    ui.draw_glyph_quads(font_tex.handle, &glyph, 1, vulkan::ui_blend_mode::alpha);

    // ImGui draw list quad at [160..220, 10..60] in magenta (clipped to include full rect)
    vulkan::vk_imgui_draw_list dl;
    dl.vertices = {
        {160.0f, 10.0f, 0.0f, 0.0f, 0xffff00ffu},
        {220.0f, 10.0f, 1.0f, 0.0f, 0xffff00ffu},
        {220.0f, 60.0f, 1.0f, 1.0f, 0xffff00ffu},
        {160.0f, 60.0f, 0.0f, 1.0f, 0xffff00ffu}
    };
    dl.indices = {0, 1, 2, 0, 2, 3};
    dl.commands.push_back({6, 0, 0, {160.0f, 10.0f, 220.0f, 60.0f}, font_tex.handle});
    ui.render_imgui_lists({dl});

    // Optional cursor quad if real DDS loaded
    if (cursor_tex.handle != RHI_INVALID_HANDLE)
        ui.draw_quad(cursor_tex.handle, 224.0f, 10.0f, 250.0f, 36.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffffu, vulkan::ui_blend_mode::alpha);

    // Loading progress bar at bottom ([38..218, 200..215] at 100% cyan)
    vulkan::vk_loading_screen::render(ui, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, 1.0f, 0xffffff00u);
    ui.set_linearize_colors(true);
    ui.draw_quad(font_tex.handle, 100.0f, 70.0f, 150.0f, 130.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xff606060u,
        vulkan::ui_blend_mode::opaque);
    ui.draw_quad(edge.handle, 160, 80, 164, 82, 0, 0, 1, 1);
    ui.draw_quad(edge.handle, 160, 84, 162, 85, 0, 0, 1, 1);
    ui.set_linearize_colors(false);

    check(ui.frame_stats().draw_calls >= 5, "UI renderer submitted >= 5 draw calls");
    check(backend.end_frame(), "end_frame #1");
    check(backend.present(), "present #1");

    auto f1 = backend.capture_frame();
    check(f1.width == 256 && f1.height == 256, "capture #1 dimensions 256x256");

    u8 r = 0, g = 0, b = 0;
    read_rgb(f1, 25, 30, r, g, b); // inside scissored red quad
    check(r > 200 && g < 30 && b < 30, "scissored quad unclipped region is red");
    read_rgb(f1, 70, 30, r, g, b); // clipped right half should remain black clear
    check(r < 20 && g < 20 && b < 20, "scissored quad clipped region stayed clear");
    read_rgb(f1, 40, 100, r, g, b); // video frame #1 (blue)
    check(b > 180 && r < 40, "YUV420 video frame #1 rendered blue");
    read_rgb(f1, 125, 35, r, g, b); // yellow font glyph
    check(r > 200 && g > 200 && b < 30, "font glyph quad rendered yellow");
    read_rgb(f1, 190, 35, r, g, b); // magenta ImGui draw list
    check(r > 200 && g < 30 && b > 200, "ImGui draw list rendered magenta");
    read_rgb(f1, 128, 207, r, g, b); // cyan loading bar
    check(g > 200 && b > 200 && r < 40, "loading bar rendered cyan");
    read_rgb(f1, 125, 100, r, g, b);
    check(std::abs(int(r) - 96) <= 1 && g == r && b == r, "sRGB UI colors round-trip through the sRGB swapchain");
    // At 2x, keep the transition smoother than nearest and narrower than bilinear (64/191).
    read_rgb(f1, 161, 80, r, g, b);
    check(r > 30 && r < 60, "enlarged UI edge preserves a dark transition");
    read_rgb(f1, 162, 80, r, g, b);
    check(r > 195 && r < 225, "enlarged UI edge preserves a light transition");
    read_rgb(f1, 161, 84, r, g, b);
    check(r == 255, "native UI texel remains unchanged");

    // Frame #2: update YUV420 video frame to strong green (Y=149, U=43, V=21 -> ~R=0,G=255,B=0)
    std::fill(y_plane.begin(), y_plane.end(), 149);
    std::fill(u_plane.begin(), u_plane.end(), 43);
    std::fill(v_plane.begin(), v_plane.end(), 21);
    video.upload_yuv420(y_plane.data(), u_plane.data(), v_plane.data(), 32, 16);

    check(backend.begin_frame(), "begin_frame #2");
    ui.draw_quad(RHI_INVALID_HANDLE, 0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffffu,
        vulkan::ui_blend_mode::opaque);
    backend.set_scissor(10, 10, 20, 20);
    backend.clear_color(0.0f, 0.0f, 0.0f, 1.0f);
    video.draw(ui, 10.0f, 70.0f, 60.0f, 60.0f);
    check(backend.end_frame(), "end_frame #2");
    check(backend.present(), "present #2");

    auto f2 = backend.capture_frame();
    read_rgb(f2, 40, 100, r, g, b);
    check(g > 180 && r < 40 && b < 40, "YUV420 dynamic video frame #2 updated to green");
    read_rgb(f2, 128, 128, r, g, b);
    check(r == 0 && g == 0 && b == 0, "loading clear erases previously drawn scene color outside the scissor");
    read_rgb(f2, 255, 255, r, g, b);
    check(r == 0 && g == 0 && b == 0, "loading clear covers the last row and column");

    // Frame #3: blend loading UI as SDR and convert only when presenting it.
    vulkan::vk_render_target_pair loading_target;
    check(loading_target.create(backend, 256, 256, false), "create SDR loading target");
    check(backend.begin_frame(), "begin_frame #3");
    backend.end_render_pass();
    loading_target.begin_pass();
    ui.draw_quad(RHI_INVALID_HANDLE, 0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xff202020u,
        vulkan::ui_blend_mode::opaque);
    ui.draw_quad(RHI_INVALID_HANDLE, 8.0f, 8.0f, 248.0f, 248.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0x80e0e0e0u,
        vulkan::ui_blend_mode::alpha);
    loading_target.end_pass_for_sampling();
    backend.begin_presentation_pass();
    ui.set_linearize_colors(true);
    ui.draw_quad(loading_target.color_handle(), 0.0f, 0.0f, 256.0f, 256.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffffu,
        vulkan::ui_blend_mode::opaque);
    check(backend.end_frame(), "end_frame #3");
    check(backend.present(), "present #3");

    auto f3 = backend.capture_frame();
    read_rgb(f3, 128, 128, r, g, b);
    check(std::abs(int(r) - 128) <= 1 && g == r && b == r, "loading overlay blends in SDR like DX11");
    read_rgb(f3, 255, 255, r, g, b);
    check(std::abs(int(r) - 32) <= 1 && g == r && b == r, "loading artwork fills the final output pixel");
    loading_target.destroy();

    // Clean shutdown
    video.destroy();
    ui.shutdown();
    textures.shutdown();
    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf = backend.performance();
    check(perf.device_memory.live_allocations == 0 && perf.device_memory.live_bytes == 0,
        "zero live Vulkan device allocations after UI/video shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_vk_ui_imgui_video_contract\n");
    return 0;
}
