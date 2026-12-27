#include "net/xrr_lan_session.h"
#include "net/xrr_transport.h"
#include "net/xrr_wine_steam_overlay.h"

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

namespace
{
struct ScopedEnv
{
    const char* key;
    std::optional<std::string> prev;

    explicit ScopedEnv(const char* k) : key(k)
    {
#ifdef _WIN32
        const std::string v = xrr::wine_overlay::get_env_prefer_unix(k);
        if (!v.empty())
            prev = v;
#else
        if (const char* v = std::getenv(k))
            prev = std::string(v);
#endif
    }

    ~ScopedEnv()
    {
        set(prev ? prev->c_str() : nullptr);
    }

    void set(const char* v) const
    {
#ifdef _WIN32
        xrr::wine_overlay::set_env_win_and_unix(key, v);
#else
        if (v)
            setenv(key, v, 1);
        else
            unsetenv(key);
#endif
    }
};
} // namespace

int main()
{
    const xrr::NpcLock lock{42, xrr::NpcPurpose::trade, 3};
    auto packet = xrr::encode_npc_lock({xrr::MessageType::NPC_LOCK_RESULT, lock, true});
    for (std::size_t n = 0; n < packet.size(); ++n)
        if (xrr::decode_npc_lock(std::span(packet).first(n)))
            return 1;
    packet.back() = 2;
    if (xrr::decode_npc_lock(packet))
        return 1;
    xrr::NpcLockBook claims;
    if (!claims.acquire(10, lock) || !claims.acquire(10, lock) ||
        claims.release(10, {42, xrr::NpcPurpose::trade, 2}) ||
        claims.acquire(11, lock) || !claims.release(10, lock) || !claims.acquire(11, lock))
        return 1;
    for (unsigned flags = 0; flags < 256; ++flags)
    {
        const auto rules = xrr::HostRules::decode(static_cast<std::uint8_t>(flags));
        if ((flags <= 0x1Fu) != rules.has_value() || (rules && rules->flags() != flags))
            return 1;
    }
    std::uint32_t ipv4 = 0;
    std::uint16_t port = 0;
    if (!xrr::parse_ipv4_port("127.0.0.1:27015", ipv4, port) || ipv4 != 0x7f000001u || port != 27015u)
    {
        std::cerr << "parse_ipv4_port valid failed\n";
        return 1;
    }
    for (const char* bad : {"", "127.0.0.1:0", "256.0.0.1:27015", "127.0.0.1:abc", "76561198000000001"})
    {
        if (xrr::parse_ipv4_port(bad, ipv4, port))
        {
            std::cerr << "parse_ipv4_port accepted invalid: " << bad << '\n';
            return 1;
        }
    }

    if (xrr::parse_steam_id64("76561198000000001") != std::optional<std::uint64_t>{76561198000000001ULL})
    {
        std::cerr << "parse_steam_id64 valid failed\n";
        return 1;
    }
    for (const char* bad : {"", "12345", "127.0.0.1:27015", "76561197960265727", "7656119800000000a"})
    {
        if (xrr::parse_steam_id64(bad))
        {
            std::cerr << "parse_steam_id64 accepted invalid: " << bad << '\n';
            return 1;
        }
    }

    if (xrr::parse_steam_connect_arg("+connect 76561198000000001") != std::optional<std::uint64_t>{76561198000000001ULL} ||
        xrr::parse_steam_connect_arg("-r5 +connect 76561198000000042 -nointro") != std::optional<std::uint64_t>{76561198000000042ULL} ||
        xrr::parse_steam_connect_arg("76561198000000099") != std::optional<std::uint64_t>{76561198000000099ULL} ||
        xrr::parse_steam_connect_arg("127.0.0.1:27015").has_value() ||
        xrr::parse_steam_connect_arg("foo+connect 76561198000000001").has_value())
    {
        std::cerr << "parse_steam_connect_arg failed\n";
        return 1;
    }

    if (xrr::parse_steam_lobby_arg("+connect_lobby 109775241917155840") != std::optional<std::uint64_t>{109775241917155840ULL} ||
        xrr::parse_steam_lobby_arg("-r5 +connect_lobby=109775241917155840 -nointro") != std::optional<std::uint64_t>{109775241917155840ULL} ||
        xrr::parse_steam_lobby_arg("").has_value() ||
        xrr::parse_steam_lobby_arg("+connect_lobby 12345").has_value() ||
        xrr::parse_steam_lobby_arg("+connect 76561198000000001").has_value() ||
        xrr::parse_steam_lobby_arg("foo+connect_lobby 109775241917155840").has_value())
    {
        std::cerr << "parse_steam_lobby_arg failed\n";
        return 1;
    }

    if (!xrr::steamworks_support_compiled())
    {
        std::cerr << "expected steamworks headers to be compiled in\n";
        return 1;
    }

    // Pure Wine/Proton Steam overlay helper contracts.
    {
        const std::string json =
            R"({"layer":{"library_path":"\/home\/user\/.local\/share\/Steam\/steamrt64\/steamoverlayvulkanlayer.so"}})";
        const std::string lib = xrr::overlay_detail::extract_vulkan_layer_library_path(json);
        if (lib != "/home/user/.local/share/Steam/steamrt64/steamoverlayvulkanlayer.so")
        {
            std::cerr << "extract_vulkan_layer_library_path failed: " << lib << '\n';
            return 1;
        }
        if (xrr::overlay_detail::posix_dirname(lib) != "/home/user/.local/share/Steam/steamrt64" ||
            xrr::overlay_detail::posix_dirname("/a") != "/" ||
            xrr::overlay_detail::posix_dirname("bare") != "")
        {
            std::cerr << "posix_dirname failed\n";
            return 1;
        }
        if (xrr::overlay_detail::prepend_colon_entry_if_missing(
                "/lib/foo.so", "/steam/gameoverlayrenderer.so", "gameoverlayrenderer.so") !=
                "/steam/gameoverlayrenderer.so:/lib/foo.so" ||
            xrr::overlay_detail::prepend_colon_entry_if_missing(
                "/other/gameoverlayrenderer.so:/lib/foo.so", "/steam/gameoverlayrenderer.so", "gameoverlayrenderer.so") !=
                "/other/gameoverlayrenderer.so:/lib/foo.so")
        {
            std::cerr << "prepend_colon_entry_if_missing failed\n";
            return 1;
        }
        if (xrr::overlay_detail::append_colon_entry_if_missing("/a:/b", "/c") != "/a:/b:/c" ||
            xrr::overlay_detail::append_colon_entry_if_missing("/a:/b", "/b") != "/a:/b" ||
            xrr::overlay_detail::append_colon_entry_if_missing("/a:/b2", "/b") != "/a:/b2:/b")
        {
            std::cerr << "append_colon_entry_if_missing failed\n";
            return 1;
        }
        if (xrr::overlay_detail::posix_path_to_wine_z_path("/home/u/lib.so") != "Z:\\home\\u\\lib.so")
        {
            std::cerr << "posix_path_to_wine_z_path failed\n";
            return 1;
        }
        const auto shortcut = xrr::overlay_detail::resolve_steam_env_values(
            "41700", true, "0", "12345678901234567890", "");
        if (shortcut.steam_app_id != "41700" ||
            shortcut.steam_game_id.has_value() ||
            shortcut.steam_overlay_game_id != "12345678901234567890")
        {
            std::cerr << "resolve_steam_env_values did not preserve shortcut GameId\n";
            return 1;
        }
        const auto no_app = xrr::overlay_detail::resolve_steam_env_values(
            "41700", false, "", "", "0");
        if (no_app.steam_app_id.has_value() ||
            no_app.steam_game_id != "41700" ||
            no_app.steam_overlay_game_id != "41700")
        {
            std::cerr << "resolve_steam_env_values set_app_id=false failed\n";
            return 1;
        }
    }

    // prepare_steam_overlay_env must preserve non-zero shortcut SteamGameId / SteamOverlayGameId.
    {
        ScopedEnv e_app("SteamAppId");
        ScopedEnv e_game("SteamGameId");
        ScopedEnv e_ov("SteamOverlayGameId");
        ScopedEnv e_en("ENABLE_VK_LAYER_VALVE_steam_overlay_1");
        ScopedEnv e_dis("DISABLE_VK_LAYER_VALVE_steam_overlay_1");

        e_app.set("0");
        e_game.set("12345678901234567890");
        e_ov.set(nullptr);
        e_en.set(nullptr);
        e_dis.set(nullptr);
        xrr::prepare_steam_overlay_env(41700u);
        const char* app = std::getenv("SteamAppId");
        const char* game = std::getenv("SteamGameId");
        const char* ov = std::getenv("SteamOverlayGameId");
        const char* en = std::getenv("ENABLE_VK_LAYER_VALVE_steam_overlay_1");
        if (!app || std::string(app) != "41700" ||
            !game || std::string(game) != "12345678901234567890" ||
            !ov || std::string(ov) != "12345678901234567890" ||
            !en || std::string(en) != "1")
        {
            std::cerr << "prepare_steam_overlay_env failed to preserve non-zero GameId\n";
            return 1;
        }

        e_app.set(nullptr);
        e_game.set(nullptr);
        e_ov.set("0");
        e_en.set(nullptr);
        e_dis.set("1");
        xrr::prepare_steam_overlay_env(41700u);
        app = std::getenv("SteamAppId");
        game = std::getenv("SteamGameId");
        ov = std::getenv("SteamOverlayGameId");
        en = std::getenv("ENABLE_VK_LAYER_VALVE_steam_overlay_1");
        if (!app || std::string(app) != "41700" ||
            !game || std::string(game) != "41700" ||
            !ov || std::string(ov) != "41700" ||
            (en && en[0] != '\0'))
        {
            std::cerr << "prepare_steam_overlay_env empty/disabled case failed\n";
            return 1;
        }
    }

    // Without an active Steam client or adjacent runtime library, init must fail cleanly.
    std::string steam_err;
    auto steam = xrr::create_steam_transport(xrr::steam_cop_app_id, steam_err);
    if (!steam && steam_err.empty())
    {
        std::cerr << "create_steam_transport returned null with empty error\n";
        return 1;
    }
    steam.reset();

    // External GNS transport attachment, max_peers clamping, and safe overlay/lobby defaults.
    std::string gns_err;
    auto gns = xrr::create_gns_transport(gns_err);
    if (!gns)
    {
        std::cerr << "create_gns_transport failed: " << gns_err << '\n';
        return 1;
    }
    if (gns->create_lobby(4) || gns->join_lobby(109775241917155840ULL) ||
        gns->active_lobby_id() != 0 || gns->invite_user(76561198000000001ULL, "+connect 76561198000000001") ||
        gns->open_invite_overlay("+connect 76561198000000001") || gns->open_overlay("Friends") ||
        gns->is_overlay_enabled() || gns->is_overlay_active() || !gns->list_friends().empty())
    {
        std::cerr << "GNS transport overlay/lobby defaults must be safe no-ops\n";
        return 1;
    }
    xrr::LanSession session;
    session.attach_external_transport(gns.get());
    session.set_max_peers(3);
    if (session.active_transport_mode() != xrr::TransportMode::lan || session.max_peers() != 3)
    {
        std::cerr << "LanSession external transport check failed\n";
        return 1;
    }
    session.attach_external_transport(nullptr);
    gns.reset();

    std::cout << "xrr_transport_contract OK (steam_err='" << steam_err << "')\n";
    return 0;
}
