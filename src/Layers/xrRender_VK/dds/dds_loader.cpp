#include "dds/dds_loader.h"
#include "vulkan/texture_format.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

namespace xray::render::dds
{

namespace
{

constexpr u32 k_dds_magic = 0x20534444u; // "DDS "
constexpr u32 k_dds_header_size = 124u;
constexpr u32 k_dds_pixel_format_size = 32u;

// dwFlags
constexpr u32 k_ddsd_caps = 0x1u;
constexpr u32 k_ddsd_height = 0x2u;
constexpr u32 k_ddsd_width = 0x4u;
constexpr u32 k_ddsd_pitch = 0x8u;
constexpr u32 k_ddsd_pixelformat = 0x1000u;
constexpr u32 k_ddsd_mipmapcount = 0x20000u;
constexpr u32 k_ddsd_depth = 0x800000u;

// dwCaps / dwCaps2
constexpr u32 k_ddscaps_complex = 0x8u;
constexpr u32 k_ddscaps2_cubemap = 0x200u;
constexpr u32 k_ddscaps2_cubemap_allfaces = 0xFC00u;

// ddpfFlags
constexpr u32 k_ddpf_alphapixels = 0x1u;
constexpr u32 k_ddpf_alpha = 0x2u;
constexpr u32 k_ddpf_fourcc = 0x4u;
constexpr u32 k_ddpf_rgb = 0x40u;
constexpr u32 k_ddpf_luminance = 0x20000u;

constexpr u32 make_fourcc(char a, char b, char c, char d) noexcept
{
    return u32(u8(a)) | (u32(u8(b)) << 8) | (u32(u8(c)) << 16) | (u32(u8(d)) << 24);
}

constexpr u32 k_fourcc_dxt1 = make_fourcc('D', 'X', 'T', '1');
constexpr u32 k_fourcc_dxt3 = make_fourcc('D', 'X', 'T', '3');
constexpr u32 k_fourcc_dxt5 = make_fourcc('D', 'X', 'T', '5');
constexpr u32 k_fourcc_ati1 = make_fourcc('A', 'T', 'I', '1');
constexpr u32 k_fourcc_bc4u = make_fourcc('B', 'C', '4', 'U');
constexpr u32 k_fourcc_bc4s = make_fourcc('B', 'C', '4', 'S');
constexpr u32 k_fourcc_ati2 = make_fourcc('A', 'T', 'I', '2');
constexpr u32 k_fourcc_bc5u = make_fourcc('B', 'C', '5', 'U');
constexpr u32 k_fourcc_bc5s = make_fourcc('B', 'C', '5', 'S');
constexpr u32 k_fourcc_dx10 = make_fourcc('D', 'X', '1', '0');

struct dds_pixel_format
{
    u32 size;
    u32 flags;
    u32 fourcc;
    u32 bits;
    u32 r;
    u32 g;
    u32 b;
    u32 a;
};
static_assert(sizeof(dds_pixel_format) == 32);

struct dds_header
{
    u32 size;
    u32 flags;
    u32 height;
    u32 width;
    u32 pitch;
    u32 depth;
    u32 mip_count;
    u32 reserved[11];
    dds_pixel_format pixel;
    u32 caps;
    u32 caps2;
    u32 caps3;
    u32 caps4;
    u32 reserved2;
};
static_assert(sizeof(dds_header) == 124);

struct dds_header_dxt10
{
    u32 dxgi_format;
    u32 resource_dimension; // 3 == TEXTURE2D
    u32 misc_flag;          // 0x4 == TEXTURECUBE
    u32 array_size;
    u32 misc_flags2;
};
static_assert(sizeof(dds_header_dxt10) == 20);

enum class uncompressed_kind : u8
{
    none = 0,
    rgba32,
    bgra32,
    rgbx32,
    bgrx32,
    bgr24,
    rgb24,
    r8,
    rg8,
    a8,
    l8a8
};

struct parsed_format_info
{
    rhi::format format = rhi::format::unknown;
    uncompressed_kind unpack = uncompressed_kind::none;
    size_t source_pixel_bytes = 0;
};

rhi::format apply_srgb_hint(rhi::format base, bool srgb) noexcept
{
    if (!srgb)
        return base;
    switch (base)
    {
        case rhi::format::r8g8b8a8_unorm: return rhi::format::r8g8b8a8_srgb;
        case rhi::format::b8g8r8a8_unorm: return rhi::format::b8g8r8a8_srgb;
        case rhi::format::bc1_unorm:      return rhi::format::bc1_srgb;
        case rhi::format::bc2_unorm:      return rhi::format::bc2_srgb;
        case rhi::format::bc3_unorm:      return rhi::format::bc3_srgb;
        case rhi::format::bc7_unorm:      return rhi::format::bc7_srgb;
        default:                          return base;
    }
}

parsed_format_info map_dxgi_format(u32 dxgi, bool srgb)
{
    switch (dxgi)
    {
        case 2:  return {rhi::format::r32g32b32a32_float};
        case 10: return {rhi::format::r16g16b16a16_float};
        case 11: return {rhi::format::r16g16b16a16_unorm};
        case 26: return {rhi::format::r11g11b10_float};
        case 27:
        case 28: return {apply_srgb_hint(rhi::format::r8g8b8a8_unorm, srgb)};
        case 29: return {rhi::format::r8g8b8a8_srgb};
        case 34: return {rhi::format::r16g16_float};
        case 35: return {rhi::format::r16g16_unorm};
        case 41: return {rhi::format::r32_float};
        case 48:
        case 49: return {rhi::format::r8g8_unorm};
        case 54: return {rhi::format::r16_float};
        case 60:
        case 61: return {rhi::format::r8_unorm};
        case 65: return {rhi::format::r8g8b8a8_unorm, uncompressed_kind::a8, 1};
        case 70:
        case 71: return {apply_srgb_hint(rhi::format::bc1_unorm, srgb)};
        case 72: return {rhi::format::bc1_srgb};
        case 73:
        case 74: return {apply_srgb_hint(rhi::format::bc2_unorm, srgb)};
        case 75: return {rhi::format::bc2_srgb};
        case 76:
        case 77: return {apply_srgb_hint(rhi::format::bc3_unorm, srgb)};
        case 78: return {rhi::format::bc3_srgb};
        case 79:
        case 80: return {rhi::format::bc4_unorm};
        case 81: return {rhi::format::bc4_snorm};
        case 82:
        case 83: return {rhi::format::bc5_unorm};
        case 84: return {rhi::format::bc5_snorm};
        case 87: return {apply_srgb_hint(rhi::format::b8g8r8a8_unorm, srgb)};
        case 88: return {apply_srgb_hint(rhi::format::r8g8b8a8_unorm, srgb), uncompressed_kind::bgrx32, 4};
        case 90:
        case 91: return {rhi::format::b8g8r8a8_srgb};
        case 94:
        case 95: return {rhi::format::bc6h_ufloat};
        case 96: return {rhi::format::bc6h_sfloat};
        case 97:
        case 98: return {apply_srgb_hint(rhi::format::bc7_unorm, srgb)};
        case 99: return {rhi::format::bc7_srgb};
        default:
            throw std::runtime_error("Unsupported DX10 DXGI_FORMAT (" + std::to_string(dxgi) + ")");
    }
}

parsed_format_info map_legacy_format(dds_pixel_format const& p, bool srgb)
{
    auto const rgba_fmt = apply_srgb_hint(rhi::format::r8g8b8a8_unorm, srgb);
    if ((p.flags & k_ddpf_fourcc) != 0)
    {
        switch (p.fourcc)
        {
            case k_fourcc_dxt1: return {apply_srgb_hint(rhi::format::bc1_unorm, srgb)};
            case k_fourcc_dxt3: return {apply_srgb_hint(rhi::format::bc2_unorm, srgb)};
            case k_fourcc_dxt5: return {apply_srgb_hint(rhi::format::bc3_unorm, srgb)};
            case k_fourcc_ati1:
            case k_fourcc_bc4u: return {rhi::format::bc4_unorm};
            case k_fourcc_bc4s: return {rhi::format::bc4_snorm};
            case k_fourcc_ati2:
            case k_fourcc_bc5u: return {rhi::format::bc5_unorm};
            case k_fourcc_bc5s: return {rhi::format::bc5_snorm};
            case 34:            return {rhi::format::r16g16_unorm};
            case 36:            return {rhi::format::r16g16b16a16_unorm};
            case 111:           return {rhi::format::r16_float};
            case 112:           return {rhi::format::r16g16_float};
            case 113:           return {rhi::format::r16g16b16a16_float};
            case 114:           return {rhi::format::r32_float};
            case 116:           return {rhi::format::r32g32b32a32_float};
            default:
                throw std::runtime_error("Unsupported DDS FourCC (0x" + std::to_string(p.fourcc) + ")");
        }
    }

    if ((p.flags & k_ddpf_rgb) != 0)
    {
        if (p.bits == 32 && p.g == 0x0000FF00u)
        {
            if (p.r == 0x000000FFu && p.b == 0x00FF0000u)
            {
                if ((p.flags & k_ddpf_alphapixels) && p.a == 0xFF000000u)
                    return {rgba_fmt, uncompressed_kind::rgba32, 4};
                return {rgba_fmt, uncompressed_kind::rgbx32, 4};
            }
            if (p.r == 0x00FF0000u && p.b == 0x000000FFu)
            {
                if ((p.flags & k_ddpf_alphapixels) && p.a == 0xFF000000u)
                    return {rgba_fmt, uncompressed_kind::bgra32, 4};
                return {rgba_fmt, uncompressed_kind::bgrx32, 4};
            }
        }
        if (p.bits == 24 && p.g == 0x0000FF00u)
        {
            if (p.r == 0x00FF0000u && p.b == 0x000000FFu)
                return {rgba_fmt, uncompressed_kind::bgr24, 3};
            if (p.r == 0x000000FFu && p.b == 0x00FF0000u)
                return {rgba_fmt, uncompressed_kind::rgb24, 3};
        }
    }

    if ((p.flags & k_ddpf_luminance) != 0)
    {
        if (p.bits == 8 && p.r == 0xFFu)
            return {rhi::format::r8_unorm, uncompressed_kind::r8, 1};
        if (p.bits == 16 && (p.flags & k_ddpf_alphapixels) != 0 && p.r == 0x00FFu && p.a == 0xFF00u)
            return {rgba_fmt, uncompressed_kind::l8a8, 2};
    }

    if ((p.flags & k_ddpf_alpha) != 0 && p.bits == 8)
        return {rhi::format::r8g8b8a8_unorm, uncompressed_kind::a8, 1};

    throw std::runtime_error("Unsupported legacy DDS pixel format");
}

void decode_bc_palette_8bit(u8 c0, u8 c1, bool allow_special_zero_one, u8 out[8]) noexcept
{
    out[0] = c0;
    out[1] = c1;
    if (c0 > c1 || !allow_special_zero_one)
    {
        for (int i = 1; i <= 6; ++i)
            out[i + 1] = static_cast<u8>(((7 - i) * unsigned(c0) + i * unsigned(c1)) / 7u);
    }
    else
    {
        for (int i = 1; i <= 4; ++i)
            out[i + 1] = static_cast<u8>(((5 - i) * unsigned(c0) + i * unsigned(c1)) / 5u);
        out[6] = 0;
        out[7] = 255;
    }
}

void decode_bc4_block(u8 const* block, u8 out_16[16]) noexcept
{
    u8 palette[8] = {};
    decode_bc_palette_8bit(block[0], block[1], true, palette);
    u64 indices = 0;
    for (unsigned i = 0; i < 6; ++i)
        indices |= u64(block[2 + i]) << (i * 8u);
    for (unsigned idx = 0; idx < 16; ++idx)
        out_16[idx] = palette[(indices >> (idx * 3u)) & 7u];
}

void decode_bc123_to_rgba8(
    rhi::format fmt,
    u32 width,
    u32 height,
    std::vector<u8> const& encoded,
    std::vector<u8>& out_pixels)
{
    unsigned kind = (fmt == rhi::format::bc1_unorm || fmt == rhi::format::bc1_srgb) ? 1
                  : (fmt == rhi::format::bc2_unorm || fmt == rhi::format::bc2_srgb) ? 2
                  : (fmt == rhi::format::bc3_unorm || fmt == rhi::format::bc3_srgb) ? 3
                                                                                     : 0;
    if (!kind)
        throw std::runtime_error("Expected BC1/BC2/BC3 format for RGBA8 decode");

    size_t const block_size = (kind == 1) ? 8u : 16u;
    size_t const expected_size = size_t((width + 3u) / 4u) * size_t((height + 3u) / 4u) * block_size;
    if (encoded.size() != expected_size)
        throw std::runtime_error("BC1/2/3 mip byte count mismatch");

    out_pixels.assign(size_t(width) * height * 4u, 0);
    size_t offset = 0;
    for (u32 y = 0; y < height; y += 4u)
    {
        for (u32 x = 0; x < width; x += 4u)
        {
            u8 const* block = encoded.data() + offset;
            u8 const* color = block + (kind == 1 ? 0 : 8);
            u16 const a = u16(color[0]) | (u16(color[1]) << 8);
            u16 const b = u16(color[2]) | (u16(color[3]) << 8);

            unsigned palette[4][4] = {};
            auto unpack = [](u16 c, unsigned* rgb)
            {
                unsigned const r = (c >> 11) & 31u;
                unsigned const g = (c >> 5) & 63u;
                unsigned const bl = c & 31u;
                rgb[0] = (r << 3) | (r >> 2);
                rgb[1] = (g << 2) | (g >> 4);
                rgb[2] = (bl << 3) | (bl >> 2);
                rgb[3] = 255u;
            };
            unpack(a, palette[0]);
            unpack(b, palette[1]);
            for (unsigned ch = 0; ch < 3u; ++ch)
            {
                palette[2][ch] = (kind != 1 || a > b)
                    ? (2u * palette[0][ch] + palette[1][ch]) / 3u
                    : (palette[0][ch] + palette[1][ch]) / 2u;
                palette[3][ch] = (kind != 1 || a > b)
                    ? (palette[0][ch] + 2u * palette[1][ch]) / 3u
                    : 0u;
            }
            palette[2][3] = 255u;
            palette[3][3] = (kind != 1 || a > b) ? 255u : 0u;

            u32 indices = 0;
            std::memcpy(&indices, color + 4, 4);
            u8 alphas_bc3[16] = {};
            if (kind == 3)
                decode_bc4_block(block, alphas_bc3);

            for (u32 row = 0; row < 4u; ++row)
            {
                for (u32 col = 0; col < 4u; ++col)
                {
                    if (x + col >= width || y + row >= height)
                        continue;
                    unsigned const index = row * 4u + col;
                    unsigned const entry = (indices >> (index * 2u)) & 3u;
                    u8* dst = out_pixels.data() + (size_t(y + row) * width + (x + col)) * 4u;
                    dst[0] = static_cast<u8>(palette[entry][0]);
                    dst[1] = static_cast<u8>(palette[entry][1]);
                    dst[2] = static_cast<u8>(palette[entry][2]);
                    dst[3] = static_cast<u8>(palette[entry][3]);
                    if (kind == 2)
                        dst[3] = static_cast<u8>(((block[index / 2u] >> ((index % 2u) * 4u)) & 15u) * 17u);
                    else if (kind == 3)
                        dst[3] = alphas_bc3[index];
                }
            }
            offset += block_size;
        }
    }
}

void decode_bc4_to_r8(u32 width, u32 height, std::vector<u8> const& encoded, std::vector<u8>& out_pixels)
{
    size_t const expected_size = size_t((width + 3u) / 4u) * size_t((height + 3u) / 4u) * 8u;
    if (encoded.size() != expected_size)
        throw std::runtime_error("BC4 mip byte count mismatch");

    out_pixels.assign(size_t(width) * height, 0);
    size_t offset = 0;
    for (u32 y = 0; y < height; y += 4u)
    {
        for (u32 x = 0; x < width; x += 4u)
        {
            u8 vals[16] = {};
            decode_bc4_block(encoded.data() + offset, vals);
            for (u32 row = 0; row < 4u; ++row)
            {
                for (u32 col = 0; col < 4u; ++col)
                {
                    if (x + col < width && y + row < height)
                        out_pixels[size_t(y + row) * width + (x + col)] = vals[row * 4u + col];
                }
            }
            offset += 8u;
        }
    }
}

void decode_bc5_to_rg8(u32 width, u32 height, std::vector<u8> const& encoded, std::vector<u8>& out_pixels)
{
    size_t const expected_size = size_t((width + 3u) / 4u) * size_t((height + 3u) / 4u) * 16u;
    if (encoded.size() != expected_size)
        throw std::runtime_error("BC5 mip byte count mismatch");

    out_pixels.assign(size_t(width) * height * 2u, 0);
    size_t offset = 0;
    for (u32 y = 0; y < height; y += 4u)
    {
        for (u32 x = 0; x < width; x += 4u)
        {
            u8 ch_r[16] = {};
            u8 ch_g[16] = {};
            decode_bc4_block(encoded.data() + offset, ch_r);
            decode_bc4_block(encoded.data() + offset + 8u, ch_g);
            for (u32 row = 0; row < 4u; ++row)
            {
                for (u32 col = 0; col < 4u; ++col)
                {
                    if (x + col < width && y + row < height)
                    {
                        u8* dst = out_pixels.data() + (size_t(y + row) * width + (x + col)) * 2u;
                        dst[0] = ch_r[row * 4u + col];
                        dst[1] = ch_g[row * 4u + col];
                    }
                }
            }
            offset += 16u;
        }
    }
}

bool needs_sub4x4_bc_promotion(rhi::format fmt, u32 width, u32 height) noexcept
{
    if (!vulkan::is_block_compressed(fmt))
        return false;
    return width < 4u || height < 4u || (width % 4u) != 0u || (height % 4u) != 0u;
}

void promote_bc_texture(loaded_dds_texture& tex, bool force_rgba8)
{
    auto const src_fmt = tex.description.pixel_format;
    bool const srgb = (src_fmt == rhi::format::bc1_srgb || src_fmt == rhi::format::bc2_srgb
        || src_fmt == rhi::format::bc3_srgb || src_fmt == rhi::format::bc7_srgb);

    if (src_fmt == rhi::format::bc1_unorm || src_fmt == rhi::format::bc1_srgb
        || src_fmt == rhi::format::bc2_unorm || src_fmt == rhi::format::bc2_srgb
        || src_fmt == rhi::format::bc3_unorm || src_fmt == rhi::format::bc3_srgb)
    {
        std::vector<std::vector<u8>> decoded(tex.mips.size());
        for (u32 layer = 0; layer < tex.description.array_layers; ++layer)
        {
            for (u32 mip = 0; mip < tex.description.mip_levels; ++mip)
            {
                u32 w = std::max(1u, tex.description.width >> mip);
                u32 h = std::max(1u, tex.description.height >> mip);
                size_t idx = size_t(layer) * tex.description.mip_levels + mip;
                decode_bc123_to_rgba8(src_fmt, w, h, tex.mips[idx], decoded[idx]);
            }
        }
        tex.mips = std::move(decoded);
        tex.description.pixel_format = srgb ? rhi::format::r8g8b8a8_srgb : rhi::format::r8g8b8a8_unorm;
        tex.promoted_from_sub4x4_bc = true;
        return;
    }

    if (src_fmt == rhi::format::bc4_unorm && !force_rgba8)
    {
        std::vector<std::vector<u8>> decoded(tex.mips.size());
        for (u32 layer = 0; layer < tex.description.array_layers; ++layer)
        {
            for (u32 mip = 0; mip < tex.description.mip_levels; ++mip)
            {
                u32 w = std::max(1u, tex.description.width >> mip);
                u32 h = std::max(1u, tex.description.height >> mip);
                size_t idx = size_t(layer) * tex.description.mip_levels + mip;
                decode_bc4_to_r8(w, h, tex.mips[idx], decoded[idx]);
            }
        }
        tex.mips = std::move(decoded);
        tex.description.pixel_format = rhi::format::r8_unorm;
        tex.promoted_from_sub4x4_bc = true;
        return;
    }

    if (src_fmt == rhi::format::bc5_unorm && !force_rgba8)
    {
        std::vector<std::vector<u8>> decoded(tex.mips.size());
        for (u32 layer = 0; layer < tex.description.array_layers; ++layer)
        {
            for (u32 mip = 0; mip < tex.description.mip_levels; ++mip)
            {
                u32 w = std::max(1u, tex.description.width >> mip);
                u32 h = std::max(1u, tex.description.height >> mip);
                size_t idx = size_t(layer) * tex.description.mip_levels + mip;
                decode_bc5_to_rg8(w, h, tex.mips[idx], decoded[idx]);
            }
        }
        tex.mips = std::move(decoded);
        tex.description.pixel_format = rhi::format::r8g8_unorm;
        tex.promoted_from_sub4x4_bc = true;
        return;
    }

    // Sub-4x4 BC6H / BC7 (or snorm BC4/BC5): pad extent up to whole 4x4 block multiples at mip 0 cleanly.
    if (tex.description.width < 4u || tex.description.height < 4u || (tex.description.width % 4u) != 0u || (tex.description.height % 4u) != 0u)
    {
        u32 const padded_w = std::max(4u, (tex.description.width + 3u) & ~3u);
        u32 const padded_h = std::max(4u, (tex.description.height + 3u) & ~3u);
        auto const block = vulkan::sampled_texture_block(src_fmt);
        std::vector<std::vector<u8>> padded_mips;
        padded_mips.reserve(tex.description.array_layers);
        for (u32 layer = 0; layer < tex.description.array_layers; ++layer)
        {
            size_t const src_idx = size_t(layer) * tex.description.mip_levels;
            size_t const src_cols = (size_t(tex.description.width) + 3u) / 4u;
            size_t const src_rows = (size_t(tex.description.height) + 3u) / 4u;
            size_t const dst_cols = size_t(padded_w) / 4u;
            size_t const dst_rows = size_t(padded_h) / 4u;
            std::vector<u8> padded(dst_cols * dst_rows * block.bytes, 0);
            for (size_t by = 0; by < dst_rows; ++by)
            {
                size_t const sy = std::min(by, src_rows - 1);
                for (size_t bx = 0; bx < dst_cols; ++bx)
                {
                    size_t const sx = std::min(bx, src_cols - 1);
                    std::memcpy(
                        padded.data() + (by * dst_cols + bx) * block.bytes,
                        tex.mips[src_idx].data() + (sy * src_cols + sx) * block.bytes,
                        block.bytes);
                }
            }
            padded_mips.push_back(std::move(padded));
        }
        tex.mips = std::move(padded_mips);
        tex.description.width = padded_w;
        tex.description.height = padded_h;
        tex.description.mip_levels = 1;
        tex.promoted_from_sub4x4_bc = true;
    }
}

std::vector<u8> convert_uncompressed_mip(
    u8 const* src,
    size_t src_bytes,
    u32 width,
    u32 height,
    uncompressed_kind kind)
{
    size_t const pixel_count = size_t(width) * height;
    if (kind == uncompressed_kind::rgba32 || kind == uncompressed_kind::r8 || kind == uncompressed_kind::rg8)
        return std::vector<u8>(src, src + src_bytes);

    if (kind == uncompressed_kind::bgra32)
    {
        std::vector<u8> dst(src, src + src_bytes);
        for (size_t i = 0; i < dst.size(); i += 4u)
            std::swap(dst[i], dst[i + 2]);
        return dst;
    }
    if (kind == uncompressed_kind::rgbx32)
    {
        std::vector<u8> dst(src, src + src_bytes);
        for (size_t i = 0; i < dst.size(); i += 4u)
            dst[i + 3] = 255u;
        return dst;
    }
    if (kind == uncompressed_kind::bgrx32)
    {
        std::vector<u8> dst(src, src + src_bytes);
        for (size_t i = 0; i < dst.size(); i += 4u)
        {
            std::swap(dst[i], dst[i + 2]);
            dst[i + 3] = 255u;
        }
        return dst;
    }
    if (kind == uncompressed_kind::bgr24)
    {
        std::vector<u8> dst(pixel_count * 4u);
        for (size_t i = 0; i < pixel_count; ++i)
        {
            dst[i * 4 + 0] = src[i * 3 + 2];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 0];
            dst[i * 4 + 3] = 255u;
        }
        return dst;
    }
    if (kind == uncompressed_kind::rgb24)
    {
        std::vector<u8> dst(pixel_count * 4u);
        for (size_t i = 0; i < pixel_count; ++i)
        {
            dst[i * 4 + 0] = src[i * 3 + 0];
            dst[i * 4 + 1] = src[i * 3 + 1];
            dst[i * 4 + 2] = src[i * 3 + 2];
            dst[i * 4 + 3] = 255u;
        }
        return dst;
    }
    if (kind == uncompressed_kind::a8)
    {
        std::vector<u8> dst(pixel_count * 4u, 0u);
        for (size_t i = 0; i < pixel_count; ++i)
            dst[i * 4 + 3] = src[i];
        return dst;
    }
    if (kind == uncompressed_kind::l8a8)
    {
        std::vector<u8> dst(pixel_count * 4u);
        for (size_t i = 0; i < pixel_count; ++i)
        {
            u8 const luminance = src[i * 2];
            dst[i * 4 + 0] = luminance;
            dst[i * 4 + 1] = luminance;
            dst[i * 4 + 2] = luminance;
            dst[i * 4 + 3] = src[i * 2 + 1];
        }
        return dst;
    }
    throw std::runtime_error("Unsupported uncompressed DDS pixel conversion");
}

} // namespace

bool loaded_dds_texture::has_cutout_alpha() const noexcept
{
    if (cached_cutout_alpha >= 0)
        return cached_cutout_alpha != 0;
    auto finish = [this](bool v) noexcept -> bool
    {
        cached_cutout_alpha = v ? 1 : 0;
        return v;
    };
    if (mips.empty())
        return finish(false);
    auto const& bytes = mips.front();
    using enum rhi::format;
    auto const format = description.pixel_format;
    if (format == r8g8b8a8_unorm || format == r8g8b8a8_srgb || format == b8g8r8a8_unorm || format == b8g8r8a8_srgb)
    {
        for (size_t i = 3; i < bytes.size(); i += 4)
            if (bytes[i] < 115u)
                return finish(true);
        return finish(false);
    }

    bool const bc1 = format == bc1_unorm || format == bc1_srgb;
    bool const bc2 = format == bc2_unorm || format == bc2_srgb;
    bool const bc3 = format == bc3_unorm || format == bc3_srgb;
    if (!bc1 && !bc2 && !bc3)
        return finish(format == bc7_unorm || format == bc7_srgb);

    u32 const columns = (description.width + 3u) / 4u;
    u32 const rows = (description.height + 3u) / 4u;
    for (u32 by = 0; by < rows; ++by)
    {
        for (u32 bx = 0; bx < columns; ++bx)
        {
            auto const* block = bytes.data() + (size_t(by) * columns + bx) * (bc1 ? 8u : 16u);
            u64 indices = 0;
            u8 palette[8] = {};
            if (bc1)
            {
                u32 const first = u32(block[0]) | (u32(block[1]) << 8);
                u32 const second = u32(block[2]) | (u32(block[3]) << 8);
                if (first > second)
                    continue;
                std::memcpy(&indices, block + 4, 4);
            }
            else if (bc2)
                std::memcpy(&indices, block, 8);
            else
            {
                if (block[0] > block[1] && block[1] >= 115u)
                    continue;
                decode_bc_palette_8bit(block[0], block[1], true, palette);
                std::memcpy(&indices, block + 2, 6);
            }
            for (u32 y = 0; y < std::min(4u, description.height - by * 4u); ++y)
            {
                for (u32 x = 0; x < std::min(4u, description.width - bx * 4u); ++x)
                {
                    u32 const pixel = y * 4u + x;
                    if ((bc1 && ((indices >> (2u * pixel)) & 3u) == 3u)
                        || (bc2 && ((indices >> (4u * pixel)) & 15u) < 7u)
                        || (bc3 && palette[(indices >> (3u * pixel)) & 7u] < 115u))
                        return finish(true);
                }
            }
        }
    }
    return finish(false);
}

std::vector<rhi::texture_subresource_data> loaded_dds_texture::subresource_views() const
{
    std::vector<rhi::texture_subresource_data> views;
    views.reserve(mips.size());
    for (u32 layer = 0; layer < description.array_layers; ++layer)
    {
        for (u32 mip = 0; mip < description.mip_levels; ++mip)
        {
            size_t const idx = size_t(layer) * description.mip_levels + mip;
            u32 const w = std::max(1u, description.width >> mip);
            u32 const h = std::max(1u, description.height >> mip);
            auto const layout = vulkan::sampled_mip_layout(description.pixel_format, w, h);
            views.push_back({mip, layer, mips[idx].data(), mips[idx].size(), layout.row_bytes});
        }
    }
    return views;
}

loaded_dds_texture load_dds_from_memory(
    void const* data,
    size_t size,
    dds_load_options const& options)
{
    if (!data || size < 128u || size > 256ull * 1024u * 1024u)
        throw std::runtime_error("DDS is missing, truncated or exceeds 256 MiB");

    auto const* bytes = static_cast<u8 const*>(data);
    u32 magic = 0;
    dds_header header = {};
    std::memcpy(&magic, bytes, sizeof(magic));
    std::memcpy(&header, bytes + 4, sizeof(header));

    auto const& p = header.pixel;
    if (magic != k_dds_magic || header.size != k_dds_header_size || p.size != k_dds_pixel_format_size
        || (header.flags & (k_ddsd_caps | k_ddsd_height | k_ddsd_width | k_ddsd_pixelformat)) != (k_ddsd_caps | k_ddsd_height | k_ddsd_width | k_ddsd_pixelformat))
        throw std::runtime_error("Invalid DDS header flags or magic");

    bool const has_dx10 = ((p.flags & k_ddpf_fourcc) != 0) && (p.fourcc == k_fourcc_dx10);
    size_t offset = 128u;
    dds_header_dxt10 dx10 = {};
    if (has_dx10)
    {
        if (size < offset + sizeof(dds_header_dxt10))
            throw std::runtime_error("Truncated DDS DX10 extended header");
        std::memcpy(&dx10, bytes + offset, sizeof(dx10));
        offset += sizeof(dds_header_dxt10);
        if (dx10.resource_dimension != 3u)
            throw std::runtime_error("Only 2D/Cube DDS DX10 resources are supported");
    }
    else if ((header.flags & k_ddsd_depth) != 0 && header.depth > 1u)
    {
        throw std::runtime_error("3D volume DDS textures are not supported");
    }

    if (!header.width || !header.height || header.width > 16384u || header.height > 16384u)
        throw std::runtime_error("Unsupported DDS dimensions");

    bool cube = false;
    u32 array_layers = 1u;
    if (has_dx10)
    {
        cube = (dx10.misc_flag & 0x4u) != 0;
        u32 const arr = std::max(1u, dx10.array_size);
        array_layers = cube ? arr * 6u : arr;
        if (cube && (header.width != header.height || arr != 1u))
            throw std::runtime_error("DDS DX10 cubemap requires square 6-face single cube");
    }
    else
    {
        cube = (header.caps2 & k_ddscaps2_cubemap) != 0;
        if (cube)
        {
            if ((header.caps2 & k_ddscaps2_cubemap_allfaces) != k_ddscaps2_cubemap_allfaces
                || (header.caps & k_ddscaps_complex) == 0 || header.width != header.height)
                throw std::runtime_error("DDS cubemap requires six square faces and COMPLEX caps");
            array_layers = 6u;
        }
    }
    if (array_layers == 0 || array_layers > 256u)
        throw std::runtime_error("Unsupported DDS array layer count");

    u32 levels = (header.flags & k_ddsd_mipmapcount) ? std::max(1u, header.mip_count) : 1u;
    u32 max_levels = 1u;
    for (u32 side = std::max(header.width, header.height); side > 1u; side >>= 1u)
        ++max_levels;
    if (levels > max_levels)
        levels = max_levels;

    parsed_format_info const fmt_info = has_dx10
        ? map_dxgi_format(dx10.dxgi_format, options.srgb)
        : map_legacy_format(p, options.srgb);

    loaded_dds_texture result;
    result.has_dx10_header = has_dx10;
    result.original_format = fmt_info.format;
    result.description.width = header.width;
    result.description.height = header.height;
    result.description.mip_levels = levels;
    result.description.pixel_format = fmt_info.format;
    result.description.array_layers = array_layers;
    result.description.usage = rhi::texture_usage::sampled;
    result.description.samples = 1u;
    result.description.type = cube ? rhi::texture_type::type_cube
                                   : (array_layers > 1u ? rhi::texture_type::type_2d_array : rhi::texture_type::type_2d);

    result.mips.reserve(size_t(array_layers) * levels);
    for (u32 layer = 0; layer < array_layers; ++layer)
    {
        for (u32 mip = 0; mip < levels; ++mip)
        {
            u32 const w = std::max(1u, header.width >> mip);
            u32 const h = std::max(1u, header.height >> mip);
            if (fmt_info.unpack == uncompressed_kind::none)
            {
                size_t const mip_bytes = vulkan::sampled_mip_layout(fmt_info.format, w, h).size;
                if (mip_bytes > size - offset)
                    throw std::runtime_error("Truncated DDS mip payload");
                result.mips.emplace_back(bytes + offset, bytes + offset + mip_bytes);
                offset += mip_bytes;
            }
            else
            {
                size_t const row_bytes = size_t(w) * fmt_info.source_pixel_bytes;
                size_t const mip_bytes = row_bytes * h;
                if (mip_bytes > size - offset)
                    throw std::runtime_error("Truncated uncompressed DDS mip payload");
                result.mips.push_back(convert_uncompressed_mip(bytes + offset, mip_bytes, w, h, fmt_info.unpack));
                offset += mip_bytes;
            }
        }
    }

    // Apply optional top-mip skipping (texture_lod) without shrinking textures below 16px on their longest side.
    if (options.skip_mips > 0 && levels > 1u)
    {
        u32 skip = 0u;
        u32 const max_skip = std::min(options.skip_mips, levels - 1u);
        while (skip < max_skip)
        {
            u32 const next_w = std::max(1u, result.description.width >> (skip + 1u));
            u32 const next_h = std::max(1u, result.description.height >> (skip + 1u));
            if (std::max(next_w, next_h) < 16u)
                break;
            ++skip;
        }
        if (skip > 0u)
        {
            u32 const new_levels = levels - skip;
            std::vector<std::vector<u8>> trimmed;
            trimmed.reserve(size_t(array_layers) * new_levels);
            for (u32 layer = 0; layer < array_layers; ++layer)
            {
                for (u32 mip = skip; mip < levels; ++mip)
                    trimmed.push_back(std::move(result.mips[size_t(layer) * levels + mip]));
            }
            result.mips = std::move(trimmed);
            result.description.width = std::max(1u, result.description.width >> skip);
            result.description.height = std::max(1u, result.description.height >> skip);
            result.description.mip_levels = new_levels;
        }
    }

    // NOTE: Anomaly .dds textures do NOT have X-Ray 2.0's 1-byte sRGB footer, and some exporters append trailing padding; do not fail on extra bytes after mip payload.
    if (options.promote_sub4x4_bc && needs_sub4x4_bc_promotion(result.description.pixel_format, result.description.width, result.description.height))
        promote_bc_texture(result, options.force_rgba8_on_cpu_decode);
    else if (options.force_rgba8_on_cpu_decode && vulkan::is_block_compressed(result.description.pixel_format))
        promote_bc_texture(result, true);

    return result;
}

loaded_dds_texture load_dds_from_file(
    std::filesystem::path const& path,
    dds_load_options const& options)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Failed to open DDS file: " + path.string());
    auto const end_pos = file.tellg();
    if (end_pos <= 0)
        throw std::runtime_error("DDS file is empty: " + path.string());
    std::vector<u8> raw(static_cast<size_t>(end_pos));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size())))
        throw std::runtime_error("Failed to read DDS file: " + path.string());
    return load_dds_from_memory(raw.data(), raw.size(), options);
}

} // namespace xray::render::dds
