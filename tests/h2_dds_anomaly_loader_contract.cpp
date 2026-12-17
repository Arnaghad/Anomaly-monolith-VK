#include "dds/dds_loader.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_platform_surface.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace
{

using namespace xray::render;

void check(bool cond, char const* msg)
{
    if (!cond)
    {
        std::fprintf(stderr, "[FAIL] h2_dds_anomaly_loader_contract: %s\n", msg);
        std::fflush(stderr);
        std::abort();
    }
}

void push_u32(std::vector<u8>& out, u32 v)
{
    u8 bytes[4];
    std::memcpy(bytes, &v, 4);
    out.insert(out.end(), bytes, bytes + 4);
}

constexpr u32 fourcc(char a, char b, char c, char d)
{
    return u32(u8(a)) | (u32(u8(b)) << 8) | (u32(u8(c)) << 16) | (u32(u8(d)) << 24);
}

std::vector<u8> build_dds_blob(
    u32 width,
    u32 height,
    u32 mip_count,
    u32 pfflags,
    u32 pffourcc,
    u32 bitcount,
    u32 rmask,
    u32 gmask,
    u32 bmask,
    u32 amask,
    u32 caps2,
    std::vector<u8> const& payload,
    bool has_dx10 = false,
    u32 dxgi_format = 0,
    u32 dx10_misc = 0,
    u32 dx10_array = 1)
{
    std::vector<u8> out;
    out.reserve(128 + (has_dx10 ? 20 : 0) + payload.size());
    push_u32(out, 0x20534444u); // "DDS "
    push_u32(out, 124u);        // dwSize
    u32 flags = 0x1007u;        // CAPS | HEIGHT | WIDTH | PIXELFORMAT
    if (mip_count > 1)
        flags |= 0x20000u;      // MIPMAPCOUNT
    push_u32(out, flags);
    push_u32(out, height);
    push_u32(out, width);
    push_u32(out, 0u);          // pitchOrLinearSize
    push_u32(out, 0u);          // depth
    push_u32(out, mip_count);
    for (int i = 0; i < 11; ++i)
        push_u32(out, 0u);

    // DDS_PIXELFORMAT (32 bytes)
    push_u32(out, 32u);
    push_u32(out, has_dx10 ? 0x4u : pfflags);
    push_u32(out, has_dx10 ? fourcc('D', 'X', '1', '0') : pffourcc);
    push_u32(out, bitcount);
    push_u32(out, rmask);
    push_u32(out, gmask);
    push_u32(out, bmask);
    push_u32(out, amask);

    // caps
    u32 caps = 0x1000u; // TEXTURE
    if (mip_count > 1 || caps2 != 0)
        caps |= 0x400008u; // COMPLEX | MIPMAP
    push_u32(out, caps);
    push_u32(out, caps2);
    push_u32(out, 0u);
    push_u32(out, 0u);
    push_u32(out, 0u);

    if (has_dx10)
    {
        push_u32(out, dxgi_format);
        push_u32(out, 3u); // D3D10_RESOURCE_DIMENSION_TEXTURE2D
        push_u32(out, dx10_misc);
        push_u32(out, dx10_array);
        push_u32(out, 0u);
    }

    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

// Construct a solid-color 8-byte BC1 block with c0 == c1 == RGB565
std::vector<u8> make_solid_bc1_block(u16 rgb565)
{
    return {
        u8(rgb565 & 0xFFu), u8(rgb565 >> 8),
        u8(rgb565 & 0xFFu), u8(rgb565 >> 8),
        0, 0, 0, 0
    };
}

// Construct a 16-byte BC3 block: uniform alpha + solid RGB565
std::vector<u8> make_solid_bc3_block(u8 alpha, u16 rgb565)
{
    return {
        alpha, alpha, 0, 0, 0, 0, 0, 0,
        u8(rgb565 & 0xFFu), u8(rgb565 >> 8),
        u8(rgb565 & 0xFFu), u8(rgb565 >> 8),
        0, 0, 0, 0
    };
}

} // namespace

int main()
{
    auto surface = xray::pal::native_surface_handle::from_offscreen(3);
    vulkan::surface_adapter::set_surface_extent(surface, 64, 64);
    vulkan::vulkan_backend backend;
    check(backend.initialize(surface), "initialize vulkan backend for DDS test");

    // Font atlases use either pure alpha or luminance with a separate alpha channel.
    {
        auto legacy = build_dds_blob(2, 1, 1, 0x2u, 0, 8, 0, 0, 0, 0xFFu, 0, {0, 192});
        auto dx10 = build_dds_blob(2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, {0, 192}, true, 65);
        for (auto const& blob : {legacy, dx10})
        {
            auto atlas = dds::load_dds_from_memory(blob.data(), blob.size());
            check(atlas.description.pixel_format == rhi::format::r8g8b8a8_unorm, "A8 atlas converts to RGBA8");
            check(atlas.mips[0] == std::vector<u8>{0, 0, 0, 0, 0, 0, 0, 192}, "A8 coverage is stored in alpha");
            auto texture = backend.create_texture(atlas.description, atlas.subresource_views());
            check(texture != RHI_INVALID_HANDLE, "A8 atlas uploads to Vulkan");
            backend.destroy_texture(texture);
        }
        auto blob = build_dds_blob(2, 1, 1, 0x20001u, 0, 16, 0xFFu, 0, 0, 0xFF00u, 0, {37, 0, 99, 192});
        auto atlas = dds::load_dds_from_memory(blob.data(), blob.size());
        check(atlas.description.pixel_format == rhi::format::r8g8b8a8_unorm, "L8A8 atlas converts to RGBA8");
        check(atlas.mips[0] == std::vector<u8>{37, 37, 37, 0, 99, 99, 99, 192}, "L8A8 preserves luminance and alpha");
    }

    // 1. Sub-4x4 BC textures (1x1 DXT1, 2x2 DXT5, 4x2 DXT1, 2x2 ATI1/BC4, 2x2 ATI2/BC5, 2x2 DX10 BC7)
    {
        // 1x1 DXT1 pure red (R=31 -> 0xF800) with extra non-footer bytes simulating Anomaly exporter padding
        auto dxt1_1x1 = make_solid_bc1_block(0xF800u);
        dxt1_1x1.push_back(0xAA); // extra byte != 0/1 to prove NO X-Ray 2.0 1-byte sRGB footer check!
        auto blob = build_dds_blob(1, 1, 1, 0x4u, fourcc('D', 'X', 'T', '1'), 0, 0, 0, 0, 0, 0, dxt1_1x1);
        auto loaded = dds::load_dds_from_memory(blob.data(), blob.size());
        check(loaded.promoted_from_sub4x4_bc, "1x1 DXT1 promoted");
        check(loaded.original_format == rhi::format::bc1_unorm, "1x1 DXT1 original format recorded");
        check(loaded.description.pixel_format == rhi::format::r8g8b8a8_unorm, "1x1 DXT1 -> r8g8b8a8_unorm");
        check(loaded.description.width == 1 && loaded.description.height == 1, "1x1 dims preserved");
        check(loaded.mips[0][0] == 255 && loaded.mips[0][1] == 0 && loaded.mips[0][2] == 0 && loaded.mips[0][3] == 255,
            "1x1 DXT1 decoded pixel is pure red");
        auto h = backend.create_texture(loaded.description, loaded.subresource_views());
        check(h != RHI_INVALID_HANDLE, "1x1 promoted DXT1 uploads to Vulkan");
        backend.destroy_texture(h);
    }

    {
        // 2x2 DXT5 (BC3) pure green with alpha=128
        auto dxt5_2x2 = make_solid_bc3_block(128, 0x07E0u);
        auto blob = build_dds_blob(2, 2, 1, 0x4u, fourcc('D', 'X', 'T', '5'), 0, 0, 0, 0, 0, 0, dxt5_2x2);
        auto loaded = dds::load_dds_from_memory(blob.data(), blob.size(), {.srgb = true});
        check(loaded.promoted_from_sub4x4_bc && loaded.description.pixel_format == rhi::format::r8g8b8a8_srgb,
            "2x2 DXT5 sRGB -> r8g8b8a8_srgb");
        check(loaded.mips[0].size() == 2 * 2 * 4, "2x2 RGBA8 byte size");
        check(loaded.mips[0][1] == 255 && loaded.mips[0][3] == 128, "2x2 DXT5 green/alpha decoded");
        auto h = backend.create_texture(loaded.description, loaded.subresource_views());
        check(h != RHI_INVALID_HANDLE, "2x2 promoted DXT5 uploads to Vulkan");
        backend.destroy_texture(h);
    }

    {
        // 4x2 DXT1 non-square sub-4x4
        auto dxt1_4x2 = make_solid_bc1_block(0x001Fu); // blue
        auto blob = build_dds_blob(4, 2, 1, 0x4u, fourcc('D', 'X', 'T', '1'), 0, 0, 0, 0, 0, 0, dxt1_4x2);
        auto loaded = dds::load_dds_from_memory(blob.data(), blob.size());
        check(loaded.promoted_from_sub4x4_bc && loaded.description.width == 4 && loaded.description.height == 2,
            "4x2 DXT1 promoted cleanly");
        auto h = backend.create_texture(loaded.description, loaded.subresource_views());
        check(h != RHI_INVALID_HANDLE, "4x2 promoted DXT1 uploads to Vulkan");
        backend.destroy_texture(h);
    }

    {
        // 2x2 ATI1 (BC4) & ATI2 (BC5)
        std::vector<u8> bc4_blk = {200, 200, 0, 0, 0, 0, 0, 0};
        auto blob4 = build_dds_blob(2, 2, 1, 0x4u, fourcc('A', 'T', 'I', '1'), 0, 0, 0, 0, 0, 0, bc4_blk);
        auto l4 = dds::load_dds_from_memory(blob4.data(), blob4.size());
        check(l4.promoted_from_sub4x4_bc && l4.description.pixel_format == rhi::format::r8_unorm && l4.mips[0][0] == 200,
            "2x2 ATI1/BC4 -> r8_unorm with value 200");
        auto h4 = backend.create_texture(l4.description, l4.subresource_views());
        check(h4 != RHI_INVALID_HANDLE, "2x2 BC4 promoted upload succeeds");
        backend.destroy_texture(h4);

        std::vector<u8> bc5_blk = {100, 100, 0, 0, 0, 0, 0, 0, 220, 220, 0, 0, 0, 0, 0, 0};
        auto blob5 = build_dds_blob(2, 2, 1, 0x4u, fourcc('A', 'T', 'I', '2'), 0, 0, 0, 0, 0, 0, bc5_blk);
        auto l5 = dds::load_dds_from_memory(blob5.data(), blob5.size());
        check(l5.promoted_from_sub4x4_bc && l5.description.pixel_format == rhi::format::r8g8_unorm
                && l5.mips[0][0] == 100 && l5.mips[0][1] == 220,
            "2x2 ATI2/BC5 -> r8g8_unorm with RG=(100,220)");
        auto h5 = backend.create_texture(l5.description, l5.subresource_views());
        check(h5 != RHI_INVALID_HANDLE, "2x2 BC5 promoted upload succeeds");
        backend.destroy_texture(h5);
    }

    // 2. DX10 extended formats (BC7 8x8 + R11G11B10_FLOAT 4x4)
    {
        std::vector<u8> bc7_payload(4 * 16, 0x22); // 8x8 = 2x2 blocks of 16 bytes
        auto blob = build_dds_blob(8, 8, 1, 0, 0, 0, 0, 0, 0, 0, 0, bc7_payload, true, 98u /*DXGI_FORMAT_BC7_UNORM*/);
        auto l = dds::load_dds_from_memory(blob.data(), blob.size(), {.srgb = true});
        check(l.has_dx10_header && !l.promoted_from_sub4x4_bc && l.description.pixel_format == rhi::format::bc7_srgb,
            "8x8 DX10 BC7_SRGB parsed without promotion");
        auto h = backend.create_texture(l.description, l.subresource_views());
        check(h != RHI_INVALID_HANDLE, "8x8 DX10 BC7_SRGB uploads to Vulkan");
        backend.destroy_texture(h);
    }

    {
        std::vector<u8> r11_payload(4 * 4 * 4, 0x3C);
        auto blob = build_dds_blob(4, 4, 1, 0, 0, 0, 0, 0, 0, 0, 0, r11_payload, true, 26u /*DXGI_FORMAT_R11G11B10_FLOAT*/);
        auto l = dds::load_dds_from_memory(blob.data(), blob.size());
        check(l.has_dx10_header && l.description.pixel_format == rhi::format::r11g11b10_float,
            "DX10 R11G11B10_FLOAT parsed");
        auto h = backend.create_texture(l.description, l.subresource_views());
        check(h != RHI_INVALID_HANDLE, "DX10 R11G11B10_FLOAT uploads to Vulkan");
        backend.destroy_texture(h);
    }

    // 3. Uncompressed A8R8G8B8 4x4 (BGRA -> RGBA swizzle) & 8x8 L8 -> r8_unorm
    {
        std::vector<u8> bgra_px(4 * 4 * 4, 0);
        for (size_t i = 0; i < bgra_px.size(); i += 4)
        {
            bgra_px[i + 0] = 10;  // B
            bgra_px[i + 1] = 20;  // G
            bgra_px[i + 2] = 240; // R
            bgra_px[i + 3] = 255; // A
        }
        auto blob = build_dds_blob(4, 4, 1, 0x41u, 0, 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u, 0, bgra_px);
        auto l = dds::load_dds_from_memory(blob.data(), blob.size());
        check(l.description.pixel_format == rhi::format::r8g8b8a8_unorm && l.mips[0][0] == 240 && l.mips[0][2] == 10,
            "A8R8G8B8 swizzled cleanly to RGBA8 without sRGB footer");
        auto h = backend.create_texture(l.description, l.subresource_views());
        check(h != RHI_INVALID_HANDLE, "A8R8G8B8 uploads to Vulkan");
        backend.destroy_texture(h);
    }

    // 4. Real Anomaly 1.5.3 assets (if available locally)
    for (char const* real_path : {
        "/home/hturuta/Stalker/Anomaly/gamedata/textures/ui/cursor_cross.dds",
        "/home/hturuta/Stalker/Anomaly/gamedata/levels/l05_bar/lmap#10_2.dds"
    })
    {
        std::filesystem::path p(real_path);
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec))
        {
            auto l = dds::load_dds_from_file(p);
            check(l.description.width > 0 && l.description.height > 0 && !l.mips.empty(), "real Anomaly DDS parsed");
            auto h = backend.create_texture(l.description, l.subresource_views());
            check(h != RHI_INVALID_HANDLE, "real Anomaly DDS uploaded to Vulkan");
            backend.destroy_texture(h);
            std::printf("[INFO] Loaded & uploaded real Anomaly DDS: %s (%ux%u, mips=%u)\n",
                real_path, l.description.width, l.description.height, l.description.mip_levels);
        }
    }

    backend.shutdown();
    vulkan::surface_adapter::clear_surface_properties(surface);

    std::printf("[PASS] h2_dds_anomaly_loader_contract\n");
    return 0;
}
