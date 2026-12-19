#include <steam/steamnetworkingsockets.h>

#include "net/xrr_handshake.h"

#include <charconv>
#include <chrono>
#include <iostream>
#include <string_view>
#include <thread>

namespace
{
using namespace std::chrono_literals;
static_assert(xrr::max_wire_message_size == k_cbMaxSteamNetworkingSocketsMessageSizeSend);
constexpr int rejected = k_ESteamNetConnectionEnd_App_Min;
constexpr int completed = rejected + 1;
constexpr int incompatible_config = rejected + 2;
constexpr std::string_view hello_accepted = "xrRazom hello accepted";
constexpr std::string_view diagnostic_received = "xrRazom diagnostic received";
constexpr std::string_view reliable_payload = "xrRazom reliable";
constexpr std::string_view unreliable_payload = "xrRazom unreliable";
constexpr std::string_view acknowledgment = "xrRazom received both";

bool server = false;
bool reject = false;
bool test_config_mismatch = false;
bool connected = false;
bool done = false;
bool failed = false;
HSteamNetConnection connection = k_HSteamNetConnection_Invalid;

void connection_changed(SteamNetConnectionStatusChangedCallback_t* event)
{
    auto* sockets = SteamNetworkingSockets();
    switch (event->m_info.m_eState)
    {
    case k_ESteamNetworkingConnectionState_Connecting:
        if (server)
        {
            connection = event->m_hConn;
            if (reject)
                done = sockets->CloseConnection(connection, rejected, "Test rejection", false);
            else
                failed = sockets->AcceptConnection(connection) != k_EResultOK;
        }
        break;
    case k_ESteamNetworkingConnectionState_Connected:
        connected = true;
        break;
    case k_ESteamNetworkingConnectionState_ClosedByPeer:
    {
        const int expected_reason = reject ? rejected : (test_config_mismatch ? incompatible_config : completed);
        if (!server && event->m_info.m_eEndReason == expected_reason)
        {
            done = true;
            break;
        }
        [[fallthrough]];
    }
    case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
        std::cerr << event->m_info.m_szEndDebug << '\n';
        failed = true;
        break;
    default:
        break;
    }
}

bool send(const void* data, std::size_t size, bool reliable)
{
    const int flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle;
    return SteamNetworkingSockets()->SendMessageToConnection(connection, data, static_cast<uint32>(size),
        flags, nullptr) == k_EResultOK;
}

bool send(std::string_view payload, bool reliable)
{
    return send(payload.data(), payload.size(), reliable);
}

xrr::Hello fixture_hello(bool host)
{
    return xrr::Hello{
        .build = std::string(xrr::build_version()),
        .player_id = host ? 1u : 2u,
        .nickname = host ? "Host" : "Guest",
        .config_crc = !host && test_config_mismatch ? 0x103u : 0x102u,
        .task_crc = 0x202u,
        .world_crc = 0x302u,
        .config_files = {{"system.ltx", !host && test_config_mismatch ? 0x103u : 0x102u}},
    };
}

struct Handshake
{
    bool accepted = false;
    bool diagnostic = false;

    bool receive(std::string_view payload)
    {
        const std::span packet(reinterpret_cast<const std::uint8_t*>(payload.data()), payload.size());
        if (server)
        {
            if (diagnostic)
            {
                if (payload != diagnostic_received)
                    return false;
                done = SteamNetworkingSockets()->CloseConnection(connection, incompatible_config,
                    "Config mismatch diagnosed", false);
                return done;
            }

            const auto peer = xrr::decode_hello(packet);
            if (!peer)
            {
                std::cerr << xrr::hello_error_text(peer.error()) << '\n';
                return false;
            }
            const auto host = fixture_hello(true);
            const auto mismatch = xrr::check_hello(host, *peer);
            if (mismatch == xrr::HelloError::config_mismatch)
            {
                const auto diff = xrr::encode_hello_mods_diff({xrr::DiffKind::config_rejected, host.config_files});
                diagnostic = diff && send(diff->data(), diff->size(), true);
                return diagnostic;
            }
            if (mismatch)
            {
                std::cerr << xrr::hello_error_text(*mismatch) << '\n';
                return false;
            }
            accepted = send(hello_accepted, true);
            return accepted;
        }

        if (!test_config_mismatch)
        {
            accepted = payload == hello_accepted;
            return accepted;
        }

        const auto diff = xrr::decode_hello_mods_diff(packet);
        if (!diff || diff->kind != xrr::DiffKind::config_rejected || diff->config_files != fixture_hello(true).config_files)
            return false;
        diagnostic = send(diagnostic_received, true);
        return diagnostic;
    }
};

bool exchange()
{
    bool reliable_received = false;
    bool unreliable_received = false;
    bool hello_sent = false;
    bool initial_sent = false;
    bool acknowledgment_sent = false;
    Handshake handshake;
    auto* sockets = SteamNetworkingSockets();

    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (!failed && !done && std::chrono::steady_clock::now() < deadline)
    {
        sockets->RunCallbacks();
        if (failed || done)
            break;
        if (connected)
        {
            if (!server && !reject && !hello_sent)
            {
                const auto hello = xrr::encode_hello(fixture_hello(false));
                if (!hello || !send(hello->data(), hello->size(), true))
                    return false;
                hello_sent = true;
            }
            if (!server && handshake.accepted && !initial_sent)
            {
                if (!send(reliable_payload, true) || !send(unreliable_payload, false))
                    return false;
                initial_sent = true;
            }

            SteamNetworkingMessage_t* message = nullptr;
            const int received = sockets->ReceiveMessagesOnConnection(connection, &message, 1);
            if (received < 0)
                return false;
            if (received == 1)
            {
                const std::string_view payload(static_cast<const char*>(message->m_pData), message->m_cbSize);
                const bool reliable = (message->m_nFlags & k_nSteamNetworkingSend_Reliable) != 0;
                if (!handshake.accepted)
                {
                    failed = !reliable || !handshake.receive(payload);
                    message->Release();
                    continue;
                }
                if (payload == reliable_payload && reliable)
                    reliable_received = true;
                else if (payload == unreliable_payload && !reliable)
                    unreliable_received = true;
                else if (server && payload == acknowledgment && reliable && reliable_received && unreliable_received)
                    done = sockets->CloseConnection(connection, completed, "Both messages received", false);
                else
                    failed = true;

                if (server && !done && !failed)
                    failed = !send(payload, reliable);
                message->Release();
            }

            if (!server && reliable_received && unreliable_received && !acknowledgment_sent)
            {
                if (!send(acknowledgment, true))
                    return false;
                acknowledgment_sent = true;
            }
        }
        std::this_thread::sleep_for(2ms);
    }
    return !failed && done && (reject || handshake.diagnostic ||
        (handshake.accepted && reliable_received && unreliable_received));
}
}

int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;
    const std::string_view mode = argv[1];
    server = mode == "serve" || mode == "reject";
    reject = mode == "reject" || mode == "expect-rejection";
    test_config_mismatch = mode == "connect-different-config";
    if (!server && mode != "connect" && !reject && !test_config_mismatch)
        return 2;
    const std::string_view port_text = argv[2];
    uint16 port = 0;
    const auto [end, error] = std::from_chars(port_text.data(), port_text.data() + port_text.size(), port);
    if (error != std::errc{} || end != port_text.data() + port_text.size() || port == 0)
        return 2;

    SteamNetworkingErrMsg diagnostic;
    if (!GameNetworkingSockets_Init(nullptr, diagnostic))
    {
        std::cerr << diagnostic << '\n';
        return 1;
    }

    auto* sockets = SteamNetworkingSockets();
    SteamNetworkingIPAddr address{};
    address.SetIPv4(0x7f000001, port);
    SteamNetworkingConfigValue_t callback;
    callback.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, reinterpret_cast<void*>(connection_changed));
    HSteamListenSocket listener = k_HSteamListenSocket_Invalid;
    if (server)
    {
        listener = sockets->CreateListenSocketIP(address, 1, &callback);
        if (listener != k_HSteamListenSocket_Invalid)
            std::cout << "Listening" << std::endl;
    }
    else
        connection = sockets->ConnectByIPAddress(address, 1, &callback);

    const bool started = server ? listener != k_HSteamListenSocket_Invalid : connection != k_HSteamNetConnection_Invalid;
    const bool passed = started && exchange();
    if (connection != k_HSteamNetConnection_Invalid)
        sockets->CloseConnection(connection, k_ESteamNetConnectionEnd_App_Min, nullptr, false);
    if (listener != k_HSteamListenSocket_Invalid)
        sockets->CloseListenSocket(listener);
    GameNetworkingSockets_Kill();
    if (!passed)
        std::cerr << mode << " failed on loopback UDP port " << port << '\n';
    return passed ? 0 : 1;
}
