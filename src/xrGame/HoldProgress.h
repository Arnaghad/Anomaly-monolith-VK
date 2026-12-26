#pragma once

#include "../Include/xrRender/FactoryPtr.h"
class IUIShader;
#include "ui_defs.h"

// A hold prompt: one text line over a ring around the crosshair that fills with
// progress. It shows only on frames a caller shows it, so a caller re-shows it every
// frame and it disappears when the caller stops; the last Show of a frame wins.
// Its look is read from system.ltx [hud_hold_progress]; every key has a default.
class CHoldProgress
{
public:
    CHoldProgress();

    void Show(pcstr text, float progress);
    void Hide();
    void Render();

private:
    void DrawRing(float cx, float cy, float r_in, float r_out, float frac, u32 color) const;

    ui_shader m_shader;
    xr_string m_text;
    float     m_progress = 0.f;
    u32       m_shown_frame = 0;
    bool      m_visible = false;

    u32   m_text_color;
    float m_text_y;         // UI units, of UI_BASE_HEIGHT
    float m_radius;         // fraction of screen height
    float m_thickness;      // fraction of the outer radius
    u32   m_segments;
    u32   m_track_color;
    u32   m_fill_color;
};
