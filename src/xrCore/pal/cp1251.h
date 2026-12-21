#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace xray::pal
{

inline constexpr std::uint16_t kCp1251HighToUnicode[64] = {
    // 0x80..0x8F
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
    0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
    // 0x90..0x9F
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x0000, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
    // 0xA0..0xAF
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
    0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    // 0xB0..0xBF
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
};

inline bool unicode_to_cp1251(std::uint32_t codepoint, char& out) noexcept
{
    if ((codepoint & 0x40000000u) != 0 || codepoint < 0x20u || codepoint == 0x7Fu)
        return false;

    if (codepoint <= 0x7Eu)
    {
        out = static_cast<char>(codepoint);
        return true;
    }

    if (codepoint >= 0x0410u && codepoint <= 0x044Fu)
    {
        out = static_cast<char>(0xC0u + (codepoint - 0x0410u));
        return true;
    }

    for (std::size_t i = 0; i < std::size(kCp1251HighToUnicode); ++i)
    {
        if (kCp1251HighToUnicode[i] != 0 && kCp1251HighToUnicode[i] == codepoint)
        {
            out = static_cast<char>(0x80u + i);
            return true;
        }
    }

    return false;
}

inline std::uint32_t toggle_unicode_letter_case(std::uint32_t codepoint) noexcept
{
    if (codepoint >= 'a' && codepoint <= 'z')
        return codepoint - ('a' - 'A');
    if (codepoint >= 'A' && codepoint <= 'Z')
        return codepoint + ('a' - 'A');
    if (codepoint >= 0x0410u && codepoint <= 0x042Fu)
        return codepoint + 0x20u;
    if (codepoint >= 0x0430u && codepoint <= 0x044Fu)
        return codepoint - 0x20u;

    switch (codepoint)
    {
    case 0x0401u: return 0x0451u; // Ё <-> ё
    case 0x0451u: return 0x0401u;
    case 0x0402u: return 0x0452u; // Ђ <-> ђ
    case 0x0452u: return 0x0402u;
    case 0x0403u: return 0x0453u; // Ѓ <-> ѓ
    case 0x0453u: return 0x0403u;
    case 0x0404u: return 0x0454u; // Є <-> є
    case 0x0454u: return 0x0404u;
    case 0x0405u: return 0x0455u; // Ѕ <-> ѕ
    case 0x0455u: return 0x0405u;
    case 0x0406u: return 0x0456u; // І <-> і
    case 0x0456u: return 0x0406u;
    case 0x0407u: return 0x0457u; // Ї <-> ї
    case 0x0457u: return 0x0407u;
    case 0x0408u: return 0x0458u; // Ј <-> ј
    case 0x0458u: return 0x0408u;
    case 0x0409u: return 0x0459u; // Љ <-> љ
    case 0x0459u: return 0x0409u;
    case 0x040Au: return 0x045Au; // Њ <-> њ
    case 0x045Au: return 0x040Au;
    case 0x040Bu: return 0x045Bu; // Ћ <-> ћ
    case 0x045Bu: return 0x040Bu;
    case 0x040Cu: return 0x045Cu; // Ќ <-> ќ
    case 0x045Cu: return 0x040Cu;
    case 0x040Eu: return 0x045Eu; // Ў <-> ў
    case 0x045Eu: return 0x040Eu;
    case 0x040Fu: return 0x045Fu; // Џ <-> џ
    case 0x045Fu: return 0x040Fu;
    case 0x0490u: return 0x0491u; // Ґ <-> ґ
    case 0x0491u: return 0x0490u;
    default: return codepoint;
    }
}

namespace detail
{

inline void append_utf8(std::string& out, std::uint32_t cp)
{
    if (cp < 0x80u)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800u)
    {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp < 0x10000u)
    {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    else if (cp <= 0x10FFFFu)
    {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

inline char ascii_lower(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline bool iequals_ascii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (ascii_lower(a[i]) != ascii_lower(b[i]))
            return false;
    }
    return true;
}

inline bool find_xml_encoding_value(std::string_view xml, std::size_t& out_pos, std::size_t& out_len) noexcept
{
    std::size_t pos = 0;
    if (xml.size() >= 3 &&
        static_cast<unsigned char>(xml[0]) == 0xEFu &&
        static_cast<unsigned char>(xml[1]) == 0xBBu &&
        static_cast<unsigned char>(xml[2]) == 0xBFu)
    {
        pos = 3;
    }
    while (pos < xml.size() && (xml[pos] == ' ' || xml[pos] == '\t' || xml[pos] == '\r' || xml[pos] == '\n'))
        ++pos;

    if (xml.size() - pos < 5 || !iequals_ascii(xml.substr(pos, 5), "<?xml"))
        return false;
    const char after_xml = (pos + 5 < xml.size()) ? xml[pos + 5] : '\0';
    if (after_xml != ' ' && after_xml != '\t' && after_xml != '\r' && after_xml != '\n')
        return false;

    const std::size_t decl_end = xml.find("?>", pos + 5);
    if (decl_end == std::string_view::npos)
        return false;

    const std::string_view decl = xml.substr(pos + 5, decl_end - (pos + 5));
    constexpr std::string_view kKey = "encoding";
    for (std::size_t i = 0; i + kKey.size() <= decl.size(); ++i)
    {
        if (!iequals_ascii(decl.substr(i, kKey.size()), kKey))
            continue;
        if (i > 0 && decl[i - 1] != ' ' && decl[i - 1] != '\t' && decl[i - 1] != '\r' && decl[i - 1] != '\n')
            continue;

        std::size_t j = i + kKey.size();
        while (j < decl.size() && (decl[j] == ' ' || decl[j] == '\t' || decl[j] == '\r' || decl[j] == '\n'))
            ++j;
        if (j >= decl.size() || decl[j] != '=')
            continue;
        ++j;
        while (j < decl.size() && (decl[j] == ' ' || decl[j] == '\t' || decl[j] == '\r' || decl[j] == '\n'))
            ++j;
        if (j >= decl.size() || (decl[j] != '"' && decl[j] != '\''))
            continue;

        const char quote = decl[j++];
        const std::size_t val_start = j;
        const std::size_t val_end = decl.find(quote, val_start);
        if (val_end == std::string_view::npos)
            return false;

        out_pos = pos + 5 + val_start;
        out_len = val_end - val_start;
        return true;
    }

    return false;
}

} // namespace detail

inline bool decode_utf8_one(const unsigned char*& p, const unsigned char* end, std::uint32_t& out_cp) noexcept
{
    if (!p || p >= end)
        return false;

    const unsigned char b0 = *p;
    if (b0 < 0x80u)
    {
        ++p;
        out_cp = b0;
        return true;
    }
    if ((b0 & 0xE0u) == 0xC0u)
    {
        if (static_cast<std::size_t>(end - p) < 2)
        {
            ++p;
            return false;
        }
        const unsigned char b1 = p[1];
        if ((b1 & 0xC0u) != 0x80u)
        {
            ++p;
            return false;
        }
        const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x1Fu) << 6) |
                                 static_cast<std::uint32_t>(b1 & 0x3Fu);
        p += 2;
        if (cp < 0x80u)
            return false;
        out_cp = cp;
        return true;
    }
    if ((b0 & 0xF0u) == 0xE0u)
    {
        if (static_cast<std::size_t>(end - p) < 3)
        {
            ++p;
            return false;
        }
        const unsigned char b1 = p[1];
        const unsigned char b2 = p[2];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u)
        {
            ++p;
            return false;
        }
        const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x0Fu) << 12) |
                                 (static_cast<std::uint32_t>(b1 & 0x3Fu) << 6) |
                                 static_cast<std::uint32_t>(b2 & 0x3Fu);
        p += 3;
        if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))
            return false;
        out_cp = cp;
        return true;
    }
    if ((b0 & 0xF8u) == 0xF0u)
    {
        if (static_cast<std::size_t>(end - p) < 4)
        {
            ++p;
            return false;
        }
        const unsigned char b1 = p[1];
        const unsigned char b2 = p[2];
        const unsigned char b3 = p[3];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u)
        {
            ++p;
            return false;
        }
        const std::uint32_t cp = (static_cast<std::uint32_t>(b0 & 0x07u) << 18) |
                                 (static_cast<std::uint32_t>(b1 & 0x3Fu) << 12) |
                                 (static_cast<std::uint32_t>(b2 & 0x3Fu) << 6) |
                                 static_cast<std::uint32_t>(b3 & 0x3Fu);
        p += 4;
        if (cp < 0x10000u || cp > 0x10FFFFu)
            return false;
        out_cp = cp;
        return true;
    }
    ++p;
    return false;
}

inline std::string cp1251_to_utf8(std::string_view src)
{
    std::string out;
    out.reserve(src.size());

    for (char c : src)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x80u)
        {
            out.push_back(static_cast<char>(byte));
        }
        else if (byte >= 0xC0u)
        {
            detail::append_utf8(out, 0x0410u + (byte - 0xC0u));
        }
        else
        {
            const std::uint32_t cp = kCp1251HighToUnicode[byte - 0x80u];
            if (cp != 0)
                detail::append_utf8(out, cp);
        }
    }
    return out;
}

inline std::string cp1251_to_utf8(const char* src)
{
    return src ? cp1251_to_utf8(std::string_view(src)) : std::string{};
}

inline bool utf8_to_cp1251(const char* src, char* dst, std::size_t dst_sz) noexcept
{
    if (!dst || dst_sz == 0)
        return false;

    dst[0] = '\0';
    if (!src)
        return false;

    const std::string_view view(src);
    const auto* p = reinterpret_cast<const unsigned char*>(view.data());
    const auto* end = p + view.size();
    std::size_t out_len = 0;

    while (p < end && out_len + 1 < dst_sz)
    {
        std::uint32_t cp = 0;
        if (!decode_utf8_one(p, end, cp))
            continue;

        char ch = 0;
        if (unicode_to_cp1251(cp, ch))
            dst[out_len++] = ch;
    }
    dst[out_len] = '\0';
    return true;
}

inline bool is_valid_utf8(std::string_view src) noexcept
{
    const auto* p = reinterpret_cast<const unsigned char*>(src.data());
    const auto* end = p + src.size();
    while (p < end)
    {
        std::uint32_t cp = 0;
        if (!decode_utf8_one(p, end, cp))
            return false;
    }
    return true;
}

inline bool try_convert_utf8_to_cp1251_lossless(std::string_view src, std::string& out)
{
    bool has_non_ascii = false;
    for (char c : src)
    {
        if (static_cast<unsigned char>(c) >= 0x80u)
        {
            has_non_ascii = true;
            break;
        }
    }
    if (!has_non_ascii)
        return false;

    std::string converted;
    converted.reserve(src.size());

    const auto* p = reinterpret_cast<const unsigned char*>(src.data());
    const auto* end = p + src.size();
    bool saw_bom = false;
    bool saw_multibyte = false;
    bool at_start = true;

    while (p < end)
    {
        std::uint32_t cp = 0;
        if (!decode_utf8_one(p, end, cp))
            return false;

        if (at_start && cp == 0xFEFFu)
        {
            saw_bom = true;
            at_start = false;
            continue;
        }
        at_start = false;

        if (cp < 0x80u)
        {
            converted.push_back(static_cast<char>(cp));
            continue;
        }

        saw_multibyte = true;
        if (cp == 0x02BCu) // Ukrainian modifier letter apostrophe 'ʼ'
        {
            converted.push_back('\'');
            continue;
        }

        char ch = 0;
        if (!unicode_to_cp1251(cp, ch))
            return false;

        converted.push_back(ch);
    }

    if (!saw_bom && !saw_multibyte)
        return false;

    out = std::move(converted);
    return true;
}

inline bool normalize_xml_utf8_to_cp1251(std::string_view raw, std::string& out)
{
    std::size_t enc_pos = 0;
    std::size_t enc_len = 0;
    if (detail::find_xml_encoding_value(raw, enc_pos, enc_len))
    {
        const std::string_view enc = raw.substr(enc_pos, enc_len);
        if (detail::iequals_ascii(enc, "windows-1251") || detail::iequals_ascii(enc, "cp1251"))
            return false;
    }

    std::string converted;
    if (!try_convert_utf8_to_cp1251_lossless(raw, converted))
        return false;

    std::size_t new_enc_pos = 0;
    std::size_t new_enc_len = 0;
    if (detail::find_xml_encoding_value(converted, new_enc_pos, new_enc_len))
    {
        const std::string_view enc = std::string_view(converted).substr(new_enc_pos, new_enc_len);
        if (detail::iequals_ascii(enc, "utf-8"))
            converted.replace(new_enc_pos, new_enc_len, "windows-1251");
    }

    out = std::move(converted);
    return true;
}

} // namespace xray::pal
