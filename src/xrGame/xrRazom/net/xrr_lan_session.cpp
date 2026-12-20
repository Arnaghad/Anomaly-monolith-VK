#include "xrr_lan_session.h"

#include <algorithm>
#include <array>
#include <charconv>

namespace xrr
{
namespace
{
LanSession* active_session = nullptr;
constexpr auto handshake_timeout = std::chrono::seconds(10);
constexpr auto world_rows_timeout = std::chrono::seconds(30);
constexpr int disconnected = k_ESteamNetConnectionEnd_App_Min;
constexpr int failure = k_ESteamNetConnectionEnd_AppException_Min;
constexpr int busy = failure + 1;
constexpr int world_rows_failed = failure + 2;
constexpr int first_hello_error = failure + 16;
constexpr std::array accepted{static_cast<std::uint8_t>(MessageType::HELLO_ACCEPTED)};
constexpr std::array character_accepted{static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_ACCEPTED)};
constexpr std::array<std::uint8_t, 25> lobby_show_start{
    static_cast<std::uint8_t>(MessageType::SHOW_START),
    0, 0, // No level name while preparing a character in the lobby.
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, // Level and game vertex IDs.
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // Spawn position.
    0, 1, // Story flags and economy tier.
};

bool valid_faction(std::string_view faction)
{
    return std::ranges::find(lobby_factions, faction) != std::end(lobby_factions);
}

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
    if (reason == world_rows_failed)
        return "xrRazom world snapshot transfer failed";
    if (reason == disconnected)
        return "xrRazom LAN connection closed";
    return "xrRazom LAN connection lost";
}

bool send_reliable(HSteamNetConnection connection, std::span<const std::uint8_t> bytes)
{
    return SteamNetworkingSockets()->SendMessageToConnection(connection, bytes.data(),
        static_cast<uint32>(bytes.size()), k_nSteamNetworkingSend_ReliableNoNagle, nullptr) == k_EResultOK;
}

bool send_unreliable(HSteamNetConnection connection, std::span<const std::uint8_t> bytes)
{
    return SteamNetworkingSockets()->SendMessageToConnection(connection, bytes.data(),
        static_cast<uint32>(bytes.size()), k_nSteamNetworkingSend_UnreliableNoNagle, nullptr) == k_EResultOK;
}

constexpr std::size_t max_buffered_player_states = 16;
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
    character_state_ = CharacterState::unavailable;
    peer_id_ = 0;
    faction_.clear();
    reset_world_rows();
}

void LanSession::drop(std::string reason, int close_reason, bool linger)
{
    if (connection_ != k_HSteamNetConnection_Invalid)
        SteamNetworkingSockets()->CloseConnection(connection_, close_reason, nullptr, linger);
    connection_ = k_HSteamNetConnection_Invalid;
    remote_close_.reset();
    character_state_ = CharacterState::unavailable;
    peer_id_ = 0;
    faction_.clear();
    reset_world_rows();
    error_ = std::move(reason);
    if (is_host())
        state_ = State::listening;
    else
        release_transport();
}

void LanSession::reset_world_rows()
{
    world_rows_state_ = WorldRowsState::waiting;
    world_rows_receiver_ = {};
    world_rows_out_.reset();
    world_rows_in_.reset();
    world_create_out_.reset();
    load_level_in_.reset();
    world_create_in_.reset();
    lease_refill_in_.reset();
    lease_grant_in_.reset();
    client_ready_in_.reset();
    join_bulk_complete_in_ = false;
    peer_live_in_ = false;
    player_states_in_.clear();
    player_equipped_in_.reset();
    player_died_in_ = false;
    load_level_seen_ = false;
    world_create_seen_ = false;
    world_rows_chunk_ = 0;
}

bool LanSession::send_world_rows(PackedWorldRows cut)
{
    if (!is_host() || character_state_ != CharacterState::selected || world_rows_state_ != WorldRowsState::waiting ||
        cut.packed.empty() || cut.packed.size() > max_packed_world_rows_size ||
        cut.raw_size < 12 || cut.raw_size > max_world_rows_size)
        return false;

    if (!send_reliable(connection_, world_rows_begin()))
        return false;
    world_rows_out_ = std::move(cut);
    world_rows_state_ = WorldRowsState::sending;
    deadline_ = Clock::now() + world_rows_timeout;
    return true;
}

bool LanSession::send_world_join(const LoadLevelTarget& target, PackedWorldRows cut, const WorldCreateBundle& create)
{
    if (!is_host() || state_ != State::connected || character_state_ != CharacterState::selected ||
        world_rows_state_ != WorldRowsState::waiting)
        return false;
    const auto load_level_wire = encode_load_level(target);
    auto world_create_wire = encode_world_create(create);
    if (!load_level_wire || !world_create_wire)
        return false;
    if (!send_reliable(connection_, *load_level_wire))
        return false;
    world_create_out_ = std::move(*world_create_wire);
    if (!send_world_rows(std::move(cut)))
    {
        world_create_out_.reset();
        return false;
    }
    return true;
}

bool LanSession::send_lease_grant(std::span<const std::uint16_t> ids)
{
    if (!is_host() || state_ != State::connected)
        return false;
    const auto wire = encode_id_lease_grant(ids);
    return wire && send_reliable(connection_, *wire);
}

bool LanSession::send_lease_refill(std::uint16_t wanted)
{
    if (is_host() || state_ != State::connected || wanted == 0 || wanted > id_lease_max_grant)
        return false;
    return send_reliable(connection_, encode_id_lease_refill({local_hello_.player_id, wanted}));
}

bool LanSession::send_client_ready(const ClientReady& ready)
{
    if (is_host() || state_ != State::connected || ready.player_id != local_hello_.player_id)
        return false;
    const auto wire = encode_client_ready(ready);
    return wire && send_reliable(connection_, *wire);
}

bool LanSession::send_join_bulk_complete()
{
    if (!is_host() || state_ != State::connected)
        return false;
    return send_reliable(connection_, encode_join_bulk_complete());
}

bool LanSession::send_peer_live()
{
    if (is_host() || state_ != State::connected)
        return false;
    return send_reliable(connection_, encode_peer_live());
}

bool LanSession::send_player_state(const PlayerState& state, bool reliable)
{
    if (state_ != State::connected || state.player_id != local_hello_.player_id)
        return false;
    const auto wire = encode_player_state(state);
    if (!wire)
        return false;
    return reliable ? send_reliable(connection_, *wire) : send_unreliable(connection_, *wire);
}

bool LanSession::send_player_equipped(const PlayerEquipped& equipped)
{
    if (state_ != State::connected || equipped.player_id != local_hello_.player_id)
        return false;
    const auto wire = encode_player_equipped(equipped);
    return wire && send_reliable(connection_, *wire);
}

bool LanSession::send_player_died()
{
    if (state_ != State::connected)
        return false;
    const auto wire = encode_player_died(local_hello_.player_id);
    return wire && send_reliable(connection_, *wire);
}

void LanSession::pump_world_rows()
{
    SteamNetConnectionRealTimeStatus_t status{};
    if (SteamNetworkingSockets()->GetConnectionRealTimeStatus(connection_, &status, 0, nullptr) != k_EResultOK)
    {
        fail_world_rows("Cannot query the xrRazom world snapshot connection");
        return;
    }
    // Keep headroom beneath GNS's default 512 KiB send buffer, including retransmissions.
    if (status.m_cbPendingReliable + status.m_cbSentUnackedReliable > 128 * 1024)
        return;

    const auto packed = std::span(world_rows_out_->packed);
    for (int i = 0; i < 4; ++i)
    {
        const auto offset = static_cast<std::size_t>(world_rows_chunk_) * world_rows_chunk_size;
        if (offset >= packed.size())
        {
            if (!send_reliable(connection_, world_rows_end(*world_rows_out_, world_rows_chunk_)))
                fail_world_rows("Cannot send xrRazom WORLD_ROWS END");
            else
            {
                world_rows_out_.reset();
                if (world_create_out_)
                {
                    const auto create_wire = std::move(*world_create_out_);
                    world_create_out_.reset();
                    if (!send_reliable(connection_, create_wire))
                    {
                        fail_world_rows("Cannot send xrRazom WORLD_CREATE");
                        return;
                    }
                }
                world_rows_state_ = WorldRowsState::sent;
            }
            return;
        }

        const auto bytes = packed.subspan(offset, std::min(world_rows_chunk_size, packed.size() - offset));
        if (!send_reliable(connection_, world_rows_chunk(world_rows_chunk_, bytes)))
        {
            fail_world_rows("Cannot send an xrRazom WORLD_ROWS chunk");
            return;
        }
        ++world_rows_chunk_;
        deadline_ = Clock::now() + world_rows_timeout;
    }
}

void LanSession::receive_world_rows(std::span<const std::uint8_t> packet)
{
    if (is_host() || character_state_ != CharacterState::selected ||
        (world_rows_state_ != WorldRowsState::waiting && world_rows_state_ != WorldRowsState::receiving))
    {
        fail_world_rows("Unexpected xrRazom world snapshot");
        return;
    }
    auto result = world_rows_receiver_.receive(packet);
    if (!result)
    {
        fail_world_rows(result.error());
        return;
    }
    world_rows_in_ = std::move(*result);
    world_rows_state_ = world_rows_in_ ? WorldRowsState::received : WorldRowsState::receiving;
    deadline_ = Clock::now() + world_rows_timeout;
}

std::optional<LoadLevelTarget> LanSession::take_load_level()
{
    return std::exchange(load_level_in_, std::nullopt);
}

std::optional<PackedWorldRows> LanSession::take_world_rows()
{
    return std::exchange(world_rows_in_, std::nullopt);
}

std::optional<WorldCreateBundle> LanSession::take_world_create()
{
    return std::exchange(world_create_in_, std::nullopt);
}

std::optional<IdLeaseRefill> LanSession::take_lease_refill()
{
    return std::exchange(lease_refill_in_, std::nullopt);
}

std::optional<std::vector<std::uint16_t>> LanSession::take_lease_grant()
{
    return std::exchange(lease_grant_in_, std::nullopt);
}

std::optional<ClientReady> LanSession::take_client_ready()
{
    return std::exchange(client_ready_in_, std::nullopt);
}

bool LanSession::take_join_bulk_complete()
{
    return std::exchange(join_bulk_complete_in_, false);
}

bool LanSession::take_peer_live()
{
    return std::exchange(peer_live_in_, false);
}

std::vector<PlayerState> LanSession::take_player_states()
{
    std::vector<PlayerState> result;
    result.reserve(player_states_in_.size());
    for (auto& entry : player_states_in_)
        result.push_back(std::move(entry.state));
    player_states_in_.clear();
    return result;
}

std::optional<PlayerEquipped> LanSession::take_player_equipped()
{
    return std::exchange(player_equipped_in_, std::nullopt);
}

bool LanSession::take_player_died()
{
    return std::exchange(player_died_in_, false);
}

void LanSession::fail_world_rows(std::string_view reason)
{
    if (state_ == State::connected)
        drop(std::string(reason), world_rows_failed);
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
        deadline_ = Clock::now() + handshake_timeout;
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
        if (send_reliable(connection_, accepted) && send_reliable(connection_, lobby_show_start))
        {
            peer_id_ = peer->player_id;
            state_ = State::connected;
            character_state_ = CharacterState::choosing;
        }
        else
            drop("Cannot open xrRazom character selection", failure);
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

bool LanSession::select_character(std::string_view faction)
{
    if (is_host() || character_state_ != CharacterState::choosing || !valid_faction(faction))
        return false;

    WireWriter packet;
    packet.u8(static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_SELECT));
    packet.u64(local_hello_.player_id);
    packet.string(faction);
    packet.u32(0); // Starting money will be assigned by the host world.
    packet.u16(0); // No client-supplied items in the lobby.
    const auto bytes = std::move(packet).take();
    if (!send_reliable(connection_, bytes))
        return false;
    faction_ = faction;
    character_state_ = CharacterState::submitting;
    deadline_ = Clock::now() + handshake_timeout;
    return true;
}

bool LanSession::receive_character(std::span<const std::uint8_t> packet)
{
    if (!is_host())
    {
        if (character_state_ == CharacterState::unavailable && std::ranges::equal(packet, lobby_show_start))
            character_state_ = CharacterState::choosing;
        else if (character_state_ == CharacterState::submitting && std::ranges::equal(packet, character_accepted))
            character_state_ = CharacterState::selected;
        else
            return false;
        return true;
    }

    WireReader selection(packet);
    if (character_state_ != CharacterState::choosing ||
        selection.u8() != static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_SELECT) ||
        selection.u64() != peer_id_)
        return false;
    const auto faction = selection.string();
    if (!valid_faction(faction) || selection.u32() != 0 || selection.u16() != 0 || !selection.finished())
        return false;
    if (!send_reliable(connection_, character_accepted))
    {
        drop("Cannot confirm xrRazom character selection", failure);
        return true;
    }
    faction_ = faction;
    character_state_ = CharacterState::selected;
    return true;
}

void LanSession::receive(std::span<const std::uint8_t> packet, bool reliable)
{
    if (packet.empty() || !accepts_message(is_host() ? Role::host : Role::peer, packet.front()))
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    const auto packet_type = static_cast<MessageType>(packet.front());
    if (!reliable && packet_type != MessageType::PLAYER_STATE)
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (state_ == State::connected)
    {
        const auto type = packet_type;
        if (type == MessageType::LOAD_LEVEL)
        {
            if (is_host() || character_state_ != CharacterState::selected ||
                world_rows_state_ != WorldRowsState::waiting || load_level_seen_)
            {
                fail_world_rows("Unexpected xrRazom LOAD_LEVEL message");
                return;
            }
            auto target = decode_load_level(packet);
            if (!target)
            {
                fail_world_rows(target.error());
                return;
            }
            load_level_in_ = std::move(*target);
            load_level_seen_ = true;
            deadline_ = Clock::now() + world_rows_timeout;
        }
        else if (type == MessageType::WORLD_ROWS)
            receive_world_rows(packet);
        else if (type == MessageType::WORLD_CREATE)
        {
            if (is_host() || character_state_ != CharacterState::selected)
            {
                fail_world_rows("Unexpected xrRazom WORLD_CREATE message");
                return;
            }
            if (world_rows_state_ != WorldRowsState::received || world_create_seen_)
            {
                fail_world_rows("WORLD_CREATE arrived before a complete WORLD_ROWS snapshot");
                return;
            }
            auto bundle = decode_world_create(packet);
            if (!bundle)
            {
                fail_world_rows(bundle.error());
                return;
            }
            world_create_in_ = std::move(*bundle);
            world_create_seen_ = true;
        }
        else if (type == MessageType::ID_LEASE_REFILL)
        {
            if (!is_host() || world_rows_state_ != WorldRowsState::sent)
            {
                drop("Unexpected xrRazom ID_LEASE_REFILL message", reason_code(HelloError::unexpected_message));
                return;
            }
            auto refill = decode_id_lease_refill(packet);
            if (!refill)
            {
                drop(refill.error(), reason_code(HelloError::unexpected_message));
                return;
            }
            lease_refill_in_ = *refill;
        }
        else if (type == MessageType::ID_LEASE_GRANT)
        {
            if (is_host() || !world_create_seen_)
            {
                drop("Unexpected xrRazom ID_LEASE_GRANT message", reason_code(HelloError::unexpected_message));
                return;
            }
            auto grant = decode_id_lease_grant(packet);
            if (!grant)
            {
                drop(grant.error(), reason_code(HelloError::unexpected_message));
                return;
            }
            lease_grant_in_ = std::move(*grant);
        }
        else if (type == MessageType::CLIENT_READY)
        {
            if (!is_host())
            {
                drop("Unexpected xrRazom CLIENT_READY message", reason_code(HelloError::unexpected_message));
                return;
            }
            if (auto ready = decode_client_ready(packet); ready && ready->player_id == peer_id_)
                client_ready_in_ = std::move(*ready);
        }
        else if (type == MessageType::JOIN_BULK_COMPLETE)
        {
            if (is_host() || !decode_join_bulk_complete(packet))
            {
                drop("Unexpected xrRazom JOIN_BULK_COMPLETE message", reason_code(HelloError::unexpected_message));
                return;
            }
            join_bulk_complete_in_ = true;
        }
        else if (type == MessageType::PEER_LIVE)
        {
            if (!is_host() || !decode_peer_live(packet))
            {
                drop("Unexpected xrRazom PEER_LIVE message", reason_code(HelloError::unexpected_message));
                return;
            }
            peer_live_in_ = true;
        }
        else if (type == MessageType::PLAYER_STATE)
        {
            auto state = decode_player_state(packet);
            if (!state)
                return;
            if (is_host())
            {
                if (state->player_id != peer_id_)
                    return;
            }
            else if (peer_id_ == 0)
            {
                peer_id_ = state->player_id;
            }
            else if (state->player_id != peer_id_)
            {
                return;
            }
            if (player_states_in_.size() >= max_buffered_player_states)
            {
                const auto drop_it = std::ranges::find_if(player_states_in_,
                    [](const BufferedPlayerState& entry) { return !entry.reliable; });
                if (drop_it != player_states_in_.end())
                    player_states_in_.erase(drop_it);
                else if (!reliable)
                    return;
                else
                    player_states_in_.erase(player_states_in_.begin());
            }
            player_states_in_.push_back({std::move(*state), reliable});
        }
        else if (type == MessageType::PLAYER_EQUIPPED)
        {
            auto equipped = decode_player_equipped(packet);
            if (!equipped)
                return;
            if (is_host())
            {
                if (equipped->player_id != peer_id_)
                    return;
            }
            else if (peer_id_ == 0)
            {
                peer_id_ = equipped->player_id;
            }
            else if (equipped->player_id != peer_id_)
            {
                return;
            }
            player_equipped_in_ = std::move(*equipped);
        }
        else if (type == MessageType::PLAYER_DIED)
        {
            auto player_id = decode_player_died(packet);
            if (!player_id)
                return;
            if (is_host())
            {
                if (*player_id != peer_id_)
                    return;
            }
            else if (peer_id_ == 0)
            {
                peer_id_ = *player_id;
            }
            else if (*player_id != peer_id_)
            {
                return;
            }
            player_died_in_ = true;
        }
        else if (!receive_character(packet))
            drop("Unexpected xrRazom character selection message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (state_ != State::checking)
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
    else if (character_state_ == CharacterState::submitting && Clock::now() >= deadline_)
        drop("xrRazom character selection timed out", failure);
    else if ((world_rows_state_ == WorldRowsState::sending || world_rows_state_ == WorldRowsState::receiving) &&
        Clock::now() >= deadline_)
        fail_world_rows("xrRazom world snapshot transfer timed out");
    else if (world_rows_state_ == WorldRowsState::sending)
        pump_world_rows();
}
}
