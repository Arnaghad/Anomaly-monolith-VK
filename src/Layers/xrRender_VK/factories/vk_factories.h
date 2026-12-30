#pragma once

#include "../../Include/xrRender/ApplicationRender.h"
#include "../../Include/xrRender/ConsoleRender.h"
#include "../../Include/xrRender/EnvironmentRender.h"
#include "../../Include/xrRender/FontRender.h"
#include "../../../xrEngine/FontAtlas.h"
#include "../../Include/xrRender/ImGuiRender.h"
#include "../../Include/xrRender/LensFlareRender.h"
#include "../../Include/xrRender/RainRender.h"
#include "../../Include/xrRender/RenderDeviceRender.h"
#include "../../Include/xrRender/RenderFactory.h"
#include "../../Include/xrRender/StatGraphRender.h"
#include "../../Include/xrRender/StatsRender.h"
#include "../../Include/xrRender/ThunderboltDescRender.h"
#include "../../Include/xrRender/ThunderboltRender.h"
#include "../../Include/xrRender/UIRender.h"
#include "../../Include/xrRender/UISequenceVideoItem.h"
#include "../../Include/xrRender/UIShader.h"
#include "../../Include/xrRender/WallMarkArray.h"
#include "ui/vk_texture_manager.h"
#ifdef DEBUG
#include "../../Include/xrRender/ObjectSpaceRender.h"
#endif

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace xray::render::vulkan
{
class vk_video_surface;
struct vk_ui_video_texture;
struct vk_render_context;
}

class vkUIShader : public IUIShader
{
public:
    virtual ~vkUIShader() override = default;
    virtual void Copy(IUIShader& _in) override;
    virtual void create(LPCSTR sh, LPCSTR tex = nullptr, bool no_cache = false) override;
    virtual bool inited() override;

    xray::render::rhi::rhi_texture_handle texture_handle() const noexcept { return m_tex_handle; }
    u32 tex_width() const noexcept { return m_tex_width; }
    u32 tex_height() const noexcept { return m_tex_height; }
    bool is_additive() const noexcept { return m_additive; }
    LPCSTR texture_name() const noexcept override { return m_tex_name.c_str(); }

private:
    std::string m_shader_name;
    std::string m_tex_name;
    xray::render::rhi::rhi_texture_handle m_tex_handle = RHI_INVALID_HANDLE;
    u32 m_tex_width = 0;
    u32 m_tex_height = 0;
    bool m_additive = false;
    bool m_inited = false;
};

class vkWallMarkArrayImpl final : public IWallMarkArray
{
public:
    void Copy(IWallMarkArray& other) override;
    void AppendMark(LPCSTR s_textures) override;
    void clear() override;
    bool empty() override;
    wm_shader GenerateWallmark() override;

    xray::render::rhi::rhi_texture_handle pick_random_texture();

private:
    struct entry
    {
        std::string name;
        xray::render::rhi::rhi_texture_handle handle = RHI_INVALID_HANDLE;
    };
    std::vector<entry> m_entries;
};

class vkUIRender : public IUIRender
{
public:
    vkUIRender() = default;
    explicit vkUIRender(xray::render::vulkan::vk_render_context& context) : m_context(&context) {}
    void reset_draw_state();

    virtual void CreateUIGeom() override;
    virtual void DestroyUIGeom() override;

    virtual void SetShader(IUIShader& shader) override;
    virtual void SetAlphaRef(int aref) override;
    virtual void SetScissor(Irect* rect = NULL) override;
    virtual void GetActiveTextureResolution(Fvector2& res) override;
    virtual bool GetTextureResolution(LPCSTR name, Fvector2& res) override;

    virtual void PushPoint(float x, float y, float z, u32 C, float u, float v) override;
    virtual void StartPrimitive(u32 iMaxVerts, ePrimitiveType primType, ePointType pointType) override;
    virtual void FlushPrimitive() override;

    virtual LPCSTR UpdateShaderName(LPCSTR tex_name, LPCSTR sh_name) override;
    virtual void CacheSetXformWorld(const Fmatrix& M) override;
    virtual void CacheSetCullMode(CullMode mode) override;

private:
    struct pending_vertex
    {
        float x, y, z;
        u32 color;
        float u, v;
    };

    struct ui_texture
    {
        xray::render::vulkan::managed_texture image;
        std::shared_ptr<xray::render::vulkan::vk_ui_video_texture> video;
        std::shared_ptr<xray::render::vulkan::texture_sequence const> sequence;
    };

    xray::render::vulkan::vk_render_context& context() const;
    xray::render::vulkan::managed_texture resolve_texture(std::string const& name);
    xray::render::vulkan::vk_render_context* m_context = nullptr;
    std::unordered_map<std::string, ui_texture> m_ui_textures;
    std::string m_active_texture;
    bool m_active_additive = false;
    Fmatrix m_world_xform = Fidentity;
    int m_alpha_ref = 0;
    ePrimitiveType m_prim_type = ptNone;
    ePointType m_point_type = pttNone;
    u32 m_max_verts = 0;
    bool m_scissor_pushed = false;
    std::vector<pending_vertex> m_vertices;
};

class vkFontRender : public IFontRender
{
public:
    virtual ~vkFontRender() override = default;
    virtual void Initialize(LPCSTR cShader, LPCSTR cTexture) override;
    virtual void OnRender(CGameFont& owner) override;
    void Draw(xray::render::vulkan::vk_render_context& context, CGameFont& owner, LPCSTR texture);

private:
    FontAtlas m_atlas;
    vkUIShader m_shader;
};

class vkImGuiRender : public IImGuiRender
{
public:
    virtual ~vkImGuiRender() override = default;
    virtual void Copy(IImGuiRender& _in) override;
    virtual void Frame() override;
    virtual void Render(ImDrawData* data) override;
    virtual void OnDeviceCreate(ImGuiContext* context) override;
    virtual void OnDeviceDestroy() override;
    virtual void OnDeviceResetBegin() override;
    virtual void OnDeviceResetEnd() override;

private:
    void ensure_font_atlas(xray::render::vulkan::vk_render_context& ctx);
    ImGuiContext* m_imgui_context = nullptr;
    xray::render::rhi::rhi_texture_handle m_font_tex = RHI_INVALID_HANDLE;
};

class vkApplicationRender : public IApplicationRender
{
public:
    virtual ~vkApplicationRender() override = default;
    virtual void Copy(IApplicationRender& _in) override;
    virtual void LoadBegin() override;
    virtual void destroy_loading_shaders() override;
    virtual void setLevelLogo(LPCSTR pszLogoName) override;
    virtual void load_draw_internal(CApplication& owner) override;
    virtual void KillHW() override;
    static void Draw(xray::render::vulkan::vk_render_context& context, CApplication& owner, LPCSTR level_logo);

private:
    std::string m_level_logo;
};

class vkUISequenceVideoItem : public IUISequenceVideoItem
{
public:
    vkUISequenceVideoItem();
    virtual ~vkUISequenceVideoItem() override;
    virtual void Copy(IUISequenceVideoItem& _in) override;

    virtual bool HasTexture() override;
    virtual void CaptureTexture() override;
    virtual void ResetTexture() override;
    virtual BOOL video_IsPlaying() override;
    virtual void video_Sync(u32 _time) override;
    virtual void video_Play(BOOL looped, u32 _time = 0xFFFFFFFF) override;
    virtual void video_Stop() override;

private:
    std::shared_ptr<xray::render::vulkan::vk_video_surface> m_surface;
    bool m_playing = false;
    bool m_looped = false;
    u32 m_play_start = 0;
};

class vkRenderDeviceRender : public IRenderDeviceRender
{
public:
    virtual ~vkRenderDeviceRender() override = default;
    virtual void Copy(IRenderDeviceRender& _in) override;

    virtual void setGamma(float fGamma) override;
    virtual void setBrightness(float fGamma) override;
    virtual void setContrast(float fGamma) override;
    virtual void updateGamma() override;

    virtual void OnDeviceDestroy(BOOL bKeepTextures) override;
    virtual void ValidateHW() override;
    virtual void DestroyHW() override;
    virtual void Reset(const xray::pal::native_surface_handle& surface, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override;
    virtual void SetupStates() override;
    virtual void OnDeviceCreate(LPCSTR shName) override;
    virtual void Create(const xray::pal::native_surface_handle& surface, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2, bool move_window) override;
    virtual void SetupGPU(BOOL bForceGPU_SW, BOOL bForceGPU_NonPure, BOOL bForceGPU_REF) override;
    virtual void overdrawBegin() override;
    virtual void overdrawEnd() override;

    virtual void DeferredLoad(BOOL E) override;
    virtual void ResourcesDeferredUpload() override;
    virtual void ResourcesDeferredUnload() override;
    virtual void ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps) override;
    virtual void ResourcesDestroyNecessaryTextures() override;
    virtual void ResourcesStoreNecessaryTextures() override;
    virtual void ResourcesDumpMemoryUsage() override;
    virtual void ResourcesPrefetchCreateTexture(LPCSTR name) override;

    virtual bool HWSupportsShaderYUV2RGB() override;

    virtual DeviceState GetDeviceState() override;
    virtual BOOL GetForceGPU_REF() override;
    virtual u32 GetCacheStatPolys() override;
    virtual void Begin() override;
    virtual void Clear() override;
    virtual void End() override;
    virtual void ClearTarget() override;
    virtual void SetCacheXform(Fmatrix& mView, Fmatrix& mProject) override;
    virtual void SetCacheXform_prev(Fmatrix& mView, Fmatrix& mProject) override;
    virtual void OnAssetsChanged() override;
    virtual bool SwitchOutputMonitor(u64 targetMonitorHandle, const xray::pal::native_surface_handle& surface, u32 g_screenmode, u32& vidModeW, u32& vidModeH) override;
    virtual const char* GetLastCreateError() const override { return m_last_create_error.empty() ? nullptr : m_last_create_error.c_str(); }

private:
    xray::pal::native_surface_handle m_surface;
    std::string m_last_create_error;
    bool m_owns_vid_modes = false;
    float m_gamma = 1.0f;
    float m_brightness = 1.0f;
    float m_contrast = 1.0f;
};

class vkRenderFactory : public IRenderFactory
{
public:
    virtual IUISequenceVideoItem* CreateUISequenceVideoItem() override;
    virtual void DestroyUISequenceVideoItem(IUISequenceVideoItem* pObject) override;
    virtual IUIShader* CreateUIShader() override;
    virtual void DestroyUIShader(IUIShader* pObject) override;
    virtual IStatGraphRender* CreateStatGraphRender() override;
    virtual void DestroyStatGraphRender(IStatGraphRender* pObject) override;
    virtual IConsoleRender* CreateConsoleRender() override;
    virtual void DestroyConsoleRender(IConsoleRender* pObject) override;
    virtual IRenderDeviceRender* CreateRenderDeviceRender() override;
    virtual void DestroyRenderDeviceRender(IRenderDeviceRender* pObject) override;
#ifdef DEBUG
    virtual IObjectSpaceRender* CreateObjectSpaceRender() override;
    virtual void DestroyObjectSpaceRender(IObjectSpaceRender* pObject) override;
#endif
    virtual IApplicationRender* CreateApplicationRender() override;
    virtual void DestroyApplicationRender(IApplicationRender* pObject) override;
    virtual IWallMarkArray* CreateWallMarkArray() override;
    virtual void DestroyWallMarkArray(IWallMarkArray* pObject) override;
    virtual IStatsRender* CreateStatsRender() override;
    virtual void DestroyStatsRender(IStatsRender* pObject) override;
    virtual IEnvironmentRender* CreateEnvironmentRender() override;
    virtual void DestroyEnvironmentRender(IEnvironmentRender* pObject) override;
    virtual IEnvDescriptorMixerRender* CreateEnvDescriptorMixerRender() override;
    virtual void DestroyEnvDescriptorMixerRender(IEnvDescriptorMixerRender* pObject) override;
    virtual IEnvDescriptorRender* CreateEnvDescriptorRender() override;
    virtual void DestroyEnvDescriptorRender(IEnvDescriptorRender* pObject) override;
    virtual IRainRender* CreateRainRender() override;
    virtual void DestroyRainRender(IRainRender* pObject) override;
    virtual ILensFlareRender* CreateLensFlareRender() override;
    virtual void DestroyLensFlareRender(ILensFlareRender* pObject) override;
    virtual IThunderboltRender* CreateThunderboltRender() override;
    virtual void DestroyThunderboltRender(IThunderboltRender* pObject) override;
    virtual IThunderboltDescRender* CreateThunderboltDescRender() override;
    virtual void DestroyThunderboltDescRender(IThunderboltDescRender* pObject) override;
    virtual IFlareRender* CreateFlareRender() override;
    virtual void DestroyFlareRender(IFlareRender* pObject) override;
    virtual IImGuiRender* CreateImGuiRender() override;
    virtual void DestroyImGuiRender(IImGuiRender* pObject) override;
    virtual IFontRender* CreateFontRender() override;
    virtual void DestroyFontRender(IFontRender* pObject) override;
};

extern IRenderFactory* xrRender_VK_GetFactory();
extern IUIRender* xrRender_VK_GetUIRender();
