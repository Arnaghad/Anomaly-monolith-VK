#include "StdAfx.h"
#include "HoldProgress.h"
#include "ui_base.h"

#include "../Include/xrRender/UIRender.h"
#include "../Include/xrRender/UIShader.h"

namespace {

constexpr pcstr SECTION = "hud_hold_progress";

// Sutherland-Hodgman clip of a convex polygon to y >= y_line (screen y grows
// downward). A quad clipped by one line yields at most 5 vertices.
u32 clip_below(const Fvector2* in, u32 count, float y_line, Fvector2* out)
{
    u32 out_count = 0;
    for (u32 i = 0; i < count; ++i)
    {
        const Fvector2& from = in[i];
        const Fvector2& to = in[(i + 1) % count];
        const bool a_in = from.y >= y_line;
        const bool b_in = to.y >= y_line;
        if (a_in) out[out_count++] = from;
        if (a_in != b_in)
        {
            const float fraction = (y_line - from.y) / (to.y - from.y);
            out[out_count++].set(from.x + (to.x - from.x) * fraction, y_line);
        }
    }
    return out_count;
}

void push_fan(const Fvector2* points, u32 count, u32 color)
{
    for (u32 vertex = 1; vertex + 1 < count; ++vertex)
    {
        UIRender->PushPoint(points[0].x,          points[0].y,          0, color, 0.f, 0.f);
        UIRender->PushPoint(points[vertex].x,     points[vertex].y,     0, color, 0.f, 0.f);
        UIRender->PushPoint(points[vertex + 1].x, points[vertex + 1].y, 0, color, 0.f, 0.f);
    }
}

} // namespace

CHoldProgress::CHoldProgress()
{
    m_shader->create("hud\\crosshair");   // untextured, blended

    // The y default is maingame.xml's quick_info line. The radius is a fraction of
    // screen height because UI space stretches per axis: a circle in UI units draws
    // as an ellipse off 4:3.
    m_text_color  = READ_IF_EXISTS(pSettings, r_color, SECTION, "text_color", color_rgba(225, 225, 250, 255));
    m_text_y      = READ_IF_EXISTS(pSettings, r_float, SECTION, "text_y", 670.f);
    m_radius      = READ_IF_EXISTS(pSettings, r_float, SECTION, "radius", 0.01875f);
    m_thickness   = READ_IF_EXISTS(pSettings, r_float, SECTION, "thickness", 0.22f);
    m_segments    = _max(READ_IF_EXISTS(pSettings, r_u32, SECTION, "segments", 96u), 8u);
    m_track_color = READ_IF_EXISTS(pSettings, r_color, SECTION, "track_color", color_rgba(255, 255, 255, 80));
    m_fill_color  = READ_IF_EXISTS(pSettings, r_color, SECTION, "fill_color", color_rgba(225, 225, 250, 255));
}

void CHoldProgress::Show(pcstr text, float progress)
{
    m_text        = text ? text : "";
    m_progress    = _min(_max(progress, 0.f), 1.f);
    m_shown_frame = Device.dwFrame;
    m_visible     = true;
}

void CHoldProgress::Hide()
{
    m_visible = false;
}

// Filled bottom-to-top up to a water line at `frac` of the ring's height.
void CHoldProgress::DrawRing(float cx, float cy, float r_in, float r_out, float frac, u32 color) const
{
    if (frac <= 0.f) return;
    const float y_line = (frac >= 1.f) ? (cy - r_out)
                                       : (cy + r_out - 2.f * r_out * frac);

    UIRender->SetShader(*m_shader);
    UIRender->CacheSetCullMode(IUIRender::cmNONE);
    // Upper bound: a clipped quad fans into at most 3 triangles.
    UIRender->StartPrimitive(m_segments * 9, IUIRender::ptTriList, UI().m_currentPointType);

    for (u32 i = 0; i < m_segments; ++i)
    {
        const float a0 = PI_MUL_2 * (float(i)     / float(m_segments));
        const float a1 = PI_MUL_2 * (float(i + 1) / float(m_segments));
        const float s0 = _sin(a0), c0 = _cos(a0);
        const float s1 = _sin(a1), c1 = _cos(a1);

        Fvector2 quad[4], clipped[8];
        quad[0].set(cx + r_out * s0, cy - r_out * c0);
        quad[1].set(cx + r_out * s1, cy - r_out * c1);
        quad[2].set(cx + r_in  * s1, cy - r_in  * c1);
        quad[3].set(cx + r_in  * s0, cy - r_in  * c0);

        const u32 count = clip_below(quad, 4, y_line, clipped);
        if (count >= 3) push_fan(clipped, count, color);
    }

    UIRender->FlushPrimitive();
    UIRender->CacheSetCullMode(IUIRender::cmCCW);
}

// A caller that shows from its update runs before this frame's render, one that
// shows from the render phase runs just before it: one frame of slack covers both.
void CHoldProgress::Render()
{
    if (!m_visible || Device.dwFrame - m_shown_frame > 1)
        return;

    if (CGameFont* font = UI().Font().pFontGraffiti22Russian)
    {
        font->SetAligment(CGameFont::alCenter);
        font->SetColor(m_text_color);
        // CGameFont::Out is printf-style: text goes through "%s".
        font->Out(Device.dwWidth * 0.5f, Device.dwHeight * (m_text_y / UI_BASE_HEIGHT), "%s", m_text.c_str());
    }

    const float cx    = Device.dwWidth * 0.5f;
    const float cy    = Device.dwHeight * 0.5f;
    const float r_out = Device.dwHeight * m_radius;
    const float r_in  = r_out * (1.f - m_thickness);

    DrawRing(cx, cy, r_in, r_out, 1.f, m_track_color);
    DrawRing(cx, cy, r_in, r_out, m_progress, m_fill_color);
}
