#include "xrr_transport.h"

#include <charconv>
#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>

namespace xrr
{
namespace
{
static_assert(k_ESteamNetConnectionEnd_App_Min == conn_end_app_disconnected);
static_assert(k_ESteamNetConnectionEnd_AppException_Min == conn_end_app_exception_min);

std::vector<TransportStatusEvent>* g_pending_events = nullptr;

ConnState translate_state(ESteamNetworkingConnectionState state)
{
    switch (state)
    {
    case k_ESteamNetworkingConnectionState_Connecting:
        return ConnState::connecting;
    case k_ESteamNetworkingConnectionState_FindingRoute:
        return ConnState::finding_route;
    case k_ESteamNetworkingConnectionState_Connected:
        return ConnState::connected;
    case k_ESteamNetworkingConnectionState_ClosedByPeer:
        return ConnState::closed_by_peer;
    case k_ESteamNetworkingConnectionState_ProblemDetectedLocally:
        return ConnState::problem_detected;
    default:
        return ConnState::none;
    }
}

void gns_status_callback(SteamNetConnectionStatusChangedCallback_t* event)
{
    if (!g_pending_events || !event)
        return;
    g_pending_events->push_back({
        .conn = static_cast<ConnHandle>(event->m_hConn),
        .listen = static_cast<ListenHandle>(event->m_info.m_hListenSocket),
        .state = translate_state(event->m_info.m_eState),
        .end_reason = event->m_info.m_eEndReason,
    });
}

class GnsTransport final : public ITransport
{
public:
    ~GnsTransport() override
    {
        if (initialized_)
        {
            if (g_pending_events == &events_)
                g_pending_events = nullptr;
            GameNetworkingSockets_Kill();
            initialized_ = false;
        }
    }

    bool init(std::string& out_error)
    {
        if (g_pending_events)
        {
            out_error = "Standalone GNS transport is already active";
            return false;
        }
        SteamNetworkingErrMsg diagnostic{};
        if (!GameNetworkingSockets_Init(nullptr, diagnostic))
        {
            out_error = diagnostic;
            return false;
        }
        initialized_ = true;
        g_pending_events = &events_;
        return true;
    }

    TransportMode mode() const override { return TransportMode::lan; }
    bool has_p2p() const override { return false; }

    ListenHandle listen_ip(std::string_view ipv4_port) override
    {
        SteamNetworkingIPAddr ip{};
        std::uint32_t addr = 0;
        std::uint16_t port = 0;
        if (!parse_ipv4_port(ipv4_port, addr, port))
            return invalid_listen_handle;
        ip.SetIPv4(addr, port);
        SteamNetworkingConfigValue_t options[2];
        options[0].SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged,
            reinterpret_cast<void*>(gns_status_callback));
        options[1].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
        return static_cast<ListenHandle>(SteamNetworkingSockets()->CreateListenSocketIP(ip, 2, options));
    }

    ConnHandle connect_ip(std::string_view ipv4_port) override
    {
        SteamNetworkingIPAddr ip{};
        std::uint32_t addr = 0;
        std::uint16_t port = 0;
        if (!parse_ipv4_port(ipv4_port, addr, port))
            return invalid_conn_handle;
        ip.SetIPv4(addr, port);
        SteamNetworkingConfigValue_t options[2];
        options[0].SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged,
            reinterpret_cast<void*>(gns_status_callback));
        options[1].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
        return static_cast<ConnHandle>(SteamNetworkingSockets()->ConnectByIPAddress(ip, 2, options));
    }

    bool accept_connection(ConnHandle conn) override
    {
        return SteamNetworkingSockets()->AcceptConnection(static_cast<HSteamNetConnection>(conn)) == k_EResultOK;
    }

    void close_connection(ConnHandle conn, int reason, bool linger) override
    {
        if (conn == invalid_conn_handle)
            return;
        SteamNetworkingSockets()->CloseConnection(static_cast<HSteamNetConnection>(conn), reason, nullptr, linger);
    }

    void close_listen_socket(ListenHandle sock) override
    {
        if (sock == invalid_listen_handle)
            return;
        SteamNetworkingSockets()->CloseListenSocket(static_cast<HSteamListenSocket>(sock));
    }

    SendResult send_message(ConnHandle conn, std::span<const std::uint8_t> bytes, bool reliable) override
    {
        if (conn == invalid_conn_handle)
            return SendResult::failed;
        const int flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle;
        const auto result = SteamNetworkingSockets()->SendMessageToConnection(
                   static_cast<HSteamNetConnection>(conn), bytes.data(),
                   static_cast<uint32>(bytes.size()), flags, nullptr);
        if (result == k_EResultLimitExceeded)
            return SendResult::limit_exceeded;
        return result == k_EResultOK ? SendResult::sent : SendResult::failed;
    }

    bool receive_message(ConnHandle conn, TransportPacket& out, std::size_t max_bytes) override
    {
        out.bytes.clear();
        out.reliable = false;
        if (conn == invalid_conn_handle)
            return false;
        SteamNetworkingMessage_t* message = nullptr;
        if (SteamNetworkingSockets()->ReceiveMessagesOnConnection(
                static_cast<HSteamNetConnection>(conn), &message, 1) < 1 || !message)
            return false;
        if (message->m_cbSize > 0 && static_cast<std::size_t>(message->m_cbSize) <= max_bytes)
        {
            const auto* begin = static_cast<const std::uint8_t*>(message->m_pData);
            out.bytes.assign(begin, begin + message->m_cbSize);
        }
        out.reliable = (message->m_nFlags & k_nSteamNetworkingSend_Reliable) != 0;
        message->Release();
        return true;
    }

    bool query_pending_reliable(ConnHandle conn, std::size_t& out_pending_bytes) override
    {
        out_pending_bytes = 0;
        SteamNetConnectionRealTimeStatus_t status{};
        if (SteamNetworkingSockets()->GetConnectionRealTimeStatus(
                static_cast<HSteamNetConnection>(conn), &status, 0, nullptr) != k_EResultOK)
            return false;
        out_pending_bytes = static_cast<std::size_t>(
            std::max(0, status.m_cbPendingReliable) + std::max(0, status.m_cbSentUnackedReliable));
        return true;
    }

    void apply_net_sim(const TransportNetSim& cfg) override
    {
        auto* utils = SteamNetworkingUtils();
        if (!utils)
            return;
        const int send_lag = cfg.lag_ms / 2;
        const int recv_lag = cfg.lag_ms - send_lag;
        utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketLag_Send, send_lag);
        utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketLag_Recv, recv_lag);
        utils->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Send, cfg.loss_pct);
        utils->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketLoss_Recv, 0.f);
        utils->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketReorder_Send, cfg.reorder_pct);
        utils->SetGlobalConfigValueFloat(k_ESteamNetworkingConfig_FakePacketReorder_Recv, 0.f);
        utils->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_FakePacketReorder_Time,
            cfg.reorder_pct > 0.f ? cfg.reorder_ms : 0);
    }

    void poll(std::vector<TransportStatusEvent>& out_events) override
    {
        if (!initialized_)
            return;
        SteamNetworkingSockets()->RunCallbacks();
        if (!events_.empty())
        {
            out_events.insert(out_events.end(), events_.begin(), events_.end());
            events_.clear();
        }
    }

private:
    bool initialized_ = false;
    std::vector<TransportStatusEvent> events_;
};
} // namespace

bool parse_ipv4_port(std::string_view text, std::uint32_t& out_ipv4_host_order, std::uint16_t& out_port)
{
    if (text.empty() || text.size() > 21)
        return false;
    std::uint32_t address = 0;
    const char* cursor = text.data();
    const char* const end = cursor + text.size();
    for (int i = 0; i < 4; ++i)
    {
        const char separator = i == 3 ? ':' : '.';
        std::uint8_t octet = 0;
        const auto [next, error] = std::from_chars(cursor, end, octet);
        if (error != std::errc{} || next == end || *next != separator)
            return false;
        address = (address << 8) | octet;
        cursor = next + 1;
    }

    std::uint16_t port = 0;
    const auto [next, error] = std::from_chars(cursor, end, port);
    if (error != std::errc{} || next != end || port == 0)
        return false;
    out_ipv4_host_order = address;
    out_port = port;
    return true;
}

std::optional<std::uint64_t> parse_steam_id64(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
        text.remove_suffix(1);
    if (text.size() != 17)
        return std::nullopt;
    std::uint64_t value = 0;
    const auto [next, err] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (err != std::errc{} || next != text.data() + text.size())
        return std::nullopt;
    constexpr std::uint64_t min_individual_steamid64 = 76561197960265728ULL;
    constexpr std::uint64_t max_individual_steamid64 = 76561202255233023ULL;
    if (value < min_individual_steamid64 || value > max_individual_steamid64)
        return std::nullopt;
    return value;
}

std::optional<std::uint64_t> parse_steam_connect_arg(std::string_view text)
{
    if (const auto direct = parse_steam_id64(text))
        return direct;

    std::size_t pos = 0;
    constexpr std::string_view marker = "+connect";
    while ((pos = text.find(marker, pos)) != std::string_view::npos)
    {
        const bool start_ok = (pos == 0) || text[pos - 1] == ' ' || text[pos - 1] == '\t' || text[pos - 1] == '"';
        std::size_t after = pos + marker.size();
        const bool sep_ok = (after < text.size()) && (text[after] == ' ' || text[after] == '\t' || text[after] == '=');
        pos = after;
        if (!start_ok || !sep_ok)
            continue;
        while (after < text.size() && (text[after] == ' ' || text[after] == '\t' || text[after] == '=' || text[after] == '"'))
            ++after;
        std::size_t end = after;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9')
            ++end;
        if (const auto id = parse_steam_id64(text.substr(after, end - after)))
            return id;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> parse_steam_lobby_arg(std::string_view text)
{
    std::size_t pos = 0;
    constexpr std::string_view marker = "+connect_lobby";
    while ((pos = text.find(marker, pos)) != std::string_view::npos)
    {
        const bool start_ok = (pos == 0) || text[pos - 1] == ' ' || text[pos - 1] == '\t' || text[pos - 1] == '"';
        std::size_t after = pos + marker.size();
        const bool sep_ok = (after < text.size()) && (text[after] == ' ' || text[after] == '\t' || text[after] == '=');
        pos = after;
        if (!start_ok || !sep_ok)
            continue;
        while (after < text.size() && (text[after] == ' ' || text[after] == '\t' || text[after] == '=' || text[after] == '"'))
            ++after;
        std::size_t end = after;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9')
            ++end;
        const std::string_view digits = text.substr(after, end - after);
        if (digits.size() < 10)
            continue;
        std::uint64_t value = 0;
        const auto [next, err] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
        if (err == std::errc{} && next == digits.data() + digits.size() && value != 0)
            return value;
    }
    return std::nullopt;
}

std::unique_ptr<ITransport> create_gns_transport(std::string& out_error)
{
    auto transport = std::make_unique<GnsTransport>();
    if (!transport->init(out_error))
        return nullptr;
    return transport;
}
} // namespace xrr
