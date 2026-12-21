#include "net/xrr_lan_session.h"
#include "net/xrr_transport.h"

#include <iostream>
#include <string>

int main()
{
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

    if (!xrr::steamworks_support_compiled())
    {
        std::cerr << "expected steamworks headers to be compiled in\n";
        return 1;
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

    // External GNS transport attachment & max_peers clamping.
    std::string gns_err;
    auto gns = xrr::create_gns_transport(gns_err);
    if (!gns)
    {
        std::cerr << "create_gns_transport failed: " << gns_err << '\n';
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
