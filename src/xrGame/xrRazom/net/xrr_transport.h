#pragma once

#include "../core/xrr_wire.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xrr
{
enum class TransportMode
{
    none,
    lan,
    steam,
};

using ListenHandle = std::uint32_t;
inline constexpr ListenHandle invalid_listen_handle = 0;

using ConnHandle = std::uint32_t;
inline constexpr ConnHandle invalid_conn_handle = 0;

// S.T.A.L.K.E.R.: Call of Pripyat AppID on Steam (matches upstream xrRazom).
inline constexpr std::uint32_t steam_cop_app_id = 41700;

inline constexpr int conn_end_app_disconnected = 1000;
inline constexpr int conn_end_app_exception_min = 2000;

enum class ConnState
{
    none,
    connecting,
    finding_route,
    connected,
    closed_by_peer,
    problem_detected,
};

struct TransportStatusEvent
{
    ConnHandle conn = invalid_conn_handle;
    ListenHandle listen = invalid_listen_handle;
    ConnState state = ConnState::none;
    int end_reason = 0;
};

struct TransportPacket
{
    WireBytes bytes;
    bool reliable = false;
};

struct TransportNetSim
{
    int lag_ms = 0;          // Total RTT lag in ms (0..2000), split across send/recv.
    float loss_pct = 0.f;    // Packet loss percentage (0..100).
    float reorder_pct = 0.f; // Packet reorder percentage (0..100).
    int reorder_ms = 25;     // Reorder delay window in ms (0..500).

    bool active() const { return lag_ms > 0 || loss_pct > 0.f || reorder_pct > 0.f; }
    bool operator==(const TransportNetSim&) const = default;
};

struct SteamFriendInfo
{
    std::uint64_t steam_id = 0;
    std::string name;
    int persona_state = 0; // EPersonaState (0 = offline)
    bool in_same_game = false;
};

enum class SendResult { sent, failed, limit_exceeded };

class ITransport
{
public:
    virtual ~ITransport() = default;

    virtual TransportMode mode() const = 0;
    virtual bool has_p2p() const = 0;
    virtual std::uint64_t steam_id() const { return 0; }
    virtual std::string persona_name() const { return {}; }

    virtual ListenHandle listen_ip(std::string_view ipv4_port) = 0;
    virtual ConnHandle connect_ip(std::string_view ipv4_port) = 0;
    virtual ListenHandle listen_p2p(int virtual_port = 0)
    {
        (void)virtual_port;
        return invalid_listen_handle;
    }
    virtual ConnHandle connect_p2p(std::uint64_t steam64, int virtual_port = 0)
    {
        (void)steam64;
        (void)virtual_port;
        return invalid_conn_handle;
    }

    virtual bool accept_connection(ConnHandle conn) = 0;
    virtual void close_connection(ConnHandle conn, int reason, bool linger) = 0;
    virtual void close_listen_socket(ListenHandle sock) = 0;
    virtual SendResult send_message(ConnHandle conn, std::span<const std::uint8_t> bytes, bool reliable) = 0;
    virtual bool receive_message(ConnHandle conn, TransportPacket& out, std::size_t max_bytes) = 0;
    virtual bool query_pending_reliable(ConnHandle conn, std::size_t& out_pending_bytes) = 0;
    virtual void apply_net_sim(const TransportNetSim& cfg) = 0;

    virtual void set_rich_presence(std::string_view key, std::string_view value)
    {
        (void)key;
        (void)value;
    }
    virtual void clear_rich_presence() {}
    virtual bool create_lobby(int max_members)
    {
        (void)max_members;
        return false;
    }
    virtual bool join_lobby(std::uint64_t lobby_id)
    {
        (void)lobby_id;
        return false;
    }
    virtual void leave_lobby() {}
    virtual std::uint64_t active_lobby_id() const { return 0; }
    virtual bool invite_user(std::uint64_t friend_steam64, std::string_view connect_str)
    {
        (void)friend_steam64;
        (void)connect_str;
        return false;
    }
    virtual bool open_invite_overlay(std::string_view connect_str)
    {
        (void)connect_str;
        return false;
    }
    virtual bool open_overlay(std::string_view dialog)
    {
        (void)dialog;
        return false;
    }
    virtual bool is_overlay_enabled() const { return false; }
    virtual bool is_overlay_active() const { return false; }
    virtual std::vector<SteamFriendInfo> list_friends() const { return {}; }
    virtual std::optional<std::uint64_t> take_pending_steam_join() { return std::nullopt; }
    virtual void poll(std::vector<TransportStatusEvent>& out_events) = 0;
};

bool parse_ipv4_port(std::string_view text, std::uint32_t& out_ipv4_host_order, std::uint16_t& out_port);
std::optional<std::uint64_t> parse_steam_id64(std::string_view text);
std::optional<std::uint64_t> parse_steam_connect_arg(std::string_view text);
std::optional<std::uint64_t> parse_steam_lobby_arg(std::string_view text);

void prepare_steam_overlay_env(std::uint32_t app_id);
bool try_load_steam_overlay_runtime(std::string& out_detail);
std::string find_linux_steam_overlay_so();

std::unique_ptr<ITransport> create_gns_transport(std::string& out_error);
std::unique_ptr<ITransport> create_steam_transport(std::uint32_t app_id, std::string& out_error);
bool is_steam_runtime_library_present();
bool steamworks_support_compiled();
} // namespace xrr
