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
constexpr int first_hello_error = failure + 16;

WireBytes encode_hello_accepted(std::uint64_t host_id, std::string_view host_nickname)
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::HELLO_ACCEPTED));
    writer.u64(host_id);
    writer.string(host_nickname);
    return std::move(writer).take();
}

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
    return transport && transport->send_message(conn, bytes, true);
}

bool LanSession::send_unreliable(ConnHandle conn, std::span<const std::uint8_t> bytes)
{
    auto* transport = active_transport();
    return transport && transport->send_message(conn, bytes, false);
}

bool LanSession::host(std::string_view address, const Hello& hello)
{
    return start(address, hello, true);
}

bool LanSession::join(std::string_view address, const Hello& hello)
{
    return start(address, hello, false);
}

bool LanSession::host_steam(const Hello& hello, int virtual_port)
{
    return start_p2p(0, hello, true, virtual_port);
}

bool LanSession::join_steam(std::uint64_t host_steam64, const Hello& hello, int virtual_port)
{
    return start_p2p(host_steam64, hello, false, virtual_port);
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
    if (auto* transport = active_transport(); transport && connection_ != invalid_conn_handle)
        transport->close_connection(connection_, close_reason, linger);
    connection_ = invalid_conn_handle;
    remote_close_.reset();
    character_state_ = CharacterState::unavailable;
    peer_id_ = 0;
    peer_nickname_.clear();
    returning_peer_ = false;
    faction_.clear();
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
    const std::uint64_t dropped_id = it->peer_id;
    const bool was_connected = (it->state == State::connected);
    if (auto* transport = active_transport(); transport && it->connection != invalid_conn_handle)
        transport->close_connection(it->connection, close_reason, linger);
    host_peers_.erase(it);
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
    fixture_deltas_in_.clear();
    fixture_bytes_in_ = 0;
    item_events_in_.clear();
    item_event_bytes_in_ = 0;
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
    return send_to_peer(peer_id, wire, true);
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
    return send_reliable(connection_, encode_peer_live());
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

bool LanSession::send_peer_progress(const PeerProgress& progress)
{
    const auto bytes = encode_peer_progress(progress);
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

bool LanSession::send_peer_level_request(const PeerLevelRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_peer_level_request(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_quicksave_request(const PeerSaveRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
        return false;
    const auto bytes = encode_peer_quicksave_request(req);
    return bytes && send_reliable(connection_, *bytes);
}

bool LanSession::send_peer_load_last_save_request(const PeerLoadRequest& req)
{
    if (is_host() || state_ != State::connected || !world_create_seen_)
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
            slot->remote_close = event.end_reason;
        return;
    }

    if (event.conn != connection_)
        return;
    if (event.state == ConnState::connected)
    {
        state_ = State::checking;
        deadline_ = Clock::now() + handshake_timeout;
        if (!send_reliable(connection_, outgoing_hello_))
            remote_close_ = failure;
    }
    if (event.state == ConnState::closed_by_peer || event.state == ConnState::problem_detected)
        remote_close_ = event.end_reason;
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
        const auto accepted_pkt = encode_hello_accepted(local_hello_.player_id, local_hello_.nickname);
        std::optional<std::string> saved_faction;
        if (returning_peer_lookup_)
            saved_faction = returning_peer_lookup_(peer->player_id, peer->nickname);
        if (saved_faction && !saved_faction->empty())
        {
            if (send_reliable(conn, accepted_pkt) && send_reliable(conn, character_accepted))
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
        if (send_reliable(conn, accepted_pkt) && send_reliable(conn, lobby_show_start))
        {
            if (auto* slot = find_peer_by_conn(conn))
            {
                slot->peer_id = peer->player_id;
                slot->peer_nickname = peer->nickname;
                slot->returning_peer = false;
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
    const auto faction = selection.string();
    if (!valid_faction(faction) || selection.u32() != 0 || selection.u16() != 0 || !selection.finished())
        return false;
    if (!send_reliable(conn, character_accepted))
    {
        drop_host_peer(conn, "Cannot confirm xrRazom character selection", failure);
        return true;
    }
    slot->faction = faction;
    slot->character_state = CharacterState::selected;
    return true;
}

bool LanSession::receive_guest_character(std::span<const std::uint8_t> packet)
{
    if (character_state_ == CharacterState::unavailable && std::ranges::equal(packet, lobby_show_start))
    {
        returning_peer_ = false;
        character_state_ = CharacterState::choosing;
    }
    else if (character_state_ == CharacterState::unavailable && std::ranges::equal(packet, character_accepted))
    {
        returning_peer_ = true;
        character_state_ = CharacterState::selected;
    }
    else if (character_state_ == CharacterState::submitting && std::ranges::equal(packet, character_accepted))
        character_state_ = CharacterState::selected;
    else
        return false;
    return true;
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
    if (!reliable && type != MessageType::PLAYER_STATE && type != MessageType::ALIFE_NPC_STATE_BULK)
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
    if (!reliable && type != MessageType::PLAYER_STATE && type != MessageType::ALIFE_NPC_STATE_BULK)
    {
        drop("Unexpected xrRazom LAN message", reason_code(HelloError::unexpected_message));
        return;
    }
    if (state_ == State::connected)
    {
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
        if (!reader.finished() || host_id == 0 || !valid_peer_nickname(host_nick))
        {
            drop(std::string(hello_error_text(HelloError::malformed)), reason_code(HelloError::malformed));
            return;
        }
        peer_id_ = host_id;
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

void LanSession::poll()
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
            for (int i = 0; i < 8 && find_peer_by_conn(conn); ++i)
            {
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
    for (int i = 0; i < 8 && connection_ != invalid_conn_handle; ++i)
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
