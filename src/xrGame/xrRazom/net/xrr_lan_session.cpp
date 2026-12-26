#include "xrr_lan_session.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace xrr
{
namespace
{
constexpr auto handshake_timeout = std::chrono::seconds(10);
constexpr auto world_rows_timeout = std::chrono::seconds(30);
constexpr int disconnected = conn_end_app_disconnected;
constexpr int failure = conn_end_app_exception_min;
constexpr int busy = failure + 1;
constexpr int world_rows_failed = failure + 2;
constexpr int world_fixtures_failed = failure + 3;
constexpr int creature_sync_failed = failure + 4;
constexpr int item_sync_failed = failure + 5;
constexpr int env_sync_failed = failure + 6;
constexpr int send_overflow = failure + 7;
constexpr int first_hello_error = failure + 16;

WireBytes encode_hello_accepted(std::uint64_t host_id, std::string_view host_nickname, HostRules rules)
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::HELLO_ACCEPTED));
    writer.u64(host_id);
    writer.string(host_nickname);
    writer.u8(rules.flags());
    writer.u8(rules.clamped_voice_range());
    return std::move(writer).take();
}

std::uint64_t voice_steady_ms()
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

constexpr std::size_t max_buffered_voice_packets = 256u;

bool valid_faction(std::string_view faction)
{
    return std::ranges::find(lobby_factions, faction) != std::end(lobby_factions);
}

bool valid_section_name(std::string_view section)
{
    if (section.empty() || section.size() > max_character_item_section_len)
        return false;
    for (unsigned char c : section)
    {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

bool valid_icon_name(std::string_view icon)
{
    if (icon.size() > max_character_icon_len)
        return false;
    for (unsigned char c : icon)
    {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '\\' || c == '/' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

bool valid_show_start(const ShowStartInfo& info)
{
    return info.level_name.size() <= 128 &&
        info.level_name.find('\0') == std::string::npos &&
        (info.faction.empty() || valid_faction(info.faction)) &&
        info.difficulty >= 1 && info.difficulty <= 3 &&
        info.economy >= 1 && info.economy <= 3 &&
        info.mode_flags <= show_start_mode_mask;
}

WireBytes encode_show_start(const ShowStartInfo& info)
{
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::SHOW_START));
    w.string(info.level_name);
    w.string(info.faction);
    w.u8(info.difficulty);
    w.u8(info.economy);
    w.u16(info.mode_flags);
    w.u8(info.hardcore_lives);
    w.u16(info.hardcore_regen_hrs);
    w.u16(info.timer_minutes);
    return std::move(w).take();
}

std::optional<ShowStartInfo> decode_show_start(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::SHOW_START))
        return std::nullopt;
    ShowStartInfo info;
    info.level_name = r.string();
    info.faction = r.string();
    info.difficulty = r.u8();
    info.economy = r.u8();
    info.mode_flags = r.u16();
    info.hardcore_lives = r.u8();
    info.hardcore_regen_hrs = r.u16();
    info.timer_minutes = r.u16();
    if (!r.finished() || !valid_show_start(info))
        return std::nullopt;
    return info;
}

WireBytes encode_character_accepted(std::uint8_t status, std::string_view error_key)
{
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_ACCEPTED));
    w.u8(status);
    w.string(error_key);
    return std::move(w).take();
}

struct CharacterAcceptedMsg
{
    std::uint8_t status = 0;
    std::string error_key;
};

std::optional<CharacterAcceptedMsg> decode_character_accepted(std::span<const std::uint8_t> packet)
{
    WireReader r(packet);
    if (r.u8() != static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_ACCEPTED))
        return std::nullopt;
    CharacterAcceptedMsg msg;
    msg.status = r.u8();
    msg.error_key = r.string();
    if (!r.finished() || msg.status > 1 || msg.error_key.size() > 128 ||
        msg.error_key.find('\0') != std::string::npos)
        return std::nullopt;
    return msg;
}

int reason_code(HelloError error)
{
    return first_hello_error + static_cast<int>(error);
}

std::string_view hello_error_key(HelloError error)
{
    switch (error)
    {
    case HelloError::protocol_mismatch: return "ui_xrr_err_protocol_mismatch";
    case HelloError::build_mismatch: return "ui_xrr_err_build_mismatch";
    case HelloError::message_table_mismatch: return "ui_xrr_err_message_table_mismatch";
    case HelloError::config_mismatch: return "ui_xrr_err_config_mismatch";
    case HelloError::task_mismatch: return "ui_xrr_err_task_mismatch";
    case HelloError::world_mismatch: return "ui_xrr_err_world_mismatch";
    case HelloError::invalid_player: return "ui_xrr_err_invalid_player";
    case HelloError::duplicate_player_id: return "ui_xrr_err_duplicate_player_id";
    case HelloError::duplicate_nickname: return "ui_xrr_err_duplicate_nickname";
    case HelloError::malformed:
    case HelloError::unexpected_message: return "ui_xrr_err_handshake";
    }
    return "ui_xrr_err_handshake";
}

std::string_view rejection_key(int reason)
{
    if (reason >= first_hello_error && reason <= reason_code(HelloError::duplicate_nickname))
        return hello_error_key(static_cast<HelloError>(reason - first_hello_error));
    if (reason == busy)
        return "ui_xrr_err_session_full";
    if (reason == world_rows_failed)
        return "ui_xrr_err_world_rows";
    if (reason == world_fixtures_failed || reason == creature_sync_failed ||
        reason == item_sync_failed || reason == env_sync_failed)
        return "ui_xrr_err_sync_failed";
    if (reason == disconnected)
        return "ui_xrr_err_connection_closed";
    return "ui_xrr_err_connection_lost";
}

std::string rejection_text(int reason)
{
    if (reason >= first_hello_error && reason <= reason_code(HelloError::duplicate_nickname))
        return std::string(hello_error_text(static_cast<HelloError>(reason - first_hello_error)));
    if (reason == busy)
        return "xrRazom LAN session is full";
    if (reason == world_rows_failed)
        return "xrRazom world snapshot transfer failed";
    if (reason == world_fixtures_failed)
        return "xrRazom world fixture synchronization failed";
    if (reason == creature_sync_failed)
        return "xrRazom creature synchronization failed";
    if (reason == item_sync_failed)
        return "xrRazom item synchronization failed";
    if (reason == env_sync_failed)
        return "xrRazom environment synchronization failed";
    if (reason == disconnected)
        return "xrRazom LAN connection closed";
    return "xrRazom LAN connection lost";
}

constexpr std::size_t max_buffered_player_states = 32;
constexpr std::size_t max_buffered_player_actions = 256;
constexpr std::size_t max_buffered_fixture_deltas = 1024;
constexpr std::size_t max_buffered_fixture_bytes = 4 * 1024 * 1024;
constexpr std::size_t max_buffered_creature_edges = 2048;
constexpr std::size_t max_buffered_creature_bytes = 8 * 1024 * 1024;
constexpr std::size_t max_buffered_creature_state_bulks = 16;
constexpr std::size_t max_buffered_creature_weapons = 512;
constexpr std::size_t max_buffered_combat_hits = 256;
constexpr std::size_t max_buffered_item_events = 1024;
constexpr std::size_t max_buffered_item_bytes = 8 * 1024 * 1024;
constexpr std::size_t max_buffered_info_events = 1024;
constexpr std::size_t max_buffered_interact_events = 2048;
constexpr std::size_t max_buffered_logic_sections = 1024;
constexpr std::size_t max_buffered_task_events = 1024;
constexpr std::size_t max_buffered_world_mdata = 64;
constexpr std::size_t max_buffered_world_mdata_bytes = 1024 * 1024;
constexpr std::size_t max_buffered_chat_messages = 64;
} // namespace

LanSession::~LanSession()
{
    stop();
}

ITransport* LanSession::active_transport()
{
    return external_transport_ ? external_transport_ : owned_transport_.get();
}

const ITransport* LanSession::active_transport() const
{
    return external_transport_ ? external_transport_ : owned_transport_.get();
}

void LanSession::attach_external_transport(ITransport* transport)
{
    if (external_transport_ == transport)
        return;
    stop();
    external_transport_ = transport;
}

void LanSession::set_local_rules(HostRules rules)
{
    if (local_rules_ == rules)
        return;
    local_rules_ = rules;
    if (!is_host())
        return;
    // Cancel pending actions too, even if the host re-enables them before the next tick.
    if (!rules.allow_save_load)
    {
        peer_save_request_in_.reset();
        peer_load_request_in_.reset();
    }
    if (!rules.allow_level_change)
        peer_level_request_in_.reset();
    const std::array packet{
        static_cast<std::uint8_t>(MessageType::HOST_RULES),
        rules.flags(),
        rules.clamped_voice_range(),
    };
    std::vector<ConnHandle> failed;
    for (const auto& peer : host_peers_)
        if (peer.state == State::connected && !send_reliable(peer.connection, packet))
            failed.push_back(peer.connection);
    for (auto conn : failed)
        drop_host_peer(conn, "Cannot sync xrRazom host rules", failure);
}

void LanSession::set_max_peers(std::size_t max_peers)
{
    max_peers_ = std::clamp<std::size_t>(max_peers, 1, max_lan_peers);
}

TransportMode LanSession::active_transport_mode() const
{
    if (const auto* transport = active_transport())
        return transport->mode();
    return TransportMode::none;
}

bool LanSession::send_reliable(ConnHandle conn, std::span<const std::uint8_t> bytes)
{
    auto* transport = active_transport();
    if (!transport)
        return false;
    auto* slot = is_host() ? find_peer_by_conn(conn) : nullptr;
    auto& pending_close = slot ? slot->remote_close : remote_close_;
    if (pending_close == send_overflow)
        return false;
    const auto result = transport->send_message(conn, bytes, true);
    // Broadcast callers iterate host_peers_. Retire just this connection at the
    // poll boundary (or in the caller's immediate drop), never erase it here.
    if (result == SendResult::limit_exceeded)
        pending_close = send_overflow;
    return result == SendResult::sent;
}

bool LanSession::send_unreliable(ConnHandle conn, std::span<const std::uint8_t> bytes)
{
    auto* transport = active_transport();
    return transport && transport->send_message(conn, bytes, false) == SendResult::sent;
}

bool LanSession::host(std::string_view address, const Hello& hello)
{
    return start(address, hello, true);
}

bool LanSession::join(std::string_view address, const Hello& hello, JoinMode mode)
{
    if (!start(address, hello, false))
        return false;
    join_trial_ = mode == JoinMode::join_trial;
    return true;
}

bool LanSession::host_steam(const Hello& hello, int virtual_port)
{
    return start_p2p(0, hello, true, virtual_port);
}

bool LanSession::join_steam(std::uint64_t host_steam64, const Hello& hello, int virtual_port, JoinMode mode)
{
    if (!start_p2p(host_steam64, hello, false, virtual_port))
        return false;
    join_trial_ = mode == JoinMode::join_trial;
    return true;
}

bool LanSession::is_connecting() const
{
    return !is_host() && (state_ == State::connecting || state_ == State::checking);
}

bool LanSession::cancel_connect()
{
    if (!is_connecting())
        return false;
    stop();
    return true;
}

bool LanSession::take_accepted_trial()
{
    // Keep the accepted socket and any SHOW_START / LOAD_LEVEL already received.
    if (!join_trial_ || state_ != State::connected)
        return false;
    join_trial_ = false;
    return true;
}

bool LanSession::needs_menu_level_frame() const
{
    return state_ == State::connected && !join_trial_;
}

bool LanSession::set_net_sim(const NetSimConfig& cfg)
{
    if (cfg.lag_ms < 0 || cfg.lag_ms > 2000 ||
        !std::isfinite(cfg.loss_pct) || cfg.loss_pct < 0.f || cfg.loss_pct > 100.f ||
        !std::isfinite(cfg.reorder_pct) || cfg.reorder_pct < 0.f || cfg.reorder_pct > 100.f ||
        cfg.reorder_ms < 0 || cfg.reorder_ms > 500)
        return false;
    net_sim_ = cfg;
    apply_net_sim();
    return true;
}

void LanSession::apply_net_sim()
{
    if (auto* transport = active_transport())
        transport->apply_net_sim(net_sim_);
}

LanSession::HostPeerSlot* LanSession::find_peer(std::uint64_t peer_id)
{
    if (peer_id == 0)
        return nullptr;
    for (auto& slot : host_peers_)
        if (slot.peer_id == peer_id)
            return &slot;
    return nullptr;
}

const LanSession::HostPeerSlot* LanSession::find_peer(std::uint64_t peer_id) const
{
    if (peer_id == 0)
        return nullptr;
    for (const auto& slot : host_peers_)
        if (slot.peer_id == peer_id)
            return &slot;
    return nullptr;
}

LanSession::HostPeerSlot* LanSession::find_peer_by_conn(ConnHandle conn)
{
    for (auto& slot : host_peers_)
        if (slot.connection == conn)
            return &slot;
    return nullptr;
}

LanSession::HostPeerSlot* LanSession::primary_peer()
{
    for (auto& slot : host_peers_)
        if (slot.state == State::connected)
            return &slot;
    return host_peers_.empty() ? nullptr : &host_peers_.front();
}

const LanSession::HostPeerSlot* LanSession::primary_peer() const
{
    for (const auto& slot : host_peers_)
        if (slot.state == State::connected)
            return &slot;
    return host_peers_.empty() ? nullptr : &host_peers_.front();
}

void LanSession::sync_host_aggregate_state()
{
    if (!is_host())
        return;
    bool any_connected = false;
    bool any_checking = false;
    for (const auto& slot : host_peers_)
    {
        if (slot.state == State::connected)
            any_connected = true;
        else if (slot.state == State::checking)
            any_checking = true;
    }
    if (any_connected)
        state_ = State::connected;
    else if (any_checking)
        state_ = State::checking;
    else
        state_ = State::listening;
}

std::vector<LanSession::PeerSnapshot> LanSession::connected_peers() const
{
    std::vector<PeerSnapshot> out;
    if (!is_host())
        return out;
    out.reserve(host_peers_.size());
    for (const auto& slot : host_peers_)
    {
        if (slot.state == State::connected)
        {
            out.push_back({
                slot.peer_id,
                slot.peer_nickname,
                slot.faction,
                slot.character_state,
                slot.world_rows_state,
                slot.returning_peer,
            });
        }
    }
    return out;
}

std::size_t LanSession::connected_peer_count() const
{
    if (!is_host())
        return state_ == State::connected ? 1u : 0u;
    std::size_t count = 0;
    for (const auto& slot : host_peers_)
        if (slot.state == State::connected)
            ++count;
    return count;
}

std::vector<std::uint64_t> LanSession::take_disconnected_peers()
{
    return std::exchange(disconnected_peers_in_, {});
}

LanSession::CharacterState LanSession::character_state() const
{
    if (is_host())
    {
        const auto* slot = primary_peer();
        return slot ? slot->character_state : CharacterState::unavailable;
    }
    return character_state_;
}

LanSession::WorldRowsState LanSession::world_rows_state() const
{
    if (is_host())
    {
        const auto* slot = primary_peer();
        return slot ? slot->world_rows_state : WorldRowsState::waiting;
    }
    return world_rows_state_;
}

std::uint64_t LanSession::peer_id() const
{
    if (is_host())
    {
        const auto* slot = primary_peer();
        return slot ? slot->peer_id : 0u;
    }
    return peer_id_;
}

std::string_view LanSession::peer_nickname() const
{
    if (is_host())
    {
        const auto* slot = primary_peer();
        return slot ? std::string_view(slot->peer_nickname) : std::string_view{};
    }
    return peer_nickname_;
}

void LanSession::set_peer_nickname(std::uint64_t peer_id, std::string_view nickname)
{
    if (is_host())
    {
        if (auto* slot = find_peer(peer_id))
            slot->peer_nickname = std::string(nickname);
        return;
    }
    peer_nickname_ = std::string(nickname);
}

void LanSession::set_peer_faction(std::uint64_t peer_id, std::string_view faction)
{
    if (is_host())
    {
        if (auto* slot = find_peer(peer_id))
            slot->faction = std::string(faction);
        return;
    }
    faction_ = std::string(faction);
}

void LanSession::set_peer_nickname(std::string_view nickname)
{
    if (is_host())
    {
        if (auto* slot = primary_peer())
            slot->peer_nickname = std::string(nickname);
        return;
    }
    peer_nickname_ = std::string(nickname);
}

bool LanSession::is_returning_peer() const
{
    if (is_host())
    {
        const auto* slot = primary_peer();
        return slot ? slot->returning_peer : false;
    }
    return returning_peer_;
}

void LanSession::set_returning_peer(std::uint64_t peer_id, bool returning)
{
    if (is_host())
    {
        if (auto* slot = find_peer(peer_id))
            slot->returning_peer = returning;
        return;
    }
    returning_peer_ = returning;
}

void LanSession::set_returning_peer(bool returning)
{
    if (is_host())
    {
        for (auto& slot : host_peers_)
            if (slot.state == State::connected)
                slot.returning_peer = returning;
        return;
    }
    returning_peer_ = returning;
}

std::string_view LanSession::faction() const
{
    if (is_host())
    {
        const auto* slot = primary_peer();
        return slot ? std::string_view(slot->faction) : std::string_view{};
    }
    return faction_;
}

bool LanSession::broadcast_ready(std::span<const std::uint8_t> bytes, bool reliable, std::uint64_t exclude_peer_id)
{
    if (!is_host())
        return false;
    bool sent = false;
    for (const auto& slot : host_peers_)
    {
        if (slot.state != State::connected || slot.world_rows_state != WorldRowsState::sent)
            continue;
        if (exclude_peer_id != 0 && slot.peer_id == exclude_peer_id)
            continue;
        const bool ok = reliable ? send_reliable(slot.connection, bytes) : send_unreliable(slot.connection, bytes);
        sent = sent || ok;
    }
    return sent;
}

bool LanSession::broadcast_connected(std::span<const std::uint8_t> bytes, bool reliable, std::uint64_t exclude_peer_id)
{
    if (!is_host())
        return false;
    bool sent = false;
    for (const auto& slot : host_peers_)
    {
        if (slot.state != State::connected)
            continue;
        if (exclude_peer_id != 0 && slot.peer_id == exclude_peer_id)
            continue;
        const bool ok = reliable ? send_reliable(slot.connection, bytes) : send_unreliable(slot.connection, bytes);
        sent = sent || ok;
    }
    return sent;
}

bool LanSession::send_to_peer(std::uint64_t peer_id, std::span<const std::uint8_t> bytes, bool reliable)
{
    if (!is_host())
        return false;
    const auto* slot = find_peer(peer_id);
    if (!slot || slot->state != State::connected)
        return false;
    return reliable ? send_reliable(slot->connection, bytes) : send_unreliable(slot->connection, bytes);
}

bool LanSession::start(std::string_view address, const Hello& hello, bool hosting)
{
    if (state_ != State::idle)
    {
        error_ = "Close the current xrRazom session first";
        error_key_ = "ui_xrr_err_connection_lost";
        return false;
    }

    stop();
    std::uint32_t addr = 0;
    std::uint16_t port = 0;
    if (!parse_ipv4_port(address, addr, port))
    {
        error_ = "Expected an IPv4 address and port";
        error_key_ = "ui_xrr_err_bad_address";
        return false;
    }
    auto packet = encode_hello(hello);
    if (!packet)
    {
        error_ = hello_error_text(packet.error());
        error_key_ = hello_error_key(packet.error());
        return false;
    }
    if (!external_transport_)
    {
        std::string transport_error;
        owned_transport_ = create_gns_transport(transport_error);
        if (!owned_transport_)
        {
            error_ = transport_error.empty() ? "Cannot initialize xrRazom GNS transport" : std::move(transport_error);
            error_key_ = "ui_xrr_err_connection_lost";
            return false;
        }
    }
    auto* transport = active_transport();
    apply_net_sim();
    local_hello_ = hello;
    outgoing_hello_ = std::move(*packet);
    p2p_session_ = false;
    if (hosting)
    {
        listener_ = transport->listen_ip(address);
        if (is_host())
        {
            state_ = State::listening;
            return true;
        }
    }
    else
    {
        connection_ = transport->connect_ip(address);
        if (connection_ != invalid_conn_handle)
        {
            state_ = State::connecting;
            deadline_ = Clock::now() + handshake_timeout;
            return true;
        }
    }
    release_transport();
    error_ = hosting ? "Cannot open the xrRazom LAN port" : "Cannot start the xrRazom LAN connection";
    error_key_ = "ui_xrr_err_connection_lost";
    return false;
}

bool LanSession::start_p2p(std::uint64_t host_steam64, const Hello& hello, bool hosting, int virtual_port)
{
    if (state_ != State::idle)
    {
        error_ = "Close the current xrRazom session first";
        error_key_ = "ui_xrr_err_connection_lost";
        return false;
    }

    stop();
    if (!external_transport_ || !external_transport_->has_p2p())
    {
        error_ = "Steam P2P transport is unavailable";
        error_key_ = "ui_xrr_err_steam_unavailable";
        return false;
    }
    if (!hosting && host_steam64 == 0)
    {
        error_ = "Invalid host SteamID64";
        error_key_ = "ui_xrr_err_bad_address";
        return false;
    }
    auto packet = encode_hello(hello);
    if (!packet)
    {
        error_ = hello_error_text(packet.error());
        error_key_ = hello_error_key(packet.error());
        return false;
    }
    apply_net_sim();
    local_hello_ = hello;
    outgoing_hello_ = std::move(*packet);
    p2p_session_ = true;
    if (hosting)
    {
        listener_ = external_transport_->listen_p2p(virtual_port);
        if (is_host())
        {
            state_ = State::listening;
            return true;
        }
    }
    else
    {
        connection_ = external_transport_->connect_p2p(host_steam64, virtual_port);
        if (connection_ != invalid_conn_handle)
        {
            state_ = State::connecting;
            deadline_ = Clock::now() + handshake_timeout;
            return true;
        }
    }
    release_transport();
    error_ = hosting ? "Cannot open the xrRazom Steam P2P socket" : "Cannot connect to host over Steam P2P";
    error_key_ = "ui_xrr_err_steam_unavailable";
    return false;
}

void LanSession::release_transport()
{
    join_trial_ = false;
    remote_rules_.reset();
    if (auto* transport = active_transport())
    {
        for (auto& slot : host_peers_)
            if (slot.connection != invalid_conn_handle)
                transport->close_connection(slot.connection, disconnected, false);
        if (connection_ != invalid_conn_handle)
            transport->close_connection(connection_, disconnected, false);
        if (is_host())
            transport->close_listen_socket(listener_);
    }
    host_peers_.clear();
    connection_ = invalid_conn_handle;
    listener_ = invalid_listen_handle;
    p2p_session_ = false;
    status_events_.clear();
    owned_transport_.reset();
    state_ = State::idle;
}

void LanSession::stop()
{
    release_transport();
    error_.clear();
    error_key_.clear();
    diff_.reset();
    remote_close_.reset();
    local_hello_ = {};
    outgoing_hello_.clear();
    character_state_ = CharacterState::unavailable;
    peer_id_ = 0;
    peer_nickname_.clear();
    returning_peer_ = false;
    faction_.clear();
    show_start_in_.reset();
    pending_character_choice_.reset();
    confirmed_character_choice_.reset();
    character_error_key_.clear();
    disconnected_peers_in_.clear();
    player_roster_in_.reset();
    reset_world_rows();
}

void LanSession::drop(std::string reason, int close_reason, bool linger, std::string_view key)
{
    if (is_host())
    {
        auto* slot = primary_peer();
        if (slot)
            drop_host_peer(slot->connection, std::move(reason), close_reason, linger, key);
        else
        {
            error_ = std::move(reason);
            error_key_ = key.empty() ? std::string(rejection_key(close_reason)) : std::string(key);
            sync_host_aggregate_state();
        }
        return;
    }
    if (remote_close_ == send_overflow)
    {
        close_reason = send_overflow;
        reason = "xrRazom reliable send buffer full";
        key = "ui_xrr_err_connection_lost";
        linger = false;
    }
    if (auto* transport = active_transport(); transport && connection_ != invalid_conn_handle)
        transport->close_connection(connection_, close_reason, linger);
    connection_ = invalid_conn_handle;
    remote_close_.reset();
    character_state_ = CharacterState::unavailable;
    peer_id_ = 0;
    peer_nickname_.clear();
    returning_peer_ = false;
    faction_.clear();
    show_start_in_.reset();
    pending_character_choice_.reset();
    confirmed_character_choice_.reset();
    character_error_key_.clear();
    player_roster_in_.reset();
    reset_world_rows();
    error_ = std::move(reason);
    error_key_ = key.empty() ? std::string(rejection_key(close_reason)) : std::string(key);
    release_transport();
}

void LanSession::drop_host_peer(ConnHandle conn, std::string reason, int close_reason,
                                bool linger, std::string_view key)
{
    auto it = std::ranges::find_if(host_peers_, [conn](const HostPeerSlot& s) { return s.connection == conn; });
    if (it == host_peers_.end())
        return;
    if (it->remote_close == send_overflow)
    {
        close_reason = send_overflow;
        reason = "xrRazom reliable send buffer full";
        key = "ui_xrr_err_connection_lost";
        linger = false;
    }
    const std::uint64_t dropped_id = it->peer_id;
    const bool was_connected = (it->state == State::connected);
    if (auto* transport = active_transport(); transport && it->connection != invalid_conn_handle)
        transport->close_connection(it->connection, close_reason, linger);
    host_peers_.erase(it);
    std::erase_if(npc_lock_events_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(container_opens_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(money_transfers_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(quest_list_requests_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(quest_accepts_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(quest_skips_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(actor_shots_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(player_grenades_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(peer_actor_hits_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(peer_anims_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(peer_pushes_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(wounded_events_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(peer_disguises_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(peer_faction_changes_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(time_advance_reqs_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(sleep_reqs_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(pulse_anomalies_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(artifact_reveals_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(detector_beeps_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(peer_teleport_reqs_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(alife_teleports_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(route_openeds_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(map_spot_deltas_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(map_marks_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(player_tags_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(ranking_requests_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(pda_stash_reveals_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(achievement_earneds_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(encyclopedia_unlockeds_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    std::erase_if(host_voice_packets_in_, [dropped_id](const auto& e) { return e.peer_id == dropped_id; });
    voice_rate_limiter_.drop_peer(dropped_id);
    if (was_connected && dropped_id != 0)
        disconnected_peers_in_.push_back(dropped_id);
    error_ = std::move(reason);
    error_key_ = key.empty() ? std::string(rejection_key(close_reason)) : std::string(key);
    sync_host_aggregate_state();
    if (host_peers_.empty())
        reset_world_rows();
}

void LanSession::clear_level_scoped_queues()
{
    guest_live_ = false;
    npc_lock_events_.clear();
    container_opens_in_.clear();
    container_readies_in_.clear();
    quest_list_requests_in_.clear();
    quest_list_responses_in_.clear();
    quest_accepts_in_.clear();
    quest_skips_in_.clear();
    actor_shots_in_.clear();
    player_grenades_in_.clear();
    peer_actor_hits_in_.clear();
    peer_anims_in_.clear();
    peer_pushes_in_.clear();
    wounded_events_in_.clear();
    npc_script_anims_in_.clear();
    npc_shots_in_.clear();
    npc_grenades_in_.clear();
    npc_state_edges_in_.clear();
    monster_abilities_in_.clear();
    npc_sounds_in_.clear();
    npc_flags_in_.clear();
    npc_info_portions_in_.clear();
    community_relations_in_.clear();
    npc_community_changes_in_.clear();
    peer_disguises_in_.clear();
    disguise_mirrors_in_.clear();
    disguise_exposes_in_.clear();
    peer_faction_changes_in_.clear();
    tele_events_in_.clear();
    time_advance_reqs_in_.clear();
    sleep_reqs_in_.clear();
    sleep_begins_in_.clear();
    emissions_in_.clear();
    emission_syncs_in_.clear();
    // ANOMALY_ZONES_SYNC is Scope::WORLD and survives cross-level queue clears.
    zone_states_in_.clear();
    pulse_anomalies_in_.clear();
    world_effectors_in_.clear();
    level_musics_in_.clear();
    join_torrid_zones_in_.clear();
    join_artifact_paths_in_.clear();
    artifact_positions_in_.clear();
    artifact_reveals_in_.clear();
    detector_beeps_in_.clear();
    peer_teleport_reqs_in_.clear();
    teleport_alls_in_.clear();
    // ALIFE_TELEPORT is jf=1 and must survive level transition queue clears.
    restrictor_effects_in_.clear();
    join_routes_in_.clear();
    route_openeds_in_.clear();
    join_map_spots_in_.clear();
    join_stash_spots_in_.clear();
    join_achievements_in_.clear();
    join_encyclopedia_in_.clear();
    join_squad_registry_in_.clear();
    player_tags_in_.clear();
    map_marks_in_.clear();
    game_news_in_.clear();
    peer_screen_msgs_in_.clear();
    ranking_requests_in_.clear();
    ranking_responses_in_.clear();
    pda_stash_reveals_in_.clear();
    rf_binds_in_.clear();
    radio_channel_states_in_.clear();
    encyclopedia_unlockeds_in_.clear();
    join_destroyed_objects_in_.clear();
    peer_destroyable_hits_in_.clear();
    phys_state_bulks_in_.clear();
    phys_impulses_in_.clear();
    corpse_poses_in_.clear();
    corpse_drags_in_.clear();
    despawn_requests_in_.clear();
    peer_mine_plants_in_.clear();
    host_voice_packets_in_.clear();
    peer_voice_packets_in_.clear();
    // Scope::WORLD queues survive cross-level clears: MAP_SPOT_DELTA, SQUAD_REGISTRY, STAT_INCREMENT, ACHIEVEMENT_EARNED,
    // DESTROYABLE_DESTROY, EXPLOSIVE_EXPLODE, WORLD_OBJECT_SPAWN, WORLD_OBJECT_REMOVE, STATIC_RELEASED.
    auto is_level = [](MessageType type)
    {
        const auto* info = message_info(static_cast<std::uint8_t>(type));
        return info && info->scope == Scope::LEVEL;
    };

    if (is_level(MessageType::ALIFE_ENTITY_ONLINE))
    {
        creature_edges_in_.clear();
        creature_bytes_in_ = 0;
    }
    if (is_level(MessageType::ALIFE_NPC_STATE_BULK))
        creature_states_in_.clear();
    if (is_level(MessageType::ALIFE_NPC_WEAPON_CHANGE))
        creature_weapons_in_.clear();
    if (is_level(MessageType::PEER_NPC_HIT))
        peer_npc_hits_in_.clear();
    if (is_level(MessageType::PEER_NPC_HIT_ECHO))
        peer_npc_hit_echoes_in_.clear();
    if (is_level(MessageType::NPC_HIT_PEER))
        npc_hit_peers_in_.clear();
    if (is_level(MessageType::ITEM_INTENT))
    {
        item_intents_in_.clear();
        item_intent_bytes_in_ = 0;
        peer_gifts_in_.clear();
    }
    if (is_level(MessageType::TIME_SYNC))
        time_sync_in_.reset();
    if (is_level(MessageType::WEATHER_SYNC))
        weather_sync_in_.reset();
    if (is_level(MessageType::JOIN_INFO_PORTIONS))
        info_events_in_.clear();
    if (is_level(MessageType::INTERACT))
        interact_events_in_.clear();
    if (is_level(MessageType::WORLD_MDATA))
    {
        world_mdata_in_.clear();
        world_mdata_bytes_in_ = 0;
    }
    if (is_level(MessageType::ID_LEASE_REFILL))
        lease_refills_in_.clear();
    if (is_level(MessageType::ID_LEASE_GRANT))
        lease_grant_in_.reset();
    if (is_level(MessageType::CLIENT_READY))
        client_readies_in_.clear();
    if (is_level(MessageType::JOIN_BULK_COMPLETE))
        join_bulk_complete_in_ = false;
    if (is_level(MessageType::PEER_LIVE))
        peer_lives_in_.clear();
    if (is_level(MessageType::PLAYER_STATE))
        player_states_in_.clear();
    if (is_level(MessageType::PLAYER_EQUIPPED))
        player_actions_in_.clear();
    if (is_level(MessageType::PEER_PROGRESS))
        peer_progresses_in_.clear();
    if (is_level(MessageType::PLAYER_INVENTORY))
        player_inventories_in_.clear();
    if (is_level(MessageType::REQUEST_INVENTORY))
        request_inventory_in_ = false;
    if (is_level(MessageType::PEER_VAR))
        peer_inventory_restore_in_.reset();
    if (is_level(MessageType::PLAYER_NAME_CHANGE))
        name_changes_in_.clear();
    if (is_level(MessageType::PLAYER_CHAT))
        player_chats_in_.clear();
    if (is_level(MessageType::PEER_LEVEL_REQUEST))
        peer_level_request_in_.reset();
    if (is_level(MessageType::PEER_QUICKSAVE_REQUEST))
        peer_save_request_in_.reset();
    if (is_level(MessageType::PEER_LOAD_LAST_SAVE_REQUEST))
        peer_load_request_in_.reset();
    if (is_level(MessageType::HOST_GAME_SAVED))
        host_game_saved_in_.reset();

    // Preserve FORCED_TASK (Scope::WORLD) while dropping JoinTaskBulk / TaskUpdate (Scope::LEVEL).
    std::erase_if(task_events_in_, [](const FromPeer<TaskSyncEvent>& ev)
    {
        return !std::holds_alternative<ForcedTaskEvent>(ev.value);
    });
}

void LanSession::clear_all_world_queues()
{
    clear_level_scoped_queues();
    money_transfers_in_.clear();
    quest_rewards_in_.clear();
    anomaly_zones_in_.clear();
    alife_teleports_in_.clear();
    map_spot_deltas_in_.clear();
    squad_deltas_in_.clear();
    stat_increments_in_.clear();
    achievement_earneds_in_.clear();
    destroyable_destroys_in_.clear();
    explosive_explodes_in_.clear();
    world_object_spawns_in_.clear();
    world_object_removes_in_.clear();
    static_releaseds_in_.clear();
    fixture_deltas_in_.clear();
    fixture_bytes_in_ = 0;
    item_events_in_.clear();
    item_event_bytes_in_ = 0;
    peer_gifts_in_.clear();
    logic_sections_in_.clear();
    task_events_in_.clear();
    player_chats_in_.clear();
}

void LanSession::reset_world_rows()
{
    world_rows_state_ = WorldRowsState::waiting;
    world_rows_receiver_ = {};
    world_rows_in_.reset();
    load_level_in_.reset();
    world_create_in_.reset();
    clear_all_world_queues();
    session_reset_in_.reset();
    peer_level_request_in_.reset();
    peer_save_request_in_.reset();
    peer_load_request_in_.reset();
    host_game_saved_in_.reset();
    voice_rate_limiter_.clear();
    load_level_seen_ = false;
    world_create_seen_ = false;
}

bool LanSession::send_player_roster(const PlayerRoster& roster)
{
    if (!is_host())
        return false;
    const auto wire = encode_player_roster(roster);
    return wire && broadcast_connected(*wire, true);
}

bool LanSession::send_player_roster_to(std::uint64_t peer_id, const PlayerRoster& roster)
{
    const auto wire = encode_player_roster(roster);
    return wire && send_to_peer(peer_id, *wire, true);
}

std::optional<PlayerRoster> LanSession::take_player_roster()
{
    return std::exchange(player_roster_in_, std::nullopt);
}

bool LanSession::send_world_rows(PackedWorldRows cut)
{
    auto* slot = primary_peer();
    if (!is_host() || !slot || slot->character_state != CharacterState::selected ||
        slot->world_rows_state != WorldRowsState::waiting ||
        cut.packed.empty() || cut.packed.size() > max_packed_world_rows_size ||
        cut.raw_size < 12 || cut.raw_size > max_world_rows_size)
        return false;

    if (!send_reliable(slot->connection, world_rows_begin()))
        return false;
    slot->world_rows_out = std::move(cut);
    slot->world_rows_chunk = 0;
    slot->world_rows_state = WorldRowsState::sending;
    slot->deadline = Clock::now() + world_rows_timeout;
    return true;
}

bool LanSession::send_world_join_to(std::uint64_t peer_id, const LoadLevelTarget& target,
                                    PackedWorldRows cut, const WorldCreateBundle& create)
{
    if (!is_host())
        return false;
    auto* slot = find_peer(peer_id);
    if (!slot || slot->state != State::connected || slot->character_state != CharacterState::selected ||
        slot->world_rows_state != WorldRowsState::waiting ||
        cut.packed.empty() || cut.packed.size() > max_packed_world_rows_size ||
        cut.raw_size < 12 || cut.raw_size > max_world_rows_size)
        return false;
    const auto load_level_wire = encode_load_level(target);
    auto world_create_wire = encode_world_create(create);
    if (!load_level_wire || !world_create_wire)
        return false;
    if (!send_reliable(slot->connection, *load_level_wire))
        return false;
    if (!send_reliable(slot->connection, world_rows_begin()))
        return false;
    slot->world_create_out = std::move(*world_create_wire);
    slot->world_rows_out = std::move(cut);
    slot->world_rows_chunk = 0;
    slot->world_rows_state = WorldRowsState::sending;
    slot->deadline = Clock::now() + world_rows_timeout;
    return true;
}

bool LanSession::send_world_join(const LoadLevelTarget& target, PackedWorldRows cut, const WorldCreateBundle& create)
{
    const auto* slot = primary_peer();
    if (!is_host() || !slot)
        return false;
    return send_world_join_to(slot->peer_id, target, std::move(cut), create);
}

bool LanSession::send_lease_grant_to(std::uint64_t peer_id, std::span<const std::uint16_t> ids)
{
    const auto wire = encode_id_lease_grant(ids);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_join_bulk_complete_to(std::uint64_t peer_id)
{
    return send_to_peer(peer_id, encode_join_bulk_complete(), true);
}

bool LanSession::send_peer_inventory_restore_to(std::uint64_t peer_id, const PeerInventorySnapshot& snapshot)
{
    const auto wire = encode_peer_inventory_restore(snapshot);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_request_inventory_to(std::uint64_t peer_id)
{
    return send_to_peer(peer_id, encode_request_inventory(), true);
}

bool LanSession::send_player_name_change_to(std::uint64_t peer_id, const PlayerNameChange& change)
{
    const auto wire = encode_player_name_change(change);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_npc_hit_peer_to(std::uint64_t peer_id, const CreatureHit& hit)
{
    const auto wire = encode_npc_hit_peer(hit);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_creature_edge_to(std::uint64_t peer_id, const CreatureEdge& edge)
{
    const auto wire = encode_creature_edge(edge);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_item_move_to(std::uint64_t peer_id, const ItemMove& move)
{
    const auto wire = encode_item_move(move);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_item_remove_to(std::uint64_t peer_id, const ItemRemove& remove)
{
    const auto wire = encode_item_remove(remove);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_item_state_to(std::uint64_t peer_id, const ItemState& state)
{
    const auto wire = encode_item_state(state);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_join_interactables_to(std::uint64_t peer_id, const JoinInteractables& bulk)
{
    const auto wire = encode_join_interactables(bulk);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_logic_section_to(std::uint64_t peer_id, const LogicSectionEvent& event)
{
    const auto wire = encode_logic_section(event);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_join_task_bulk_to(std::uint64_t peer_id, const JoinTaskBulk& bulk)
{
    const auto wire = encode_join_task_bulk(bulk);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_info_portions_to(std::uint64_t peer_id, const InfoPortionBatch& batch)
{
    const auto wire = encode_info_portions(batch);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_world_mdata_to(std::uint64_t peer_id, const WorldMDataEntry& entry)
{
    const auto wire = encode_world_mdata(entry);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_time_sync_to(std::uint64_t peer_id, const TimeSync& sync)
{
    const auto wire = encode_time_sync(sync);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_weather_sync_to(std::uint64_t peer_id, const WeatherSync& sync)
{
    const auto wire = encode_weather_sync(sync);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_player_state_to(std::uint64_t peer_id, const PlayerState& state, bool reliable)
{
    const auto wire = encode_player_state(state);
    return wire && send_to_peer(peer_id, *wire, reliable);
}

bool LanSession::send_player_equipped_to(std::uint64_t peer_id, const PlayerEquipped& equipped)
{
    const auto wire = encode_player_equipped(equipped);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_weapon_state_edge_to(std::uint64_t peer_id, const WeaponStateEdge& edge)
{
    const auto wire = encode_weapon_state_edge(edge);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_player_died_to(std::uint64_t peer_id, std::uint64_t dead_player_id)
{
    const auto wire = encode_player_died(dead_player_id);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_peer_progress_to(std::uint64_t peer_id, const PeerProgress& progress)
{
    const auto wire = encode_peer_progress(progress);
    return !wire.empty() && send_to_peer(peer_id, wire, true);
}

bool LanSession::send_fixture_delta(const WorldFixtureDelta& delta)
{
    const auto wire = encode_fixture_delta(delta);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_creature_edge(const CreatureEdge& edge)
{
    const auto wire = encode_creature_edge(edge);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_creature_state_bulk(const CreatureStateBulk& bulk)
{
    const auto wire = encode_creature_state_bulk(bulk);
    return wire && broadcast_ready(*wire, false);
}

bool LanSession::send_creature_weapon_change(const CreatureWeaponChange& change)
{
    const auto wire = encode_creature_weapon_change(change);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_peer_npc_hit(const CreatureHit& hit)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto wire = encode_peer_npc_hit(hit);
    return wire && send_reliable(connection_, *wire);
}

bool LanSession::send_peer_npc_hit_echo(const CreatureHitEcho& echo, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_peer_npc_hit_echo(echo);
    return wire && broadcast_ready(*wire, true, exclude_peer_id);
}

bool LanSession::send_npc_hit_peer(const CreatureHit& hit)
{
    const auto wire = encode_npc_hit_peer(hit);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_item_intent(const ItemIntent& intent)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto wire = encode_item_intent(intent);
    return wire && send_reliable(connection_, *wire);
}

bool LanSession::send_item_intent_to(std::uint64_t peer_id, const ItemIntent& intent)
{
    if (!is_host() || state_ != State::connected || intent.op != ItemIntentOp::peer_give)
        return false;
    const auto wire = encode_item_intent(intent);
    return wire && send_to_peer(peer_id, *wire, true);
}

bool LanSession::send_item_spawn(const ItemSpawn& spawn, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_item_spawn(spawn);
    return wire && broadcast_ready(*wire, true, exclude_peer_id);
}

bool LanSession::send_item_move(const ItemMove& move, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_item_move(move);
    return wire && broadcast_ready(*wire, true, exclude_peer_id);
}

bool LanSession::send_item_remove(const ItemRemove& remove, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_item_remove(remove);
    return wire && broadcast_ready(*wire, true, exclude_peer_id);
}

bool LanSession::send_item_state(const ItemState& state, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_item_state(state);
    return wire && broadcast_ready(*wire, true, exclude_peer_id);
}

bool LanSession::send_time_sync(const TimeSync& sync)
{
    const auto wire = encode_time_sync(sync);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_weather_sync(const WeatherSync& sync)
{
    const auto wire = encode_weather_sync(sync);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_info_portions(const InfoPortionBatch& batch, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_info_portions(batch);
    if (!wire)
        return false;
    if (is_host())
        return broadcast_ready(*wire, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *wire);
}

bool LanSession::send_info_portion_disable(const InfoPortionDisable& disable, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_info_portion_disable(disable);
    if (!wire)
        return false;
    if (is_host())
        return broadcast_ready(*wire, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *wire);
}

bool LanSession::send_join_interactables(const JoinInteractables& bulk)
{
    const auto wire = encode_join_interactables(bulk);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_interact(const InteractEvent& event, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_interact(event);
    if (!wire)
        return false;
    if (is_host())
        return broadcast_ready(*wire, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *wire);
}

bool LanSession::send_logic_section(const LogicSectionEvent& event, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_logic_section(event);
    if (!wire)
        return false;
    if (is_host())
        return broadcast_ready(*wire, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *wire);
}

bool LanSession::send_join_task_bulk(const JoinTaskBulk& bulk)
{
    const auto wire = encode_join_task_bulk(bulk);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_task_update(const TaskUpdate& update)
{
    const auto wire = encode_task_update(update);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_forced_task(const ForcedTaskEvent& event, std::uint64_t exclude_peer_id)
{
    const auto wire = encode_forced_task(event);
    if (!wire)
        return false;
    if (is_host())
        return broadcast_ready(*wire, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *wire);
}

bool LanSession::send_world_mdata(const WorldMDataEntry& entry)
{
    const auto wire = encode_world_mdata(entry);
    return wire && broadcast_ready(*wire, true);
}

bool LanSession::send_lease_grant(std::span<const std::uint16_t> ids)
{
    const auto wire = encode_id_lease_grant(ids);
    return wire && broadcast_connected(*wire, true);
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
    return broadcast_connected(encode_join_bulk_complete(), true);
}

bool LanSession::send_peer_live()
{
    if (is_host() || state_ != State::connected)
        return false;
    if (!world_create_seen_ || !send_reliable(connection_, encode_peer_live()))
        return false;
    guest_live_ = true;
    return true;
}

bool LanSession::send_player_state(const PlayerState& state, bool reliable, std::uint64_t exclude_peer_id)
{
    if (is_host())
    {
        if (state.player_id == 0)
            return false;
        const auto wire = encode_player_state(state);
        const std::uint64_t exclude = exclude_peer_id ? exclude_peer_id : state.player_id;
        return wire && broadcast_ready(*wire, reliable, exclude);
    }
    if (state_ != State::connected || state.player_id != local_hello_.player_id)
        return false;
    const auto wire = encode_player_state(state);
    if (!wire)
        return false;
    return reliable ? send_reliable(connection_, *wire) : send_unreliable(connection_, *wire);
}

bool LanSession::send_player_equipped(const PlayerEquipped& equipped, std::uint64_t exclude_peer_id)
{
    if (is_host())
    {
        if (equipped.player_id == 0)
            return false;
        const auto wire = encode_player_equipped(equipped);
        const std::uint64_t exclude = exclude_peer_id ? exclude_peer_id : equipped.player_id;
        return wire && broadcast_ready(*wire, true, exclude);
    }
    if (state_ != State::connected || equipped.player_id != local_hello_.player_id)
        return false;
    const auto wire = encode_player_equipped(equipped);
    return wire && send_reliable(connection_, *wire);
}

bool LanSession::send_player_died()
{
    return send_player_died_for(local_hello_.player_id, 0);
}

bool LanSession::send_player_died_for(std::uint64_t dead_player_id, std::uint64_t exclude_peer_id)
{
    if (dead_player_id == 0)
        return false;
    const auto wire = encode_player_died(dead_player_id);
    if (!wire)
        return false;
    if (is_host())
    {
        const std::uint64_t exclude = exclude_peer_id ? exclude_peer_id : dead_player_id;
        return broadcast_ready(*wire, true, exclude);
    }
    return state_ == State::connected && dead_player_id == local_hello_.player_id &&
        send_reliable(connection_, *wire);
}

bool LanSession::send_weapon_state_edge(const WeaponStateEdge& edge, std::uint64_t exclude_peer_id)
{
    if (is_host())
    {
        if (edge.player_id == 0)
            return false;
        const auto wire = encode_weapon_state_edge(edge);
        const std::uint64_t exclude = exclude_peer_id ? exclude_peer_id : edge.player_id;
        return wire && broadcast_ready(*wire, true, exclude);
    }
    if (state_ != State::connected || edge.player_id != local_hello_.player_id)
        return false;
    const auto wire = encode_weapon_state_edge(edge);
    return wire && send_reliable(connection_, *wire);
}

void LanSession::pump_host_world_rows(ConnHandle conn)
{
    auto* slot = find_peer_by_conn(conn);
    auto* transport = active_transport();
    if (!slot || !slot->world_rows_out || !transport)
        return;

    std::size_t pending_bytes = 0;
    if (!transport->query_pending_reliable(conn, pending_bytes))
    {
        drop_host_peer(conn, "Cannot query the xrRazom world snapshot connection", world_rows_failed);
        return;
    }
    // Keep headroom beneath GNS's default 512 KiB send buffer, including retransmissions.
    if (pending_bytes > 128 * 1024)
        return;

    const auto packed = std::span(slot->world_rows_out->packed);
    for (int i = 0; i < 4; ++i)
    {
        const auto offset = static_cast<std::size_t>(slot->world_rows_chunk) * world_rows_chunk_size;
        if (offset >= packed.size())
        {
            const auto end_wire = world_rows_end(*slot->world_rows_out, slot->world_rows_chunk);
            if (!send_reliable(conn, end_wire))
            {
                drop_host_peer(conn, "Cannot send xrRazom WORLD_ROWS END", world_rows_failed);
                return;
            }
            slot->world_rows_out.reset();
            if (slot->world_create_out)
            {
                const auto create_wire = std::move(*slot->world_create_out);
                slot->world_create_out.reset();
                if (!send_reliable(conn, create_wire))
                {
                    drop_host_peer(conn, "Cannot send xrRazom WORLD_CREATE", world_rows_failed);
                    return;
                }
            }
            slot->world_rows_state = WorldRowsState::sent;
            return;
        }

        const auto bytes = packed.subspan(offset, std::min(world_rows_chunk_size, packed.size() - offset));
        if (!send_reliable(conn, world_rows_chunk(slot->world_rows_chunk, bytes)))
        {
            drop_host_peer(conn, "Cannot send an xrRazom WORLD_ROWS chunk", world_rows_failed);
            return;
        }
        ++slot->world_rows_chunk;
        slot->deadline = Clock::now() + world_rows_timeout;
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
    const auto result = world_rows_receiver_.receive(packet);
    if (!result)
    {
        fail_world_rows(result.error());
        return;
    }
    deadline_ = Clock::now() + world_rows_timeout;
    if (*result)
    {
        world_rows_in_ = std::move(**result);
        world_rows_state_ = WorldRowsState::received;
        return;
    }
    world_rows_state_ = WorldRowsState::receiving;
}

std::vector<ClientReady> LanSession::take_client_readies()
{
    return std::exchange(client_readies_in_, {});
}

std::vector<std::uint64_t> LanSession::take_peer_lives()
{
    return std::exchange(peer_lives_in_, {});
}

std::vector<IdLeaseRefill> LanSession::take_lease_refills()
{
    return std::exchange(lease_refills_in_, {});
}

std::vector<FromPeer<PeerProgress>> LanSession::take_peer_progresses()
{
    return std::exchange(peer_progresses_in_, {});
}

std::vector<FromPeer<PeerInventorySnapshot>> LanSession::take_player_inventories()
{
    return std::exchange(player_inventories_in_, {});
}

std::vector<FromPeer<PlayerNameChange>> LanSession::take_peer_name_changes()
{
    return std::exchange(name_changes_in_, {});
}

std::vector<FromPeer<CreatureHit>> LanSession::take_peer_npc_hits_from()
{
    return std::exchange(peer_npc_hits_in_, {});
}

const FromPeer<ItemIntent>* LanSession::next_peer_item_intent() const
{
    return item_intents_in_.empty() ? nullptr : &item_intents_in_.front();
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

const WorldFixtureDelta* LanSession::next_fixture_delta() const
{
    return fixture_deltas_in_.empty() ? nullptr : &fixture_deltas_in_.front();
}

void LanSession::pop_fixture_delta()
{
    fixture_bytes_in_ -= fixture_deltas_in_.front().row.size();
    fixture_deltas_in_.pop_front();
}

const CreatureEdge* LanSession::next_creature_edge() const
{
    return creature_edges_in_.empty() ? nullptr : &creature_edges_in_.front();
}

void LanSession::pop_creature_edge()
{
    creature_bytes_in_ -= creature_edges_in_.front().row.size();
    creature_edges_in_.pop_front();
}

std::vector<CreatureStateBulk> LanSession::take_creature_state_bulks()
{
    return std::exchange(creature_states_in_, {});
}

std::vector<CreatureWeaponChange> LanSession::take_creature_weapon_changes()
{
    return std::exchange(creature_weapons_in_, {});
}

std::vector<CreatureHit> LanSession::take_peer_npc_hits()
{
    std::vector<CreatureHit> out;
    out.reserve(peer_npc_hits_in_.size());
    for (const auto& entry : peer_npc_hits_in_)
        out.push_back(entry.value);
    peer_npc_hits_in_.clear();
    return out;
}

std::vector<CreatureHitEcho> LanSession::take_peer_npc_hit_echoes()
{
    return std::exchange(peer_npc_hit_echoes_in_, {});
}

std::vector<CreatureHit> LanSession::take_npc_hit_peers()
{
    return std::exchange(npc_hit_peers_in_, {});
}

const ItemIntent* LanSession::next_item_intent() const
{
    return item_intents_in_.empty() ? nullptr : &item_intents_in_.front().value;
}

void LanSession::pop_item_intent()
{
    item_intent_bytes_in_ -= item_intents_in_.front().value.row.size();
    item_intents_in_.pop_front();
}

std::vector<ItemIntent> LanSession::take_peer_gifts()
{
    std::vector<ItemIntent> out;
    out.reserve(peer_gifts_in_.size());
    while (!peer_gifts_in_.empty())
    {
        out.push_back(std::move(peer_gifts_in_.front()));
        peer_gifts_in_.pop_front();
    }
    return out;
}

const HostItemEvent* LanSession::next_item_event() const
{
    return item_events_in_.empty() ? nullptr : &item_events_in_.front();
}

void LanSession::pop_item_event()
{
    if (const auto* spawn = std::get_if<ItemSpawn>(&item_events_in_.front()))
        item_event_bytes_in_ -= spawn->row.size();
    item_events_in_.pop_front();
}

std::optional<TimeSync> LanSession::take_time_sync()
{
    return std::exchange(time_sync_in_, std::nullopt);
}

std::optional<WeatherSync> LanSession::take_weather_sync()
{
    return std::exchange(weather_sync_in_, std::nullopt);
}

std::vector<FromPeer<InfoPortionEvent>> LanSession::take_peer_info_portion_events()
{
    std::vector<FromPeer<InfoPortionEvent>> events;
    events.reserve(info_events_in_.size());
    for (auto& event : info_events_in_)
        events.push_back(std::move(event));
    info_events_in_.clear();
    return events;
}

std::vector<FromPeer<InteractEvent>> LanSession::take_peer_interact_events()
{
    std::vector<FromPeer<InteractEvent>> events;
    events.reserve(interact_events_in_.size());
    for (auto& event : interact_events_in_)
        events.push_back(std::move(event));
    interact_events_in_.clear();
    return events;
}

std::vector<FromPeer<LogicSectionEvent>> LanSession::take_peer_logic_sections()
{
    std::vector<FromPeer<LogicSectionEvent>> events;
    events.reserve(logic_sections_in_.size());
    for (auto& event : logic_sections_in_)
        events.push_back(std::move(event));
    logic_sections_in_.clear();
    return events;
}

std::vector<FromPeer<TaskSyncEvent>> LanSession::take_peer_task_events()
{
    std::vector<FromPeer<TaskSyncEvent>> events;
    events.reserve(task_events_in_.size());
    for (auto& event : task_events_in_)
        events.push_back(std::move(event));
    task_events_in_.clear();
    return events;
}

std::vector<InfoPortionEvent> LanSession::take_info_portion_events()
{
    std::vector<InfoPortionEvent> events;
    events.reserve(info_events_in_.size());
    for (auto& event : info_events_in_)
        events.push_back(std::move(event.value));
    info_events_in_.clear();
    return events;
}

std::vector<InteractEvent> LanSession::take_interact_events()
{
    std::vector<InteractEvent> events;
    events.reserve(interact_events_in_.size());
    for (auto& event : interact_events_in_)
        events.push_back(std::move(event.value));
    interact_events_in_.clear();
    return events;
}

std::vector<LogicSectionEvent> LanSession::take_logic_sections()
{
    std::vector<LogicSectionEvent> events;
    events.reserve(logic_sections_in_.size());
    for (auto& event : logic_sections_in_)
        events.push_back(std::move(event.value));
    logic_sections_in_.clear();
    return events;
}

std::vector<TaskSyncEvent> LanSession::take_task_events()
{
    std::vector<TaskSyncEvent> events;
    events.reserve(task_events_in_.size());
    for (auto& event : task_events_in_)
        events.push_back(std::move(event.value));
    task_events_in_.clear();
    return events;
}

std::optional<WorldMDataEntry> LanSession::take_world_mdata()
{
    if (world_mdata_in_.empty())
        return std::nullopt;
    auto entry = std::move(world_mdata_in_.front());
    world_mdata_bytes_in_ -= entry.blob.size();
    world_mdata_in_.pop_front();
    return entry;
}

std::optional<IdLeaseRefill> LanSession::take_lease_refill()
{
    if (lease_refills_in_.empty())
        return std::nullopt;
    auto r = lease_refills_in_.front();
    lease_refills_in_.erase(lease_refills_in_.begin());
    return r;
}

std::optional<std::vector<std::uint16_t>> LanSession::take_lease_grant()
{
    return std::exchange(lease_grant_in_, std::nullopt);
}

std::optional<ClientReady> LanSession::take_client_ready()
{
    if (client_readies_in_.empty())
        return std::nullopt;
    auto r = std::move(client_readies_in_.front());
    client_readies_in_.erase(client_readies_in_.begin());
    return r;
}

bool LanSession::take_join_bulk_complete()
{
    return std::exchange(join_bulk_complete_in_, false);
}

bool LanSession::take_peer_live()
{
    if (peer_lives_in_.empty())
        return false;
    peer_lives_in_.erase(peer_lives_in_.begin());
    return true;
}

std::vector<PlayerState> LanSession::take_player_states()
{
    std::vector<PlayerState> out;
    out.reserve(player_states_in_.size());
    for (auto& entry : player_states_in_)
        out.push_back(std::move(entry.state));
    player_states_in_.clear();
    return out;
}

std::vector<PlayerAction> LanSession::take_player_actions()
{
    return std::exchange(player_actions_in_, {});
}

void LanSession::set_returning_peer_lookup(
    std::function<std::optional<std::string>(std::uint64_t player_id, std::string_view nickname)> lookup)
{
    returning_peer_lookup_ = std::move(lookup);
}

void LanSession::set_show_start_provider(std::function<ShowStartInfo()> provider)
{
    show_start_provider_ = std::move(provider);
}

void LanSession::set_character_validator(
    std::function<std::string(std::uint64_t player_id, std::string_view current_nick,
                              const ShowStartInfo& start, const PeerCharacterChoice& choice)> validator)
{
    character_validator_ = std::move(validator);
}

bool LanSession::send_peer_progress(const PeerProgress& progress)
{
    const auto bytes = encode_peer_progress(progress);
    if (bytes.empty())
        return false;
    if (is_host())
        return broadcast_ready(bytes, true);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, bytes);
}

bool LanSession::send_player_inventory(const PeerInventorySnapshot& snapshot)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_player_inventory(snapshot);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_request_inventory()
{
    return broadcast_ready(encode_request_inventory(), true);
}

bool LanSession::send_peer_inventory_restore(const PeerInventorySnapshot& snapshot)
{
    const auto bytes = encode_peer_inventory_restore(snapshot);
    return bytes && broadcast_ready(*bytes, true);
}

bool LanSession::send_player_name_change(const PlayerNameChange& change)
{
    const auto bytes = encode_player_name_change(change);
    if (!bytes)
        return false;
    if (is_host())
        return broadcast_connected(*bytes, true);
    return state_ == State::connected && send_reliable(connection_, *bytes);
}

bool LanSession::send_session_reset(SessionResetKind kind)
{
    if (!is_host())
        return false;
    const auto bytes = encode_session_reset(kind);
    if (!bytes || !broadcast_connected(*bytes, true))
        return false;
    for (auto& slot : host_peers_)
    {
        if (slot.state == State::connected)
        {
            slot.world_rows_state = WorldRowsState::waiting;
            slot.world_rows_out.reset();
            slot.world_create_out.reset();
            slot.world_rows_chunk = 0;
        }
    }
    if (kind == SessionResetKind::level_transition)
        clear_level_scoped_queues();
    else
        clear_all_world_queues();
    return true;
}

bool LanSession::send_npc_lock_event(NpcLockEvent event, std::uint64_t recipient)
{
    const auto bytes = encode_npc_lock(event);
    if (is_host())
        return (event.type == MessageType::NPC_LOCK_RESULT || event.type == MessageType::NPC_UNLOCK) &&
            send_to_peer(recipient, bytes, true);
    return state_ == State::connected && world_create_seen_ &&
        (event.type == MessageType::NPC_LOCK || event.type == MessageType::NPC_UNLOCK) &&
        send_reliable(connection_, bytes);
}

std::vector<FromPeer<NpcLockEvent>> LanSession::take_npc_lock_events()
{
    return std::exchange(npc_lock_events_, {});
}

bool LanSession::send_container_open(const ContainerOpen& open)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_container_open(open);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_container_ready_to(std::uint64_t peer_id, const ContainerReady& ready)
{
    if (!is_host())
        return false;
    const auto bytes = encode_container_ready(ready);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

std::vector<FromPeer<ContainerOpen>> LanSession::take_container_opens()
{
    return std::exchange(container_opens_in_, {});
}

std::vector<ContainerReady> LanSession::take_container_readies()
{
    return std::exchange(container_readies_in_, {});
}

bool LanSession::send_money_transfer(const MoneyTransfer& transfer)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    if (transfer.kind != MoneyTransferKind::transfer_request)
        return false;
    const auto bytes = encode_money_transfer(transfer);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_money_transfer_to(std::uint64_t peer_id, const MoneyTransfer& transfer)
{
    if (!is_host())
        return false;
    if (transfer.kind == MoneyTransferKind::transfer_request)
        return false;
    const auto bytes = encode_money_transfer(transfer);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

std::vector<FromPeer<MoneyTransfer>> LanSession::take_money_transfers()
{
    if (!is_host() && !guest_live_)
        return {};
    return std::exchange(money_transfers_in_, {});
}

bool LanSession::send_quest_list_request(const QuestListRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_quest_list_request(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_quest_list_response_to(std::uint64_t peer_id, const QuestListResponse& rsp)
{
    if (!is_host())
        return false;
    const auto bytes = encode_quest_list_response(rsp);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

bool LanSession::send_quest_accept(const QuestAccept& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_quest_accept(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_quest_skip(const QuestSkip& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_quest_skip(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_quest_reward(const QuestReward& reward, std::uint64_t exclude_peer_id)
{
    if (!is_host())
        return false;
    const auto bytes = encode_quest_reward(reward);
    return bytes && broadcast_connected(*bytes, true, exclude_peer_id);
}

bool LanSession::send_quest_reward_to(std::uint64_t peer_id, const QuestReward& reward)
{
    if (!is_host())
        return false;
    const auto bytes = encode_quest_reward(reward);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

std::vector<FromPeer<QuestListRequest>> LanSession::take_quest_list_requests()
{
    return std::exchange(quest_list_requests_in_, {});
}

std::vector<QuestListResponse> LanSession::take_quest_list_responses()
{
    return std::exchange(quest_list_responses_in_, {});
}

std::vector<FromPeer<QuestAccept>> LanSession::take_quest_accepts()
{
    return std::exchange(quest_accepts_in_, {});
}

std::vector<FromPeer<QuestSkip>> LanSession::take_quest_skips()
{
    return std::exchange(quest_skips_in_, {});
}

std::vector<QuestReward> LanSession::take_quest_rewards()
{
    if (!guest_live_)
        return {};
    return std::exchange(quest_rewards_in_, {});
}

bool LanSession::send_actor_shots(const ActorShots& shots, std::uint64_t exclude_peer_id)
{
    const auto bytes = encode_actor_shots(shots);
    if (!bytes)
        return false;
    if (is_host())
        return broadcast_ready(*bytes, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *bytes);
}

bool LanSession::send_player_grenade_throw(const PlayerGrenadeThrow& grenade, std::uint64_t exclude_peer_id)
{
    const auto bytes = encode_player_grenade_throw(grenade);
    if (!bytes)
        return false;
    if (is_host())
        return broadcast_ready(*bytes, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_actor_hit(const PeerActorHit& hit)
{
    if (is_host() || state_ != State::connected || !world_create_seen_ || !rules().friendly_fire)
        return false;
    const auto bytes = encode_peer_actor_hit(hit);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_actor_hit_to(std::uint64_t peer_id, const PeerActorHit& hit)
{
    if (!is_host() || !local_rules_.friendly_fire)
        return false;
    const auto bytes = encode_peer_actor_hit(hit);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

bool LanSession::send_peer_anim(const PeerAnim& anim, std::uint64_t exclude_peer_id)
{
    const auto bytes = encode_peer_anim(anim);
    if (!bytes)
        return false;
    if (is_host())
        return broadcast_ready(*bytes, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_push(const PeerPush& push)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_peer_push(push);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_push_to(std::uint64_t peer_id, const PeerPush& push)
{
    if (!is_host())
        return false;
    const auto bytes = encode_peer_push(push);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

bool LanSession::send_wounded_state(const WoundedStateEvent& event, std::uint64_t exclude_peer_id)
{
    const auto bytes = encode_wounded_state(event);
    if (!bytes)
        return false;
    if (is_host())
        return broadcast_ready(*bytes, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *bytes);
}

bool LanSession::send_wounded_state_to(std::uint64_t peer_id, const WoundedStateEvent& event)
{
    if (!is_host())
        return false;
    const auto bytes = encode_wounded_state(event);
    return bytes && send_to_peer(peer_id, *bytes, true);
}

std::vector<FromPeer<ActorShots>> LanSession::take_actor_shots()
{
    return std::exchange(actor_shots_in_, {});
}

std::vector<FromPeer<PlayerGrenadeThrow>> LanSession::take_player_grenade_throws()
{
    return std::exchange(player_grenades_in_, {});
}

std::vector<FromPeer<PeerActorHit>> LanSession::take_peer_actor_hits()
{
    return std::exchange(peer_actor_hits_in_, {});
}

std::vector<FromPeer<PeerAnim>> LanSession::take_peer_anims()
{
    return std::exchange(peer_anims_in_, {});
}

std::vector<FromPeer<PeerPush>> LanSession::take_peer_pushes()
{
    return std::exchange(peer_pushes_in_, {});
}

std::vector<FromPeer<WoundedStateEvent>> LanSession::take_wounded_state_events()
{
    return std::exchange(wounded_events_in_, {});
}

bool LanSession::send_npc_script_anim(const NpcScriptAnim& anim, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_script_anim(anim) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_npc_shots(const NpcShots& shots, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_shots(shots) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_npc_grenade_throw(const NpcGrenadeThrow& grenade, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_grenade_throw(grenade) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_npc_state_edge(const NpcStateEdge& edge, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_state_edge(edge) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_monster_ability(const MonsterAbilityEffect& effect)
{
    const auto b = is_host() ? encode_monster_ability(effect) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, 0);
}
bool LanSession::send_monster_ability_to(std::uint64_t peer_id, const MonsterAbilityEffect& effect)
{
    const auto b = is_host() ? encode_monster_ability(effect) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_npc_sound(const NpcSound& sound, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_sound(sound) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_npc_flags(const NpcFlags& flags, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_flags(flags) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_npc_flags_to(std::uint64_t peer_id, const NpcFlags& flags)
{
    const auto b = is_host() ? encode_npc_flags(flags) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_npc_info_portion(const NpcInfoPortion& portion, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_info_portion(portion) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_community_relations(const CommunityRelations& rels, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_community_relations(rels) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_community_relations_to(std::uint64_t peer_id, const CommunityRelations& rels)
{
    const auto b = is_host() ? encode_community_relations(rels) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_npc_community_change(const NpcCommunityChange& change, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_npc_community_change(change) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_npc_community_change_to(std::uint64_t peer_id, const NpcCommunityChange& change)
{
    const auto b = is_host() ? encode_npc_community_change(change) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_peer_disguise(const PeerDisguise& disguise)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_peer_disguise(MessageType::PEER_DISGUISE, disguise);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_disguise_mirror(const PeerDisguise& disguise, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_peer_disguise(MessageType::DISGUISE_MIRROR, disguise)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_disguise_expose_to(std::uint64_t peer_id, const DisguiseExpose& expose)
{
    const auto b = is_host() ? encode_disguise_expose(expose)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_peer_faction_change(const PeerFactionChange& change)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_peer_faction_change(change);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_tele_event(const TeleEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_tele_event(ev) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}

std::vector<NpcScriptAnim> LanSession::take_npc_script_anims() { return std::exchange(npc_script_anims_in_, {}); }
std::vector<NpcShots> LanSession::take_npc_shots() { return std::exchange(npc_shots_in_, {}); }
std::vector<NpcGrenadeThrow> LanSession::take_npc_grenade_throws() { return std::exchange(npc_grenades_in_, {}); }
std::vector<NpcStateEdge> LanSession::take_npc_state_edges() { return std::exchange(npc_state_edges_in_, {}); }
std::vector<MonsterAbilityEffect> LanSession::take_monster_abilities() { return std::exchange(monster_abilities_in_, {}); }
std::vector<NpcSound> LanSession::take_npc_sounds() { return std::exchange(npc_sounds_in_, {}); }
std::vector<NpcFlags> LanSession::take_npc_flags() { return std::exchange(npc_flags_in_, {}); }
std::vector<NpcInfoPortion> LanSession::take_npc_info_portions() { return std::exchange(npc_info_portions_in_, {}); }
std::vector<CommunityRelations> LanSession::take_community_relations() { return std::exchange(community_relations_in_, {}); }
std::vector<NpcCommunityChange> LanSession::take_npc_community_changes() { return std::exchange(npc_community_changes_in_, {}); }
std::vector<FromPeer<PeerDisguise>> LanSession::take_peer_disguises() { return std::exchange(peer_disguises_in_, {}); }
std::vector<PeerDisguise> LanSession::take_disguise_mirrors() { return std::exchange(disguise_mirrors_in_, {}); }
std::vector<DisguiseExpose> LanSession::take_disguise_exposes() { return std::exchange(disguise_exposes_in_, {}); }
std::vector<FromPeer<PeerFactionChange>> LanSession::take_peer_faction_changes() { return std::exchange(peer_faction_changes_in_, {}); }
std::vector<TeleEvent> LanSession::take_tele_events() { return std::exchange(tele_events_in_, {}); }

bool LanSession::send_time_advance_request(const TimeAdvanceRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_time_advance_request(req);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_sleep_request(const SleepRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_sleep_request(req);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_sleep_begin(const SleepBegin& begin)
{
    const auto b = is_host() ? encode_sleep_begin(begin) : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, 0);
}
bool LanSession::send_emission(const EmissionState& state, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_emission(MessageType::EMISSION, state)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_emission_sync_to(std::uint64_t peer_id, const EmissionState& state)
{
    const auto b = is_host() ? encode_emission(MessageType::EMISSION_SYNC_WITH, state)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_anomaly_zones_sync(const AnomalyZonesSync& sync, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_anomaly_zones_sync(sync)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_anomaly_zones_sync_to(std::uint64_t peer_id, const AnomalyZonesSync& sync)
{
    const auto b = is_host() ? encode_anomaly_zones_sync(sync)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_zone_state(const ZoneStateEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_zone_state(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_pulse_anomaly(const PulseAnomalyEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_pulse_anomaly(ev);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_world_effector(const WorldEffectorEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_world_effector(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_level_music(const LevelMusicEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_level_music(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_join_torrid_zones_to(std::uint64_t peer_id, const JoinTorridZones& tz)
{
    const auto b = is_host() ? encode_join_torrid_zones(tz)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_join_artifact_paths_to(std::uint64_t peer_id, const JoinArtifactPaths& ap)
{
    const auto b = is_host() ? encode_join_artifact_paths(ap)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_artifact_pos(const ArtifactPosEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_artifact_pos(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, false, exclude_peer_id);
}
bool LanSession::send_artifact_reveal(const ArtifactRevealEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_artifact_reveal(ev);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_artifact_reveal_to(std::uint64_t peer_id, const ArtifactRevealEvent& ev)
{
    const auto b = is_host() ? encode_artifact_reveal(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_detector_beep(const DetectorBeepEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_detector_beep(ev);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, false, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_unreliable(connection_, *b);
}
bool LanSession::send_peer_teleport_request(const PeerTeleportRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_peer_teleport_request(req);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_teleport_all(const TeleportAllEvent& ev)
{
    const auto b = is_host() ? encode_teleport_all(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, 0);
}
bool LanSession::send_alife_teleport(const AlifeTeleportEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_alife_teleport(ev);
    if (!b) return false;
    if (is_host()) return broadcast_connected(*b, true, exclude_peer_id);
    return state_ == State::connected && send_reliable(connection_, *b);
}
bool LanSession::send_restrictor_effect(const RestrictorEffectEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_restrictor_effect(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_join_routes_to(std::uint64_t peer_id, const JoinRoutes& jr)
{
    const auto b = is_host() ? encode_join_routes(jr)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_route_opened(const RoutePair& rp, std::uint64_t exclude_peer_id)
{
    const auto b = encode_route_opened(rp);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}

std::vector<FromPeer<TimeAdvanceRequest>> LanSession::take_time_advance_requests() { return std::exchange(time_advance_reqs_in_, {}); }
std::vector<FromPeer<SleepRequest>> LanSession::take_sleep_requests() { return std::exchange(sleep_reqs_in_, {}); }
std::vector<SleepBegin> LanSession::take_sleep_begins() { return std::exchange(sleep_begins_in_, {}); }
std::vector<EmissionState> LanSession::take_emissions() { return std::exchange(emissions_in_, {}); }
std::vector<EmissionState> LanSession::take_emission_syncs() { return std::exchange(emission_syncs_in_, {}); }
std::vector<AnomalyZonesSync> LanSession::take_anomaly_zones_syncs() { return std::exchange(anomaly_zones_in_, {}); }
std::vector<ZoneStateEvent> LanSession::take_zone_states() { return std::exchange(zone_states_in_, {}); }
std::vector<FromPeer<PulseAnomalyEvent>> LanSession::take_pulse_anomalies() { return std::exchange(pulse_anomalies_in_, {}); }
std::vector<WorldEffectorEvent> LanSession::take_world_effectors() { return std::exchange(world_effectors_in_, {}); }
std::vector<LevelMusicEvent> LanSession::take_level_musics() { return std::exchange(level_musics_in_, {}); }
std::vector<JoinTorridZones> LanSession::take_join_torrid_zones() { return std::exchange(join_torrid_zones_in_, {}); }
std::vector<JoinArtifactPaths> LanSession::take_join_artifact_paths() { return std::exchange(join_artifact_paths_in_, {}); }
std::vector<ArtifactPosEvent> LanSession::take_artifact_positions() { return std::exchange(artifact_positions_in_, {}); }
std::vector<FromPeer<ArtifactRevealEvent>> LanSession::take_artifact_reveals() { return std::exchange(artifact_reveals_in_, {}); }
std::vector<FromPeer<DetectorBeepEvent>> LanSession::take_detector_beeps() { return std::exchange(detector_beeps_in_, {}); }
std::vector<FromPeer<PeerTeleportRequest>> LanSession::take_peer_teleport_requests() { return std::exchange(peer_teleport_reqs_in_, {}); }
std::vector<TeleportAllEvent> LanSession::take_teleport_alls() { return std::exchange(teleport_alls_in_, {}); }
std::vector<FromPeer<AlifeTeleportEvent>> LanSession::take_alife_teleports() { return std::exchange(alife_teleports_in_, {}); }
std::vector<RestrictorEffectEvent> LanSession::take_restrictor_effects() { return std::exchange(restrictor_effects_in_, {}); }
std::vector<JoinRoutes> LanSession::take_join_routes() { return std::exchange(join_routes_in_, {}); }
std::vector<FromPeer<RoutePair>> LanSession::take_route_openeds() { return std::exchange(route_openeds_in_, {}); }

bool LanSession::send_join_map_spots_to(std::uint64_t peer_id, const JoinMapSpots& bulk)
{
    const auto b = is_host() ? encode_join_map_spots(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_map_spot_delta(const MapSpotDelta& delta, std::uint64_t exclude_peer_id)
{
    const auto b = encode_map_spot_delta(delta);
    if (!b) return false;
    if (is_host()) return broadcast_connected(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_join_stash_spots_to(std::uint64_t peer_id, const JoinStashSpots& bulk)
{
    const auto b = is_host() ? encode_join_stash_spots(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_pda_stash_reveal(const PdaStashReveal& reveal)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_pda_stash_reveal(reveal);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_join_squad_registry_to(std::uint64_t peer_id, const JoinSquadRegistry& bulk)
{
    const auto b = is_host() ? encode_join_squad_registry(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_squad_registry(const SquadDelta& delta, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_squad_registry(delta)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_squad_registry_to(std::uint64_t peer_id, const SquadDelta& delta)
{
    const auto b = is_host() ? encode_squad_registry(delta)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_map_mark(const MapMarkEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_map_mark(ev);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, true, exclude_peer_id);
    if (ev.op == MapMarkOp::snapshot) return false;
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_map_mark_to(std::uint64_t peer_id, const MapMarkEvent& ev)
{
    const auto b = is_host() ? encode_map_mark(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_player_tag(const PlayerTagEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_player_tag(ev);
    if (!b) return false;
    if (is_host()) return broadcast_connected(*b, true, exclude_peer_id);
    return state_ == State::connected && send_reliable(connection_, *b);
}
bool LanSession::send_game_news(const GameNewsEvent& news, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_game_news(news)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_peer_screen_msg_to(std::uint64_t peer_id, const PeerScreenMsgEvent& msg)
{
    const auto b = is_host() ? encode_peer_screen_msg(msg)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_stat_increment(const StatIncrementEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_stat_increment(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_stat_increment_to(std::uint64_t peer_id, const StatIncrementEvent& ev)
{
    const auto b = is_host() ? encode_stat_increment(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_ranking_request(const RankingRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_ranking_request(req);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_ranking_response_to(std::uint64_t peer_id, const RankingResponse& rsp)
{
    const auto b = is_host() ? encode_ranking_response(rsp)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_join_achievements_to(std::uint64_t peer_id, const StringListBulk& bulk)
{
    const auto b = is_host() ? encode_string_list_bulk(MessageType::JOIN_ACHIEVEMENTS, bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_achievement_earned(std::string_view name, std::uint64_t exclude_peer_id)
{
    const auto b = encode_named_unlock(MessageType::ACHIEVEMENT_EARNED, name);
    if (!b) return false;
    if (is_host()) return broadcast_connected(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_join_encyclopedia_to(std::uint64_t peer_id, const StringListBulk& bulk)
{
    const auto b = is_host() ? encode_string_list_bulk(MessageType::JOIN_ENCYCLOPEDIA, bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_encyclopedia_unlocked(std::string_view section, std::uint64_t exclude_peer_id)
{
    const auto b = encode_named_unlock(MessageType::ENCYCLOPEDIA_UNLOCKED, section);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_rf_bind(const RfBindEvent& rf, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_rf_bind(rf)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_rf_bind_to(std::uint64_t peer_id, const RfBindEvent& rf)
{
    const auto b = is_host() ? encode_rf_bind(rf)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_radio_channel_state(const RadioChannelState& ch, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_radio_channel_state(ch)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, true, exclude_peer_id);
}
bool LanSession::send_radio_channel_state_to(std::uint64_t peer_id, const RadioChannelState& ch)
{
    const auto b = is_host() ? encode_radio_channel_state(ch)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}

std::vector<JoinMapSpots> LanSession::take_join_map_spots() { return std::exchange(join_map_spots_in_, {}); }
std::vector<FromPeer<MapSpotDelta>> LanSession::take_map_spot_deltas() { return std::exchange(map_spot_deltas_in_, {}); }
std::vector<JoinStashSpots> LanSession::take_join_stash_spots() { return std::exchange(join_stash_spots_in_, {}); }
std::vector<FromPeer<PdaStashReveal>> LanSession::take_pda_stash_reveals() { return std::exchange(pda_stash_reveals_in_, {}); }
std::vector<JoinSquadRegistry> LanSession::take_join_squad_registries() { return std::exchange(join_squad_registry_in_, {}); }
std::vector<SquadDelta> LanSession::take_squad_deltas() { return std::exchange(squad_deltas_in_, {}); }
std::vector<FromPeer<MapMarkEvent>> LanSession::take_map_marks() { return std::exchange(map_marks_in_, {}); }
std::vector<FromPeer<PlayerTagEvent>> LanSession::take_player_tags() { return std::exchange(player_tags_in_, {}); }
std::vector<GameNewsEvent> LanSession::take_game_news() { return std::exchange(game_news_in_, {}); }
std::vector<PeerScreenMsgEvent> LanSession::take_peer_screen_msgs() { return std::exchange(peer_screen_msgs_in_, {}); }
std::vector<StatIncrementEvent> LanSession::take_stat_increments()
{
    if (!guest_live_)
        return {};
    return std::exchange(stat_increments_in_, {});
}
std::vector<FromPeer<RankingRequest>> LanSession::take_ranking_requests() { return std::exchange(ranking_requests_in_, {}); }
std::vector<RankingResponse> LanSession::take_ranking_responses() { return std::exchange(ranking_responses_in_, {}); }
std::vector<StringListBulk> LanSession::take_join_achievements()
{
    if (!guest_live_)
        return {};
    return std::exchange(join_achievements_in_, {});
}
std::vector<FromPeer<std::string>> LanSession::take_achievement_earneds()
{
    if (!is_host() && !guest_live_)
        return {};
    return std::exchange(achievement_earneds_in_, {});
}
std::vector<StringListBulk> LanSession::take_join_encyclopedias() { return std::exchange(join_encyclopedia_in_, {}); }
std::vector<FromPeer<std::string>> LanSession::take_encyclopedia_unlockeds() { return std::exchange(encyclopedia_unlockeds_in_, {}); }
std::vector<RfBindEvent> LanSession::take_rf_binds() { return std::exchange(rf_binds_in_, {}); }
std::vector<RadioChannelState> LanSession::take_radio_channel_states() { return std::exchange(radio_channel_states_in_, {}); }

// Stage 8 send/take implementations.
bool LanSession::send_join_destroyed_objects_to(std::uint64_t peer_id, const JoinDestroyedObjects& bulk)
{
    const auto b = is_host() ? encode_join_destroyed_objects(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && send_to_peer(peer_id, *b, true);
}
bool LanSession::send_destroyable_destroy(const DestroyableDestroy& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_destroyable_destroy(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_explosive_explode(const ExplosiveExplode& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_explosive_explode(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_peer_destroyable_hit(const PeerDestroyableHit& hit)
{
    if (is_host() || state_ != State::connected || !world_create_seen_) return false;
    PeerDestroyableHit stamped = hit;
    if (stamped.sender_id == 0) stamped.sender_id = local_player_id();
    const auto b = encode_peer_destroyable_hit(stamped);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_phys_state_bulk(const PhysStateBulk& bulk, bool reliable)
{
    const auto b = is_host() ? encode_phys_state_bulk(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, reliable);
}
bool LanSession::send_phys_impulse(const PhysImpulseEvent& ev, std::uint64_t exclude_peer_id)
{
    const auto b = encode_phys_impulse(ev);
    if (!b) return false;
    if (is_host()) return broadcast_ready(*b, true, exclude_peer_id);
    return state_ == State::connected && world_create_seen_ && send_reliable(connection_, *b);
}
bool LanSession::send_corpse_pose(const CorpsePoseBulk& bulk, bool reliable)
{
    const auto b = is_host() ? encode_corpse_pose(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_ready(*b, reliable);
}
bool LanSession::send_corpse_drag(const CorpseDragEvent& ev)
{
    if (is_host() || state_ != State::connected || !world_create_seen_) return false;
    CorpseDragEvent stamped = ev;
    if (stamped.sender_id == 0) stamped.sender_id = local_player_id();
    const auto b = encode_corpse_drag(stamped);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_world_object_spawn(const WorldObjectSpawn& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_world_object_spawn(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_world_object_remove(const WorldObjectRemove& ev, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_world_object_remove(ev)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_static_released(const StaticReleasedBulk& bulk, std::uint64_t exclude_peer_id)
{
    const auto b = is_host() ? encode_static_released(bulk)
                             : std::expected<WireBytes, const char*>{std::unexpected("Host only")};
    return b && broadcast_connected(*b, true, exclude_peer_id);
}
bool LanSession::send_despawn_request(const DespawnRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_) return false;
    const auto b = encode_despawn_request(req);
    return b && send_reliable(connection_, *b);
}
bool LanSession::send_peer_mine_plant(const PeerMinePlant& plant)
{
    if (is_host() || state_ != State::connected || !world_create_seen_) return false;
    const auto b = encode_peer_mine_plant(plant);
    return b && send_reliable(connection_, *b);
}

std::vector<JoinDestroyedObjects> LanSession::take_join_destroyed_objects() { return std::exchange(join_destroyed_objects_in_, {}); }
std::vector<DestroyableDestroy> LanSession::take_destroyable_destroys() { return std::exchange(destroyable_destroys_in_, {}); }
std::vector<ExplosiveExplode> LanSession::take_explosive_explodes() { return std::exchange(explosive_explodes_in_, {}); }
std::vector<FromPeer<PeerDestroyableHit>> LanSession::take_peer_destroyable_hits() { return std::exchange(peer_destroyable_hits_in_, {}); }
std::vector<PhysStateBulk> LanSession::take_phys_state_bulks() { return std::exchange(phys_state_bulks_in_, {}); }
std::vector<FromPeer<PhysImpulseEvent>> LanSession::take_phys_impulses() { return std::exchange(phys_impulses_in_, {}); }
std::vector<CorpsePoseBulk> LanSession::take_corpse_poses() { return std::exchange(corpse_poses_in_, {}); }
std::vector<FromPeer<CorpseDragEvent>> LanSession::take_corpse_drags() { return std::exchange(corpse_drags_in_, {}); }
std::vector<WorldObjectSpawn> LanSession::take_world_object_spawns() { return std::exchange(world_object_spawns_in_, {}); }
std::vector<WorldObjectRemove> LanSession::take_world_object_removes() { return std::exchange(world_object_removes_in_, {}); }
std::vector<StaticReleasedBulk> LanSession::take_static_releaseds() { return std::exchange(static_releaseds_in_, {}); }
std::vector<FromPeer<DespawnRequest>> LanSession::take_despawn_requests() { return std::exchange(despawn_requests_in_, {}); }
std::vector<FromPeer<PeerMinePlant>> LanSession::take_peer_mine_plants() { return std::exchange(peer_mine_plants_in_, {}); }

bool LanSession::send_voice(const VoicePacket& packet)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto b = encode_voice_packet(packet);
    return b && send_unreliable(connection_, *b);
}

bool LanSession::send_voice_to(std::uint64_t peer_id, const VoicePacket& packet)
{
    if (!is_host())
        return false;
    auto* slot = find_peer(peer_id);
    if (!slot || slot->state != State::connected || slot->world_rows_state != WorldRowsState::sent)
        return false;
    const auto b = encode_voice_packet(packet);
    return b && send_unreliable(slot->connection, *b);
}

std::vector<FromPeer<TimedVoicePacket>> LanSession::take_host_voice_packets()
{
    const std::uint64_t now_ms = voice_steady_ms();
    std::vector<FromPeer<TimedVoicePacket>> out;
    out.reserve(host_voice_packets_in_.size());
    while (!host_voice_packets_in_.empty())
    {
        auto item = std::move(host_voice_packets_in_.front());
        host_voice_packets_in_.pop_front();
        if (now_ms >= item.value.recv_ms && (now_ms - item.value.recv_ms) > voice_max_queue_age_ms)
            continue;
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<TimedVoicePacket> LanSession::take_peer_voice_packets()
{
    const std::uint64_t now_ms = voice_steady_ms();
    std::vector<TimedVoicePacket> out;
    out.reserve(peer_voice_packets_in_.size());
    while (!peer_voice_packets_in_.empty())
    {
        auto item = std::move(peer_voice_packets_in_.front());
        peer_voice_packets_in_.pop_front();
        if (now_ms >= item.recv_ms && (now_ms - item.recv_ms) > voice_max_queue_age_ms)
            continue;
        out.push_back(std::move(item));
    }
    return out;
}

bool LanSession::send_peer_level_request(const PeerLevelRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_ || !rules().allow_level_change)
        return false;
    const auto bytes = encode_peer_level_request(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_quicksave_request(const PeerSaveRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_ || !rules().allow_save_load)
        return false;
    const auto bytes = encode_peer_quicksave_request(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_load_last_save_request(const PeerLoadRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_ || !rules().allow_save_load)
        return false;
    const auto bytes = encode_peer_load_last_save_request(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_host_game_saved(const HostGameSaved& saved)
{
    const auto bytes = encode_host_game_saved(saved);
    return bytes && broadcast_ready(*bytes, true);
}

std::optional<SessionResetKind> LanSession::take_session_reset()
{
    return std::exchange(session_reset_in_, std::nullopt);
}

std::optional<PeerLevelRequest> LanSession::take_peer_level_request()
{
    return std::exchange(peer_level_request_in_, std::nullopt);
}

std::optional<PeerSaveRequest> LanSession::take_peer_quicksave_request()
{
    return std::exchange(peer_save_request_in_, std::nullopt);
}

std::optional<PeerLoadRequest> LanSession::take_peer_load_last_save_request()
{
    return std::exchange(peer_load_request_in_, std::nullopt);
}

std::optional<HostGameSaved> LanSession::take_host_game_saved()
{
    return std::exchange(host_game_saved_in_, std::nullopt);
}

std::optional<PeerProgress> LanSession::take_peer_progress()
{
    if (peer_progresses_in_.empty())
        return std::nullopt;
    auto p = peer_progresses_in_.front().value;
    peer_progresses_in_.erase(peer_progresses_in_.begin());
    return p;
}

std::optional<PeerInventorySnapshot> LanSession::take_player_inventory()
{
    if (player_inventories_in_.empty())
        return std::nullopt;
    auto inv = std::move(player_inventories_in_.front().value);
    player_inventories_in_.erase(player_inventories_in_.begin());
    return inv;
}

bool LanSession::take_request_inventory()
{
    return std::exchange(request_inventory_in_, false);
}

std::optional<PeerInventorySnapshot> LanSession::take_peer_inventory_restore()
{
    return std::exchange(peer_inventory_restore_in_, std::nullopt);
}

std::vector<PlayerNameChange> LanSession::take_player_name_changes()
{
    std::vector<PlayerNameChange> out;
    out.reserve(name_changes_in_.size());
    for (auto& entry : name_changes_in_)
        out.push_back(std::move(entry.value));
    name_changes_in_.clear();
    return out;
}

bool LanSession::send_player_chat(const PlayerChat& chat, std::uint64_t exclude_peer_id)
{
    const auto bytes = encode_player_chat(chat);
    if (!bytes)
        return false;
    if (is_host())
    {
        const std::uint64_t exclude = exclude_peer_id ? exclude_peer_id : chat.player_id;
        return broadcast_connected(*bytes, true, exclude);
    }
    return state_ == State::connected && send_reliable(connection_, *bytes);
}

std::vector<PlayerChat> LanSession::take_player_chats()
{
    std::vector<PlayerChat> out(player_chats_in_.begin(), player_chats_in_.end());
    player_chats_in_.clear();
    return out;
}

void LanSession::fail_world_rows(std::string_view reason)
{
    if (state_ == State::connected)
        drop(std::string(reason), world_rows_failed);
}

void LanSession::fail_world_fixtures(std::string_view reason)
{
    drop(std::string(reason), world_fixtures_failed);
}

void LanSession::fail_creature_sync(std::string_view reason)
{
    drop(std::string(reason), creature_sync_failed);
}

void LanSession::fail_item_sync(std::string_view reason)
{
    drop(std::string(reason), item_sync_failed);
}

void LanSession::fail_env_sync(std::string_view reason)
{
    drop(std::string(reason), env_sync_failed);
}

void LanSession::on_status(const TransportStatusEvent& event)
{
    auto* transport = active_transport();
    if (!transport)
        return;
    if (event.state == ConnState::connecting && is_host() && event.listen == listener_)
    {
        if (host_peers_.size() >= max_peers_)
        {
            transport->close_connection(event.conn, busy, false);
            return;
        }
        if (!transport->accept_connection(event.conn))
        {
            transport->close_connection(event.conn, failure, false);
            error_ = "Cannot accept the incoming xrRazom connection";
            error_key_ = "ui_xrr_err_connection_lost";
            return;
        }
        HostPeerSlot slot;
        slot.connection = event.conn;
        slot.state = State::checking;
        slot.deadline = Clock::now() + handshake_timeout;
        host_peers_.push_back(std::move(slot));
        error_.clear();
        error_key_.clear();
        sync_host_aggregate_state();
        return;
    }

    if (is_host())
    {
        auto* slot = find_peer_by_conn(event.conn);
        if (!slot)
            return;
        if (event.state == ConnState::closed_by_peer || event.state == ConnState::problem_detected)
            slot->remote_close = slot->remote_close.value_or(event.end_reason);
        return;
    }

    if (event.conn != connection_)
        return;
    if (event.state == ConnState::connected)
    {
        state_ = State::checking;
        deadline_ = Clock::now() + handshake_timeout;
        if (!send_reliable(connection_, outgoing_hello_) && !remote_close_)
            remote_close_ = failure;
    }
    if (event.state == ConnState::closed_by_peer || event.state == ConnState::problem_detected)
        remote_close_ = remote_close_.value_or(event.end_reason);
}

void LanSession::accept_hello(ConnHandle conn, std::span<const std::uint8_t> packet)
{
    const auto peer = decode_hello(packet);
    std::optional<HelloError> mismatch = peer ? check_hello(local_hello_, *peer) : std::optional{peer.error()};
    if (!mismatch)
    {
        const std::string peer_key = normalize_peer_key(peer->nickname);
        for (const auto& other : host_peers_)
        {
            if (other.connection == conn || other.state != State::connected)
                continue;
            if (other.peer_id == peer->player_id)
            {
                mismatch = HelloError::duplicate_player_id;
                break;
            }
            if (!peer_key.empty() && normalize_peer_key(other.peer_nickname) == peer_key)
            {
                mismatch = HelloError::duplicate_nickname;
                break;
            }
        }
    }

    if (!mismatch)
    {
        const auto accepted_pkt = encode_hello_accepted(local_hello_.player_id, local_hello_.nickname, local_rules_);
        std::optional<std::string> saved_faction;
        if (returning_peer_lookup_)
            saved_faction = returning_peer_lookup_(peer->player_id, peer->nickname);
        if (saved_faction && !saved_faction->empty())
        {
            const auto ok_pkt = encode_character_accepted(0, "");
            if (send_reliable(conn, accepted_pkt) && send_reliable(conn, ok_pkt))
            {
                if (auto* slot = find_peer_by_conn(conn))
                {
                    slot->peer_id = peer->player_id;
                    slot->peer_nickname = peer->nickname;
                    slot->faction = std::move(*saved_faction);
                    slot->returning_peer = true;
                    slot->state = State::connected;
                    slot->character_state = CharacterState::selected;
                    sync_host_aggregate_state();
                }
            }
            else
                drop_host_peer(conn, "Cannot resume returning xrRazom peer", failure);
            return;
        }
        ShowStartInfo start = show_start_provider_ ? show_start_provider_() : ShowStartInfo{};
        if (!valid_show_start(start))
            start = ShowStartInfo{};
        const auto start_pkt = encode_show_start(start);
        if (send_reliable(conn, accepted_pkt) && send_reliable(conn, start_pkt))
        {
            if (auto* slot = find_peer_by_conn(conn))
            {
                slot->peer_id = peer->player_id;
                slot->peer_nickname = peer->nickname;
                slot->returning_peer = false;
                slot->show_start = std::move(start);
                slot->state = State::connected;
                slot->character_state = CharacterState::choosing;
                sync_host_aggregate_state();
            }
        }
        else
            drop_host_peer(conn, "Cannot open xrRazom character selection", failure);
        return;
    }

    std::expected<WireBytes, HelloError> message = std::unexpected(*mismatch);
    if (*mismatch == HelloError::config_mismatch)
        message = encode_hello_mods_diff({DiffKind::config_rejected, local_hello_.config_files});
    else if (*mismatch == HelloError::world_mismatch)
        message = encode_hello_mods_diff({DiffKind::world_rejected, {}, local_hello_.world_crc});

    const bool sent_diff = message && send_reliable(conn, *message);
    drop_host_peer(conn, std::string(hello_error_text(*mismatch)), reason_code(*mismatch), sent_diff);
}

bool LanSession::select_character(const PeerCharacterChoice& choice)
{
    if (is_host() || character_state_ != CharacterState::choosing || !valid_faction(choice.faction))
        return false;
    if (show_start_in_ && !show_start_in_->faction.empty() && choice.faction != show_start_in_->faction)
        return false;
    if (choice.money > max_character_money || choice.loadout.size() > max_character_loadout_items)
        return false;
    for (const auto& sec : choice.loadout)
        if (!valid_section_name(sec))
            return false;
    if (!choice.name.empty() && !valid_peer_nickname(choice.name))
        return false;
    if (!choice.icon.empty() && !valid_icon_name(choice.icon))
        return false;

    WireWriter packet;
    packet.u8(static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_SELECT));
    packet.u64(local_hello_.player_id);
    packet.string(choice.faction);
    packet.u32(choice.money);
    packet.u16(static_cast<std::uint16_t>(choice.loadout.size()));
    for (const auto& sec : choice.loadout)
        packet.string(sec);
    packet.string(choice.name);
    packet.string(choice.icon);
    if (!packet.good())
        return false;
    const auto bytes = std::move(packet).take();
    if (!send_reliable(connection_, bytes))
        return false;
    pending_character_choice_ = choice;
    character_error_key_.clear();
    faction_ = choice.faction;
    character_state_ = CharacterState::submitting;
    deadline_ = Clock::now() + handshake_timeout;
    return true;
}

bool LanSession::select_character(std::string_view faction)
{
    PeerCharacterChoice choice;
    choice.faction = std::string(faction);
    return select_character(choice);
}

bool LanSession::receive_host_character(ConnHandle conn, std::span<const std::uint8_t> packet)
{
    auto* slot = find_peer_by_conn(conn);
    if (!slot)
        return false;
    WireReader selection(packet);
    if (slot->character_state != CharacterState::choosing ||
        selection.u8() != static_cast<std::uint8_t>(MessageType::PEER_CHARACTER_SELECT) ||
        selection.u64() != slot->peer_id)
        return false;
    PeerCharacterChoice choice;
    choice.faction = selection.string();
    choice.money = selection.u32();
    const std::uint16_t loadout_count = selection.u16();
    if (!selection.good() || loadout_count > max_character_loadout_items)
        return false;
    choice.loadout.reserve(loadout_count);
    for (std::uint16_t i = 0; i < loadout_count; ++i)
        choice.loadout.emplace_back(selection.string());
    choice.name = selection.string();
    choice.icon = selection.string();
    if (!selection.finished())
        return false;

    auto reject = [&](std::string_view err_key)
    {
        if (!send_reliable(conn, encode_character_accepted(1, err_key)))
            drop_host_peer(conn, "Cannot reject xrRazom character selection", failure);
        return true;
    };

    if (!valid_faction(choice.faction) ||
        (!slot->show_start.faction.empty() && choice.faction != slot->show_start.faction))
        return reject("ui_xrr_lan_character_failed");

    if (!choice.name.empty())
    {
        if (!valid_peer_nickname(choice.name))
            return reject("ui_xrr_lan_nick_invalid");
        const std::string chosen_key = normalize_peer_key(choice.name);
        if (chosen_key == normalize_peer_key(local_hello_.nickname))
            return reject("ui_xrr_err_duplicate_nickname");
        for (const auto& other : host_peers_)
        {
            if (other.connection == conn || other.state != State::connected)
                continue;
            if (!chosen_key.empty() && normalize_peer_key(other.peer_nickname) == chosen_key)
                return reject("ui_xrr_err_duplicate_nickname");
        }
    }

    if (choice.money > max_character_money)
        return reject("ui_xrr_lan_character_invalid_loadout");
    for (const auto& sec : choice.loadout)
        if (!valid_section_name(sec))
            return reject("ui_xrr_lan_character_invalid_loadout");
    if (!choice.icon.empty() && !valid_icon_name(choice.icon))
        return reject("ui_xrr_lan_character_invalid_loadout");

    if (character_validator_)
    {
        const std::string err_key = character_validator_(slot->peer_id, slot->peer_nickname, slot->show_start, choice);
        if (!err_key.empty())
            return reject(err_key);
    }

    if (!send_reliable(conn, encode_character_accepted(0, "")))
    {
        drop_host_peer(conn, "Cannot confirm xrRazom character selection", failure);
        return true;
    }
    slot->faction = choice.faction;
    if (!choice.name.empty())
        slot->peer_nickname = choice.name;
    slot->character_state = CharacterState::selected;
    return true;
}

bool LanSession::receive_guest_character(std::span<const std::uint8_t> packet)
{
    if (character_state_ == CharacterState::unavailable)
    {
        if (auto start = decode_show_start(packet))
        {
            show_start_in_ = std::move(*start);
            character_error_key_.clear();
            returning_peer_ = false;
            character_state_ = CharacterState::choosing;
            return true;
        }
        if (auto accepted = decode_character_accepted(packet); accepted && accepted->status == 0)
        {
            returning_peer_ = true;
            character_error_key_.clear();
            character_state_ = CharacterState::selected;
            return true;
        }
        return false;
    }
    if (character_state_ == CharacterState::submitting)
    {
        auto accepted = decode_character_accepted(packet);
        if (!accepted)
            return false;
        if (accepted->status == 0)
        {
            confirmed_character_choice_ = std::move(pending_character_choice_);
            pending_character_choice_.reset();
            if (confirmed_character_choice_ && !confirmed_character_choice_->name.empty())
                local_hello_.nickname = confirmed_character_choice_->name;
            character_error_key_.clear();
            character_state_ = CharacterState::selected;
        }
        else
        {
            pending_character_choice_.reset();
            character_error_key_ = accepted->error_key.empty()
                ? std::string("ui_xrr_lan_character_failed")
                : std::move(accepted->error_key);
            deadline_ = {};
            character_state_ = CharacterState::choosing;
        }
        return true;
    }
    return false;
}

void LanSession::receive_fixture_delta(std::span<const std::uint8_t> packet)
{
    if (is_host() || world_rows_state_ != WorldRowsState::received || !world_create_seen_)
    {
        fail_world_fixtures("xrRazom fixture change arrived before WORLD_CREATE");
        return;
    }
    auto delta = decode_fixture_delta(packet);
    if (!delta)
    {
        fail_world_fixtures(delta.error());
        return;
    }
    if (fixture_deltas_in_.size() == max_buffered_fixture_deltas ||
        delta->row.size() > max_buffered_fixture_bytes - fixture_bytes_in_)
    {
        fail_world_fixtures("Too many pending xrRazom fixture changes");
        return;
    }
    fixture_bytes_in_ += delta->row.size();
    fixture_deltas_in_.push_back(std::move(*delta));
}

void LanSession::receive_creature_edge(std::span<const std::uint8_t> packet)
{
    if (is_host() || world_rows_state_ != WorldRowsState::received || !world_create_seen_)
    {
        fail_creature_sync("xrRazom creature edge arrived before WORLD_CREATE");
        return;
    }
    auto edge = decode_creature_edge(packet);
    if (!edge)
    {
        fail_creature_sync(edge.error());
        return;
    }
    if (creature_edges_in_.size() == max_buffered_creature_edges ||
        edge->row.size() > max_buffered_creature_bytes - creature_bytes_in_)
    {
        fail_creature_sync("Too many pending xrRazom creature edges");
        return;
    }
    creature_bytes_in_ += edge->row.size();
    creature_edges_in_.push_back(std::move(*edge));
}

void LanSession::receive_world_mdata(std::span<const std::uint8_t> packet)
{
    if (is_host() || !world_create_seen_)
    {
        drop("Unexpected xrRazom WORLD_MDATA message", reason_code(HelloError::unexpected_message));
        return;
    }
    auto entry = decode_world_mdata(packet);
    if (!entry)
    {
        drop(entry.error(), reason_code(HelloError::unexpected_message));
        return;
    }
    if (world_mdata_in_.size() == max_buffered_world_mdata ||
        entry->blob.size() > max_buffered_world_mdata_bytes - world_mdata_bytes_in_)
    {
        drop("Too many pending xrRazom WORLD_MDATA updates", reason_code(HelloError::unexpected_message));
        return;
    }
    world_mdata_bytes_in_ += entry->blob.size();
    world_mdata_in_.push_back(std::move(*entry));
}

void LanSession::receive_player_action(std::uint64_t expected_peer_id, std::uint64_t player_id, PlayerAction action)
{
    if (is_host())
    {
        if (player_id != expected_peer_id)
            return;
    }
    else
    {
        if (player_id == 0 || player_id == local_hello_.player_id)
            return;
    }
    if (player_actions_in_.size() == max_buffered_player_actions)
    {
        drop("Too many pending xrRazom player actions", reason_code(HelloError::unexpected_message));
        return;
    }
    player_actions_in_.push_back(std::move(action));
}

void LanSession::receive_host(ConnHandle conn, std::span<const std::uint8_t> packet, bool reliable)
{
    auto* slot = find_peer_by_conn(conn);
    if (!slot)
        return;
    if (packet.empty() || !accepts_message(Role::host, packet.front()))
    {
        drop_host_peer(conn, "Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    const auto type = static_cast<MessageType>(packet.front());
    if (!reliable && type != MessageType::PLAYER_STATE && type != MessageType::ALIFE_NPC_STATE_BULK &&
        type != MessageType::DETECTOR_BEEP && type != MessageType::PLAYER_VOICE)
    {
        drop_host_peer(conn, "Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (slot->state != State::connected)
    {
        if (slot->state != State::checking)
        {
            drop_host_peer(conn, "Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
            return;
        }
        accept_hello(conn, packet);
        return;
    }

    const std::uint64_t sender_id = slot->peer_id;
    const bool peer_world_sent = (slot->world_rows_state == WorldRowsState::sent);

    if (type == MessageType::PEER_NPC_HIT)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom PEER_NPC_HIT message", creature_sync_failed);
            return;
        }
        auto hit = decode_peer_npc_hit(packet);
        if (!hit)
        {
            drop_host_peer(conn, hit.error(), creature_sync_failed);
            return;
        }
        if (peer_npc_hits_in_.size() >= max_buffered_combat_hits)
        {
            drop_host_peer(conn, "Too many pending xrRazom PEER_NPC_HIT messages", creature_sync_failed);
            return;
        }
        peer_npc_hits_in_.push_back({sender_id, *hit});
    }
    else if (type == MessageType::ITEM_INTENT)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom ITEM_INTENT message", item_sync_failed);
            return;
        }
        auto intent = decode_item_intent(packet);
        if (!intent)
        {
            drop_host_peer(conn, intent.error(), item_sync_failed);
            return;
        }
        if (item_intents_in_.size() >= max_buffered_item_events ||
            intent->row.size() > max_buffered_item_bytes - item_intent_bytes_in_)
        {
            drop_host_peer(conn, "Too many pending xrRazom ITEM_INTENT messages", item_sync_failed);
            return;
        }
        item_intent_bytes_in_ += intent->row.size();
        item_intents_in_.push_back({sender_id, std::move(*intent)});
    }
    else if (type == MessageType::JOIN_INFO_PORTIONS)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom JOIN_INFO_PORTIONS message", env_sync_failed);
            return;
        }
        auto batch = decode_info_portions(packet);
        if (!batch)
        {
            drop_host_peer(conn, batch.error(), env_sync_failed);
            return;
        }
        if (info_events_in_.size() >= max_buffered_info_events)
        {
            drop_host_peer(conn, "Too many pending xrRazom info portion updates", env_sync_failed);
            return;
        }
        info_events_in_.push_back({sender_id, InfoPortionEvent(std::move(*batch))});
    }
    else if (type == MessageType::INFO_PORTION_DISABLE)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom INFO_PORTION_DISABLE message", env_sync_failed);
            return;
        }
        auto disable = decode_info_portion_disable(packet);
        if (!disable)
        {
            drop_host_peer(conn, disable.error(), env_sync_failed);
            return;
        }
        if (info_events_in_.size() >= max_buffered_info_events)
        {
            drop_host_peer(conn, "Too many pending xrRazom info portion disables", env_sync_failed);
            return;
        }
        info_events_in_.push_back({sender_id, InfoPortionEvent(std::move(*disable))});
    }
    else if (type == MessageType::NPC_LOCK || type == MessageType::NPC_UNLOCK)
    {
        const auto event = decode_npc_lock(packet);
        if (!peer_world_sent || !event || npc_lock_events_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom NPC lock", env_sync_failed);
            return;
        }
        npc_lock_events_.push_back({sender_id, *event});
    }
    else if (type == MessageType::CONTAINER_OPEN)
    {
        const auto open = decode_container_open(packet);
        if (!peer_world_sent || !open || container_opens_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom CONTAINER_OPEN message", item_sync_failed);
            return;
        }
        container_opens_in_.push_back({sender_id, *open});
    }
    else if (type == MessageType::MONEY_TRANSFER)
    {
        const auto transfer = decode_money_transfer(packet);
        if (!peer_world_sent || !transfer || transfer->kind != MoneyTransferKind::transfer_request ||
            money_transfers_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom MONEY_TRANSFER message", item_sync_failed);
            return;
        }
        money_transfers_in_.push_back({sender_id, *transfer});
    }
    else if (type == MessageType::QUEST_LIST_REQUEST)
    {
        const auto req = decode_quest_list_request(packet);
        if (!peer_world_sent || !req || quest_list_requests_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom QUEST_LIST_REQUEST message", env_sync_failed);
            return;
        }
        quest_list_requests_in_.push_back({sender_id, *req});
    }
    else if (type == MessageType::QUEST_ACCEPT)
    {
        const auto req = decode_quest_accept(packet);
        if (!peer_world_sent || !req || quest_accepts_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom QUEST_ACCEPT message", env_sync_failed);
            return;
        }
        quest_accepts_in_.push_back({sender_id, *req});
    }
    else if (type == MessageType::QUEST_SKIP)
    {
        const auto req = decode_quest_skip(packet);
        if (!peer_world_sent || !req || quest_skips_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom QUEST_SKIP message", env_sync_failed);
            return;
        }
        quest_skips_in_.push_back({sender_id, *req});
    }
    else if (type == MessageType::ACTOR_SHOTS)
    {
        const auto shots = decode_actor_shots(packet);
        if (!peer_world_sent || !shots || shots->player_id != sender_id || actor_shots_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom ACTOR_SHOTS message", env_sync_failed);
            return;
        }
        actor_shots_in_.push_back({sender_id, std::move(*shots)});
    }
    else if (type == MessageType::PLAYER_GRENADE_THROW)
    {
        const auto grenade = decode_player_grenade_throw(packet);
        if (!peer_world_sent || !grenade || grenade->player_id != sender_id || player_grenades_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PLAYER_GRENADE_THROW message", env_sync_failed);
            return;
        }
        player_grenades_in_.push_back({sender_id, std::move(*grenade)});
    }
    else if (type == MessageType::PEER_ACTOR_HIT)
    {
        const auto hit = decode_peer_actor_hit(packet);
        if (!peer_world_sent || !hit || hit->attacker_id != sender_id || peer_actor_hits_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_ACTOR_HIT message", env_sync_failed);
            return;
        }
        if (local_rules_.friendly_fire)
            peer_actor_hits_in_.push_back({sender_id, *hit});
    }
    else if (type == MessageType::PEER_ANIM)
    {
        const auto anim = decode_peer_anim(packet);
        if (!peer_world_sent || !anim || anim->player_id != sender_id || peer_anims_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_ANIM message", env_sync_failed);
            return;
        }
        peer_anims_in_.push_back({sender_id, std::move(*anim)});
    }
    else if (type == MessageType::PEER_PUSH)
    {
        const auto push = decode_peer_push(packet);
        if (!peer_world_sent || !push || push->pusher_id != sender_id || peer_pushes_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_PUSH message", env_sync_failed);
            return;
        }
        peer_pushes_in_.push_back({sender_id, *push});
    }
    else if (type == MessageType::WOUNDED_STATE)
    {
        const auto event = decode_wounded_state(packet);
        const bool host_only = event && (
            event->sub == WoundedSub::rescue_result ||
            event->sub == WoundedSub::script_rescue ||
            event->sub == WoundedSub::respawn_wait ||
            event->sub == WoundedSub::respawn_execute ||
            event->sub == WoundedSub::squad_wipe ||
            event->sub == WoundedSub::camp_sync);
        const bool bad_sender = event && (
            ((event->sub == WoundedSub::enter || event->sub == WoundedSub::exit ||
              event->sub == WoundedSub::finish_off) && event->target_id != sender_id) ||
            ((event->sub == WoundedSub::rescue_request ||
              event->sub == WoundedSub::camp_set_request) && event->actor_id != sender_id));
        if (!peer_world_sent || !event || wounded_events_in_.size() >= 128 || host_only || bad_sender)
        {
            drop_host_peer(conn, "Invalid xrRazom WOUNDED_STATE message", env_sync_failed);
            return;
        }
        wounded_events_in_.push_back({sender_id, std::move(*event)});
    }
    else if (type == MessageType::PEER_DISGUISE)
    {
        const auto disg = decode_peer_disguise(MessageType::PEER_DISGUISE, packet);
        if (!peer_world_sent || !disg || disg->player_id != sender_id || peer_disguises_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_DISGUISE message", env_sync_failed);
            return;
        }
        peer_disguises_in_.push_back({sender_id, std::move(*disg)});
    }
    else if (type == MessageType::PEER_FACTION_CHANGE)
    {
        const auto fac = decode_peer_faction_change(packet);
        if (!peer_world_sent || !fac || fac->player_id != sender_id || peer_faction_changes_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_FACTION_CHANGE message", env_sync_failed);
            return;
        }
        peer_faction_changes_in_.push_back({sender_id, std::move(*fac)});
    }
    else if (type == MessageType::TIME_ADVANCE_REQUEST)
    {
        const auto req = decode_time_advance_request(packet);
        if (!peer_world_sent || !req || time_advance_reqs_in_.size() >= 64)
        {
            drop_host_peer(conn, "Invalid xrRazom TIME_ADVANCE_REQUEST message", env_sync_failed);
            return;
        }
        time_advance_reqs_in_.push_back({sender_id, *req});
    }
    else if (type == MessageType::SLEEP_REQUEST)
    {
        const auto req = decode_sleep_request(packet);
        if (!peer_world_sent || !req || sleep_reqs_in_.size() >= 64)
        {
            drop_host_peer(conn, "Invalid xrRazom SLEEP_REQUEST message", env_sync_failed);
            return;
        }
        sleep_reqs_in_.push_back({sender_id, *req});
    }
    else if (type == MessageType::PULSE_ANOMALY)
    {
        const auto ev = decode_pulse_anomaly(packet);
        if (!peer_world_sent || !ev || pulse_anomalies_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PULSE_ANOMALY message", env_sync_failed);
            return;
        }
        pulse_anomalies_in_.push_back({sender_id, *ev});
    }
    else if (type == MessageType::ARTIFACT_REVEAL)
    {
        const auto ev = decode_artifact_reveal(packet);
        if (!peer_world_sent || !ev || artifact_reveals_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom ARTIFACT_REVEAL message", env_sync_failed);
            return;
        }
        artifact_reveals_in_.push_back({sender_id, *ev});
    }
    else if (type == MessageType::DETECTOR_BEEP)
    {
        if (!peer_world_sent)
            return;
        const auto ev = decode_detector_beep(packet);
        if (!ev || ev->player_id != sender_id)
            return;
        if (detector_beeps_in_.size() >= 64)
            detector_beeps_in_.erase(detector_beeps_in_.begin());
        detector_beeps_in_.push_back({sender_id, *ev});
    }
    else if (type == MessageType::PEER_TELEPORT_REQUEST)
    {
        const auto req = decode_peer_teleport_request(packet);
        if (!peer_world_sent || !req || peer_teleport_reqs_in_.size() >= 64)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_TELEPORT_REQUEST message", env_sync_failed);
            return;
        }
        peer_teleport_reqs_in_.push_back({sender_id, std::move(*req)});
    }
    else if (type == MessageType::ALIFE_TELEPORT)
    {
        // ALIFE_TELEPORT is jf=1 and may arrive before peer_world_sent.
        const auto ev = decode_alife_teleport(packet);
        if (!ev || alife_teleports_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom ALIFE_TELEPORT message", env_sync_failed);
            return;
        }
        alife_teleports_in_.push_back({sender_id, std::move(*ev)});
    }
    else if (type == MessageType::ROUTE_OPENED)
    {
        const auto rp = decode_route_opened(packet);
        if (!peer_world_sent || !rp || route_openeds_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom ROUTE_OPENED message", env_sync_failed);
            return;
        }
        route_openeds_in_.push_back({sender_id, std::move(*rp)});
    }
    else if (type == MessageType::MAP_SPOT_DELTA)
    {
        const auto d = decode_map_spot_delta(packet);
        if (!peer_world_sent || !d || map_spot_deltas_in_.size() >= 256)
        {
            drop_host_peer(conn, "Invalid xrRazom MAP_SPOT_DELTA message", env_sync_failed);
            return;
        }
        map_spot_deltas_in_.push_back({sender_id, std::move(*d)});
    }
    else if (type == MessageType::MAP_MARK)
    {
        const auto ev = decode_map_mark(packet);
        if (!peer_world_sent || !ev || ev->op == MapMarkOp::snapshot || map_marks_in_.size() >= 256)
        {
            drop_host_peer(conn, "Invalid xrRazom MAP_MARK message", env_sync_failed);
            return;
        }
        map_marks_in_.push_back({sender_id, std::move(*ev)});
    }
    else if (type == MessageType::PLAYER_TAG)
    {
        // Reach is CONNECTED; require owner == sender_id to prevent spoofing.
        const auto ev = decode_player_tag(packet);
        if (!ev || ev->owner != sender_id || player_tags_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PLAYER_TAG message", env_sync_failed);
            return;
        }
        player_tags_in_.push_back({sender_id, std::move(*ev)});
    }
    else if (type == MessageType::RANKING_REQUEST)
    {
        const auto req = decode_ranking_request(packet);
        if (!peer_world_sent || !req || ranking_requests_in_.size() >= 32)
        {
            drop_host_peer(conn, "Invalid xrRazom RANKING_REQUEST message", env_sync_failed);
            return;
        }
        ranking_requests_in_.push_back({sender_id, *req});
    }
    else if (type == MessageType::PDA_STASH_REVEAL)
    {
        const auto rev = decode_pda_stash_reveal(packet);
        if (!peer_world_sent || !rev || pda_stash_reveals_in_.size() >= 64)
        {
            drop_host_peer(conn, "Invalid xrRazom PDA_STASH_REVEAL message", env_sync_failed);
            return;
        }
        pda_stash_reveals_in_.push_back({sender_id, std::move(*rev)});
    }
    else if (type == MessageType::ACHIEVEMENT_EARNED)
    {
        const auto name = decode_named_unlock(MessageType::ACHIEVEMENT_EARNED, packet);
        if (!peer_world_sent || !name || achievement_earneds_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom ACHIEVEMENT_EARNED message", env_sync_failed);
            return;
        }
        achievement_earneds_in_.push_back({sender_id, std::move(*name)});
    }
    else if (type == MessageType::ENCYCLOPEDIA_UNLOCKED)
    {
        const auto sec = decode_named_unlock(MessageType::ENCYCLOPEDIA_UNLOCKED, packet);
        if (!peer_world_sent || !sec || encyclopedia_unlockeds_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom ENCYCLOPEDIA_UNLOCKED message", env_sync_failed);
            return;
        }
        encyclopedia_unlockeds_in_.push_back({sender_id, std::move(*sec)});
    }
    else if (type == MessageType::PEER_DESTROYABLE_HIT)
    {
        const auto hit = decode_peer_destroyable_hit(packet);
        if (!peer_world_sent || !hit || hit->sender_id != sender_id || peer_destroyable_hits_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_DESTROYABLE_HIT message", env_sync_failed);
            return;
        }
        peer_destroyable_hits_in_.push_back({sender_id, *hit});
    }
    else if (type == MessageType::PHYS_IMPULSE)
    {
        const auto imp = decode_phys_impulse(packet);
        if (!peer_world_sent || !imp || phys_impulses_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom PHYS_IMPULSE message", env_sync_failed);
            return;
        }
        phys_impulses_in_.push_back({sender_id, *imp});
    }
    else if (type == MessageType::CORPSE_DRAG)
    {
        const auto drag = decode_corpse_drag(packet);
        if (!peer_world_sent || !drag || drag->sender_id != sender_id || corpse_drags_in_.size() >= 64)
        {
            drop_host_peer(conn, "Invalid xrRazom CORPSE_DRAG message", env_sync_failed);
            return;
        }
        corpse_drags_in_.push_back({sender_id, *drag});
    }
    else if (type == MessageType::DESPAWN_REQUEST)
    {
        const auto req = decode_despawn_request(packet);
        if (!peer_world_sent || !req || despawn_requests_in_.size() >= 128)
        {
            drop_host_peer(conn, "Invalid xrRazom DESPAWN_REQUEST message", env_sync_failed);
            return;
        }
        despawn_requests_in_.push_back({sender_id, std::move(*req)});
    }
    else if (type == MessageType::PEER_MINE_PLANT)
    {
        const auto mine = decode_peer_mine_plant(packet);
        if (!peer_world_sent || !mine || peer_mine_plants_in_.size() >= 32)
        {
            drop_host_peer(conn, "Invalid xrRazom PEER_MINE_PLANT message", env_sync_failed);
            return;
        }
        peer_mine_plants_in_.push_back({sender_id, std::move(*mine)});
    }
    else if (type == MessageType::PLAYER_VOICE)
    {
        auto voice = decode_voice_packet(packet);
        if (!voice)
        {
            voice_rate_limiter_.record_invalid();
            return;
        }
        // Only live peers may speak, and claimed speaker_id must match sending connection (never 0).
        if (!peer_world_sent || sender_id == 0 || voice->speaker_id != sender_id)
        {
            voice_rate_limiter_.record_invalid();
            return;
        }
        const std::uint64_t now_ms = voice_steady_ms();
        if (!voice_rate_limiter_.allow(sender_id, now_ms))
            return;
        if (host_voice_packets_in_.size() >= max_buffered_voice_packets)
            host_voice_packets_in_.pop_front();
        host_voice_packets_in_.push_back({sender_id, TimedVoicePacket{std::move(*voice), now_ms}});
    }
    else if (type == MessageType::INTERACT)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom INTERACT message", env_sync_failed);
            return;
        }
        auto event = decode_interact(packet);
        if (!event)
        {
            drop_host_peer(conn, event.error(), env_sync_failed);
            return;
        }
        if (interact_events_in_.size() >= max_buffered_interact_events)
        {
            drop_host_peer(conn, "Too many pending xrRazom interact events", env_sync_failed);
            return;
        }
        interact_events_in_.push_back({sender_id, *event});
    }
    else if (type == MessageType::LOGIC_SECTION)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom LOGIC_SECTION message", env_sync_failed);
            return;
        }
        auto event = decode_logic_section(packet);
        if (!event)
        {
            drop_host_peer(conn, event.error(), env_sync_failed);
            return;
        }
        if (logic_sections_in_.size() >= max_buffered_logic_sections)
        {
            drop_host_peer(conn, "Too many pending xrRazom logic section updates", env_sync_failed);
            return;
        }
        logic_sections_in_.push_back({sender_id, std::move(*event)});
    }
    else if (type == MessageType::FORCED_TASK)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom FORCED_TASK message", env_sync_failed);
            return;
        }
        auto event = decode_forced_task(packet);
        if (!event)
        {
            drop_host_peer(conn, event.error(), env_sync_failed);
            return;
        }
        if (task_events_in_.size() >= max_buffered_task_events)
        {
            drop_host_peer(conn, "Too many pending xrRazom task updates", env_sync_failed);
            return;
        }
        task_events_in_.push_back({sender_id, TaskSyncEvent(std::move(*event))});
    }
    else if (type == MessageType::ID_LEASE_REFILL)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom ID_LEASE_REFILL message", reason_code(HelloError::unexpected_message));
            return;
        }
        auto refill = decode_id_lease_refill(packet);
        if (!refill)
        {
            drop_host_peer(conn, refill.error(), reason_code(HelloError::unexpected_message));
            return;
        }
        refill->claimed_player_id = sender_id;
        lease_refills_in_.push_back(*refill);
    }
    else if (type == MessageType::CLIENT_READY)
    {
        if (auto ready = decode_client_ready(packet); ready && ready->player_id == sender_id)
            client_readies_in_.push_back(std::move(*ready));
    }
    else if (type == MessageType::PEER_LIVE)
    {
        if (!decode_peer_live(packet))
        {
            drop_host_peer(conn, "Unexpected xrRazom PEER_LIVE message", reason_code(HelloError::unexpected_message));
            return;
        }
        peer_lives_in_.push_back(sender_id);
    }
    else if (type == MessageType::PLAYER_STATE)
    {
        auto state = decode_player_state(packet);
        if (!state || state->player_id != sender_id)
            return;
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
        if (auto equipped = decode_player_equipped(packet))
            receive_player_action(sender_id, equipped->player_id, std::move(*equipped));
    }
    else if (type == MessageType::WPN_STATE_EDGE)
    {
        if (auto edge = decode_weapon_state_edge(packet))
            receive_player_action(sender_id, edge->player_id, *edge);
    }
    else if (type == MessageType::PLAYER_DIED)
    {
        if (auto dead_id = decode_player_died(packet))
            receive_player_action(sender_id, *dead_id, PlayerDied{*dead_id});
    }
    else if (type == MessageType::PEER_PROGRESS)
    {
        if (auto progress = decode_peer_progress(packet))
            peer_progresses_in_.push_back({sender_id, *progress});
    }
    else if (type == MessageType::PLAYER_INVENTORY)
    {
        if (auto inv = decode_player_inventory(packet))
            player_inventories_in_.push_back({sender_id, std::move(*inv)});
    }
    else if (type == MessageType::PLAYER_NAME_CHANGE)
    {
        if (auto change = decode_player_name_change(packet); change && name_changes_in_.size() < 32)
            name_changes_in_.push_back({sender_id, std::move(*change)});
    }
    else if (type == MessageType::PLAYER_CHAT)
    {
        if (auto chat = decode_player_chat(packet); chat && chat->player_id == sender_id)
        {
            if (player_chats_in_.size() >= max_buffered_chat_messages)
                player_chats_in_.pop_front();
            player_chats_in_.push_back(std::move(*chat));
        }
    }
    else if (type == MessageType::PEER_LEVEL_REQUEST)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom PEER_LEVEL_REQUEST message", reason_code(HelloError::unexpected_message));
            return;
        }
        if (!local_rules_.allow_level_change)
            return;
        if (auto req = decode_peer_level_request(packet))
            peer_level_request_in_ = *req;
    }
    else if (type == MessageType::PEER_QUICKSAVE_REQUEST)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom PEER_QUICKSAVE_REQUEST message", reason_code(HelloError::unexpected_message));
            return;
        }
        if (!local_rules_.allow_save_load)
            return;
        if (auto req = decode_peer_quicksave_request(packet))
            peer_save_request_in_ = std::move(*req);
    }
    else if (type == MessageType::PEER_LOAD_LAST_SAVE_REQUEST)
    {
        if (!peer_world_sent)
        {
            drop_host_peer(conn, "Unexpected xrRazom PEER_LOAD_LAST_SAVE_REQUEST message", reason_code(HelloError::unexpected_message));
            return;
        }
        if (!local_rules_.allow_save_load)
            return;
        if (auto req = decode_peer_load_last_save_request(packet))
            peer_load_request_in_ = std::move(*req);
    }
    else if (!receive_host_character(conn, packet))
    {
        drop_host_peer(conn, "Unexpected xrRazom character selection message", reason_code(HelloError::unexpected_message));
    }
}

void LanSession::receive_guest(std::span<const std::uint8_t> packet, bool reliable)
{
    if (packet.empty() || !accepts_message(Role::peer, packet.front()))
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    const auto type = static_cast<MessageType>(packet.front());
    if (!reliable && type != MessageType::PLAYER_STATE && type != MessageType::ALIFE_NPC_STATE_BULK &&
        type != MessageType::ARTIFACT_POS && type != MessageType::DETECTOR_BEEP &&
        type != MessageType::PHYS_STATE_BULK && type != MessageType::CORPSE_POSE &&
        type != MessageType::PLAYER_VOICE)
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (state_ == State::connected)
    {
        if (type == MessageType::HOST_RULES)
        {
            const auto update = packet.size() == 3 ? HostRules::decode(packet[1], packet[2]) : std::nullopt;
            if (!update)
                drop("Malformed xrRazom host rules", reason_code(HelloError::malformed));
            else
                remote_rules_ = update;
            return;
        }
        if (type == MessageType::PLAYER_VOICE)
        {
            auto voice = decode_voice_packet(packet);
            if (!voice || !world_create_seen_)
                return;
            if (peer_voice_packets_in_.size() >= max_buffered_voice_packets)
                peer_voice_packets_in_.pop_front();
            peer_voice_packets_in_.push_back(TimedVoicePacket{std::move(*voice), voice_steady_ms()});
            return;
        }
        if (type == MessageType::SESSION_RESET)
        {
            auto kind = decode_session_reset(packet);
            if (!kind)
            {
                drop(kind.error(), reason_code(HelloError::unexpected_message));
                return;
            }
            if (*kind == SessionResetKind::level_transition)
                clear_level_scoped_queues();
            else
                clear_all_world_queues();
            world_rows_receiver_ = {};
            world_rows_in_.reset();
            world_rows_state_ = WorldRowsState::waiting;
            load_level_in_.reset();
            world_create_in_.reset();
            load_level_seen_ = false;
            world_create_seen_ = false;
            returning_peer_ = (*kind != SessionResetKind::full_rejoin);
            session_reset_in_ = *kind;
        }
        else if (type == MessageType::LOAD_LEVEL)
        {
            const bool initial_load = (!load_level_seen_ && world_rows_state_ == WorldRowsState::waiting);
            if (character_state_ != CharacterState::selected ||
                (!initial_load && !world_create_seen_))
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
            if (!initial_load)
            {
                clear_level_scoped_queues();
                world_rows_receiver_ = {};
                world_rows_in_.reset();
                world_rows_state_ = WorldRowsState::waiting;
                world_create_in_.reset();
                world_create_seen_ = false;
            }
            load_level_in_ = std::move(*target);
            load_level_seen_ = true;
            deadline_ = Clock::now() + world_rows_timeout;
        }
        else if (type == MessageType::WORLD_ROWS)
            receive_world_rows(packet);
        else if (type == MessageType::WORLD_FIXTURE)
            receive_fixture_delta(packet);
        else if (type == MessageType::ALIFE_ENTITY_ONLINE || type == MessageType::ENTITY_OFFLINE ||
                 type == MessageType::ENTITY_RELEASED || type == MessageType::NPC_DIED)
            receive_creature_edge(packet);
        else if (type == MessageType::ALIFE_NPC_STATE_BULK)
        {
            if (!world_create_seen_)
                return;
            auto bulk = decode_creature_state_bulk(packet);
            if (!bulk)
                return;
            if (creature_states_in_.size() >= max_buffered_creature_state_bulks)
                creature_states_in_.erase(creature_states_in_.begin());
            creature_states_in_.push_back(std::move(*bulk));
        }
        else if (type == MessageType::ALIFE_NPC_WEAPON_CHANGE)
        {
            if (!world_create_seen_)
            {
                fail_creature_sync("xrRazom weapon change arrived before WORLD_CREATE");
                return;
            }
            auto change = decode_creature_weapon_change(packet);
            if (!change)
            {
                fail_creature_sync(change.error());
                return;
            }
            if (creature_weapons_in_.size() >= max_buffered_creature_weapons)
            {
                fail_creature_sync("Too many pending xrRazom creature weapon changes");
                return;
            }
            creature_weapons_in_.push_back(std::move(*change));
        }
        else if (type == MessageType::PEER_NPC_HIT_ECHO)
        {
            if (!world_create_seen_)
            {
                fail_creature_sync("xrRazom PEER_NPC_HIT_ECHO arrived before WORLD_CREATE");
                return;
            }
            auto echo = decode_peer_npc_hit_echo(packet);
            if (!echo)
            {
                fail_creature_sync(echo.error());
                return;
            }
            if (peer_npc_hit_echoes_in_.size() >= max_buffered_combat_hits)
            {
                fail_creature_sync("Too many pending xrRazom PEER_NPC_HIT_ECHO messages");
                return;
            }
            peer_npc_hit_echoes_in_.push_back(*echo);
        }
        else if (type == MessageType::NPC_HIT_PEER)
        {
            if (!world_create_seen_)
            {
                fail_creature_sync("xrRazom NPC_HIT_PEER arrived before WORLD_CREATE");
                return;
            }
            auto hit = decode_npc_hit_peer(packet);
            if (!hit)
            {
                fail_creature_sync(hit.error());
                return;
            }
            if (npc_hit_peers_in_.size() >= max_buffered_combat_hits)
            {
                fail_creature_sync("Too many pending xrRazom NPC_HIT_PEER messages");
                return;
            }
            npc_hit_peers_in_.push_back(*hit);
        }
        else if (type == MessageType::ITEM_INTENT)
        {
            if (!world_create_seen_)
            {
                fail_item_sync("xrRazom ITEM_INTENT arrived before WORLD_CREATE");
                return;
            }
            auto intent = decode_item_intent(packet);
            if (!intent || intent->op != ItemIntentOp::peer_give)
            {
                fail_item_sync(intent ? "Unexpected xrRazom ITEM_INTENT op from host" : intent.error());
                return;
            }
            if (peer_gifts_in_.size() >= max_buffered_item_events)
            {
                fail_item_sync("Too many pending xrRazom peer gift messages");
                return;
            }
            peer_gifts_in_.push_back(std::move(*intent));
        }
        else if (type == MessageType::ITEM_SPAWN || type == MessageType::ITEM_MOVE ||
                 type == MessageType::ITEM_REMOVE || type == MessageType::ITEM_STATE)
        {
            if (!world_create_seen_)
            {
                fail_item_sync("xrRazom item event arrived before WORLD_CREATE");
                return;
            }
            if (item_events_in_.size() >= max_buffered_item_events)
            {
                fail_item_sync("Too many pending xrRazom item events");
                return;
            }
            if (type == MessageType::ITEM_SPAWN)
            {
                auto spawn = decode_item_spawn(packet);
                if (!spawn)
                {
                    fail_item_sync(spawn.error());
                    return;
                }
                if (spawn->row.size() > max_buffered_item_bytes - item_event_bytes_in_)
                {
                    fail_item_sync("Too many pending xrRazom item event bytes");
                    return;
                }
                item_event_bytes_in_ += spawn->row.size();
                item_events_in_.emplace_back(std::move(*spawn));
            }
            else if (type == MessageType::ITEM_MOVE)
            {
                auto move = decode_item_move(packet);
                if (!move)
                {
                    fail_item_sync(move.error());
                    return;
                }
                item_events_in_.emplace_back(*move);
            }
            else if (type == MessageType::ITEM_REMOVE)
            {
                auto remove = decode_item_remove(packet);
                if (!remove)
                {
                    fail_item_sync(remove.error());
                    return;
                }
                item_events_in_.emplace_back(*remove);
            }
            else
            {
                auto state = decode_item_state(packet);
                if (!state)
                {
                    fail_item_sync(state.error());
                    return;
                }
                item_events_in_.emplace_back(*state);
            }
        }
        else if (type == MessageType::TIME_SYNC)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("xrRazom TIME_SYNC arrived before WORLD_CREATE");
                return;
            }
            auto sync = decode_time_sync(packet);
            if (!sync)
            {
                fail_env_sync(sync.error());
                return;
            }
            time_sync_in_ = *sync;
        }
        else if (type == MessageType::WEATHER_SYNC)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("xrRazom WEATHER_SYNC arrived before WORLD_CREATE");
                return;
            }
            auto sync = decode_weather_sync(packet);
            if (!sync)
            {
                fail_env_sync(sync.error());
                return;
            }
            if (weather_sync_in_ && weather_sync_in_->forced && !sync->forced &&
                weather_sync_in_->weather == sync->weather)
                sync->forced = true;
            weather_sync_in_ = std::move(*sync);
        }
        else if (type == MessageType::JOIN_INFO_PORTIONS)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("Unexpected xrRazom JOIN_INFO_PORTIONS message");
                return;
            }
            auto batch = decode_info_portions(packet);
            if (!batch)
            {
                fail_env_sync(batch.error());
                return;
            }
            if (info_events_in_.size() >= max_buffered_info_events)
            {
                fail_env_sync("Too many pending xrRazom info portion updates");
                return;
            }
            info_events_in_.push_back({peer_id_, InfoPortionEvent(std::move(*batch))});
        }
        else if (type == MessageType::INFO_PORTION_DISABLE)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("Unexpected xrRazom INFO_PORTION_DISABLE message");
                return;
            }
            auto disable = decode_info_portion_disable(packet);
            if (!disable)
            {
                fail_env_sync(disable.error());
                return;
            }
            if (info_events_in_.size() >= max_buffered_info_events)
            {
                fail_env_sync("Too many pending xrRazom info portion disables");
                return;
            }
            info_events_in_.push_back({peer_id_, InfoPortionEvent(std::move(*disable))});
        }
        else if (type == MessageType::JOIN_INTERACTABLES)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("xrRazom JOIN_INTERACTABLES arrived before WORLD_CREATE");
                return;
            }
            auto bulk = decode_join_interactables(packet);
            if (!bulk)
            {
                fail_env_sync(bulk.error());
                return;
            }
            for (const auto& entry : bulk->entries)
            {
                if (interact_events_in_.size() >= max_buffered_interact_events)
                {
                    fail_env_sync("Too many pending xrRazom interact events");
                    return;
                }
                interact_events_in_.push_back({peer_id_, entry});
            }
        }
        else if (type == MessageType::NPC_LOCK_RESULT || type == MessageType::NPC_UNLOCK)
        {
            const auto event = decode_npc_lock(packet);
            if (!world_create_seen_ || !event || npc_lock_events_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom NPC lock response");
                return;
            }
            npc_lock_events_.push_back({peer_id_, *event});
        }
        else if (type == MessageType::CONTAINER_READY)
        {
            const auto ready = decode_container_ready(packet);
            if (!world_create_seen_ || !ready || container_readies_in_.size() >= 128)
            {
                fail_item_sync("Invalid xrRazom CONTAINER_READY response");
                return;
            }
            container_readies_in_.push_back(*ready);
        }
        else if (type == MessageType::MONEY_TRANSFER)
        {
            const auto transfer = decode_money_transfer(packet);
            if (!transfer || transfer->kind == MoneyTransferKind::transfer_request ||
                money_transfers_in_.size() >= 128)
            {
                fail_item_sync("Invalid xrRazom MONEY_TRANSFER response");
                return;
            }
            money_transfers_in_.push_back({peer_id_, *transfer});
        }
        else if (type == MessageType::QUEST_LIST_RESPONSE)
        {
            const auto rsp = decode_quest_list_response(packet);
            if (!world_create_seen_ || !rsp || quest_list_responses_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom QUEST_LIST_RESPONSE");
                return;
            }
            quest_list_responses_in_.push_back(*rsp);
        }
        else if (type == MessageType::QUEST_REWARD)
        {
            const auto reward = decode_quest_reward(packet);
            if (!reward || quest_rewards_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom QUEST_REWARD");
                return;
            }
            quest_rewards_in_.push_back(*reward);
        }
        else if (type == MessageType::ACTOR_SHOTS)
        {
            const auto shots = decode_actor_shots(packet);
            if (!world_create_seen_ || !shots || actor_shots_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom ACTOR_SHOTS");
                return;
            }
            actor_shots_in_.push_back({peer_id_, std::move(*shots)});
        }
        else if (type == MessageType::PLAYER_GRENADE_THROW)
        {
            const auto grenade = decode_player_grenade_throw(packet);
            if (!world_create_seen_ || !grenade || player_grenades_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom PLAYER_GRENADE_THROW");
                return;
            }
            player_grenades_in_.push_back({peer_id_, std::move(*grenade)});
        }
        else if (type == MessageType::PEER_ACTOR_HIT)
        {
            const auto hit = decode_peer_actor_hit(packet);
            if (!world_create_seen_ || !hit || peer_actor_hits_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom PEER_ACTOR_HIT");
                return;
            }
            peer_actor_hits_in_.push_back({peer_id_, *hit});
        }
        else if (type == MessageType::PEER_ANIM)
        {
            const auto anim = decode_peer_anim(packet);
            if (!world_create_seen_ || !anim || peer_anims_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom PEER_ANIM");
                return;
            }
            peer_anims_in_.push_back({peer_id_, std::move(*anim)});
        }
        else if (type == MessageType::PEER_PUSH)
        {
            const auto push = decode_peer_push(packet);
            if (!world_create_seen_ || !push || peer_pushes_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom PEER_PUSH");
                return;
            }
            peer_pushes_in_.push_back({peer_id_, *push});
        }
        else if (type == MessageType::WOUNDED_STATE)
        {
            const auto event = decode_wounded_state(packet);
            if (!world_create_seen_ || !event || wounded_events_in_.size() >= 128)
            {
                fail_env_sync("Invalid xrRazom WOUNDED_STATE");
                return;
            }
            wounded_events_in_.push_back({peer_id_, std::move(*event)});
        }
        else if (type == MessageType::ALIFE_NPC_SCRIPT_ANIM)
        {
            const auto v = decode_npc_script_anim(packet);
            if (!world_create_seen_ || !v || npc_script_anims_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom ALIFE_NPC_SCRIPT_ANIM"); return; }
            npc_script_anims_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::NPC_SHOTS)
        {
            const auto v = decode_npc_shots(packet);
            if (!world_create_seen_ || !v || npc_shots_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom NPC_SHOTS"); return; }
            npc_shots_in_.push_back(*v);
        }
        else if (type == MessageType::GRENADE_THROW)
        {
            const auto v = decode_npc_grenade_throw(packet);
            if (!world_create_seen_ || !v || npc_grenades_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom GRENADE_THROW"); return; }
            npc_grenades_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::NPC_STATE_EDGE)
        {
            const auto v = decode_npc_state_edge(packet);
            if (!world_create_seen_ || !v || npc_state_edges_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom NPC_STATE_EDGE"); return; }
            npc_state_edges_in_.push_back(*v);
        }
        else if (type == MessageType::MONSTER_ABILITY_EFFECT)
        {
            const auto v = decode_monster_ability(packet);
            if (!world_create_seen_ || !v || monster_abilities_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom MONSTER_ABILITY_EFFECT"); return; }
            monster_abilities_in_.push_back(*v);
        }
        else if (type == MessageType::SOUND)
        {
            const auto v = decode_npc_sound(packet);
            if (!world_create_seen_ || !v || npc_sounds_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom SOUND"); return; }
            npc_sounds_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::NPC_FLAGS)
        {
            const auto v = decode_npc_flags(packet);
            if (!world_create_seen_ || !v || npc_flags_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom NPC_FLAGS"); return; }
            npc_flags_in_.push_back(*v);
        }
        else if (type == MessageType::NPC_INFO_PORTION)
        {
            const auto v = decode_npc_info_portion(packet);
            if (!world_create_seen_ || !v || npc_info_portions_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom NPC_INFO_PORTION"); return; }
            npc_info_portions_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::COMMUNITY_RELATIONS)
        {
            const auto v = decode_community_relations(packet);
            if (!world_create_seen_ || !v || community_relations_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom COMMUNITY_RELATIONS"); return; }
            community_relations_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::NPC_COMMUNITY_CHANGE)
        {
            const auto v = decode_npc_community_change(packet);
            if (!world_create_seen_ || !v || npc_community_changes_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom NPC_COMMUNITY_CHANGE"); return; }
            npc_community_changes_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::DISGUISE_MIRROR)
        {
            const auto v = decode_peer_disguise(MessageType::DISGUISE_MIRROR, packet);
            if (!world_create_seen_ || !v || disguise_mirrors_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom DISGUISE_MIRROR"); return; }
            disguise_mirrors_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::DISGUISE_EXPOSE)
        {
            const auto v = decode_disguise_expose(packet);
            if (!world_create_seen_ || !v || disguise_exposes_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom DISGUISE_EXPOSE"); return; }
            disguise_exposes_in_.push_back(*v);
        }
        else if (type == MessageType::TELE_GRAB || type == MessageType::TELE_RELEASE)
        {
            const auto v = decode_tele_event(packet);
            if (!world_create_seen_ || !v || tele_events_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom TELE event"); return; }
            tele_events_in_.push_back(*v);
        }
        else if (type == MessageType::SLEEP_BEGIN)
        {
            const auto v = decode_sleep_begin(packet);
            if (!world_create_seen_ || !v || sleep_begins_in_.size() >= 16)
            { fail_env_sync("Invalid xrRazom SLEEP_BEGIN"); return; }
            sleep_begins_in_.push_back(*v);
        }
        else if (type == MessageType::EMISSION)
        {
            const auto v = decode_emission(MessageType::EMISSION, packet);
            if (!world_create_seen_ || !v || emissions_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom EMISSION"); return; }
            emissions_in_.push_back(*v);
        }
        else if (type == MessageType::EMISSION_SYNC_WITH)
        {
            const auto v = decode_emission(MessageType::EMISSION_SYNC_WITH, packet);
            if (!world_create_seen_ || !v || emission_syncs_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom EMISSION_SYNC_WITH"); return; }
            emission_syncs_in_.push_back(*v);
        }
        else if (type == MessageType::ANOMALY_ZONES_SYNC)
        {
            // Scope::WORLD: may arrive across level transitions before WORLD_CREATE.
            const auto v = decode_anomaly_zones_sync(packet);
            if (!v || anomaly_zones_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom ANOMALY_ZONES_SYNC"); return; }
            anomaly_zones_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::ZONE_STATE)
        {
            const auto v = decode_zone_state(packet);
            if (!world_create_seen_ || !v || zone_states_in_.size() >= 512)
            { fail_env_sync("Invalid xrRazom ZONE_STATE"); return; }
            zone_states_in_.push_back(*v);
        }
        else if (type == MessageType::PULSE_ANOMALY)
        {
            const auto v = decode_pulse_anomaly(packet);
            if (!world_create_seen_ || !v || pulse_anomalies_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom PULSE_ANOMALY"); return; }
            pulse_anomalies_in_.push_back({peer_id_, *v});
        }
        else if (type == MessageType::WORLD_EFFECTOR)
        {
            const auto v = decode_world_effector(packet);
            if (!world_create_seen_ || !v || world_effectors_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom WORLD_EFFECTOR"); return; }
            world_effectors_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::LEVEL_MUSIC)
        {
            const auto v = decode_level_music(packet);
            if (!world_create_seen_ || !v || level_musics_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom LEVEL_MUSIC"); return; }
            level_musics_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::JOIN_TORRID_ZONES)
        {
            const auto v = decode_join_torrid_zones(packet);
            if (!world_create_seen_ || !v || join_torrid_zones_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom JOIN_TORRID_ZONES"); return; }
            join_torrid_zones_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::JOIN_ARTIFACT_PATHS)
        {
            const auto v = decode_join_artifact_paths(packet);
            if (!world_create_seen_ || !v || join_artifact_paths_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom JOIN_ARTIFACT_PATHS"); return; }
            join_artifact_paths_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::ARTIFACT_POS)
        {
            if (!world_create_seen_)
                return;
            const auto v = decode_artifact_pos(packet);
            if (!v)
                return;
            if (artifact_positions_in_.size() >= 256)
                artifact_positions_in_.erase(artifact_positions_in_.begin());
            artifact_positions_in_.push_back(*v);
        }
        else if (type == MessageType::ARTIFACT_REVEAL)
        {
            const auto v = decode_artifact_reveal(packet);
            if (!world_create_seen_ || !v || artifact_reveals_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom ARTIFACT_REVEAL"); return; }
            artifact_reveals_in_.push_back({peer_id_, *v});
        }
        else if (type == MessageType::DETECTOR_BEEP)
        {
            if (!world_create_seen_)
                return;
            const auto v = decode_detector_beep(packet);
            if (!v || v->player_id == local_hello_.player_id)
                return;
            if (detector_beeps_in_.size() >= 64)
                detector_beeps_in_.erase(detector_beeps_in_.begin());
            detector_beeps_in_.push_back({peer_id_, *v});
        }
        else if (type == MessageType::TELEPORT_ALL)
        {
            const auto v = decode_teleport_all(packet);
            if (!world_create_seen_ || !v || teleport_alls_in_.size() >= 16)
            { fail_env_sync("Invalid xrRazom TELEPORT_ALL"); return; }
            teleport_alls_in_.push_back(*v);
        }
        else if (type == MessageType::ALIFE_TELEPORT)
        {
            // ALIFE_TELEPORT is jf=1 and may arrive before WORLD_CREATE.
            const auto v = decode_alife_teleport(packet);
            if (!v || alife_teleports_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom ALIFE_TELEPORT"); return; }
            alife_teleports_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::RESTRICTOR_EFFECT)
        {
            const auto v = decode_restrictor_effect(packet);
            if (!world_create_seen_ || !v || restrictor_effects_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom RESTRICTOR_EFFECT"); return; }
            restrictor_effects_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::JOIN_ROUTES)
        {
            const auto v = decode_join_routes(packet);
            if (!world_create_seen_ || !v || join_routes_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom JOIN_ROUTES"); return; }
            join_routes_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::ROUTE_OPENED)
        {
            const auto v = decode_route_opened(packet);
            if (!world_create_seen_ || !v || route_openeds_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom ROUTE_OPENED"); return; }
            route_openeds_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::JOIN_MAP_SPOTS)
        {
            const auto v = decode_join_map_spots(packet);
            if (!world_create_seen_ || !v || join_map_spots_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom JOIN_MAP_SPOTS"); return; }
            join_map_spots_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::MAP_SPOT_DELTA)
        {
            // Scope::WORLD: may arrive across level transitions before WORLD_CREATE.
            const auto v = decode_map_spot_delta(packet);
            if (!v || map_spot_deltas_in_.size() >= 512)
            { fail_env_sync("Invalid xrRazom MAP_SPOT_DELTA"); return; }
            map_spot_deltas_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::JOIN_STASH_SPOTS)
        {
            const auto v = decode_join_stash_spots(packet);
            if (!world_create_seen_ || !v || join_stash_spots_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom JOIN_STASH_SPOTS"); return; }
            join_stash_spots_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::JOIN_SQUAD_REGISTRY)
        {
            const auto v = decode_join_squad_registry(packet);
            if (!world_create_seen_ || !v || join_squad_registry_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom JOIN_SQUAD_REGISTRY"); return; }
            join_squad_registry_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::SQUAD_REGISTRY)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_squad_registry(packet);
            if (!v || squad_deltas_in_.size() >= 512)
            { fail_env_sync("Invalid xrRazom SQUAD_REGISTRY"); return; }
            squad_deltas_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::MAP_MARK)
        {
            const auto v = decode_map_mark(packet);
            if (!world_create_seen_ || !v || map_marks_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom MAP_MARK"); return; }
            map_marks_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::PLAYER_TAG)
        {
            // Reach is CONNECTED: allowed as soon as guest is connected.
            const auto v = decode_player_tag(packet);
            if (!v || player_tags_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom PLAYER_TAG"); return; }
            player_tags_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::GAME_NEWS)
        {
            const auto v = decode_game_news(packet);
            if (!world_create_seen_ || !v || game_news_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom GAME_NEWS"); return; }
            game_news_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::PEER_SCREEN_MSG)
        {
            const auto v = decode_peer_screen_msg(packet);
            if (!world_create_seen_ || !v || peer_screen_msgs_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom PEER_SCREEN_MSG"); return; }
            peer_screen_msgs_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::STAT_INCREMENT)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_stat_increment(packet);
            if (!v || stat_increments_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom STAT_INCREMENT"); return; }
            stat_increments_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::RANKING_RESPONSE)
        {
            const auto v = decode_ranking_response(packet);
            if (!world_create_seen_ || !v || ranking_responses_in_.size() >= 16)
            { fail_env_sync("Invalid xrRazom RANKING_RESPONSE"); return; }
            ranking_responses_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::JOIN_ACHIEVEMENTS)
        {
            const auto v = decode_string_list_bulk(MessageType::JOIN_ACHIEVEMENTS, packet);
            if (!world_create_seen_ || !v || join_achievements_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom JOIN_ACHIEVEMENTS"); return; }
            join_achievements_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::ACHIEVEMENT_EARNED)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_named_unlock(MessageType::ACHIEVEMENT_EARNED, packet);
            if (!v || achievement_earneds_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom ACHIEVEMENT_EARNED"); return; }
            achievement_earneds_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::JOIN_ENCYCLOPEDIA)
        {
            const auto v = decode_string_list_bulk(MessageType::JOIN_ENCYCLOPEDIA, packet);
            if (!world_create_seen_ || !v || join_encyclopedia_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom JOIN_ENCYCLOPEDIA"); return; }
            join_encyclopedia_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::ENCYCLOPEDIA_UNLOCKED)
        {
            const auto v = decode_named_unlock(MessageType::ENCYCLOPEDIA_UNLOCKED, packet);
            if (!world_create_seen_ || !v || encyclopedia_unlockeds_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom ENCYCLOPEDIA_UNLOCKED"); return; }
            encyclopedia_unlockeds_in_.push_back({peer_id_, std::move(*v)});
        }
        else if (type == MessageType::RF_BIND)
        {
            const auto v = decode_rf_bind(packet);
            if (!world_create_seen_ || !v || rf_binds_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom RF_BIND"); return; }
            rf_binds_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::RADIO_CHANNEL_STATE)
        {
            const auto v = decode_radio_channel_state(packet);
            if (!world_create_seen_ || !v || radio_channel_states_in_.size() >= 64)
            { fail_env_sync("Invalid xrRazom RADIO_CHANNEL_STATE"); return; }
            radio_channel_states_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::JOIN_DESTROYED_OBJECTS)
        {
            const auto v = decode_join_destroyed_objects(packet);
            if (!world_create_seen_ || !v || join_destroyed_objects_in_.size() >= 32)
            { fail_env_sync("Invalid xrRazom JOIN_DESTROYED_OBJECTS"); return; }
            join_destroyed_objects_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::DESTROYABLE_DESTROY)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_destroyable_destroy(packet);
            if (!v || destroyable_destroys_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom DESTROYABLE_DESTROY"); return; }
            destroyable_destroys_in_.push_back(*v);
        }
        else if (type == MessageType::EXPLOSIVE_EXPLODE)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_explosive_explode(packet);
            if (!v || explosive_explodes_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom EXPLOSIVE_EXPLODE"); return; }
            explosive_explodes_in_.push_back(*v);
        }
        else if (type == MessageType::PHYS_STATE_BULK)
        {
            if (!world_create_seen_) return;
            const auto v = decode_phys_state_bulk(packet);
            if (!v)
            {
                if (reliable) fail_env_sync("Invalid xrRazom PHYS_STATE_BULK");
                return;
            }
            if (phys_state_bulks_in_.size() >= 16)
                phys_state_bulks_in_.erase(phys_state_bulks_in_.begin());
            phys_state_bulks_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::PHYS_IMPULSE)
        {
            const auto v = decode_phys_impulse(packet);
            if (!world_create_seen_ || !v || phys_impulses_in_.size() >= 128)
            { fail_env_sync("Invalid xrRazom PHYS_IMPULSE"); return; }
            phys_impulses_in_.push_back({peer_id_, *v});
        }
        else if (type == MessageType::CORPSE_POSE)
        {
            if (!world_create_seen_) return;
            const auto v = decode_corpse_pose(packet);
            if (!v)
            {
                if (reliable) fail_env_sync("Invalid xrRazom CORPSE_POSE");
                return;
            }
            if (corpse_poses_in_.size() >= 16)
                corpse_poses_in_.erase(corpse_poses_in_.begin());
            corpse_poses_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::WORLD_OBJECT_SPAWN)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_world_object_spawn(packet);
            if (!v || world_object_spawns_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom WORLD_OBJECT_SPAWN"); return; }
            world_object_spawns_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::WORLD_OBJECT_REMOVE)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_world_object_remove(packet);
            if (!v || world_object_removes_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom WORLD_OBJECT_REMOVE"); return; }
            world_object_removes_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::STATIC_RELEASED)
        {
            // Scope::WORLD: survives cross-level transitions.
            const auto v = decode_static_released(packet);
            if (!v || static_releaseds_in_.size() >= 256)
            { fail_env_sync("Invalid xrRazom STATIC_RELEASED"); return; }
            static_releaseds_in_.push_back(std::move(*v));
        }
        else if (type == MessageType::INTERACT)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("Unexpected xrRazom INTERACT message");
                return;
            }
            auto event = decode_interact(packet);
            if (!event)
            {
                fail_env_sync(event.error());
                return;
            }
            if (interact_events_in_.size() >= max_buffered_interact_events)
            {
                fail_env_sync("Too many pending xrRazom interact events");
                return;
            }
            interact_events_in_.push_back({peer_id_, *event});
        }
        else if (type == MessageType::LOGIC_SECTION)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("Unexpected xrRazom LOGIC_SECTION message");
                return;
            }
            auto event = decode_logic_section(packet);
            if (!event)
            {
                fail_env_sync(event.error());
                return;
            }
            if (logic_sections_in_.size() >= max_buffered_logic_sections)
            {
                fail_env_sync("Too many pending xrRazom logic section updates");
                return;
            }
            logic_sections_in_.push_back({peer_id_, std::move(*event)});
        }
        else if (type == MessageType::JOIN_TASK_BULK)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("xrRazom JOIN_TASK_BULK arrived before WORLD_CREATE");
                return;
            }
            auto bulk = decode_join_task_bulk(packet);
            if (!bulk)
            {
                fail_env_sync(bulk.error());
                return;
            }
            if (task_events_in_.size() >= max_buffered_task_events)
            {
                fail_env_sync("Too many pending xrRazom task updates");
                return;
            }
            task_events_in_.push_back({peer_id_, TaskSyncEvent(std::move(*bulk))});
        }
        else if (type == MessageType::TASK_UPDATE)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("xrRazom TASK_UPDATE arrived before WORLD_CREATE");
                return;
            }
            auto update = decode_task_update(packet);
            if (!update)
            {
                fail_env_sync(update.error());
                return;
            }
            if (task_events_in_.size() >= max_buffered_task_events)
            {
                fail_env_sync("Too many pending xrRazom task updates");
                return;
            }
            task_events_in_.push_back({peer_id_, TaskSyncEvent(std::move(*update))});
        }
        else if (type == MessageType::FORCED_TASK)
        {
            if (!world_create_seen_)
            {
                fail_env_sync("Unexpected xrRazom FORCED_TASK message");
                return;
            }
            auto event = decode_forced_task(packet);
            if (!event)
            {
                fail_env_sync(event.error());
                return;
            }
            if (task_events_in_.size() >= max_buffered_task_events)
            {
                fail_env_sync("Too many pending xrRazom task updates");
                return;
            }
            task_events_in_.push_back({peer_id_, TaskSyncEvent(std::move(*event))});
        }
        else if (type == MessageType::WORLD_MDATA)
            receive_world_mdata(packet);
        else if (type == MessageType::WORLD_CREATE)
        {
            if (character_state_ != CharacterState::selected ||
                world_rows_state_ != WorldRowsState::received || world_create_seen_)
            {
                fail_world_rows("Unexpected xrRazom WORLD_CREATE message");
                return;
            }
            auto bundle = decode_world_create(packet);
            if (!bundle)
            {
                fail_world_rows(bundle.error());
                return;
            }
            world_create_in_ = std::move(*bundle);
            // A loaded save may predate this player's first visit.
            returning_peer_ = world_create_in_->restore_expected;
            world_create_seen_ = true;
            if (faction_.empty())
                faction_ = world_create_in_->faction;
        }
        else if (type == MessageType::ID_LEASE_GRANT)
        {
            auto grant = decode_id_lease_grant(packet);
            if (!grant)
            {
                drop(grant.error(), reason_code(HelloError::unexpected_message));
                return;
            }
            lease_grant_in_ = std::move(*grant);
        }
        else if (type == MessageType::JOIN_BULK_COMPLETE)
        {
            if (!decode_join_bulk_complete(packet))
            {
                drop("Unexpected xrRazom JOIN_BULK_COMPLETE message", reason_code(HelloError::unexpected_message));
                return;
            }
            join_bulk_complete_in_ = true;
        }
        else if (type == MessageType::PLAYER_STATE)
        {
            auto state = decode_player_state(packet);
            if (!state || state->player_id == 0 || state->player_id == local_hello_.player_id)
                return;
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
            if (auto equipped = decode_player_equipped(packet))
                receive_player_action(peer_id_, equipped->player_id, std::move(*equipped));
        }
        else if (type == MessageType::WPN_STATE_EDGE)
        {
            if (auto edge = decode_weapon_state_edge(packet))
                receive_player_action(peer_id_, edge->player_id, *edge);
        }
        else if (type == MessageType::PLAYER_DIED)
        {
            if (auto dead_id = decode_player_died(packet))
                receive_player_action(peer_id_, *dead_id, PlayerDied{*dead_id});
        }
        else if (type == MessageType::PEER_PROGRESS)
        {
            if (auto progress = decode_peer_progress(packet))
                peer_progresses_in_.push_back({peer_id_, *progress});
        }
        else if (type == MessageType::REQUEST_INVENTORY)
        {
            if (!decode_request_inventory(packet))
                return;
            request_inventory_in_ = true;
        }
        else if (type == MessageType::PEER_VAR)
        {
            if (auto inv = decode_peer_inventory_restore(packet))
                peer_inventory_restore_in_ = std::move(*inv);
        }
        else if (type == MessageType::PLAYER_NAME_CHANGE)
        {
            if (auto change = decode_player_name_change(packet); change && name_changes_in_.size() < 32)
                name_changes_in_.push_back({peer_id_, std::move(*change)});
        }
        else if (type == MessageType::PLAYER_CHAT)
        {
            if (auto chat = decode_player_chat(packet))
            {
                if (player_chats_in_.size() >= max_buffered_chat_messages)
                    player_chats_in_.pop_front();
                player_chats_in_.push_back(std::move(*chat));
            }
        }
        else if (type == MessageType::PLAYER_ROSTER)
        {
            if (auto roster = decode_player_roster(packet))
                player_roster_in_ = std::move(*roster);
        }
        else if (type == MessageType::HOST_GAME_SAVED)
        {
            if (!world_create_seen_)
            {
                drop("Unexpected xrRazom HOST_GAME_SAVED message", reason_code(HelloError::unexpected_message));
                return;
            }
            if (auto saved = decode_host_game_saved(packet))
                host_game_saved_in_ = std::move(*saved);
        }
        else if (!receive_guest_character(packet))
        {
            drop("Unexpected xrRazom character selection message", reason_code(HelloError::unexpected_message));
        }
        return;
    }

    if (state_ != State::checking)
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (!packet.empty() && packet.front() == static_cast<std::uint8_t>(MessageType::HELLO_ACCEPTED))
    {
        WireReader reader(packet.subspan(1));
        const auto host_id = reader.u64();
        const auto host_nick = reader.string();
        const auto host_flags = reader.u8();
        const auto host_voice_range = reader.u8();
        const auto host_rules = HostRules::decode(host_flags, host_voice_range);
        if (!reader.finished() || !host_rules || host_id == 0 || !valid_peer_nickname(host_nick))
        {
            drop(std::string(hello_error_text(HelloError::malformed)), reason_code(HelloError::malformed));
            return;
        }
        peer_id_ = host_id;
        remote_rules_ = *host_rules;
        peer_nickname_.assign(host_nick);
        state_ = State::connected;
        return;
    }
    auto diagnostic = decode_hello_mods_diff(packet);
    if (diagnostic && !diff_)
        diff_ = std::move(*diagnostic);
    else
        drop("Unexpected xrRazom handshake response", reason_code(HelloError::unexpected_message));
}

void LanSession::poll(bool hold_hello)
{
    auto* transport = active_transport();
    if (!transport || state_ == State::idle)
        return;
    status_events_.clear();
    transport->poll(status_events_);
    for (const auto& event : status_events_)
        on_status(event);
    status_events_.clear();

    if (is_host())
    {
        // Snapshot connection handles so drops inside handlers never invalidate iteration.
        std::vector<ConnHandle> conns;
        conns.reserve(host_peers_.size());
        for (const auto& slot : host_peers_)
            conns.push_back(slot.connection);

        TransportPacket pkt;
        for (const auto conn : conns)
        {
            for (int i = 0; i < 8; ++i)
            {
                auto* peer = find_peer_by_conn(conn);
                if (!peer || peer->remote_close == send_overflow)
                    break;
                // Leave HELLO in the reliable transport until the new PeerDb is installed.
                if (hold_hello && peer->state == State::checking)
                {
                    peer->deadline = Clock::now() + handshake_timeout;
                    break;
                }
                if (!transport->receive_message(conn, pkt, max_wire_message_size))
                    break;
                receive_host(conn, pkt.bytes, pkt.reliable);
            }
            auto* slot = find_peer_by_conn(conn);
            if (!slot)
                continue;
            if (slot->remote_close)
                drop_host_peer(conn, rejection_text(*slot->remote_close), *slot->remote_close);
            else if (slot->state == State::checking && Clock::now() >= slot->deadline)
                drop_host_peer(conn, "xrRazom handshake timed out", failure, false, "ui_xrr_err_timeout");
            else if (slot->world_rows_state == WorldRowsState::sending && Clock::now() >= slot->deadline)
                drop_host_peer(conn, "xrRazom world snapshot transfer timed out", world_rows_failed);
            else if (slot->world_rows_state == WorldRowsState::sending)
                pump_host_world_rows(conn);
        }
        return;
    }

    TransportPacket pkt;
    for (int i = 0; i < 8 && connection_ != invalid_conn_handle && remote_close_ != send_overflow; ++i)
    {
        if (!transport->receive_message(connection_, pkt, max_wire_message_size))
            break;
        receive_guest(pkt.bytes, pkt.reliable);
    }
    if (remote_close_)
        drop(rejection_text(*remote_close_), *remote_close_);
    else if ((state_ == State::connecting || state_ == State::checking) && Clock::now() >= deadline_)
        drop("xrRazom handshake timed out", failure, false, "ui_xrr_err_timeout");
    else if (character_state_ == CharacterState::submitting && Clock::now() >= deadline_)
        drop("xrRazom character selection timed out", failure, false, "ui_xrr_err_timeout");
    else if (world_rows_state_ == WorldRowsState::receiving && Clock::now() >= deadline_)
        fail_world_rows("xrRazom world snapshot transfer timed out");
}
} // namespace xrr
