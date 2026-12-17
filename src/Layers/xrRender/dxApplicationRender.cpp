#include "stdafx.h"

#include "dxApplicationRender.h"

extern bool use_reshade;
extern void render_reshade_effects();

namespace
{
// The TL shader adds half a pixel to screen-space vertices.
constexpr float legacy_tl_offset = -0.5f;
}

void dxApplicationRender::Copy(IApplicationRender& _in)
{
	*this = static_cast<dxApplicationRender&>(_in);
}

void dxApplicationRender::LoadBegin()
{
	loading = true;
	load_dx_resources();
	discord_gameinfo.loadscreen = true;
}

void dxApplicationRender::load_dx_resources()
{
	ll_hGeom.create(FVF::F_TL, RCache.Vertex.Buffer(), RCache.QuadIB);
	ll_hGeom2.create(FVF::F_TL, RCache.Vertex.Buffer(), NULL);
	sh_progress.create("hud\\default", "ui\\ui_actor_loadgame_screen");
	hLevelLogo_Add.create("hud\\default", "ui\\ui_actor_widescreen_sidepanels.dds");
	load_dx_logo();
}

void dxApplicationRender::load_dx_logo()
{
	if (*level_logo && level_logo[0])
		hLevelLogo.create("hud\\default", *level_logo);
	else
		hLevelLogo.destroy();
}

void dxApplicationRender::destroy_loading_shaders()
{
	loading = false;
	level_logo = nullptr;
	hLevelLogo.destroy();
	sh_progress.destroy();
	hLevelLogo_Add.destroy();
	discord_gameinfo.loadscreen = false;
	discord_gameinfo.ex_update = true;
}

void dxApplicationRender::setLevelLogo(LPCSTR name)
{
	level_logo = name;
	load_dx_logo();
}

void dxApplicationRender::KillHW()
{
	ZeroMemory(&HW, sizeof(CHW));
}

void dxApplicationRender::load_draw_internal(CApplication& owner)
{
#if defined(USE_DX10) || defined(USE_DX11)
	RImplementation.rmNormal();
	RCache.set_RT(HW.pBaseRT);
	RCache.set_ZB(HW.pBaseZB);
	FLOAT const black[4] = {0.0f, 0.0f, 0.0f, 0.0f};
	HW.pContext->ClearRenderTargetView(RCache.get_RT(), black);
#else
	CHK_DX(HW.pDevice->Clear(0, 0, D3DCLEAR_TARGET, D3DCOLOR_ARGB(0, 0, 0, 0), 1, 0));
#endif

	if (use_reshade)
		render_reshade_effects();
	if (loading && !sh_progress)
		load_dx_resources();
	if (!sh_progress || !Device.dwWidth || !Device.dwHeight)
		return;

	auto const layout = xray::render::anomaly_loading_screen_layout(float(Device.dwWidth), float(Device.dwHeight));
	auto const& progress = layout.progress;
	constexpr u32 segments = 40;
	u32 offset;
	auto* vertex = static_cast<FVF::TL*>(RCache.Vertex.Lock(2 * (segments + 1), ll_hGeom2.stride(), offset));
	for (u32 segment = 0; segment <= segments; ++segment)
	{
		float const t = float(segment) / float(segments);
		float const x = progress.bounds.left + (progress.bounds.right - progress.bounds.left) * t;
		float const u = progress.uv.left + (progress.uv.right - progress.uv.left) * t;
		float const alpha = xray::render::loading_screen_progress_alpha(segment, segments, owner.load_stage,
			owner.max_load_stage);
		u32 const color = color_argb_f(alpha, 1.0f, 1.0f, 1.0f);
		(vertex++)->set(x + legacy_tl_offset, progress.bounds.bottom + legacy_tl_offset, EPS_S, 1, color, u, progress.uv.bottom);
		(vertex++)->set(x + legacy_tl_offset, progress.bounds.top + legacy_tl_offset, EPS_S, 1, color, u, progress.uv.top);
	}
	RCache.Vertex.Unlock(2 * (segments + 1), ll_hGeom2.stride());
	RCache.set_Shader(sh_progress);
	RCache.set_Geometry(ll_hGeom2);
	RCache.Render(D3DPT_TRIANGLESTRIP, offset, 2 * segments);

	draw_face(sh_progress, layout.background);
	if (layout.widescreen)
	{
		draw_face(hLevelLogo_Add, layout.left_panel);
		draw_face(hLevelLogo_Add, layout.right_panel);
	}
	owner.draw_loading_text(layout.text_x, layout.text_y, layout.text_width);
	if (hLevelLogo)
		draw_face(hLevelLogo, layout.logo);
}

void dxApplicationRender::draw_face(ref_shader& shader, xray::render::loading_screen_quad const& quad)
{
	u32 offset;
	auto* vertex = static_cast<FVF::TL*>(RCache.Vertex.Lock(4, ll_hGeom.stride(), offset));
	auto const& bounds = quad.bounds;
	auto const& uv = quad.uv;
	constexpr u32 white = 0xffffffffu;
	(vertex++)->set(bounds.left + legacy_tl_offset, bounds.bottom + legacy_tl_offset, white, uv.left, uv.bottom);
	(vertex++)->set(bounds.left + legacy_tl_offset, bounds.top + legacy_tl_offset, white, uv.left, uv.top);
	(vertex++)->set(bounds.right + legacy_tl_offset, bounds.bottom + legacy_tl_offset, white, uv.right, uv.bottom);
	vertex->set(bounds.right + legacy_tl_offset, bounds.top + legacy_tl_offset, white, uv.right, uv.top);
	RCache.Vertex.Unlock(4, ll_hGeom.stride());
	RCache.set_Shader(shader);
	RCache.set_Geometry(ll_hGeom);
	RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}
