#include "rhi/rhi_enums.h"
#include "rhi/rhi_types.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_diagnostics.h"
#include "vulkan/vulkan_platform_surface.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h2_rhi_vulkan_core_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

std::vector<u8> make_mip_data(size_t bytes, u8 pattern)
{
    return std::vector<u8>(bytes, pattern);
}

void verify_format_mappings()
{
    check(rhi::to_vk_format(rhi::format::r8_unorm) == VK_FORMAT_R8_UNORM, "to_vk_format r8_unorm");
    check(rhi::to_vk_format(rhi::format::r8g8_unorm) == VK_FORMAT_R8G8_UNORM, "to_vk_format r8g8_unorm");
    check(rhi::to_vk_format(rhi::format::r11g11b10_float) == VK_FORMAT_B10G11R11_UFLOAT_PACK32, "to_vk_format r11g11b10_float");
    check(rhi::to_vk_format(rhi::format::r16_float) == VK_FORMAT_R16_SFLOAT, "to_vk_format r16_float");
    check(rhi::to_vk_format(rhi::format::r16g16_float) == VK_FORMAT_R16G16_SFLOAT, "to_vk_format r16g16_float");
    check(rhi::to_vk_format(rhi::format::b8g8r8a8_unorm) == VK_FORMAT_B8G8R8A8_UNORM, "to_vk_format b8g8r8a8_unorm");
    check(rhi::to_vk_format(rhi::format::b8g8r8a8_srgb) == VK_FORMAT_B8G8R8A8_SRGB, "to_vk_format b8g8r8a8_srgb");
    check(rhi::to_vk_format(rhi::format::r32_float) == VK_FORMAT_R32_SFLOAT, "to_vk_format r32_float");
    check(rhi::to_vk_format(rhi::format::bc4_unorm) == VK_FORMAT_BC4_UNORM_BLOCK, "to_vk_format bc4_unorm");
    check(rhi::to_vk_format(rhi::format::bc4_snorm) == VK_FORMAT_BC4_SNORM_BLOCK, "to_vk_format bc4_snorm");
    check(rhi::to_vk_format(rhi::format::bc5_unorm) == VK_FORMAT_BC5_UNORM_BLOCK, "to_vk_format bc5_unorm");
    check(rhi::to_vk_format(rhi::format::bc5_snorm) == VK_FORMAT_BC5_SNORM_BLOCK, "to_vk_format bc5_snorm");
    check(rhi::to_vk_format(rhi::format::bc6h_ufloat) == VK_FORMAT_BC6H_UFLOAT_BLOCK, "to_vk_format bc6h_ufloat");
    check(rhi::to_vk_format(rhi::format::bc6h_sfloat) == VK_FORMAT_BC6H_SFLOAT_BLOCK, "to_vk_format bc6h_sfloat");
    check(rhi::to_vk_format(rhi::format::bc7_unorm) == VK_FORMAT_BC7_UNORM_BLOCK, "to_vk_format bc7_unorm");
    check(rhi::to_vk_format(rhi::format::bc7_srgb) == VK_FORMAT_BC7_SRGB_BLOCK, "to_vk_format bc7_srgb");
}

} // namespace

int main()
{
    verify_format_mappings();

    auto surface = xray::pal::native_surface_handle::from_offscreen(1);
    vulkan::surface_adapter::set_surface_extent(surface, 128, 128);
    vulkan::surface_adapter::set_surface_property(surface, "XRAY_VULKAN_TEST_CAPTURE", 1);

    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "vulkan_backend::initialize(offscreen)");

    auto diag = vulkan::diagnostics();
    check(diag.api_version >= VK_API_VERSION_1_4, "GPU api_version >= Vulkan 1.4");
    check(diag.instance_api_version >= VK_API_VERSION_1_4, "Instance api_version >= Vulkan 1.4");
    check(backend.synchronization2_enabled(), "synchronization2 must be enabled");
    check(backend.dynamic_rendering_enabled(), "dynamicRendering must be enabled");
    check(backend.supports_bindless(), "Bindless descriptor indexing must be enabled");
    check(backend.bindless_2d_capacity() >= 8192, "MAX_BINDLESS_2D capacity must be >= 8192");
    check(backend.bindless_cube_capacity() >= 128, "MAX_BINDLESS_CUBE capacity must be >= 128");

    std::printf("[INFO] GPU: %s (Vulkan %u.%u.%u), bindless_2d=%u, bindless_cube=%u\n",
        diag.gpu_name,
        VK_API_VERSION_MAJOR(diag.api_version),
        VK_API_VERSION_MINOR(diag.api_version),
        VK_API_VERSION_PATCH(diag.api_version),
        backend.bindless_2d_capacity(),
        backend.bindless_cube_capacity());

    // Upload 4x4 + 2x2 mip-chained uncompressed & packed extended formats and register in bindless
    struct fmt_case
    {
        rhi::format fmt;
        size_t bpp;
        char const* label;
    };
    fmt_case const uncompressed_cases[] = {
        {rhi::format::r8_unorm, 1, "r8_unorm"},
        {rhi::format::r8g8_unorm, 2, "r8g8_unorm"},
        {rhi::format::r11g11b10_float, 4, "r11g11b10_float"},
        {rhi::format::r16_float, 2, "r16_float"},
        {rhi::format::r16g16_float, 4, "r16g16_float"},
        {rhi::format::r32_float, 4, "r32_float"},
        {rhi::format::r8g8b8a8_unorm, 4, "r8g8b8a8_unorm"},
        {rhi::format::r8g8b8a8_srgb, 4, "r8g8b8a8_srgb"},
        {rhi::format::r16g16b16a16_float, 8, "r16g16b16a16_float"},
    };

    std::vector<rhi::rhi_texture_handle> uploaded_textures;
    for (auto const& c : uncompressed_cases)
    {
        rhi::texture_desc d;
        d.width = 4;
        d.height = 4;
        d.mip_levels = 2;
        d.pixel_format = c.fmt;
        auto m0 = make_mip_data(4 * 4 * c.bpp, 0x3C);
        auto m1 = make_mip_data(2 * 2 * c.bpp, 0x5A);
        rhi::rhi_texture_handle h = backend.create_texture(d, {
            {0, 0, m0.data(), m0.size(), 4 * c.bpp},
            {1, 0, m1.data(), m1.size(), 2 * c.bpp},
        });
        check(h != RHI_INVALID_HANDLE, c.label);
        u32 const slot = backend.register_bindless_texture(h);
        check(slot >= 1 && slot < backend.bindless_2d_capacity(), "bindless 2D slot valid");
        uploaded_textures.push_back(h);
    }

    // Upload BC1..BC7 block-compressed textures (4x4 base mip) if device supports textureCompressionBC
    if (backend.bc_textures_enabled())
    {
        struct bc_case
        {
            rhi::format fmt;
            size_t block_bytes;
            char const* label;
        };
        bc_case const bc_cases[] = {
            {rhi::format::bc1_unorm, 8, "bc1_unorm"},
            {rhi::format::bc2_unorm, 16, "bc2_unorm"},
            {rhi::format::bc3_unorm, 16, "bc3_unorm"},
            {rhi::format::bc4_unorm, 8, "bc4_unorm"},
            {rhi::format::bc4_snorm, 8, "bc4_snorm"},
            {rhi::format::bc5_unorm, 16, "bc5_unorm"},
            {rhi::format::bc5_snorm, 16, "bc5_snorm"},
            {rhi::format::bc6h_ufloat, 16, "bc6h_ufloat"},
            {rhi::format::bc6h_sfloat, 16, "bc6h_sfloat"},
            {rhi::format::bc7_unorm, 16, "bc7_unorm"},
            {rhi::format::bc7_srgb, 16, "bc7_srgb"},
        };
        for (auto const& bc : bc_cases)
        {
            rhi::texture_desc d;
            d.width = 4;
            d.height = 4;
            d.mip_levels = 1;
            d.pixel_format = bc.fmt;
            auto blk = make_mip_data(bc.block_bytes, 0x11);
            rhi::rhi_texture_handle h = backend.create_texture(d, {{0, 0, blk.data(), blk.size(), bc.block_bytes}});
            check(h != RHI_INVALID_HANDLE, bc.label);
            u32 const slot = backend.register_bindless_texture(h);
            check(slot >= 1 && slot < backend.bindless_2d_capacity(), "bindless BC slot valid");
            uploaded_textures.push_back(h);
        }
    }

    // Register a cubemap into bindless cube array
    {
        rhi::texture_desc cd;
        cd.type = rhi::texture_type::type_cube;
        cd.width = 4;
        cd.height = 4;
        cd.mip_levels = 1;
        cd.array_layers = 6;
        cd.pixel_format = rhi::format::r8g8b8a8_unorm;
        auto face = make_mip_data(4 * 4 * 4, 0x80);
        std::vector<rhi::texture_subresource_data> faces;
        for (u32 f = 0; f < 6; ++f)
            faces.push_back({0, f, face.data(), face.size(), 16});
        rhi::rhi_texture_handle ch = backend.create_texture(cd, faces);
        check(ch != RHI_INVALID_HANDLE, "create cubemap");
        u32 const cslot = backend.register_bindless_texture(ch);
        check(cslot >= 1 && cslot < backend.bindless_cube_capacity(), "bindless cube slot valid");
        uploaded_textures.push_back(ch);
    }

    // Dynamic Rendering offscreen pass with r11g11b10_float target + presentation clear + capture_frame
    rhi::texture_desc rt_desc;
    rt_desc.width = 64;
    rt_desc.height = 64;
    rt_desc.mip_levels = 1;
    rt_desc.pixel_format = rhi::format::r11g11b10_float;
    rt_desc.usage = rhi::texture_usage::render_target;
    rhi::rhi_texture_handle rt = backend.create_texture(rt_desc, {});
    check(rt != RHI_INVALID_HANDLE, "create r11g11b10_float render target");

    // Set presentation clear color to known sRGB red/green/blue
    backend.clear_render_target(rhi::format::r8g8b8a8_srgb, 1.0f, 0.0f, 0.0f, 1.0f);
    check(backend.begin_frame(), "begin_frame #1");
    backend.end_render_pass(); // pause implicit presentation pass

    backend.transition_texture(rt, rhi::resource_state::render_target);
    rhi::render_pass_desc offscreen_pass;
    offscreen_pass.colors.push_back({rt, rhi::attachment_load::clear, rhi::attachment_store::store, {0.25f, 0.5f, 0.75f, 1.0f}});
    backend.begin_render_pass(offscreen_pass);
    backend.end_render_pass();
    backend.transition_texture(rt, rhi::resource_state::shader_resource);

    backend.begin_presentation_pass(true);
    check(backend.end_frame(), "end_frame #1");
    check(backend.present(), "present #1");

    auto frame = backend.capture_frame();
    check(frame.width == 128 && frame.height == 128, "captured frame 128x128");
    // B8G8R8A8 cleared to R=1.0 -> B=0, G=0, R=255
    check(frame.bgra[0] == 0 && frame.bgra[1] == 0 && frame.bgra[2] == 255, "captured clear color matches pure red");

    // Verify submit serial deferred destruction + bindless slot recycling
    rhi::rhi_buffer_handle temp_vb = backend.create_buffer(rhi::buffer_type::vertex, 256, make_mip_data(256, 0xAA).data());
    check(temp_vb != RHI_INVALID_HANDLE, "create temp_vb");
    rhi::texture_desc td;
    td.width = 4;
    td.height = 4;
    auto td_px = make_mip_data(64, 0xFF);
    rhi::rhi_texture_handle temp_tex = backend.create_texture(td, {{0, 0, td_px.data(), td_px.size(), 16}});
    check(temp_tex != RHI_INVALID_HANDLE, "create temp_tex");
    u32 const temp_slot = backend.register_bindless_texture(temp_tex);
    check(temp_slot >= 1, "temp_tex bindless slot");

    check(backend.begin_frame(), "begin_frame #2 (deferred destruction)");
    backend.destroy_buffer(temp_vb);
    backend.destroy_texture(temp_tex);
    auto retired_during_recording = backend.retired_resource_counts();
    check(retired_during_recording[0] >= 1 && retired_during_recording[3] >= 1,
        "destroyed resources queued for deferred destruction while recording");
    check(backend.end_frame(), "end_frame #2");
    check(backend.present(), "present #2");

    // Advance enough frames in flight for fence wait -> m_completed_serial >= temp_serial
    for (int f = 0; f < 3; ++f)
    {
        check(backend.begin_frame(), "begin_frame drain");
        check(backend.end_frame(), "end_frame drain");
        check(backend.present(), "present drain");
    }
    auto retired_after = backend.retired_resource_counts();
    check(retired_after[0] == 0 && retired_after[3] == 0, "retired buffers/textures drained via submit serial");

    // New bindless registration must recycle the freed slot
    rhi::rhi_texture_handle reuse_tex = backend.create_texture(td, {{0, 0, td_px.data(), td_px.size(), 16}});
    u32 const reused_slot = backend.register_bindless_texture(reuse_tex);
    check(reused_slot == temp_slot, "bindless slot recycled after retired serial completion");

    // Verify mid-pass uploads route through the pre-frame async upload cmdbuf with zero sync fence stalls.
    check(backend.begin_frame(), "begin_frame #3 (mid-pass async upload)");
    backend.clear_color(0.0f, 0.25f, 0.5f, 1.0f); // materializes active presentation pass
    auto mid_tex = backend.create_texture(td, {{0, 0, td_px.data(), td_px.size(), 16}});
    std::vector<u8> mid_vb_data(8192, 0x3C);
    auto mid_vb = backend.create_buffer(rhi::buffer_type::vertex, mid_vb_data.size(), mid_vb_data.data());
    check(mid_tex != RHI_INVALID_HANDLE && mid_vb != RHI_INVALID_HANDLE, "mid-pass async texture/buffer creation");
    check(backend.end_frame(), "end_frame #3");
    check(backend.present(), "present #3");
    backend.destroy_buffer(mid_vb);
    backend.destroy_texture(mid_tex);

    backend.destroy_texture(reuse_tex);
    backend.destroy_texture(rt);
    for (auto h : uploaded_textures)
        backend.destroy_texture(h);

    auto perf_before_shutdown = backend.performance();
    check(perf_before_shutdown.device_memory.allocations > 0, "tracked device allocations > 0");
    check(perf_before_shutdown.device_memory.suballocations > perf_before_shutdown.device_memory.allocations,
        "slab sub-allocator coalesced multiple resources into fewer physical vkAllocateMemory calls");
    check(perf_before_shutdown.async_prepass_uploads >= 2, "mid-pass uploads used async pre-pass cmdbuf");
    check(perf_before_shutdown.mid_frame_sync_uploads == 0, "zero synchronous mid-frame fence stalls");

    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    auto perf_after = backend.performance();
    check(perf_after.device_memory.live_allocations == 0 && perf_after.device_memory.live_bytes == 0
        && perf_after.device_memory.live_suballocations == 0,
        "zero live Vulkan device allocations and suballocations after shutdown");
    check(vulkan::diagnostics().validation_errors == 0, "zero Vulkan validation errors");

    std::printf("[PASS] h2_rhi_vulkan_core_contract\n");
    return 0;
}
