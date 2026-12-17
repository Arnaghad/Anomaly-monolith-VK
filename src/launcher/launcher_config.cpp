#include "launcher_config.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string_view>
#include <unordered_map>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))
#include <intrin.h>
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__amd64__))
#include <cpuid.h>
#endif

namespace xray::launcher
{
namespace
{

constexpr std::array<int, 5> kShadowMapSizes = {1536, 2048, 2560, 3072, 4096};

std::string trim_copy(std::string_view sv)
{
    std::size_t first = 0;
    while (first < sv.size() && (sv[first] == ' ' || sv[first] == '\t' || sv[first] == '\r' || sv[first] == '\n'))
        ++first;
    std::size_t last = sv.size();
    while (last > first && (sv[last - 1] == ' ' || sv[last - 1] == '\t' || sv[last - 1] == '\r' || sv[last - 1] == '\n'))
        --last;
    return std::string(sv.substr(first, last - first));
}

std::string to_lower_ascii(std::string_view sv)
{
    std::string out(sv);
    for (char& ch : out)
    {
        unsigned char uch = static_cast<unsigned char>(ch);
        if (uch >= 'A' && uch <= 'Z')
            ch = static_cast<char>(uch - 'A' + 'a');
    }
    return out;
}

std::string to_upper_ascii(std::string_view sv)
{
    std::string out(sv);
    for (char& ch : out)
    {
        unsigned char uch = static_cast<unsigned char>(ch);
        if (uch >= 'a' && uch <= 'z')
            ch = static_cast<char>(uch - 'a' + 'A');
    }
    return out;
}

bool try_parse_int(const std::string& s, int& value)
{
    if (s.empty())
        return false;
    char* end = nullptr;
    long parsed = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != '\0')
        return false;
    value = static_cast<int>(parsed);
    return true;
}

bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

bool is_gfx_reset_key(std::string_view key)
{
    return starts_with(key, "r1_") || starts_with(key, "r2_") || starts_with(key, "r3_") ||
           starts_with(key, "r4_") || starts_with(key, "r5_") || starts_with(key, "r__") ||
           starts_with(key, "rs_");
}

std::string extract_ltx_key(std::string_view line)
{
    std::string trimmed = trim_copy(line);
    if (trimmed.empty() || trimmed[0] == ';')
        return {};
    std::size_t sep = trimmed.find_first_of(" \t");
    if (sep == std::string::npos)
        return to_lower_ascii(trimmed);
    return to_lower_ascii(trimmed.substr(0, sep));
}

bool write_text_file(const std::filesystem::path& file_path, const std::string& content)
{
    std::error_code ec;
    if (file_path.has_parent_path())
        std::filesystem::create_directories(file_path.parent_path(), ec);
    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

// Self-contained RFC 1321 MD5 implementation (zero external dependencies)
class Md5Hasher
{
public:
    void update(const std::uint8_t* data, std::size_t len)
    {
        for (std::size_t i = 0; i < len; ++i)
        {
            m_buffer[m_buffer_len++] = data[i];
            if (m_buffer_len == 64)
            {
                transform(m_buffer.data());
                m_total_bytes += 64;
                m_buffer_len = 0;
            }
        }
    }

    std::string finalize_hex()
    {
        const std::uint64_t total_bits = (m_total_bytes + m_buffer_len) * 8ULL;

        std::uint8_t pad = 0x80;
        update(&pad, 1);
        std::uint8_t zero = 0x00;
        while (m_buffer_len != 56)
            update(&zero, 1);

        std::uint8_t len_le[8] = {};
        for (int i = 0; i < 8; ++i)
            len_le[i] = static_cast<std::uint8_t>((total_bits >> (8 * i)) & 0xFFu);
        update(len_le, 8);

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(32);
        for (int i = 0; i < 4; ++i)
        {
            for (int b = 0; b < 4; ++b)
            {
                std::uint8_t byte = static_cast<std::uint8_t>((m_state[i] >> (8 * b)) & 0xFFu);
                out.push_back(kHex[(byte >> 4) & 0x0F]);
                out.push_back(kHex[byte & 0x0F]);
            }
        }
        return out;
    }

private:
    static std::uint32_t rotl(std::uint32_t x, std::uint32_t n)
    {
        return (x << n) | (x >> (32 - n));
    }

    void transform(const std::uint8_t block[64])
    {
        static constexpr std::array<std::uint32_t, 64> kS = {
            7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
            5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
            6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
        };
        static constexpr std::array<std::uint32_t, 64> kK = {
            0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
            0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
            0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
            0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
            0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
            0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
            0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
            0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
        };

        std::array<std::uint32_t, 16> m{};
        for (int i = 0; i < 16; ++i)
        {
            const int o = i * 4;
            m[i] = static_cast<std::uint32_t>(block[o]) |
                   (static_cast<std::uint32_t>(block[o + 1]) << 8) |
                   (static_cast<std::uint32_t>(block[o + 2]) << 16) |
                   (static_cast<std::uint32_t>(block[o + 3]) << 24);
        }

        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];

        for (std::uint32_t i = 0; i < 64; ++i)
        {
            std::uint32_t f = 0;
            std::uint32_t g = 0;
            if (i < 16)
            {
                f = (b & c) | ((~b) & d);
                g = i;
            }
            else if (i < 32)
            {
                f = (d & b) | ((~d) & c);
                g = (5 * i + 1) % 16;
            }
            else if (i < 48)
            {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            }
            else
            {
                f = c ^ (b | (~d));
                g = (7 * i) % 16;
            }

            const std::uint32_t temp = d;
            d = c;
            c = b;
            b = b + rotl(a + f + kK[i] + m[g], kS[i]);
            a = temp;
        }

        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
    }

    std::array<std::uint32_t, 4> m_state = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    std::array<std::uint8_t, 64> m_buffer{};
    std::size_t m_buffer_len = 0;
    std::uint64_t m_total_bytes = 0;
};

bool is_hex_32(std::string_view sv)
{
    if (sv.size() != 32)
        return false;
    for (char ch : sv)
    {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
            return false;
    }
    return true;
}

bool is_monolith_modified_path(std::string_view rel_posix)
{
    std::string lower = to_lower_ascii(rel_posix);
    return starts_with(lower, "bin/") || starts_with(lower, "gamedata/") ||
           lower == "anomalylauncher.exe" || lower == "anomalylauncher.cfg" || lower == "commandline.txt";
}

} // namespace

int shadow_map_size_from_index(int index)
{
    const int clamped = std::clamp(index, 0, static_cast<int>(kShadowMapSizes.size() - 1));
    return kShadowMapSizes[static_cast<std::size_t>(clamped)];
}

std::string extract_ltx_value(std::string_view line)
{
    std::string trimmed = trim_copy(line);
    if (trimmed.empty() || trimmed[0] == ';')
        return {};
    std::size_t sep = trimmed.find_first_of(" \t");
    if (sep == std::string::npos)
        return {};
    return to_lower_ascii(trim_copy(trimmed.substr(sep + 1)));
}

bool cpu_supports_x86_64_v3()
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_AMD64))
    int info[4] = {};
    __cpuid(info, 0);
    if (info[0] < 7)
        return false;
    int ext[4] = {};
    __cpuid(ext, static_cast<int>(0x80000000u));
    if (static_cast<unsigned>(ext[0]) < 0x80000001u)
        return false;

    int l1[4] = {};
    __cpuid(l1, 1);
    const std::uint32_t ecx1 = static_cast<std::uint32_t>(l1[2]);
    // SSE3(0), SSSE3(9), FMA(12), CX16(13), SSE4.1(19), SSE4.2(20), MOVBE(22), POPCNT(23), OSXSAVE(27), AVX(28), F16C(29)
    constexpr std::uint32_t kReqEcx1 =
        (1u << 0) | (1u << 9) | (1u << 12) | (1u << 13) | (1u << 19) | (1u << 20) |
        (1u << 22) | (1u << 23) | (1u << 27) | (1u << 28) | (1u << 29);
    if ((ecx1 & kReqEcx1) != kReqEcx1)
        return false;
    if ((_xgetbv(0) & 0x6ull) != 0x6ull)
        return false;

    int l7[4] = {};
    __cpuidex(l7, 7, 0);
    const std::uint32_t ebx7 = static_cast<std::uint32_t>(l7[1]);
    // BMI1(3), AVX2(5), BMI2(8)
    constexpr std::uint32_t kReqEbx7 = (1u << 3) | (1u << 5) | (1u << 8);
    if ((ebx7 & kReqEbx7) != kReqEbx7)
        return false;

    int le1[4] = {};
    __cpuid(le1, static_cast<int>(0x80000001u));
    const std::uint32_t ecx_ext = static_cast<std::uint32_t>(le1[2]);
    return (ecx_ext & (1u << 5)) != 0; // LZCNT / ABM
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__amd64__))
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx) || eax < 7)
        return false;
    unsigned int max_ext = __get_cpuid_max(0x80000000u, nullptr);
    if (max_ext < 0x80000001u)
        return false;

    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx))
        return false;
    constexpr std::uint32_t kReqEcx1 =
        (1u << 0) | (1u << 9) | (1u << 12) | (1u << 13) | (1u << 19) | (1u << 20) |
        (1u << 22) | (1u << 23) | (1u << 27) | (1u << 28) | (1u << 29);
    if ((ecx & kReqEcx1) != kReqEcx1)
        return false;

    unsigned int xcr0_lo = 0, xcr0_hi = 0;
    __asm__ __volatile__("xgetbv" : "=a"(xcr0_lo), "=d"(xcr0_hi) : "c"(0));
    if ((xcr0_lo & 0x6u) != 0x6u)
        return false;

    if (!__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx))
        return false;
    constexpr std::uint32_t kReqEbx7 = (1u << 3) | (1u << 5) | (1u << 8);
    if ((ebx & kReqEbx7) != kReqEbx7)
        return false;

    if (!__get_cpuid(0x80000001u, &eax, &ebx, &ecx, &edx))
        return false;
    return (ecx & (1u << 5)) != 0;
#else
    return false;
#endif
}

bool effective_avx_support(bool requested_avx, bool cpu_v3_capable)
{
    return requested_avx && cpu_v3_capable;
}

std::string target_engine_exe_name(RendererMode mode, bool avx_support)
{
    switch (mode)
    {
    case RendererMode::DirectX8R1:  return avx_support ? "AnomalyDX8AVX.exe" : "AnomalyDX8.exe";
    case RendererMode::DirectX9R2:  return avx_support ? "AnomalyDX9AVX.exe" : "AnomalyDX9.exe";
    case RendererMode::DirectX10R3: return avx_support ? "AnomalyDX10AVX.exe" : "AnomalyDX10.exe";
    case RendererMode::DirectX11R4: return avx_support ? "AnomalyDX11AVX.exe" : "AnomalyDX11.exe";
    case RendererMode::VulkanR5:
    default:                        return "AnomalyVK.exe";
    }
}

bool load_launcher_cfg(const std::filesystem::path& root, LauncherSettings& out)
{
    const std::filesystem::path cfg_path = root / "AnomalyLauncher.cfg";
    std::ifstream in(cfg_path, std::ios::binary);
    if (!in)
        return false;

    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line))
        lines.push_back(trim_copy(line));

    if (lines.empty())
        return false;

    LauncherSettings loaded;

    // Line 1: renderer (VK_R5 / DX11 / DX10 / DX9 / DX8)
    {
        const std::string r = to_upper_ascii(lines[0]);
        if (r == "VK_R5" || r == "R5" || r == "VULKAN")
            loaded.renderer = RendererMode::VulkanR5;
        else if (r == "DX11")
            loaded.renderer = RendererMode::DirectX11R4;
        else if (r == "DX10")
            loaded.renderer = RendererMode::DirectX10R3;
        else if (r == "DX9")
            loaded.renderer = RendererMode::DirectX9R2;
        else if (r == "DX8")
            loaded.renderer = RendererMode::DirectX8R1;
    }

    // Line 2: AVX / NOAVX
    if (lines.size() >= 2)
    {
        const std::string v = to_upper_ascii(lines[1]);
        loaded.avx_support = (v != "NOAVX");
    }

    // Line 3: screen mode (0 = Borderless, 1 = Fullscreen, 2 = Windowed)
    if (lines.size() >= 3)
    {
        int mode_val = 0;
        if (try_parse_int(lines[2], mode_val))
        {
            if (mode_val == 1)
                loaded.screen_mode = ScreenMode::Fullscreen;
            else if (mode_val == 2)
                loaded.screen_mode = ScreenMode::Windowed;
            else
                loaded.screen_mode = ScreenMode::Borderless;
        }
    }

    // Line 4 & 5: width, height
    if (lines.size() >= 5)
    {
        int w = 0;
        int h = 0;
        if (try_parse_int(lines[3], w) && try_parse_int(lines[4], h) && w >= 640 && h >= 480)
        {
            loaded.width = w;
            loaded.height = h;
        }
    }

    // Line 6: DBG / NODBG
    if (lines.size() >= 6)
        loaded.debug_mode = (to_upper_ascii(lines[5]) == "DBG");

    // Line 7: shadow map index (0..4)
    if (lines.size() >= 7)
    {
        int smap_idx = 4;
        if (try_parse_int(lines[6], smap_idx))
            loaded.shadow_map_index = std::clamp(smap_idx, 0, 4);
    }

    // Line 8: SNDFIX / NOSNDFIX
    if (lines.size() >= 8)
        loaded.sound_fix = (to_upper_ascii(lines[7]) == "SNDFIX");

    // Line 9: SNDPREFETCH / NOSNDPREFETCH
    if (lines.size() >= 9)
        loaded.prefetch_sounds = (to_upper_ascii(lines[8]) == "SNDPREFETCH");

    // Optional Line 10: R5THREAD / NOR5THREAD
    if (lines.size() >= 10)
    {
        const std::string t = to_upper_ascii(lines[9]);
        if (t == "NOR5THREAD")
            loaded.r5_render_thread = false;
        else if (t == "R5THREAD")
            loaded.r5_render_thread = true;
    }

    out = loaded;
    return true;
}

bool save_launcher_cfg(const std::filesystem::path& root, const LauncherSettings& s, bool crlf)
{
    const char* renderer_tag = "VK_R5";
    switch (s.renderer)
    {
    case RendererMode::DirectX8R1:  renderer_tag = "DX8"; break;
    case RendererMode::DirectX9R2:  renderer_tag = "DX9"; break;
    case RendererMode::DirectX10R3: renderer_tag = "DX10"; break;
    case RendererMode::DirectX11R4: renderer_tag = "DX11"; break;
    case RendererMode::VulkanR5:
    default:                        renderer_tag = "VK_R5"; break;
    }

    const char* nl = crlf ? "\r\n" : "\n";
    std::ostringstream oss;
    oss << renderer_tag << nl;
    oss << (s.avx_support ? "AVX" : "NOAVX") << nl;
    oss << static_cast<int>(s.screen_mode) << nl;
    oss << std::max(640, s.width) << nl;
    oss << std::max(480, s.height) << nl;
    oss << (s.debug_mode ? "DBG" : "NODBG") << nl;
    oss << std::clamp(s.shadow_map_index, 0, 4) << nl;
    oss << (s.sound_fix ? "SNDFIX" : "NOSNDFIX") << nl;
    oss << (s.prefetch_sounds ? "SNDPREFETCH" : "NOSNDPREFETCH") << nl;
    oss << (s.r5_render_thread ? "R5THREAD" : "NOR5THREAD") << nl;
    return write_text_file(root / "AnomalyLauncher.cfg", oss.str());
}

std::string build_commandline(const LauncherSettings& s)
{
    std::string cmd;
    if (s.renderer == RendererMode::VulkanR5)
        cmd = "-r5 ";
    else if (s.renderer == RendererMode::DirectX11R4)
        cmd = "-r4 ";
    cmd += "-smap" + std::to_string(shadow_map_size_from_index(s.shadow_map_index));
    if (s.debug_mode)
        cmd += " -dbg";
    if (s.prefetch_sounds)
        cmd += " -prefetch_sounds";
    return cmd;
}

bool write_commandline_txt(const std::filesystem::path& root, const LauncherSettings& s, bool crlf)
{
    std::string content = build_commandline(s);
    content += (crlf ? "\r\n" : "\n");
    return write_text_file(root / "commandline.txt", content);
}

bool update_user_ltx(const std::filesystem::path& root, const LauncherSettings& s)
{
    const std::filesystem::path user_ltx = root / "appdata" / "user.ltx";
    std::vector<std::string> existing_lines;

    std::string existing_renderer_val;
    if (std::filesystem::exists(user_ltx))
    {
        std::ifstream in(user_ltx, std::ios::binary);
        if (!in)
            return false;
        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (extract_ltx_key(line) == "renderer")
                existing_renderer_val = extract_ltx_value(line);
            existing_lines.push_back(line);
        }
    }

    std::string renderer_val = "renderer_r5";
    switch (s.renderer)
    {
    case RendererMode::DirectX8R1:  renderer_val = "renderer_r1"; break;
    case RendererMode::DirectX9R2:
        if (!s.reset_gfx_settings &&
            (existing_renderer_val == "renderer_r2a" ||
             existing_renderer_val == "renderer_r2" ||
             existing_renderer_val == "renderer_r2.5"))
        {
            renderer_val = existing_renderer_val;
        }
        else
        {
            renderer_val = "renderer_r2.5";
        }
        break;
    case RendererMode::DirectX10R3: renderer_val = "renderer_r3"; break;
    case RendererMode::DirectX11R4: renderer_val = "renderer_r4"; break;
    case RendererMode::VulkanR5:
    default:                        renderer_val = "renderer_r5"; break;
    }
    const std::string vid_mode_val = std::to_string(std::max(640, s.width)) + "x" + std::to_string(std::max(480, s.height));

    std::string screen_mode_val = "fullscreen";
    std::string fullscreen_val = "on";
    std::string borderless_val = "0";
    if (s.screen_mode == ScreenMode::Borderless)
    {
        screen_mode_val = "borderless";
        fullscreen_val = "off";
        borderless_val = "1";
    }
    else if (s.screen_mode == ScreenMode::Windowed)
    {
        screen_mode_val = "windowed";
        fullscreen_val = "off";
        borderless_val = "0";
    }

    const std::vector<std::pair<std::string, std::string>> updates = {
        {"renderer", "renderer " + renderer_val},
        {"vid_mode", "vid_mode " + vid_mode_val},
        {"rs_screenmode", "rs_screenmode " + screen_mode_val},
        {"rs_fullscreen", "rs_fullscreen " + fullscreen_val},
        {"rs_borderless", "rs_borderless " + borderless_val},
        {"r5_render_thread", std::string("r5_render_thread ") + (s.r5_render_thread ? "1" : "0")},
    };

    std::unordered_map<std::string, std::string> update_map;
    for (const auto& [k, v] : updates)
        update_map.emplace(k, v);

    std::vector<std::string> out_lines;
    out_lines.reserve(existing_lines.size() + updates.size());
    std::unordered_map<std::string, bool> written;

    for (const std::string& line : existing_lines)
    {
        const std::string key = extract_ltx_key(line);
        if (s.reset_gfx_settings && !key.empty() && is_gfx_reset_key(key) && update_map.find(key) == update_map.end())
            continue;

        auto it = update_map.find(key);
        if (it != update_map.end())
        {
            if (!written[key])
            {
                out_lines.push_back(it->second);
                written[key] = true;
            }
        }
        else
        {
            out_lines.push_back(line);
        }
    }

    for (const auto& [k, line_text] : updates)
    {
        if (!written[k])
            out_lines.push_back(line_text);
    }

    std::ostringstream oss;
    for (const std::string& line : out_lines)
        oss << line << "\r\n";

    return write_text_file(user_ltx, oss.str());
}

bool clear_shader_cache(const std::filesystem::path& root, std::size_t* removed_entries)
{
    if (removed_entries)
        *removed_entries = 0;

    const std::filesystem::path cache_dir = root / "appdata" / "shaders_cache";
    std::error_code ec;
    if (!std::filesystem::exists(cache_dir, ec))
        return true;

    std::size_t removed = 0;
    for (std::filesystem::directory_iterator it(cache_dir, ec), end; it != end && !ec; it.increment(ec))
    {
        std::error_code rm_ec;
        removed += std::filesystem::remove_all(it->path(), rm_ec);
    }
    if (removed_entries)
        *removed_entries = removed;
    return !ec;
}

bool restore_default_user_ltx(const std::filesystem::path& root)
{
    const std::filesystem::path appdata = root / "appdata";
    const std::filesystem::path user_ltx = appdata / "user.ltx";
    const std::filesystem::path backup_ltx = appdata / "user.ltx.old";

    std::error_code ec;
    std::filesystem::create_directories(appdata, ec);
    if (ec)
        return false;

    if (std::filesystem::exists(user_ltx, ec))
    {
        std::filesystem::copy_file(user_ltx, backup_ltx, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec)
            return false;
    }

    const std::string minimal_default =
        "renderer renderer_r5\r\n"
        "r5_render_thread 1\r\n";
    return write_text_file(user_ltx, minimal_default);
}

std::string compute_file_md5(const std::filesystem::path& file_path)
{
    std::ifstream in(file_path, std::ios::binary);
    if (!in)
        return {};

    Md5Hasher hasher;
    std::array<std::uint8_t, 65536> buf{};
    while (in)
    {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = in.gcount();
        if (got > 0)
            hasher.update(buf.data(), static_cast<std::size_t>(got));
    }
    return hasher.finalize_hex();
}

ChecksumReport verify_checksums_md5(const std::filesystem::path& root, ProgressFn progress_cb)
{
    ChecksumReport report;
    const std::filesystem::path manifest = root / "tools" / "checksums.md5";
    std::ifstream in(manifest, std::ios::binary);
    if (!in)
        return report;

    report.manifest_found = true;

    struct ExpectedEntry
    {
        std::string expected_md5;
        std::string rel_posix;
    };
    std::vector<ExpectedEntry> entries;

    std::string line;
    while (std::getline(in, line))
    {
        std::string trimmed = trim_copy(line);
        if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#')
            continue;

        const std::size_t sep = trimmed.find_first_of(" \t");
        if (sep == std::string::npos)
            continue;

        const std::string md5_hex = to_lower_ascii(trimmed.substr(0, sep));
        if (!is_hex_32(md5_hex))
            continue;

        std::string rel = trim_copy(trimmed.substr(sep + 1));
        if (!rel.empty() && rel[0] == '*')
            rel.erase(0, 1);
        std::replace(rel.begin(), rel.end(), '\\', '/');
        if (rel.empty())
            continue;

        entries.push_back({md5_hex, rel});
    }

    report.total = entries.size();
    for (std::size_t idx = 0; idx < entries.size(); ++idx)
    {
        const auto& entry = entries[idx];
        if (progress_cb)
            progress_cb(idx + 1, entries.size(), entry.rel_posix);

        const std::filesystem::path target = root / std::filesystem::path(entry.rel_posix);
        std::error_code ec;
        if (!std::filesystem::exists(target, ec) || !std::filesystem::is_regular_file(target, ec))
        {
            if (is_monolith_modified_path(entry.rel_posix))
            {
                ++report.modified_monolith;
                report.issues.push_back({entry.rel_posix, ChecksumStatus::ModifiedMonolithVK});
            }
            else
            {
                ++report.missing;
                report.issues.push_back({entry.rel_posix, ChecksumStatus::Missing});
            }
            continue;
        }

        const std::string actual = compute_file_md5(target);
        if (actual == entry.expected_md5)
        {
            ++report.ok;
        }
        else if (is_monolith_modified_path(entry.rel_posix))
        {
            ++report.modified_monolith;
            report.issues.push_back({entry.rel_posix, ChecksumStatus::ModifiedMonolithVK});
        }
        else
        {
            ++report.mismatch;
            report.issues.push_back({entry.rel_posix, ChecksumStatus::Mismatch});
        }
    }

    return report;
}

} // namespace xray::launcher
