#pragma once

#include "xrr_handshake.h"
#include "../core/xrr_id_space.h"
#include "../player/xrr_player_wire.h"
#include "../sync/xrr_world_join.h"
#include "../sync/xrr_world_rows.h"

#include <chrono>
#include <steam/steamnetworkingsockets.h>

namespace xrr
{
inline constexpr std::string_view lobby_factions[]{
    "stalker", "bandit", "csky", "dolg", "freedom", "killer", "army", "ecolog", "monolith",
};

// Owned and pumped by one thread. A successful handshake leaves one live connection.
class LanSession
{
public:
    enum class State { idle, listening, connecting, checking, connected };
    enum class CharacterState { unavailable, choosing, submitting, selected };
    enum class WorldRowsState { waiting, sending, sent, receiving, received };

    LanSession() = default;
    ~LanSession();
    LanSession(const LanSession&) = delete;
    LanSession& operator=(const LanSession&) = delete;

    bool host(std::string_view address, const Hello& hello);
    bool join(std::string_view address, const Hello& hello);
    bool select_character(std::string_view faction);
    bool send_world_rows(PackedWorldRows cut);
    bool send_world_join(const LoadLevelTarget& target, PackedWorldRows cut, const WorldCreateBundle& create);
    bool send_lease_grant(std::span<const std::uint16_t> ids);
    bool send_lease_refill(std::uint16_t wanted);
    bool send_client_ready(const ClientReady& ready);
    bool send_join_bulk_complete();
    bool send_peer_live();
    bool send_player_state(const PlayerState& state, bool reliable = false);
    bool send_player_equipped(const PlayerEquipped& equipped);
    bool send_player_died();
    std::optional<LoadLevelTarget> take_load_level();
    std::optional<PackedWorldRows> take_world_rows();
    std::optional<WorldCreateBundle> take_world_create();
    std::optional<IdLeaseRefill> take_lease_refill();
    std::optional<std::vector<std::uint16_t>> take_lease_grant();
    std::optional<ClientReady> take_client_ready();
    bool take_join_bulk_complete();
    bool take_peer_live();
    std::vector<PlayerState> take_player_states();
    std::optional<PlayerEquipped> take_player_equipped();
    bool take_player_died();
    void fail_world_rows(std::string_view reason);
    void stop();
    void poll();

    State state() const { return state_; }
    CharacterState character_state() const { return character_state_; }
    WorldRowsState world_rows_state() const { return world_rows_state_; }
    std::uint64_t peer_id() const { return peer_id_; }
    std::uint64_t local_player_id() const { return local_hello_.player_id; }
    std::string_view faction() const { return faction_; }
    bool is_host() const { return listener_ != k_HSteamListenSocket_Invalid; }
    std::string_view error() const { return error_; }
    const std::optional<HelloModsDiff>& mods_diff() const { return diff_; }

private:
    using Clock = std::chrono::steady_clock;

    bool start(std::string_view address, const Hello& hello, bool hosting);
    void drop(std::string reason, int close_reason, bool linger = false);
    void release_transport();
    void reset_world_rows();
    void pump_world_rows();
    void receive(std::span<const std::uint8_t> packet, bool reliable);
    bool receive_character(std::span<const std::uint8_t> packet);
    void receive_world_rows(std::span<const std::uint8_t> packet);
    void accept_hello(std::span<const std::uint8_t> packet);
    void on_status(const SteamNetConnectionStatusChangedCallback_t& event);
    static void status_callback(SteamNetConnectionStatusChangedCallback_t* event);

    HSteamListenSocket listener_ = k_HSteamListenSocket_Invalid;
    HSteamNetConnection connection_ = k_HSteamNetConnection_Invalid;
    State state_ = State::idle;
    CharacterState character_state_ = CharacterState::unavailable;
    std::uint64_t peer_id_ = 0;
    std::string faction_;
    Hello local_hello_;
    WireBytes outgoing_hello_;
    std::string error_;
    std::optional<HelloModsDiff> diff_;
    std::optional<int> remote_close_;
    Clock::time_point deadline_;
    WorldRowsState world_rows_state_ = WorldRowsState::waiting;
    WorldRowsReceiver world_rows_receiver_;
    std::optional<PackedWorldRows> world_rows_out_;
    std::optional<PackedWorldRows> world_rows_in_;
    std::optional<WireBytes> world_create_out_;
    std::optional<LoadLevelTarget> load_level_in_;
    std::optional<WorldCreateBundle> world_create_in_;
    std::optional<IdLeaseRefill> lease_refill_in_;
    std::optional<std::vector<std::uint16_t>> lease_grant_in_;
    std::optional<ClientReady> client_ready_in_;
    bool join_bulk_complete_in_ = false;
    bool peer_live_in_ = false;
    struct BufferedPlayerState
    {
        PlayerState state;
        bool reliable = false;
    };
    std::vector<BufferedPlayerState> player_states_in_;
    std::optional<PlayerEquipped> player_equipped_in_;
    bool player_died_in_ = false;
    bool load_level_seen_ = false;
    bool world_create_seen_ = false;
    std::uint16_t world_rows_chunk_ = 0;
};
}
