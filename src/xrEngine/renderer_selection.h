#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace xray::render_select
{

enum class ExecutableRendererKind
{
    R1,
    R2,
    R3,
    R4,
    NativeR5,
};

struct RendererFlags
{
    bool rs_r2 = false;
    bool rs_r3 = false;
    bool rs_r4 = false;
    bool r2_sun_static = false;
    bool r2_advanced_pp = false;
    int g_current_renderer = 0;
};

struct SelectionResult
{
    std::string token;
    bool from_cli_override = false;
    std::string preserved_user_token;
    std::vector<std::string> ignored_messages;
};

inline bool ascii_iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb)
            return false;
    }
    return true;
}

inline std::string ascii_tolower(std::string_view sv)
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

inline std::string trim_ascii(std::string_view sv)
{
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])))
        ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1])))
        --e;
    return std::string(sv.substr(b, e - b));
}

inline std::vector<std::string> tokenize_cli(std::string_view params)
{
    std::vector<std::string> tokens;
    std::size_t i = 0;
    while (i < params.size())
    {
        while (i < params.size() && std::isspace(static_cast<unsigned char>(params[i])))
            ++i;
        if (i >= params.size())
            break;
        std::size_t start = i;
        while (i < params.size() && !std::isspace(static_cast<unsigned char>(params[i])))
            ++i;
        tokens.emplace_back(params.substr(start, i - start));
    }
    return tokens;
}

inline bool has_cli_flag(std::string_view params, std::string_view flag)
{
    for (const std::string& tok : tokenize_cli(params))
    {
        if (ascii_iequals(tok, flag))
            return true;
    }
    return false;
}

inline std::string_view flag_to_renderer_token(std::string_view flag)
{
    if (ascii_iequals(flag, "-r1")) return "renderer_r1";
    if (ascii_iequals(flag, "-r2a")) return "renderer_r2a";
    if (ascii_iequals(flag, "-r2")) return "renderer_r2";
    if (ascii_iequals(flag, "-r2.5")) return "renderer_r2.5";
    if (ascii_iequals(flag, "-r3")) return "renderer_r3";
    if (ascii_iequals(flag, "-r4")) return "renderer_r4";
    if (ascii_iequals(flag, "-r5")) return "renderer_r5";
    return {};
}

inline bool is_known_renderer_token(std::string_view token)
{
    return token == "renderer_r1" || token == "renderer_r2a" || token == "renderer_r2" ||
           token == "renderer_r2.5" || token == "renderer_r3" || token == "renderer_r4" ||
           token == "renderer_r5";
}

inline bool contains_token(const std::vector<std::string>& supported, std::string_view candidate)
{
    for (const auto& t : supported)
    {
        if (t == candidate)
            return true;
    }
    return false;
}

inline bool is_compatible_token_for_exe(ExecutableRendererKind kind, bool r5_bridge, std::string_view token)
{
    switch (kind)
    {
    case ExecutableRendererKind::R1:
        return token == "renderer_r1";
    case ExecutableRendererKind::R2:
        return token == "renderer_r2a" || token == "renderer_r2" || token == "renderer_r2.5";
    case ExecutableRendererKind::R3:
        return token == "renderer_r3";
    case ExecutableRendererKind::R4:
        return token == "renderer_r4" || (r5_bridge && token == "renderer_r5");
    case ExecutableRendererKind::NativeR5:
        return token == "renderer_r5";
    }
    return false;
}

inline std::string extract_first_compatible_cli_token(
    std::string_view params,
    std::string_view source_name,
    ExecutableRendererKind kind,
    bool r5_bridge,
    const std::vector<std::string>& supported_tokens,
    std::vector<std::string>& ignored_messages)
{
    std::string selected;
    for (const std::string& raw : tokenize_cli(params))
    {
        const std::string_view mapped = flag_to_renderer_token(raw);
        if (mapped.empty())
            continue;
        if (!is_compatible_token_for_exe(kind, r5_bridge, mapped))
        {
            ignored_messages.push_back(
                std::string("Ignoring incompatible renderer CLI flag '") + raw +
                "' from " + std::string(source_name) + " for this executable");
            continue;
        }
        if (!contains_token(supported_tokens, mapped))
        {
            ignored_messages.push_back(
                std::string("Ignoring unsupported renderer CLI flag '") + raw +
                "' from " + std::string(source_name) + " (not supported by GPU/backend)");
            continue;
        }
        if (selected.empty())
            selected = std::string(mapped);
    }
    return selected;
}

inline std::string normalize_user_ltx_renderer_token(std::string_view raw_line_or_value)
{
    std::string s = trim_ascii(raw_line_or_value);
    if (s.rfind("renderer", 0) == 0 && (s.size() == 8 || std::isspace(static_cast<unsigned char>(s[8]))))
    {
        s = trim_ascii(std::string_view(s).substr(8));
    }
    s = ascii_tolower(s);
    if (is_known_renderer_token(s))
        return s;
    return {};
}

inline SelectionResult select_startup_renderer(
    ExecutableRendererKind kind,
    bool r5_bridge,
    const std::vector<std::string>& supported_tokens,
    std::string_view process_params,
    std::string_view cmdfile_params,
    std::string_view exe_basename,
    std::string_view user_ltx_token_raw)
{
    SelectionResult res;
    const std::string exe_basename_lower = ascii_tolower(exe_basename);
    const std::string user_token = normalize_user_ltx_renderer_token(user_ltx_token_raw);

    const std::string proc_tok = extract_first_compatible_cli_token(
        process_params, "process CLI", kind, r5_bridge, supported_tokens, res.ignored_messages);
    const std::string file_tok = extract_first_compatible_cli_token(
        cmdfile_params, "commandline.txt", kind, r5_bridge, supported_tokens, res.ignored_messages);

    if (kind == ExecutableRendererKind::R1)
    {
        if (!user_token.empty() && user_token != "renderer_r1")
            res.ignored_messages.push_back("Ignoring non-R1 user.ltx renderer token '" + user_token + "' in R1 executable");
        res.token = "renderer_r1";
        return res;
    }

    if (kind == ExecutableRendererKind::R3)
    {
        if (!user_token.empty() && user_token != "renderer_r3")
            res.ignored_messages.push_back("Ignoring non-R3 user.ltx renderer token '" + user_token + "' in R3 executable");
        res.token = "renderer_r3";
        return res;
    }

    if (kind == ExecutableRendererKind::NativeR5)
    {
        if (!user_token.empty() && user_token != "renderer_r5")
            res.ignored_messages.push_back("Ignoring non-R5 user.ltx renderer token '" + user_token + "' in native R5 executable");
        res.token = "renderer_r5";
        return res;
    }

    if (kind == ExecutableRendererKind::R2)
    {
        if (!user_token.empty() && is_compatible_token_for_exe(kind, false, user_token) &&
            contains_token(supported_tokens, user_token))
        {
            res.preserved_user_token = user_token;
        }
        else if (!user_token.empty())
        {
            res.ignored_messages.push_back("Ignoring incompatible/unsupported user.ltx renderer token '" + user_token + "' in R2 executable");
        }

        if (!proc_tok.empty())
        {
            res.token = proc_tok;
            res.from_cli_override = true;
            return res;
        }
        if (!file_tok.empty())
        {
            res.token = file_tok;
            res.from_cli_override = true;
            return res;
        }
        if (!res.preserved_user_token.empty())
        {
            res.token = res.preserved_user_token;
            return res;
        }

        for (const char* fallback : {"renderer_r2.5", "renderer_r2", "renderer_r2a"})
        {
            if (contains_token(supported_tokens, fallback))
            {
                res.token = fallback;
                return res;
            }
        }
        if (!supported_tokens.empty())
            res.token = supported_tokens.front();
        return res;
    }

    // ExecutableRendererKind::R4 (DX11 + optional R5 Vulkan bridge)
    if (!user_token.empty() && is_compatible_token_for_exe(kind, r5_bridge, user_token) &&
        contains_token(supported_tokens, user_token))
    {
        res.preserved_user_token = user_token;
    }
    else if (!user_token.empty())
    {
        res.ignored_messages.push_back("Ignoring incompatible/unsupported user.ltx renderer token '" + user_token + "' in R4/R5 executable");
    }

    if (!proc_tok.empty())
    {
        res.token = proc_tok;
        res.from_cli_override = true;
        return res;
    }
    if (!file_tok.empty())
    {
        res.token = file_tok;
        res.from_cli_override = true;
        return res;
    }

    if (r5_bridge && exe_basename_lower.find("anomalyvk") != std::string_view::npos &&
        contains_token(supported_tokens, "renderer_r5"))
    {
        res.token = "renderer_r5";
        return res;
    }
    if (exe_basename_lower.find("anomalydx11") != std::string_view::npos &&
        contains_token(supported_tokens, "renderer_r4"))
    {
        res.token = "renderer_r4";
        return res;
    }

    if (!res.preserved_user_token.empty())
    {
        res.token = res.preserved_user_token;
        return res;
    }

    if (contains_token(supported_tokens, "renderer_r4"))
        res.token = "renderer_r4";
    else if (r5_bridge && contains_token(supported_tokens, "renderer_r5"))
        res.token = "renderer_r5";
    else if (!supported_tokens.empty())
        res.token = supported_tokens.front();
    return res;
}

inline RendererFlags compute_renderer_flags(std::string_view renderer_name)
{
    RendererFlags f{};
    if (renderer_name == "renderer_r1")
    {
        f.r2_sun_static = true;
        f.r2_advanced_pp = false;
        f.g_current_renderer = 1;
    }
    else if (renderer_name == "renderer_r2a")
    {
        f.rs_r2 = true;
        f.r2_sun_static = true;
        f.r2_advanced_pp = false;
        f.g_current_renderer = 2;
    }
    else if (renderer_name == "renderer_r2")
    {
        f.rs_r2 = true;
        f.r2_sun_static = false;
        f.r2_advanced_pp = false;
        f.g_current_renderer = 2;
    }
    else if (renderer_name == "renderer_r2.5")
    {
        f.rs_r2 = true;
        f.r2_sun_static = false;
        f.r2_advanced_pp = true;
        f.g_current_renderer = 2;
    }
    else if (renderer_name == "renderer_r3")
    {
        f.rs_r3 = true;
        f.r2_sun_static = false;
        f.r2_advanced_pp = true;
        f.g_current_renderer = 3;
    }
    else if (renderer_name == "renderer_r4" || renderer_name == "renderer_r5")
    {
        f.rs_r4 = true;
        f.r2_sun_static = false;
        f.r2_advanced_pp = true;
        f.g_current_renderer = 0;
    }
    return f;
}

struct RuntimeRendererState
{
    bool startup_locked = false;
    bool executing_user_script = false;
    bool cli_override = false;
    std::string user_saved_token;

    bool should_apply_active_flags() const { return !startup_locked; }

    // Returns true if CCC_Token::Execute should update *value (renderer_value).
    bool on_execute(std::string_view args)
    {
        if (!startup_locked)
            return true;

        if (executing_user_script)
        {
            if (cli_override)
            {
                const std::string normalized = normalize_user_ltx_renderer_token(args);
                if (!normalized.empty())
                    user_saved_token = normalized;
            }
            return false;
        }

        // Interactive console/menu change after startup: update renderer_value for next launch
        // and clear the one-shot CLI override so Save() persists the user's new choice.
        cli_override = false;
        const std::string normalized = normalize_user_ltx_renderer_token(args);
        if (!normalized.empty())
            user_saved_token = normalized;
        return true;
    }

    std::string token_to_save(std::string_view current_token_name) const
    {
        if (cli_override && !user_saved_token.empty())
            return user_saved_token;
        return std::string(current_token_name);
    }
};

} // namespace xray::render_select
