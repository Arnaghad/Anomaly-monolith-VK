#pragma once

#include <cmath>

namespace xray::render
{
struct loading_screen_rect
{
    float left, top, right, bottom;
};

struct loading_screen_quad
{
    loading_screen_rect bounds;
    loading_screen_rect uv;
};

struct loading_screen_layout
{
    loading_screen_quad progress, background, left_panel, right_panel, logo;
    float text_x, text_y, text_width;
    bool widescreen;
};

inline loading_screen_layout anomaly_loading_screen_layout(float width, float height)
{
    float const kx = width / 1024.0f;
    float const ky = height / 768.0f;
    float const aspect = width / height;
    bool const widescreen = aspect > 1.34f;
    float const content_scale = aspect > 1.77f ? 0.75f : widescreen ? 0.8333f : 1.0f;
    float const content_width = 1024.0f * content_scale;
    float const panel_width = 0.5f * (width - content_width * kx);
    float const content_right = width - panel_width;
    float const progress_left = panel_width + 260.0f * content_scale * kx;

    return {
        {{progress_left, 599.0f * ky, progress_left + 506.0f * content_scale * kx, 603.0f * ky},
            {0.0f, 772.0f / 1024.0f, 506.0f / 1024.0f, 776.0f / 1024.0f}},
        {{panel_width, 0.0f, content_right, height}, {0.0f, 0.0f, 1.0f, 0.75f}},
        {{0.0f, 0.0f, panel_width, height}, {0.0f, 0.0f, 0.125f, 0.75f}},
        {{content_right, 0.0f, width, height}, {0.125f, 0.0f, 0.25f, 0.75f}},
        {{panel_width, 173.0f * ky, content_right, 572.0f * ky}, {0.0f, 0.0f, 1.0f, 0.77926f}},
        width * 0.5f, 622.0f * ky, 600.0f * kx * (widescreen ? 0.8f : 1.0f), widescreen
    };
}

inline float loading_screen_progress_alpha(unsigned segment, unsigned total, int stage, int max_stage)
{
    float const filled = max_stage > 0 ? float(stage + 1) * float(total) / float(max_stage) : 0.0f;
    return 1.0f / (std::exp((float(segment) - filled) * 0.5f) + 1.0f);
}
}
