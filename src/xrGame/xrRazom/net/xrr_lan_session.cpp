#include "xrr_lan_session.h"

#include <array>
#include <charconv>

namespace xrr
{
namespace
{
LanSession* active_session = nullptr;
constexpr auto handshake_timeout = std::chrono::seconds(10);
constexpr int disconnected = k_ESteamNetConnectionEnd_App_Min;
constexpr int failure = k_ESteamNetConnectionEnd_AppException_Min;
constexpr int busy = failure + 1;
constexpr int first_hello_error = failure + 16;
constexpr std::array accepted{static_cast<std::uint8_t>(MessageType::HELLO_ACCEPTED)};

bool parse_address(std::string_view text, SteamNetworkingIPAddr& result)
{
    const char* cursor = text.data();
    const char* const end = cursor + text.size();
    std::uint32_t address = 0;
    for (const char separator : {'.', '.', '.', ':'})
    {
        std::uint8_t octet;
        const auto [next, error] = std::from_chars(cursor, end, octet);
        if (error != std::errc{} || next == end || *next != separator)
            return false;
        address = (address << 8) | octet;
        cursor = next + 1;
    }

    std::uint16_t port;
    const auto [next, error] = std::from_chars(cursor, end, port);
    if (error != std::errc{} || next != end || port == 0)
        return false;
    result.SetIPv4(address, port);
    return true;
}

int reason_code(HelloError error)
{
    return first_hello_error + static_cast<int>(error);
}

std::string rejection_text(int reason)
{
    if (reason >= first_hello_error && reason <= reason_code(HelloError::duplicate_player_id))
        return std::string(hello_error_text(static_cast<HelloError>(reason - first_hello_error)));
    if (reason == busy)
        return "xrRazom LAN session is full";
    if (reason == disconnected)
        return "xrRazom LAN connection closed";
    return "xrRazom LAN connection lost";
}

bool send_reliable(HSteamNetConnection connection, std::span<const std::uint8_t> bytes)
{
    return SteamNetworkingSockets()->SendMessageToConnection(connection, bytes.data(),
        static_cast<uint32>(bytes.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr) == k_EResultOK;
}
}

LanSession::~LanSession()
{
    stop();
}

bool LanSession::host(std::string_view address, const Hello& hello)
{
    return start(address, hello, true);
}

bool LanSession::join(std::string_view address, const Hello& hello)
{
    return start(address, hello, false);
}

bool LanSession::start(std::string_view address, const Hello& hello, bool hosting)
{
    if (active_session)
    {
        error_ = "Close the current xrRazom LAN session first";
        return false;
    }

    stop();
    SteamNetworkingIPAddr ip{};
    if (address.empty() || address.size() > 21 || !parse_address(address, ip))
    {
        error_ = "Expected an IPv4 address and port";
        return false;
    }
    auto packet = encode_hello(hello);
    if (!packet)
    {
        error_ = hello_error_text(packet.error());
        return false;
    }
    SteamNetworkingErrMsg diagnostic;
    if (!GameNetworkingSockets_Init(nullptr, diagnostic))
    {
        error_ = diagnostic;
        return false;
    }
    active_session = this;
    local_hello_ = hello;
    outgoing_hello_ = std::move(*packet);

    SteamNetworkingConfigValue_t options[2];
    options[0].SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged,
        reinterpret_cast<void*>(status_callback));
    options[1].SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
    auto* sockets = SteamNetworkingSockets();
    if (hosting)
    {
        listener_ = sockets->CreateListenSocketIP(ip, 2, options);
        if (is_host())
        {
            state_ = State::listening;
            return true;
        }
    }
    else
    {
        connection_ = sockets->ConnectByIPAddress(ip, 2, options);
        if (connection_ != k_HSteamNetConnection_Invalid)
        {
            state_ = State::connecting;
            deadline_ = Clock::now() + handshake_timeout;
            return true;
        }
    }
    release_transport();
    error_ = hosting ? "Cannot open the xrRazom LAN port" : "Cannot start the xrRazom LAN connection";
    return false;
}

void LanSession::release_transport()
{
    if (active_session != this)
        return;
    auto* sockets = SteamNetworkingSockets();
    if (connection_ != k_HSteamNetConnection_Invalid)
        sockets->CloseConnection(connection_, disconnected, nullptr, false);
    if (is_host())
        sockets->CloseListenSocket(listener_);
    connection_ = k_HSteamNetConnection_Invalid;
    listener_ = k_HSteamListenSocket_Invalid;
    active_session = nullptr;
    GameNetworkingSockets_Kill();
    state_ = State::idle;
}

void LanSession::stop()
{
    release_transport();
    error_.clear();
    diff_.reset();
    remote_close_.reset();
    local_hello_ = {};
    outgoing_hello_.clear();
}

void LanSession::drop(std::string reason, int close_reason, bool linger)
{
    if (connection_ != k_HSteamNetConnection_Invalid)
        SteamNetworkingSockets()->CloseConnection(connection_, close_reason, nullptr, linger);
    connection_ = k_HSteamNetConnection_Invalid;
    remote_close_.reset();
    error_ = std::move(reason);
    if (is_host())
        state_ = State::listening;
    else
        release_transport();
}

void LanSession::status_callback(SteamNetConnectionStatusChangedCallback_t* event)
{
    if (active_session)
        active_session->on_status(*event);
}

void LanSession::on_status(const SteamNetConnectionStatusChangedCallback_t& event)
{
    auto* sockets = SteamNetworkingSockets();
    if (event.m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting &&
        is_host() && event.m_info.m_hListenSocket == listener_)
    {
        if (connection_ != k_HSteamNetConnection_Invalid)
        {
            sockets->CloseConnection(event.m_hConn, busy, nullptr, false);
            return;
        }
        if (sockets->AcceptConnection(event.m_hConn) != k_EResultOK)
        {
            sockets->CloseConnection(event.m_hConn, failure, nullptr, false);
            error_ = "Cannot accept the incoming xrRazom LAN connection";
            return;
        }
        connection_ = event.m_hConn;
        deadline_ = Clock::now() + handshake_timeout;
        error_.clear();
        state_ = State::checking;
        return;
    }
    if (event.m_hConn != connection_)
        return;

    if (event.m_info.m_eState == k_ESteamNetworkingConnectionState_Connected && !is_host())
    {
        state_ = State::checking;
        if (!send_reliable(connection_, outgoing_hello_))
            remote_close_ = failure;
    }
    if (event.m_info.m_eState == k_ESteamNetworkingConnectionState_ClosedByPeer ||
        event.m_info.m_eState == k_ESteamNetworkingConnectionState_ProblemDetectedLocally)
        remote_close_ = event.m_info.m_eEndReason;
}

void LanSession::accept_hello(std::span<const std::uint8_t> packet)
{
    const auto peer = decode_hello(packet);
    const auto mismatch = peer ? check_hello(local_hello_, *peer) : std::optional{peer.error()};
    if (!mismatch)
    {
        if (send_reliable(connection_, accepted))
            state_ = State::connected;
        else
            drop("Cannot acknowledge the xrRazom handshake", failure);
        return;
    }

    std::expected<WireBytes, HelloError> message = std::unexpected(*mismatch);
    if (*mismatch == HelloError::config_mismatch)
        message = encode_hello_mods_diff({DiffKind::config_rejected, local_hello_.config_files});
    else if (*mismatch == HelloError::world_mismatch)
        message = encode_hello_mods_diff({DiffKind::world_rejected, {}, local_hello_.world_crc});

    const bool sent_diff = message && send_reliable(connection_, *message);
    drop(std::string(hello_error_text(*mismatch)), reason_code(*mismatch), sent_diff);
}

void LanSession::receive(std::span<const std::uint8_t> packet, bool reliable)
{
    if (state_ != State::checking || !reliable || packet.empty() ||
        !accepts_message(is_host() ? Role::host : Role::peer, packet.front()))
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (is_host())
    {
        accept_hello(packet);
        return;
    }
    if (packet.size() == accepted.size() && packet.front() == accepted.front())
    {
        state_ = State::connected;
        return;
    }
    auto diagnostic = decode_hello_mods_diff(packet);
    if (diagnostic && !diff_)
        diff_ = std::move(*diagnostic);
    else
        drop("Unexpected xrRazom handshake response", reason_code(HelloError::unexpected_message));
}

void LanSession::poll()
{
    if (active_session != this)
        return;
    auto* sockets = SteamNetworkingSockets();
    sockets->RunCallbacks();
    for (int i = 0; i < 8 && connection_ != k_HSteamNetConnection_Invalid; ++i)
    {
        SteamNetworkingMessage_t* message = nullptr;
        const int count = sockets->ReceiveMessagesOnConnection(connection_, &message, 1);
        if (count < 1)
            break;
        // Release GNS memory before a handler can tear down the transport.
        const auto* begin = static_cast<const std::uint8_t*>(message->m_pData);
        WireBytes bytes;
        if (message->m_cbSize > 0 && static_cast<std::size_t>(message->m_cbSize) <= max_wire_message_size)
            bytes.assign(begin, begin + message->m_cbSize);
        const bool reliable = (message->m_nFlags & k_nSteamNetworkingSend_Reliable) != 0;
        message->Release();
        receive(bytes, reliable);
    }
    if (remote_close_)
        drop(rejection_text(*remote_close_), disconnected);
    else if ((state_ == State::connecting || state_ == State::checking) && Clock::now() >= deadline_)
        drop("xrRazom handshake timed out", failure);
}
}
