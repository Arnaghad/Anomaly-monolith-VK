#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../../xrCore/xrCore.h"
#ifndef DLL_API
#define DLL_API
#endif
#ifndef ENGINE_API
#define ENGINE_API
#endif
#include "../../xrEngine/pure.h"
#include "../../xrEngine/EventAPI.h"
#include "../../xrEngine/GameFont.h"
#include "../../xrEngine/device.h"
#include "../../xrEngine/IRender.h"
#include "../../xrEngine/Stats.h"
#include "../../xrEngine/xrTheora_Surface.h"
#include "../../xrEngine/x_ray.h"
#include "../../Include/xrAPI/xrAPI.h"
#include "../../Include/xrRender/LoadingScreenLayout.h"
#include "../../Include/xrRender/particles_systems_library_interface.hpp"

#include "factories/vk_factories.h"
#include "factories/vk_render_context.h"
#include "vulkan/vulkan_platform_surface.h"
#ifndef _WIN32
#include "../../xrEngine/pal_window_sdl3.h"
#include <SDL3/SDL_video.h>
#endif

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstring>

extern ENGINE_API Fvector2 g_current_font_scale;
extern XRAPI_API xr_token* vid_mode_token;
extern ENGINE_API u32 psCurrentVidMode[];

namespace xray::render::vulkan
{
struct vk_ui_video_texture
{
    CTheoraSurface decoder;
    vk_video_surface surface;
    std::vector<u32> pixels;
};
}

namespace
{

using namespace xray::render;
using namespace xray::render::vulkan;

u32 argb_to_abgr(u32 argb) noexcept
{
    return (argb & 0xff00ff00u) | ((argb & 0x00ff0000u) >> 16) | ((argb & 0x000000ffu) << 16);
}

class vkStatGraphRenderStub final : public IStatGraphRender
{
public:
    void Copy(IStatGraphRender&) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void OnRender(CStatGraph&) override {}
};

class vkConsoleRender final : public IConsoleRender
{
public:
    void Copy(IConsoleRender&) override {}
    void OnRender(bool bGame) override
    {
        auto& ctx = vk_render_context::instance();
        if (!ctx.initialized || !ctx.is_in_frame())
            return;
        bool const prev_linearize = ctx.ui.linearize_colors();
        ctx.ui.set_linearize_colors(ctx.srgb_output());
        float const w = float(ctx.ui.viewport_width());
        float const h = bGame ? float(ctx.ui.viewport_height()) * 0.5f : float(ctx.ui.viewport_height());
        ctx.ui.draw_quad(ctx.textures.white_texture(), 0.0f, 0.0f, w, h,
            0.0f, 0.0f, 1.0f, 1.0f, 0xff202020u, ui_blend_mode::alpha);
        ctx.ui.set_linearize_colors(prev_linearize);
    }
};

#ifdef DEBUG
class vkObjectSpaceRenderStub final : public IObjectSpaceRender
{
public:
    void Copy(IObjectSpaceRender&) override {}
    void dbgRender() override {}
    void dbgAddSphere(const Fsphere&, u32) override {}
    void SetShader() override {}
};
#endif

void vkWallMarkArrayImpl::Copy(IWallMarkArray& other)
{
    auto const& rhs = static_cast<vkWallMarkArrayImpl const&>(other);
    m_entries = rhs.m_entries;
}

void vkWallMarkArrayImpl::AppendMark(LPCSTR s_textures)
{
    if (!s_textures || !s_textures[0])
        return;
    std::string name = s_textures;
    if (size_t const comma = name.find(','); comma != std::string::npos)
        name.resize(comma);
    size_t start = 0;
    while (start < name.size() && std::isspace(static_cast<unsigned char>(name[start])))
        ++start;
    size_t end = name.size();
    while (end > start && std::isspace(static_cast<unsigned char>(name[end - 1])))
        --end;
    name = name.substr(start, end - start);
    if (name.empty())
        return;

    xray::render::rhi::rhi_texture_handle h = RHI_INVALID_HANDLE;
    auto& ctx = vk_render_context::instance();
    if (ctx.initialized)
        h = ctx.load_vfs_dds(name).handle;
    m_entries.push_back({std::move(name), h});
}

void vkWallMarkArrayImpl::clear()
{
    m_entries.clear();
}

bool vkWallMarkArrayImpl::empty()
{
    return m_entries.empty();
}

wm_shader vkWallMarkArrayImpl::GenerateWallmark()
{
    wm_shader sh;
    if (m_entries.empty())
        return sh;
    u32 const idx = static_cast<u32>(::Random.randI(0, static_cast<s32>(m_entries.size())));
    sh->create("effects\\wallmark", m_entries[idx].name.c_str());
    return sh;
}

xray::render::rhi::rhi_texture_handle vkWallMarkArrayImpl::pick_random_texture()
{
    if (m_entries.empty())
        return RHI_INVALID_HANDLE;
    u32 const idx = static_cast<u32>(::Random.randI(0, static_cast<s32>(m_entries.size())));
    auto& e = m_entries[idx];
    if (e.handle == RHI_INVALID_HANDLE)
    {
        auto& ctx = vk_render_context::instance();
        if (ctx.initialized)
            e.handle = ctx.load_vfs_dds(e.name).handle;
    }
    return e.handle;
}

class vkStatsRenderStub final : public IStatsRender
{
public:
    void Copy(IStatsRender&) override {}
    void OutData1(CGameFont&) override {}
    void OutData2(CGameFont&) override {}
    void OutData3(CGameFont&) override {}
    void OutData4(CGameFont&) override {}
    void GuardVerts(CGameFont&) override {}
    void GuardDrawCalls(CGameFont&) override {}
    void SetDrawParams(IRenderDeviceRender*) override {}
};

class vkEnvDescriptorRenderImpl final : public IEnvDescriptorRender
{
public:
    void Copy(IEnvDescriptorRender& other) override { m_loaded = static_cast<vkEnvDescriptorRenderImpl const&>(other).m_loaded; }
    void OnDeviceCreate(CEnvDescriptor&) override { m_loaded = true; }
    void OnDeviceDestroy() override { m_loaded = false; }

private:
    bool m_loaded = false;
};

class vkEnvDescriptorMixerRenderImpl final : public IEnvDescriptorMixerRender
{
public:
    void Copy(IEnvDescriptorMixerRender& other) override { m_blend = static_cast<vkEnvDescriptorMixerRenderImpl const&>(other).m_blend; }
    void Destroy() override { m_blend = 0.0f; }
    void Clear() override { m_blend = 0.0f; }
    void lerp(IEnvDescriptorRender*, IEnvDescriptorRender*) override { m_blend = 0.5f; }

private:
    float m_blend = 0.0f;
};

class empty_particles_library final : public particles_systems::library_interface
{
public:
    PS::CPGDef const* const* particles_group_begin() const override { return nullptr; }
    PS::CPGDef const* const* particles_group_end() const override { return nullptr; }
    void particles_group_next(PS::CPGDef const* const*&) const override {}
    shared_str const& particles_group_id(PS::CPGDef const&) const override
    {
        static const shared_str empty_id;
        return empty_id;
    }
};

class vkEnvironmentRenderImpl final : public IEnvironmentRender
{
public:
    void Copy(IEnvironmentRender&) override {}
    void OnFrame(CEnvironment&) override
    {
        auto& ctx = vk_render_context::instance();
        if (ctx.initialized)
            ctx.weather.step_environment(12.0f, 1.0f / 60.0f);
    }
    void OnLoad() override {}
    void OnUnload() override
    {
        auto& ctx = vk_render_context::instance();
        ctx.particles.clear();
        ctx.wallmarks.clear();
    }
    void RenderSky(CEnvironment&, bool) override {}
    void RenderClouds(CEnvironment&) override {}
    void OnDeviceCreate() override
    {
        auto& ctx = vk_render_context::instance();
        if (ctx.initialized)
            ctx.weather.load_default_24h_preset();
    }
    void OnDeviceDestroy() override {}
    particles_systems::library_interface const& particles_systems_library() override
    {
        if (auto const* lib = vk_render_context::instance().particles_library)
            return *lib;
        static empty_particles_library fallback;
        return fallback;
    }
};

class vkRainRenderImpl final : public IRainRender
{
public:
    vkRainRenderImpl() { m_bounds.P.set(0.0f, 0.0f, 0.0f); m_bounds.R = 16.0f; }
    void Copy(IRainRender&) override {}
    void Render(CEffect_Rain&) override
    {
        auto& ctx = vk_render_context::instance();
        if (ctx.initialized && ctx.in_frame)
        {
            auto const ws = ctx.weather.evaluate(19.0f);
            ctx.weather_effects.render_rain(ctx.effects, ctx.active_camera, ws, 0.0f);
        }
    }
    const Fsphere& GetDropBounds() const override { return m_bounds; }

private:
    Fsphere m_bounds;
};

class vkLensFlareRenderImpl final : public ILensFlareRender
{
public:
    void Copy(ILensFlareRender&) override {}
    void Render(CLensFlare&, BOOL bSun, BOOL, BOOL) override
    {
        auto& ctx = vk_render_context::instance();
        if (ctx.initialized && ctx.in_frame && bSun)
        {
            auto const ws = ctx.weather.evaluate(12.0f);
            ctx.weather_effects.render_lens_flare(ctx.effects, ctx.active_camera, ws);
        }
    }
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
};

class vkThunderboltRenderImpl final : public IThunderboltRender
{
public:
    void Copy(IThunderboltRender&) override {}
    void Render(CEffect_Thunderbolt&) override
    {
        auto& ctx = vk_render_context::instance();
        if (ctx.initialized && ctx.in_frame)
        {
            float const start[3] = {0.0f, 25.0f, 30.0f};
            float const end[3]   = {0.0f,  0.0f, 30.0f};
            ctx.weather_effects.render_thunderbolt(ctx.effects, ctx.active_camera, start, end, ctx.weather.thunder_flash());
        }
    }
};

class vkThunderboltDescRenderImpl final : public IThunderboltDescRender
{
public:
    void Copy(IThunderboltDescRender& other) override { m_model_name = static_cast<vkThunderboltDescRenderImpl const&>(other).m_model_name; }
    void CreateModel(LPCSTR m_name) override { m_model_name = m_name ? m_name : ""; }
    void DestroyModel() override { m_model_name.clear(); }

private:
    std::string m_model_name;
};

class vkFlareRenderImpl final : public IFlareRender
{
public:
    void Copy(IFlareRender& other) override
    {
        auto const& rhs = static_cast<vkFlareRenderImpl const&>(other);
        m_shader = rhs.m_shader;
        m_tex = rhs.m_tex;
    }
    void CreateShader(LPCSTR sh_name, LPCSTR tex_name) override
    {
        m_shader = sh_name ? sh_name : "";
        m_tex = tex_name ? tex_name : "";
        vk_render_context::instance().load_vfs_dds(m_tex);
    }
    void DestroyShader() override { m_tex.clear(); }

private:
    std::string m_shader;
    std::string m_tex;
};

std::string first_texture_token(LPCSTR tex)
{
    if (!tex || !tex[0])
        return {};
    std::string raw(tex);
    size_t const comma = raw.find(',');
    if (comma != std::string::npos)
        raw.resize(comma);
    size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start])))
        ++start;
    size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1])))
        --end;
    return raw.substr(start, end - start);
}

bool contains_ci(std::string const& haystack, char const* needle)
{
    if (!needle || !needle[0])
        return false;
    std::string lower;
    lower.reserve(haystack.size());
    for (unsigned char ch : haystack)
        lower.push_back(static_cast<char>(std::tolower(ch)));
    return lower.find(needle) != std::string::npos;
}

} // namespace

void vkUIShader::Copy(IUIShader& _in)
{
    auto const& rhs = static_cast<vkUIShader const&>(_in);
    m_shader_name = rhs.m_shader_name;
    m_tex_name = rhs.m_tex_name;
    m_tex_handle = rhs.m_tex_handle;
    m_tex_width = rhs.m_tex_width;
    m_tex_height = rhs.m_tex_height;
    m_additive = rhs.m_additive;
    m_inited = rhs.m_inited;
}

void vkUIShader::create(LPCSTR sh, LPCSTR tex, bool)
{
    m_shader_name = sh ? sh : "";
    m_tex_name = first_texture_token(tex);
    m_additive = contains_ci(m_shader_name, "add");
    auto loaded = vk_render_context::instance().load_vfs_dds(m_tex_name);
    m_tex_handle = loaded.handle;
    m_tex_width = loaded.width;
    m_tex_height = loaded.height;
    m_inited = true;
}

bool vkUIShader::inited()
{
    return m_inited;
}

void vkUIRender::CreateUIGeom() {}

void vkUIRender::DestroyUIGeom()
{
    reset_draw_state();
    m_ui_textures.clear();
}

vk_render_context& vkUIRender::context() const
{
    return m_context ? *m_context : vk_render_context::instance();
}

managed_texture vkUIRender::resolve_texture(std::string const& name)
{
    auto& ctx = context();
    if (name.empty() || !ctx.initialized)
        return {};

    auto found = m_ui_textures.find(name);
    if (found == m_ui_textures.end())
    {
        ui_texture texture;
        string_path path;
        if (FS.exist(path, "$game_textures$", name.c_str(), ".ogm"))
        {
            auto video = std::make_shared<vk_ui_video_texture>();
            if (video->decoder.Load(path))
            {
                ctx.ensure_main_thread_gpu_access();
                auto const width = video->decoder.Width(false);
                auto const height = video->decoder.Height(false);
                video->pixels.resize(size_t(width) * height);
                video->surface.create(ctx.textures, width, height);
                video->decoder.Play(TRUE, Device.dwTimeContinual);
                texture.image = {video->surface.texture_handle(), width, height};
                texture.video = std::move(video);
            }
        }
        if (!texture.video)
            texture.sequence = ctx.load_vfs_sequence(name);
        if (!texture.video && !texture.sequence)
            texture.image = ctx.load_vfs_dds(name);
        found = m_ui_textures.emplace(name, std::move(texture)).first;
    }

    auto const& texture = found->second;
    if (texture.sequence)
        return texture.sequence->frame_at(Device.dwTimeContinual);
    if (auto* video = texture.video.get(); video && video->decoder.Update(Device.dwTimeContinual))
    {
        ctx.ensure_main_thread_gpu_access();
        video->decoder.DecompressFrameRGBA(video->pixels.data(), video->surface.width());
        video->surface.upload_rgba8(video->pixels.data());
    }
    return texture.image;
}

void vkUIRender::reset_draw_state()
{
    SetScissor(nullptr);
    m_active_texture.clear();
    m_active_additive = false;
    m_world_xform.identity();
    m_alpha_ref = 0;
    m_vertices.clear();
    m_prim_type = ptNone;
    m_point_type = pttNone;
}

void vkUIRender::SetShader(IUIShader& shader)
{
    auto const* texture = shader.texture_name();
    m_active_texture = texture ? texture : "";
    m_active_additive = static_cast<vkUIShader const&>(shader).is_additive();
}

void vkUIRender::SetAlphaRef(int aref)
{
    m_alpha_ref = std::clamp(aref, 0, 255);
}

void vkUIRender::SetScissor(Irect* rect)
{
    auto& ctx = context();
    if (m_scissor_pushed)
    {
        ctx.ui.pop_scissor();
        m_scissor_pushed = false;
    }
    if (ctx.initialized && rect)
    {
        int const width = int(ctx.ui.viewport_width());
        int const height = int(ctx.ui.viewport_height());
        int const left = std::clamp(rect->lt.x, 0, width);
        int const top = std::clamp(rect->lt.y, 0, height);
        int const right = std::clamp(rect->rb.x, left, width);
        int const bottom = std::clamp(rect->rb.y, top, height);
        ctx.ui.push_scissor(u32(left), u32(top), u32(right - left), u32(bottom - top));
        m_scissor_pushed = true;
    }
}

void vkUIRender::GetActiveTextureResolution(Fvector2& res)
{
    if (!GetTextureResolution(m_active_texture.c_str(), res))
        res.set(1024.0f, 1024.0f);
}

bool vkUIRender::GetTextureResolution(LPCSTR name, Fvector2& res)
{
    if (!name || !name[0])
        return false;
    auto const tex = resolve_texture(name);
    if (tex.width > 0 && tex.height > 0)
    {
        res.set(float(tex.width), float(tex.height));
        return true;
    }
    return false;
}

void vkUIRender::PushPoint(float x, float y, float z, u32 C, float u, float v)
{
    m_vertices.push_back({x, y, z, C, u, v});
}

void vkUIRender::StartPrimitive(u32 iMaxVerts, ePrimitiveType primType, ePointType pointType)
{
    m_prim_type = primType;
    m_point_type = pointType;
    m_max_verts = iMaxVerts;
    m_vertices.clear();
    m_vertices.reserve(iMaxVerts);
}

void vkUIRender::FlushPrimitive()
{
    auto& ctx = context();
    size_t const min_verts = (m_prim_type == ptLineList || m_prim_type == ptLineStrip) ? 2u : 3u;
    if (ctx.initialized && ctx.is_in_frame() && (m_point_type == pttTL || m_point_type == pttLIT) && m_vertices.size() >= min_verts)
    {
        std::vector<ui_vertex> gpu_verts;
        gpu_verts.reserve(m_vertices.size());

        Fmatrix lit_xform = Fidentity;
        bool const is_lit = (m_point_type == pttLIT);
        if (is_lit)
            lit_xform.mul(Device.mFullTransform, m_world_xform);

        float const vp_w = float(ctx.ui.viewport_width());
        float const vp_h = float(ctx.ui.viewport_height());
        for (auto const& pv : m_vertices)
        {
            float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
            vk_ui_renderer::unpack_abgr(argb_to_abgr(pv.color), r, g, b, a);
            if (!is_lit)
            {
                // Legacy UI vertices include the offset canceled by the DX11 TL vertex shader.
                gpu_verts.push_back({pv.x + 0.5f, pv.y + 0.5f, pv.z, r, g, b, a, pv.u, pv.v});
            }
            else
            {
                float const cx = lit_xform._11 * pv.x + lit_xform._21 * pv.y + lit_xform._31 * pv.z + lit_xform._41;
                float const cy = lit_xform._12 * pv.x + lit_xform._22 * pv.y + lit_xform._32 * pv.z + lit_xform._42;
                float const cz = lit_xform._13 * pv.x + lit_xform._23 * pv.y + lit_xform._33 * pv.z + lit_xform._43;
                float const cw = lit_xform._14 * pv.x + lit_xform._24 * pv.y + lit_xform._34 * pv.z + lit_xform._44;
                if (cw > 1e-4f)
                {
                    float const inv_w = 1.0f / cw;
                    float const sx = (0.5f + 0.5f * (cx * inv_w)) * vp_w;
                    float const sy = (0.5f - 0.5f * (cy * inv_w)) * vp_h;
                    float const sz = std::clamp(cz * inv_w, 0.0f, 1.0f);
                    gpu_verts.push_back({sx, sy, sz, r, g, b, a, pv.u, pv.v});
                }
            }
        }

        if (gpu_verts.size() >= min_verts)
        {
            rhi::topology topo = rhi::topology::triangle_list;
            switch (m_prim_type)
            {
                case ptTriStrip:  topo = rhi::topology::triangle_strip; break;
                case ptLineStrip: topo = rhi::topology::line_strip; break;
                case ptLineList:  topo = rhi::topology::line_list; break;
                case ptTriList:
                default:          topo = rhi::topology::triangle_list; break;
            }

            auto const tex = m_active_texture.empty()
                ? ctx.textures.white_texture()
                : resolve_texture(m_active_texture).handle;
            ui_blend_mode const blend = m_active_additive ? ui_blend_mode::additive : ui_blend_mode::alpha;
            ctx.ui.draw_vertices(tex, topo, gpu_verts.data(), gpu_verts.size(), blend, float(m_alpha_ref) / 255.0f);
        }
    }
    m_vertices.clear();
    m_prim_type = ptNone;
    m_point_type = pttNone;
}

LPCSTR vkUIRender::UpdateShaderName(LPCSTR, LPCSTR sh_name)
{
    return sh_name ? sh_name : "";
}

void vkUIRender::CacheSetXformWorld(const Fmatrix& M) { m_world_xform = M; }
void vkUIRender::CacheSetCullMode(CullMode) {}

void vkFontRender::Initialize(LPCSTR cShader, LPCSTR cTexture)
{
    string_path resolved;
    m_shader.create(cShader, m_atlas.select(cTexture, resolved));
}

void vkFontRender::OnRender(CGameFont& owner)
{
    Draw(vk_render_context::instance(), owner, m_shader.texture_name());
}

void vkFontRender::Draw(vk_render_context& ctx, CGameFont& owner, LPCSTR texture)
{
    if (!ctx.initialized || !ctx.is_in_frame() || owner.strings.empty() || !owner.TCMap || !texture)
        return;

    auto const atlas = ctx.load_vfs_dds(texture);
    if (!atlas.width || !atlas.height)
        return;
    float const texel_x = 1.0f / float(atlas.width);
    float const texel_y = 1.0f / float(atlas.height);
    float const uv_height = (m_atlas.glyphs.empty() ? owner.fHeight : m_atlas.height) * texel_y;

    std::vector<ui_vertex> vertices;
    vertices.reserve(owner.strings.size() * 16 * 6);
    bool const multibyte = owner.IsMultibyte();
    float const bottom = (owner.uFlags & CGameFont::fsGradient) ? 0.5f : 1.0f;

    for (auto const& line : owner.strings)
    {
        wide_char wide[MAX_MB_CHARS];
        int const length = multibyte ? mbhMulti2Wide(wide, nullptr, MAX_MB_CHARS, line.string) : xr_strlen(line.string);
        if (!length)
            continue;
        float x = float(iFloor(line.x));
        float const y = float(iFloor(line.y));
        float const y1 = y + line.height * g_current_font_scale.y;
        float const scale = owner.fHeight > 0.f ? line.height / owner.fHeight : 1.f;
        if (line.align != CGameFont::alLeft)
        {
            float width = multibyte ? owner.SizeOf_(wide) : owner.SizeOf_(line.string);
            if (!fis_zero(owner.GetHeight()))
                width *= line.height / owner.GetHeight();
            x -= (line.align == CGameFont::alCenter ? float(iFloor(width * 0.5f)) : float(iFloor(width))) * g_current_font_scale.x;
        }

        float r, g, b, a;
        vk_ui_renderer::unpack_abgr(argb_to_abgr(line.c), r, g, b, a);
        for (int i = 0; i < length; ++i)
        {
            u16 const ch = multibyte ? wide[i + 1] : static_cast<u8>(line.string[i]);
            auto const& metrics = owner.GetCharTC(ch);
            auto const& tc = m_atlas.glyphs.empty() ? metrics : m_atlas.glyphs[ch];
            float const width = metrics.z * scale * g_current_font_scale.x;
            if (width > 0.0f)
            {
                float const u = tc.x * texel_x;
                float const v = tc.y * texel_y;
                float const u1 = (tc.x + tc.z) * texel_x;
                float const v1 = v + uv_height;
                ui_vertex const tl{x, y, 0, r, g, b, a, u, v};
                ui_vertex const tr{x + width, y, 0, r, g, b, a, u1, v};
                ui_vertex const bl{x, y1, 0, r * bottom, g * bottom, b * bottom, a, u, v1};
                ui_vertex const br{x + width, y1, 0, r * bottom, g * bottom, b * bottom, a, u1, v1};
                vertices.insert(vertices.end(), {tl, tr, bl, tr, br, bl});
            }
            x += width * owner.vInterval.x;
            if (multibyte)
                x += (IsNeedSpaceCharacter(ch) ? owner.fXStep - 2.0f : -2.0f) * scale * g_current_font_scale.x;
        }
    }

    ctx.ui.draw_vertices(atlas.handle, rhi::topology::triangle_list, vertices.data(), vertices.size(), ui_blend_mode::alpha, 0.0f, true);
}

void vkImGuiRender::Copy(IImGuiRender& _in)
{
    *this = static_cast<vkImGuiRender const&>(_in);
}

void vkImGuiRender::Frame()
{
    ensure_font_atlas(vk_render_context::instance());
}

void vkImGuiRender::ensure_font_atlas(vk_render_context& ctx)
{
    if (!ctx.initialized || !m_imgui_context)
        return;

    ImGui::SetCurrentContext(m_imgui_context);
    ImGuiIO& io = ImGui::GetIO();
    if (m_font_tex != RHI_INVALID_HANDLE && io.Fonts && io.Fonts->IsBuilt())
        return;

    if (m_font_tex != RHI_INVALID_HANDLE)
    {
        ctx.ensure_main_thread_gpu_access();
        ctx.textures.destroy_texture(m_font_tex);
        m_font_tex = RHI_INVALID_HANDLE;
    }

    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (pixels && width > 0 && height > 0)
    {
        ctx.ensure_main_thread_gpu_access();
        auto tex = ctx.textures.create_rgba8_2d("__imgui_font_atlas__", u32(width), u32(height), pixels, false);
        m_font_tex = tex.handle;
        io.Fonts->SetTexID(static_cast<ImTextureID>(static_cast<uintptr_t>(m_font_tex)));
    }
}

void vkImGuiRender::Render(ImDrawData* data)
{
    auto& ctx = vk_render_context::instance();
    if (!ctx.initialized || !ctx.is_in_frame() || !data || data->CmdListsCount <= 0)
        return;
    ensure_font_atlas(ctx);

    std::vector<vk_imgui_draw_list> lists;
    lists.reserve(static_cast<size_t>(data->CmdListsCount));

    for (int n = 0; n < data->CmdListsCount; ++n)
    {
        ImDrawList const* src = data->CmdLists[n];
        vk_imgui_draw_list dst;
        dst.vertices.resize(static_cast<size_t>(src->VtxBuffer.Size));
        for (int v = 0; v < src->VtxBuffer.Size; ++v)
        {
            dst.vertices[v] = {
                src->VtxBuffer[v].pos.x,
                src->VtxBuffer[v].pos.y,
                src->VtxBuffer[v].uv.x,
                src->VtxBuffer[v].uv.y,
                src->VtxBuffer[v].col
            };
        }
        dst.indices.resize(static_cast<size_t>(src->IdxBuffer.Size));
        for (int i = 0; i < src->IdxBuffer.Size; ++i)
            dst.indices[i] = static_cast<u16>(src->IdxBuffer[i]);

        dst.commands.reserve(static_cast<size_t>(src->CmdBuffer.Size));
        for (int c = 0; c < src->CmdBuffer.Size; ++c)
        {
            ImDrawCmd const& sc = src->CmdBuffer[c];
            vk_imgui_cmd dc;
            dc.elem_count = sc.ElemCount;
            dc.idx_offset = sc.IdxOffset;
            dc.vtx_offset = static_cast<int32_t>(sc.VtxOffset);
            dc.clip_rect[0] = sc.ClipRect.x;
            dc.clip_rect[1] = sc.ClipRect.y;
            dc.clip_rect[2] = sc.ClipRect.z;
            dc.clip_rect[3] = sc.ClipRect.w;
            auto const raw_id = static_cast<uintptr_t>(sc.GetTexID());
            dc.texture = raw_id ? static_cast<rhi::rhi_texture_handle>(raw_id) : m_font_tex;
            dst.commands.push_back(dc);
        }
        lists.push_back(std::move(dst));
    }

    ctx.ui.render_imgui_lists(
        lists,
        data->DisplayPos.x,
        data->DisplayPos.y,
        data->DisplaySize.x,
        data->DisplaySize.y);
}

void vkImGuiRender::OnDeviceCreate(ImGuiContext* context)
{
    m_imgui_context = context;
    if (!context)
        return;
    ImGui::SetCurrentContext(context);
    ensure_font_atlas(vk_render_context::instance());
}

void vkImGuiRender::OnDeviceDestroy()
{
    auto& ctx = vk_render_context::instance();
    if (ctx.initialized && m_font_tex != RHI_INVALID_HANDLE)
    {
        ctx.ensure_main_thread_gpu_access();
        ctx.textures.destroy_texture(m_font_tex);
    }
    m_font_tex = RHI_INVALID_HANDLE;
    m_imgui_context = nullptr;
}

void vkImGuiRender::OnDeviceResetBegin() {}
void vkImGuiRender::OnDeviceResetEnd() {}

void vkApplicationRender::Copy(IApplicationRender& _in)
{
    *this = static_cast<vkApplicationRender const&>(_in);
}

void vkApplicationRender::LoadBegin()
{
    discord_gameinfo.loadscreen = true;
}

void vkApplicationRender::destroy_loading_shaders()
{
    m_level_logo.clear();
    discord_gameinfo.loadscreen = false;
    discord_gameinfo.ex_update = true;
}

void vkApplicationRender::setLevelLogo(LPCSTR pszLogoName)
{
    m_level_logo = pszLogoName ? pszLogoName : "";
}

void vkApplicationRender::load_draw_internal(CApplication& owner)
{
    Draw(vk_render_context::instance(), owner, m_level_logo.c_str());
}

void vkApplicationRender::Draw(vk_render_context& ctx, CApplication& owner, LPCSTR level_logo)
{
    if (!ctx.initialized)
        return;
    if (ctx.async_capture_active)
        ctx.abort_async_capture_and_begin_sync();
    if (!ctx.in_frame)
        return;

    ctx.begin_loading_screen();
    auto& ui = ctx.ui;
    auto const layout = anomaly_loading_screen_layout(float(ui.viewport_width()), float(ui.viewport_height()));
    auto const atlas = ctx.load_vfs_dds("ui\\ui_actor_loadgame_screen").handle;
    auto const logo = level_logo && *level_logo ? ctx.load_vfs_dds(level_logo, true).handle : RHI_INVALID_HANDLE;
    auto const draw_quad = [&](rhi::rhi_texture_handle texture, loading_screen_quad const& quad)
    {
        if (texture != RHI_INVALID_HANDLE)
            ui.draw_quad(texture, quad.bounds.left, quad.bounds.top, quad.bounds.right, quad.bounds.bottom,
                quad.uv.left, quad.uv.top, quad.uv.right, quad.uv.bottom, 0xffffffffu, ui_blend_mode::alpha);
    };

    if (atlas != RHI_INVALID_HANDLE)
    {
        auto const& bar = layout.progress;
        constexpr u32 segments = 40;
        ui_vertex vertices[2 * (segments + 1)];
        for (u32 segment = 0; segment <= segments; ++segment)
        {
            float const t = float(segment) / float(segments);
            float const x = bar.bounds.left + (bar.bounds.right - bar.bounds.left) * t;
            float const u = bar.uv.left + (bar.uv.right - bar.uv.left) * t;
            float const alpha = loading_screen_progress_alpha(segment, segments, owner.load_stage, owner.max_load_stage);
            vertices[2 * segment] = {x, bar.bounds.bottom, 0.0f, 1.0f, 1.0f, 1.0f, alpha, u, bar.uv.bottom};
            vertices[2 * segment + 1] = {x, bar.bounds.top, 0.0f, 1.0f, 1.0f, 1.0f, alpha, u, bar.uv.top};
        }
        ui.draw_vertices(atlas, rhi::topology::triangle_strip, vertices, std::size(vertices));
        draw_quad(atlas, layout.background);
        if (layout.widescreen)
        {
            auto const panels = ctx.load_vfs_dds("ui\\ui_actor_widescreen_sidepanels").handle;
            draw_quad(panels, layout.left_panel);
            draw_quad(panels, layout.right_panel);
        }
    }
    else
    {
        float const progress = owner.max_load_stage > 0 ? float(owner.load_stage) / float(owner.max_load_stage) : 0.0f;
        vk_loading_screen::render(ui, RHI_INVALID_HANDLE, RHI_INVALID_HANDLE, progress);
    }

    owner.draw_loading_text(layout.text_x, layout.text_y, layout.text_width);
    draw_quad(logo, layout.logo);
}

void vkApplicationRender::KillHW()
{
    vk_render_context::instance().shutdown();
}

vkUISequenceVideoItem::vkUISequenceVideoItem()
    : m_surface(std::make_shared<vk_video_surface>())
{
}

vkUISequenceVideoItem::~vkUISequenceVideoItem() = default;

void vkUISequenceVideoItem::Copy(IUISequenceVideoItem& _in)
{
    auto const& rhs = static_cast<vkUISequenceVideoItem const&>(_in);
    m_surface = rhs.m_surface;
    m_playing = rhs.m_playing;
    m_looped = rhs.m_looped;
    m_play_start = rhs.m_play_start;
}

bool vkUISequenceVideoItem::HasTexture()
{
    return m_surface && m_surface->texture_handle() != RHI_INVALID_HANDLE;
}

void vkUISequenceVideoItem::CaptureTexture()
{
    auto& ctx = vk_render_context::instance();
    if (ctx.initialized && m_surface && m_surface->texture_handle() == RHI_INVALID_HANDLE)
    {
        ctx.ensure_main_thread_gpu_access();
        m_surface->create(ctx.textures, 64, 64);
    }
}

void vkUISequenceVideoItem::ResetTexture()
{
    if (m_surface)
    {
        vk_render_context::instance().ensure_main_thread_gpu_access();
        m_surface->destroy();
    }
}

BOOL vkUISequenceVideoItem::video_IsPlaying() { return m_playing ? TRUE : FALSE; }
void vkUISequenceVideoItem::video_Sync(u32 _time) { m_play_start = _time; }

void vkUISequenceVideoItem::video_Play(BOOL looped, u32 _time)
{
    m_playing = true;
    m_looped = (looped != FALSE);
    m_play_start = _time;
}

void vkUISequenceVideoItem::video_Stop() { m_playing = false; }

void vkRenderDeviceRender::Copy(IRenderDeviceRender& _in)
{
    *this = static_cast<vkRenderDeviceRender const&>(_in);
}

void vkRenderDeviceRender::setGamma(float fGamma) { m_gamma = fGamma; }
void vkRenderDeviceRender::setBrightness(float fGamma) { m_brightness = fGamma; }
void vkRenderDeviceRender::setContrast(float fGamma) { m_contrast = fGamma; }
void vkRenderDeviceRender::updateGamma() {}

void vkRenderDeviceRender::OnDeviceDestroy(BOOL)
{
    static_cast<vkUIRender*>(xrRender_VK_GetUIRender())->DestroyUIGeom();
}

void vkRenderDeviceRender::ValidateHW() {}

void vkRenderDeviceRender::DestroyHW()
{
    vk_render_context::instance().shutdown();
#ifndef _WIN32
    xray::render::vulkan::surface_adapter::unregister_sdl_window(m_surface);
#endif
    m_surface = {};
    if (m_owns_vid_modes && vid_mode_token)
    {
        for (int i = 0; vid_mode_token[i].name; ++i)
            xr_free(vid_mode_token[i].name);
        xr_free(vid_mode_token);
        vid_mode_token = nullptr;
        m_owns_vid_modes = false;
    }
}

void vkRenderDeviceRender::Reset(const xray::pal::native_surface_handle& surface, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2)
{
    m_surface = surface;
    u32 target_w = dwWidth;
    u32 target_h = dwHeight;
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(surface.as_win32_hwnd_raw()))
    {
        RECT client{};
        if (GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0)
        {
            target_w = static_cast<u32>(client.right);
            target_h = static_cast<u32>(client.bottom);
        }
    }
#else
    if (Device.m_sdl_window && Device.m_sdl_window->valid())
    {
        xray::render::vulkan::surface_adapter::register_sdl_window(surface, Device.m_sdl_window->sdl_handle());
        u32 cw = 0, ch = 0;
        Device.m_sdl_window->get_client_size(cw, ch);
        if (cw > 0 && ch > 0)
        {
            target_w = cw;
            target_h = ch;
        }
        if (target_w > 0 && target_h > 0)
            xray::render::vulkan::surface_adapter::set_surface_extent(surface, target_w, target_h);
    }
#endif
    auto& ctx = vk_render_context::instance();
    ctx.reset(surface, target_w, target_h);
    dwWidth = ctx.width;
    dwHeight = ctx.height;
    fWidth_2 = 0.5f * float(dwWidth);
    fHeight_2 = 0.5f * float(dwHeight);
    Msg("* R5: restored the native swapchain at %ux%u", dwWidth, dwHeight);
    FlushLog();
}

void vkRenderDeviceRender::SetupStates() {}
void vkRenderDeviceRender::OnDeviceCreate(LPCSTR)
{
    if (::Render)
        ::Render->create();
    if (Device.Statistic)
        Device.Statistic->OnDeviceCreate();
}

void vkRenderDeviceRender::Create(const xray::pal::native_surface_handle& surface, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2, bool)
{
    m_surface = surface;
#ifdef _WIN32
    if (!vid_mode_token)
    {
        std::vector<std::string> modes;
        auto const add_mode = [&](u32 mw, u32 mh)
        {
            if (mw < 800 || mh < 600)
                return;
            string32 buf;
            xr_sprintf(buf, sizeof(buf), "%ux%u", mw, mh);
            if (std::find(modes.begin(), modes.end(), buf) == modes.end())
                modes.emplace_back(buf);
        };
        DEVMODEA dm{};
        dm.dmSize = sizeof(dm);
        for (DWORD idx = 0; EnumDisplaySettingsA(nullptr, idx, &dm); ++idx)
            add_mode(dm.dmPelsWidth, dm.dmPelsHeight);
        if (HWND hwnd = static_cast<HWND>(surface.as_win32_hwnd_raw()))
        {
            RECT client{};
            if (GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0)
                add_mode(static_cast<u32>(client.right), static_cast<u32>(client.bottom));
        }
        if (modes.empty())
            modes.emplace_back("1280x720");
        u32 const count = static_cast<u32>(modes.size()) + 1;
        vid_mode_token = xr_alloc<xr_token>(count);
        for (u32 i = 0; i < static_cast<u32>(modes.size()); ++i)
        {
            vid_mode_token[i].id = static_cast<int>(i);
            vid_mode_token[i].name = xr_strdup(modes[i].c_str());
        }
        vid_mode_token[count - 1].id = -1;
        vid_mode_token[count - 1].name = nullptr;
        m_owns_vid_modes = true;
    }
#else
    if (Device.m_sdl_window && Device.m_sdl_window->valid())
    {
        xray::render::vulkan::surface_adapter::register_sdl_window(surface, Device.m_sdl_window->sdl_handle());
        u32 cw = 0, ch = 0;
        Device.m_sdl_window->get_client_size(cw, ch);
        dwWidth = cw ? cw : psCurrentVidMode[0];
        dwHeight = ch ? ch : psCurrentVidMode[1];
        xray::render::vulkan::surface_adapter::set_surface_extent(
            surface,
            dwWidth ? dwWidth : 1280u,
            dwHeight ? dwHeight : 720u
        );
    }
    if (!vid_mode_token)
    {
        std::vector<std::string> modes;
        auto const add_mode = [&](u32 mw, u32 mh)
        {
            if (mw < 800 || mh < 600)
                return;
            string32 buf;
            xr_sprintf(buf, sizeof(buf), "%ux%u", mw, mh);
            if (std::find(modes.begin(), modes.end(), buf) == modes.end())
                modes.emplace_back(buf);
        };
        SDL_DisplayID const display = Device.m_sdl_window && Device.m_sdl_window->valid()
            ? SDL_GetDisplayForWindow(Device.m_sdl_window->sdl_handle()) : SDL_GetPrimaryDisplay();
        if (display != 0)
        {
            int mode_count = 0;
            SDL_DisplayMode** sdl_modes = SDL_GetFullscreenDisplayModes(display, &mode_count);
            if (sdl_modes)
            {
                for (int i = 0; i < mode_count; ++i)
                {
                    if (sdl_modes[i])
                        add_mode(static_cast<u32>(sdl_modes[i]->w), static_cast<u32>(sdl_modes[i]->h));
                }
                SDL_free(sdl_modes);
            }
            if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display))
                add_mode(static_cast<u32>(desktop->w), static_cast<u32>(desktop->h));
        }
        if (dwWidth > 0 && dwHeight > 0)
            add_mode(dwWidth, dwHeight);
        add_mode(1280, 720);
        add_mode(1920, 1080);
        add_mode(2560, 1440);
        u32 const count = static_cast<u32>(modes.size()) + 1;
        vid_mode_token = xr_alloc<xr_token>(count);
        for (u32 i = 0; i < static_cast<u32>(modes.size()); ++i)
        {
            vid_mode_token[i].id = static_cast<int>(i);
            vid_mode_token[i].name = xr_strdup(modes[i].c_str());
        }
        vid_mode_token[count - 1].id = -1;
        vid_mode_token[count - 1].name = nullptr;
        m_owns_vid_modes = true;
    }
#endif
    m_last_create_error.clear();
    auto& ctx = vk_render_context::instance();
    ctx.width = dwWidth ? dwWidth : 1280u;
    ctx.height = dwHeight ? dwHeight : 720u;
    if (!ctx.initialize(surface))
    {
        m_last_create_error = !ctx.last_init_error.empty()
            ? ctx.last_init_error
            : "R5 Vulkan initialization failed";
        Msg("! R5: %s", m_last_create_error.c_str());
        FlushLog();
        return;
    }
#ifndef _WIN32
    // Wayland cannot grant keyboard focus until a buffer has been presented.
    // The main loop normally only renders while focused.
    if (surface.kind == xray::pal::native_surface_kind::wayland && ctx.begin_frame())
    {
        ctx.end_frame_and_present();
        SDL_PumpEvents();
    }
#endif
    dwWidth = ctx.width;
    dwHeight = ctx.height;
    fWidth_2 = 0.5f * float(dwWidth);
    fHeight_2 = 0.5f * float(dwHeight);
    auto const sc = ctx.backend.last_swapchain_info();
    Msg("* R5: initialized native Vulkan swapchain %ux%u (images=%u, min=%u, max=%u, mode=%d)",
        dwWidth, dwHeight, sc.image_count, sc.min_images, sc.max_images, sc.present_mode);
    FlushLog();
}

void vkRenderDeviceRender::SetupGPU(BOOL, BOOL, BOOL) {}
void vkRenderDeviceRender::overdrawBegin() {}
void vkRenderDeviceRender::overdrawEnd() {}
void vkRenderDeviceRender::DeferredLoad(BOOL) {}
void vkRenderDeviceRender::ResourcesDeferredUpload() {}
void vkRenderDeviceRender::ResourcesDeferredUnload() {}

void vkRenderDeviceRender::ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps)
{
    m_base = c_base = m_lmaps = c_lmaps = 0;
}

void vkRenderDeviceRender::ResourcesDestroyNecessaryTextures() {}
void vkRenderDeviceRender::ResourcesStoreNecessaryTextures() {}
void vkRenderDeviceRender::ResourcesDumpMemoryUsage() {}
void vkRenderDeviceRender::ResourcesPrefetchCreateTexture(LPCSTR) {}
bool vkRenderDeviceRender::HWSupportsShaderYUV2RGB() { return true; }

IRenderDeviceRender::DeviceState vkRenderDeviceRender::GetDeviceState()
{
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(m_surface.as_win32_hwnd_raw()))
    {
        RECT client{};
        if (IsIconic(hwnd) || !GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0)
            return dsLost;
    }
#endif
    return dsOK;
}

BOOL vkRenderDeviceRender::GetForceGPU_REF() { return FALSE; }
u32 vkRenderDeviceRender::GetCacheStatPolys() { return vk_render_context::instance().ui.frame_stats().vertices_submitted / 3u; }

void vkRenderDeviceRender::Begin()
{
    auto& ctx = vk_render_context::instance();
    if (!ctx.initialized)
        return;

#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(m_surface.as_win32_hwnd_raw()))
    {
        RECT client{};
        if (GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0)
        {
            u32 const w = static_cast<u32>(client.right);
            u32 const h = static_cast<u32>(client.bottom);
            if (ctx.swapchain_needs_reset.load(std::memory_order_acquire)
                || w != ctx.committed_width.load(std::memory_order_acquire)
                || h != ctx.committed_height.load(std::memory_order_acquire))
            {
                ctx.flush_render_thread();
                ctx.reset(m_surface, w, h);
                Device.dwWidth = ctx.width;
                Device.dwHeight = ctx.height;
                Device.fWidth_2 = 0.5f * float(ctx.width);
                Device.fHeight_2 = 0.5f * float(ctx.height);
            }
        }
    }
#endif

    if (ctx.render_thread.is_running() && ctx.should_use_async_capture && ctx.should_use_async_capture())
    {
        if (vk_ui_command_list* ui_list = ctx.acquire_async_ui_list ? ctx.acquire_async_ui_list() : nullptr)
        {
            ctx.async_capture_active = true;
            u32 const cw = ctx.committed_width.load(std::memory_order_acquire);
            u32 const ch = ctx.committed_height.load(std::memory_order_acquire);
            bool const csrgb = ctx.committed_srgb_output.load(std::memory_order_acquire);
            ctx.ui.begin_recording(ui_list, cw, ch, csrgb);
            static_cast<vkUIRender*>(xrRender_VK_GetUIRender())->reset_draw_state();
            return;
        }
    }

    ctx.flush_render_thread();
    if (ctx.begin_frame())
    {
        ctx.ui.set_viewport_size(ctx.width, ctx.height);
        ctx.ui.set_linearize_colors(ctx.srgb_output());
        static_cast<vkUIRender*>(xrRender_VK_GetUIRender())->reset_draw_state();
    }
}

void vkRenderDeviceRender::Clear()
{
    auto& ctx = vk_render_context::instance();
    if (ctx.initialized)
    {
        ctx.flush_render_thread();
        ctx.backend.clear_render_target(rhi::format::b8g8r8a8_unorm, 0.0f, 0.0f, 0.0f, 1.0f);
    }
}

void vkRenderDeviceRender::End()
{
    auto& ctx = vk_render_context::instance();
    if (!ctx.initialized)
        return;

    if (ctx.async_capture_active)
    {
        static_cast<vkUIRender*>(xrRender_VK_GetUIRender())->reset_draw_state();
        ctx.ui.end_recording();
        ctx.async_capture_active = false;
        if (ctx.commit_async_frame)
            ctx.commit_async_frame();
        return;
    }

    if (!ctx.in_frame)
        return;
    if (!ctx.end_frame_and_present())
        return;

    using kind = vk_render_context::frame_kind;
    auto const frame = ctx.current_frame_kind;
    if (frame == kind::loading)
    {
        if (ctx.last_presented_frame != kind::loading)
        {
            Msg("* R5: presented a Vulkan loading screen using the native swapchain");
            FlushLog();
        }
    }
    else if (frame == kind::main_menu || frame == kind::pause_menu)
    {
        if (ctx.last_presented_frame != frame)
        {
            Msg("* R5: presented the Vulkan %s menu using the native swapchain",
                frame == kind::pause_menu ? "pause" : "main");
            FlushLog();
        }
    }
    else if (frame == kind::world)
    {
        auto const ui_draws = ctx.ui.frame_stats().draw_calls;
        bool const log_world = !ctx.presented_world || ctx.last_presented_frame != kind::world
            || (!ctx.presented_animation && ctx.world_animated > 0);
        bool const log_hud = !ctx.presented_hud && ui_draws > 0;
        if (log_world)
        {
            Msg("* R5: presented a Vulkan world frame using the native swapchain (%u batches, %u models, %u animated)",
                ctx.world_batches, ctx.world_models, ctx.world_animated);
            ctx.presented_world = true;
            ctx.presented_animation |= (ctx.world_animated > 0);
        }
        if (log_hud)
        {
            Msg("* R5: composited the gameplay HUD with %u Vulkan UI draws", ui_draws);
            ctx.presented_hud = true;
        }
        if (log_world || log_hud)
            FlushLog();
    }
    if (frame != kind::none)
        ctx.last_presented_frame = frame;
}

void vkRenderDeviceRender::ClearTarget() { Clear(); }
void vkRenderDeviceRender::SetCacheXform(Fmatrix&, Fmatrix&) {}
void vkRenderDeviceRender::SetCacheXform_prev(Fmatrix&, Fmatrix&) {}
void vkRenderDeviceRender::OnAssetsChanged() {}

bool vkRenderDeviceRender::SwitchOutputMonitor(u64, const xray::pal::native_surface_handle& surface, u32, u32& vidModeW, u32& vidModeH)
{
    m_surface = surface;
    auto& ctx = vk_render_context::instance();
    ctx.reset(surface, vidModeW, vidModeH);
    vidModeW = ctx.width;
    vidModeH = ctx.height;
    return true;
}

#define VK_FACTORY_IMPL(InterfaceClass, ImplClass) \
    InterfaceClass* vkRenderFactory::Create##ImplClass() { return xr_new<vk##ImplClass>(); } \
    void vkRenderFactory::Destroy##ImplClass(InterfaceClass* pObject) { xr_delete(pObject); }

#define VK_STUB_FACTORY_IMPL(Class) \
    I##Class* vkRenderFactory::Create##Class() { return xr_new<vk##Class##Stub>(); } \
    void vkRenderFactory::Destroy##Class(I##Class* pObject) { xr_delete(pObject); }

VK_FACTORY_IMPL(IUISequenceVideoItem, UISequenceVideoItem)
VK_FACTORY_IMPL(IUIShader, UIShader)
VK_FACTORY_IMPL(IRenderDeviceRender, RenderDeviceRender)
VK_FACTORY_IMPL(IApplicationRender, ApplicationRender)
VK_FACTORY_IMPL(IImGuiRender, ImGuiRender)
VK_FACTORY_IMPL(IFontRender, FontRender)

#define VK_H23_FACTORY_IMPL(Class) \
    I##Class* vkRenderFactory::Create##Class() { return xr_new<vk##Class##Impl>(); } \
    void vkRenderFactory::Destroy##Class(I##Class* pObject) { xr_delete(pObject); }

VK_STUB_FACTORY_IMPL(StatGraphRender)
VK_FACTORY_IMPL(IConsoleRender, ConsoleRender)
#ifdef DEBUG
VK_STUB_FACTORY_IMPL(ObjectSpaceRender)
#endif
VK_H23_FACTORY_IMPL(WallMarkArray)
VK_STUB_FACTORY_IMPL(StatsRender)
VK_H23_FACTORY_IMPL(EnvironmentRender)
VK_H23_FACTORY_IMPL(EnvDescriptorMixerRender)
VK_H23_FACTORY_IMPL(EnvDescriptorRender)
VK_H23_FACTORY_IMPL(RainRender)
VK_H23_FACTORY_IMPL(LensFlareRender)
VK_H23_FACTORY_IMPL(ThunderboltRender)
VK_H23_FACTORY_IMPL(ThunderboltDescRender)
VK_H23_FACTORY_IMPL(FlareRender)

IRenderFactory* xrRender_VK_GetFactory()
{
    static vkRenderFactory instance;
    return &instance;
}

IUIRender* xrRender_VK_GetUIRender()
{
    static vkUIRender instance;
    return &instance;
}
