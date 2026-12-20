#pragma once

#include "xrr_handshake.h"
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
    std::optional<PackedWorldRows> take_world_rows();
    void fail_world_rows(std::string_view reason);
    void stop();
    void poll();

    State state() const { return state_; }
    CharacterState character_state() const { return character_state_; }
    WorldRowsState world_rows_state() const { return world_rows_state_; }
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
    std::uint16_t world_rows_chunk_ = 0;
};
}
