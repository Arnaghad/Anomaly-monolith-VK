#pragma once

#include "xrr_handshake.h"

#include <chrono>
#include <steam/steamnetworkingsockets.h>

namespace xrr
{
// Owned and pumped by one thread. A successful handshake leaves one live connection.
class LanSession
{
public:
    enum class State { idle, listening, connecting, checking, connected };

    LanSession() = default;
    ~LanSession();
    LanSession(const LanSession&) = delete;
    LanSession& operator=(const LanSession&) = delete;

    bool host(std::string_view address, const Hello& hello);
    bool join(std::string_view address, const Hello& hello);
    void stop();
    void poll();

    State state() const { return state_; }
    bool is_host() const { return listener_ != k_HSteamListenSocket_Invalid; }
    std::string_view error() const { return error_; }
    const std::optional<HelloModsDiff>& mods_diff() const { return diff_; }

private:
    using Clock = std::chrono::steady_clock;

    bool start(std::string_view address, const Hello& hello, bool hosting);
    void drop(std::string reason, int close_reason, bool linger = false);
    void release_transport();
    void receive(std::span<const std::uint8_t> packet, bool reliable);
    void accept_hello(std::span<const std::uint8_t> packet);
    void on_status(const SteamNetConnectionStatusChangedCallback_t& event);
    static void status_callback(SteamNetConnectionStatusChangedCallback_t* event);

    HSteamListenSocket listener_ = k_HSteamListenSocket_Invalid;
    HSteamNetConnection connection_ = k_HSteamNetConnection_Invalid;
    State state_ = State::idle;
    Hello local_hello_;
    WireBytes outgoing_hello_;
    std::string error_;
    std::optional<HelloModsDiff> diff_;
    std::optional<int> remote_close_;
    Clock::time_point deadline_;
};
}
