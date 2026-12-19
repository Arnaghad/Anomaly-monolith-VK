#include <steam/steamnetworkingsockets.h>

#include <charconv>
#include <chrono>
#include <iostream>
#include <string_view>
#include <thread>

namespace
{
using namespace std::chrono_literals;
constexpr int rejected = k_ESteamNetConnectionEnd_App_Min;
constexpr int completed = rejected + 1;
constexpr std::string_view reliable_payload = "xrRazom reliable";
constexpr std::string_view unreliable_payload = "xrRazom unreliable";
constexpr std::string_view acknowledgment = "xrRazom received both";

bool server = false;
bool reject = false;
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
        if (!server && event->m_info.m_eEndReason == (reject ? rejected : completed))
        {
            done = true;
            break;
        }
        [[fallthrough]];
    case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
        std::cerr << event->m_info.m_szEndDebug << '\n';
        failed = true;
        break;
    default:
        break;
    }
}

bool send(std::string_view payload, bool reliable)
{
    const int flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle;
    return SteamNetworkingSockets()->SendMessageToConnection(connection, payload.data(),
        static_cast<uint32>(payload.size()), flags, nullptr) == k_EResultOK;
}

bool exchange()
{
    bool reliable_received = false;
    bool unreliable_received = false;
    bool initial_sent = false;
    bool acknowledgment_sent = false;
    auto* sockets = SteamNetworkingSockets();

    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (!failed && !done && std::chrono::steady_clock::now() < deadline)
    {
        sockets->RunCallbacks();
        if (failed || done)
            break;
        if (connected)
        {
            if (!server && !reject && !initial_sent)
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
    return !failed && done && (reject || (reliable_received && unreliable_received));
}
}

int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;
    const std::string_view mode = argv[1];
    server = mode == "serve" || mode == "reject";
    reject = mode == "reject" || mode == "expect-rejection";
    if (!server && mode != "connect" && !reject)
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
