#include "xrr_transport.h"

#ifdef XRAY_HAS_STEAMWORKS_HEADERS

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <steam/isteamfriends.h>
#include <steam/isteamnetworkingsockets.h>
#include <steam/isteamnetworkingutils.h>
#include <steam/steam_api.h>
#include <steam/steam_api_flat.h>

namespace xrr
{
namespace
{
#ifdef _WIN32
using LibHandle = HMODULE;
void close_lib(LibHandle lib) { if (lib) FreeLibrary(lib); }
void* load_sym(LibHandle lib, const char* name) { return reinterpret_cast<void*>(GetProcAddress(lib, name)); }
LibHandle open_lib(const std::string& path) { return LoadLibraryA(path.c_str()); }
void set_env_str(const char* key, const char* val) { _putenv_s(key, val); }

std::filesystem::path current_exe_dir()
{
    char buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
        return {};
    return std::filesystem::path(std::string(buf, len)).parent_path();
}

std::vector<std::string> candidate_library_paths()
{
    std::vector<std::string> out;
    const auto exe_dir = current_exe_dir();
    if (!exe_dir.empty())
    {
        out.push_back((exe_dir / "steam_api64.dll").string());
        out.push_back((exe_dir / "bin" / "steam_api64.dll").string());
    }
    out.push_back("steam_api64.dll");
    return out;
}
#else
using LibHandle = void*;
void close_lib(LibHandle lib) { if (lib) dlclose(lib); }
void* load_sym(LibHandle lib, const char* name) { return dlsym(lib, name); }
LibHandle open_lib(const std::string& path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }
void set_env_str(const char* key, const char* val) { setenv(key, val, 1); }

std::filesystem::path current_exe_dir()
{
    char buf[4096]{};
    const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len <= 0)
        return {};
    return std::filesystem::path(std::string(buf, static_cast<std::size_t>(len))).parent_path();
}

std::vector<std::string> candidate_library_paths()
{
    std::vector<std::string> out;
    const auto exe_dir = current_exe_dir();
    if (!exe_dir.empty())
    {
        out.push_back((exe_dir / "libsteam_api.so").string());
        out.push_back((exe_dir / "bin" / "libsteam_api.so").string());
    }
    out.push_back("./libsteam_api.so");
    out.push_back("./bin/libsteam_api.so");
    out.push_back("libsteam_api.so");
    return out;
}
#endif

ConnState translate_steam_state(ESteamNetworkingConnectionState state)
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

struct SteamApiTable
{
    ESteamAPIInitResult (S_CALLTYPE *InitFlat)(SteamErrMsg*) = nullptr;
    void (S_CALLTYPE *Shutdown)() = nullptr;
    HSteamPipe (S_CALLTYPE *GetHSteamPipe)() = nullptr;

    void (S_CALLTYPE *ManualDispatch_Init)() = nullptr;
    void (S_CALLTYPE *ManualDispatch_RunFrame)(HSteamPipe) = nullptr;
    bool (S_CALLTYPE *ManualDispatch_GetNextCallback)(HSteamPipe, CallbackMsg_t*) = nullptr;
    void (S_CALLTYPE *ManualDispatch_FreeLastCallback)(HSteamPipe) = nullptr;

    ISteamUser* (S_CALLTYPE *SteamUser_v023)() = nullptr;
    uint64_steamid (S_CALLTYPE *ISteamUser_GetSteamID)(ISteamUser*) = nullptr;

    ISteamFriends* (S_CALLTYPE *SteamFriends_v018)() = nullptr;
    const char* (S_CALLTYPE *ISteamFriends_GetPersonaName)(ISteamFriends*) = nullptr;
    bool (S_CALLTYPE *ISteamFriends_SetRichPresence)(ISteamFriends*, const char*, const char*) = nullptr;
    void (S_CALLTYPE *ISteamFriends_ClearRichPresence)(ISteamFriends*) = nullptr;

    ISteamNetworkingSockets* (S_CALLTYPE *SteamNetworkingSockets_v013)() = nullptr;
    HSteamListenSocket (S_CALLTYPE *CreateListenSocketP2P)(ISteamNetworkingSockets*, int, int, const SteamNetworkingConfigValue_t*) = nullptr;
    HSteamNetConnection (S_CALLTYPE *ConnectP2P)(ISteamNetworkingSockets*, const SteamNetworkingIdentity&, int, int, const SteamNetworkingConfigValue_t*) = nullptr;
    HSteamListenSocket (S_CALLTYPE *CreateListenSocketIP)(ISteamNetworkingSockets*, const SteamNetworkingIPAddr&, int, const SteamNetworkingConfigValue_t*) = nullptr;
    HSteamNetConnection (S_CALLTYPE *ConnectByIPAddress)(ISteamNetworkingSockets*, const SteamNetworkingIPAddr&, int, const SteamNetworkingConfigValue_t*) = nullptr;
    EResult (S_CALLTYPE *AcceptConnection)(ISteamNetworkingSockets*, HSteamNetConnection) = nullptr;
    bool (S_CALLTYPE *CloseConnection)(ISteamNetworkingSockets*, HSteamNetConnection, int, const char*, bool) = nullptr;
    bool (S_CALLTYPE *CloseListenSocket)(ISteamNetworkingSockets*, HSteamListenSocket) = nullptr;
    EResult (S_CALLTYPE *SendMessageToConnection)(ISteamNetworkingSockets*, HSteamNetConnection, const void*, uint32, int, int64*) = nullptr;
    int (S_CALLTYPE *ReceiveMessagesOnConnection)(ISteamNetworkingSockets*, HSteamNetConnection, SteamNetworkingMessage_t**, int) = nullptr;
    EResult (S_CALLTYPE *GetConnectionRealTimeStatus)(ISteamNetworkingSockets*, HSteamNetConnection, SteamNetConnectionRealTimeStatus_t*, int, SteamNetConnectionRealTimeLaneStatus_t*) = nullptr;

    ISteamNetworkingUtils* (S_CALLTYPE *SteamNetworkingUtils_v004)() = nullptr;
    void (S_CALLTYPE *InitRelayNetworkAccess)(ISteamNetworkingUtils*) = nullptr;
    bool (S_CALLTYPE *SetGlobalConfigValueInt32)(ISteamNetworkingUtils*, ESteamNetworkingConfigValue, int32) = nullptr;
    bool (S_CALLTYPE *SetGlobalConfigValueFloat)(ISteamNetworkingUtils*, ESteamNetworkingConfigValue, float) = nullptr;

    template <typename Fn>
    static bool bind(LibHandle lib, const char* name, Fn& out)
    {
        out = reinterpret_cast<Fn>(load_sym(lib, name));
        return out != nullptr;
    }

    bool load_all(LibHandle lib, std::string& out_error)
    {
        bool ok =
            bind(lib, "SteamAPI_InitFlat", InitFlat) &&
            bind(lib, "SteamAPI_Shutdown", Shutdown) &&
            bind(lib, "SteamAPI_GetHSteamPipe", GetHSteamPipe) &&
            bind(lib, "SteamAPI_ManualDispatch_Init", ManualDispatch_Init) &&
            bind(lib, "SteamAPI_ManualDispatch_RunFrame", ManualDispatch_RunFrame) &&
            bind(lib, "SteamAPI_ManualDispatch_GetNextCallback", ManualDispatch_GetNextCallback) &&
            bind(lib, "SteamAPI_ManualDispatch_FreeLastCallback", ManualDispatch_FreeLastCallback) &&
            bind(lib, "SteamAPI_SteamUser_v023", SteamUser_v023) &&
            bind(lib, "SteamAPI_ISteamUser_GetSteamID", ISteamUser_GetSteamID) &&
            bind(lib, "SteamAPI_SteamFriends_v018", SteamFriends_v018) &&
            bind(lib, "SteamAPI_ISteamFriends_GetPersonaName", ISteamFriends_GetPersonaName) &&
            bind(lib, "SteamAPI_ISteamFriends_SetRichPresence", ISteamFriends_SetRichPresence) &&
            bind(lib, "SteamAPI_ISteamFriends_ClearRichPresence", ISteamFriends_ClearRichPresence) &&
            bind(lib, "SteamAPI_SteamNetworkingSockets_SteamAPI_v013", SteamNetworkingSockets_v013) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P", CreateListenSocketP2P) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_ConnectP2P", ConnectP2P) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_CreateListenSocketIP", CreateListenSocketIP) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_ConnectByIPAddress", ConnectByIPAddress) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_AcceptConnection", AcceptConnection) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_CloseConnection", CloseConnection) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_CloseListenSocket", CloseListenSocket) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection", SendMessageToConnection) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection", ReceiveMessagesOnConnection) &&
            bind(lib, "SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus", GetConnectionRealTimeStatus) &&
            bind(lib, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004", SteamNetworkingUtils_v004) &&
            bind(lib, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess", InitRelayNetworkAccess) &&
            bind(lib, "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32", SetGlobalConfigValueInt32) &&
            bind(lib, "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueFloat", SetGlobalConfigValueFloat);
        if (!ok)
            out_error = "Steamworks runtime library is missing required flat API exports";
        return ok;
    }
};

class SteamTransport final : public ITransport
{
public:
    ~SteamTransport() override
    {
        if (initialized_)
        {
            clear_rich_presence();
            if (api_.Shutdown)
                api_.Shutdown();
            initialized_ = false;
        }
        if (lib_)
        {
            close_lib(lib_);
            lib_ = nullptr;
        }
    }

    bool init(std::uint32_t app_id, std::string& out_error)
    {
        for (const auto& candidate : candidate_library_paths())
        {
            lib_ = open_lib(candidate);
            if (lib_)
                break;
        }
        if (!lib_)
        {
            out_error = "Steamworks runtime library not found (steam_api64.dll / libsteam_api.so)";
            return false;
        }
        if (!api_.load_all(lib_, out_error))
        {
            close_lib(lib_);
            lib_ = nullptr;
            return false;
        }

        const std::string app_str = std::to_string(app_id);
        set_env_str("SteamAppId", app_str.c_str());
        set_env_str("SteamGameId", app_str.c_str());

        SteamErrMsg err_msg{};
        const ESteamAPIInitResult result = api_.InitFlat(&err_msg);
        if (result != k_ESteamAPIInitResult_OK)
        {
            out_error = err_msg[0] ? std::string(err_msg) : "Steam client is not running or AppID is not owned";
            close_lib(lib_);
            lib_ = nullptr;
            return false;
        }
        initialized_ = true;

        api_.ManualDispatch_Init();
        pipe_ = api_.GetHSteamPipe();
        user_ = api_.SteamUser_v023();
        friends_ = api_.SteamFriends_v018();
        sockets_ = api_.SteamNetworkingSockets_v013();
        utils_ = api_.SteamNetworkingUtils_v004();
        if (!sockets_ || !utils_)
        {
            out_error = "Steamworks networking interfaces are unavailable";
            return false;
        }
        api_.InitRelayNetworkAccess(utils_);

        if (user_)
            steam_id_ = static_cast<std::uint64_t>(api_.ISteamUser_GetSteamID(user_));
        if (friends_)
        {
            if (const char* name = api_.ISteamFriends_GetPersonaName(friends_))
                persona_name_ = name;
        }
        return true;
    }

    TransportMode mode() const override { return TransportMode::steam; }
    bool has_p2p() const override { return initialized_ && sockets_ != nullptr; }
    std::uint64_t steam_id() const override { return steam_id_; }
    std::string persona_name() const override { return persona_name_; }

    ListenHandle listen_ip(std::string_view ipv4_port) override
    {
        if (!sockets_)
            return invalid_listen_handle;
        std::uint32_t addr = 0;
        std::uint16_t port = 0;
        if (!parse_ipv4_port(ipv4_port, addr, port))
            return invalid_listen_handle;
        SteamNetworkingIPAddr ip{};
        ip.SetIPv4(addr, port);
        SteamNetworkingConfigValue_t opt{};
        opt.SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
        return static_cast<ListenHandle>(api_.CreateListenSocketIP(sockets_, ip, 1, &opt));
    }

    ConnHandle connect_ip(std::string_view ipv4_port) override
    {
        if (!sockets_)
            return invalid_conn_handle;
        std::uint32_t addr = 0;
        std::uint16_t port = 0;
        if (!parse_ipv4_port(ipv4_port, addr, port))
            return invalid_conn_handle;
        SteamNetworkingIPAddr ip{};
        ip.SetIPv4(addr, port);
        SteamNetworkingConfigValue_t opt{};
        opt.SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
        return static_cast<ConnHandle>(api_.ConnectByIPAddress(sockets_, ip, 1, &opt));
    }

    ListenHandle listen_p2p(int virtual_port) override
    {
        if (!sockets_)
            return invalid_listen_handle;
        SteamNetworkingConfigValue_t opt{};
        opt.SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
        return static_cast<ListenHandle>(api_.CreateListenSocketP2P(sockets_, virtual_port, 1, &opt));
    }

    ConnHandle connect_p2p(std::uint64_t steam64, int virtual_port) override
    {
        if (!sockets_ || steam64 == 0)
            return invalid_conn_handle;
        SteamNetworkingIdentity remote{};
        remote.Clear();
        remote.SetSteamID64(steam64);
        SteamNetworkingConfigValue_t opt{};
        opt.SetInt32(k_ESteamNetworkingConfig_RecvMaxMessageSize, static_cast<int32>(max_wire_message_size));
        return static_cast<ConnHandle>(api_.ConnectP2P(sockets_, remote, virtual_port, 1, &opt));
    }

    bool accept_connection(ConnHandle conn) override
    {
        return sockets_ && api_.AcceptConnection(sockets_, static_cast<HSteamNetConnection>(conn)) == k_EResultOK;
    }

    void close_connection(ConnHandle conn, int reason, bool linger) override
    {
        if (!sockets_ || conn == invalid_conn_handle)
            return;
        api_.CloseConnection(sockets_, static_cast<HSteamNetConnection>(conn), reason, nullptr, linger);
    }

    void close_listen_socket(ListenHandle sock) override
    {
        if (!sockets_ || sock == invalid_listen_handle)
            return;
        api_.CloseListenSocket(sockets_, static_cast<HSteamListenSocket>(sock));
    }

    bool send_message(ConnHandle conn, std::span<const std::uint8_t> bytes, bool reliable) override
    {
        if (!sockets_ || conn == invalid_conn_handle)
            return false;
        const int flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle;
        return api_.SendMessageToConnection(
                   sockets_, static_cast<HSteamNetConnection>(conn), bytes.data(),
                   static_cast<uint32>(bytes.size()), flags, nullptr) == k_EResultOK;
    }

    bool receive_message(ConnHandle conn, TransportPacket& out, std::size_t max_bytes) override
    {
        out.bytes.clear();
        out.reliable = false;
        if (!sockets_ || conn == invalid_conn_handle)
            return false;
        SteamNetworkingMessage_t* message = nullptr;
        if (api_.ReceiveMessagesOnConnection(
                sockets_, static_cast<HSteamNetConnection>(conn), &message, 1) < 1 || !message)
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
        if (!sockets_)
            return false;
        SteamNetConnectionRealTimeStatus_t status{};
        if (api_.GetConnectionRealTimeStatus(
                sockets_, static_cast<HSteamNetConnection>(conn), &status, 0, nullptr) != k_EResultOK)
            return false;
        out_pending_bytes = static_cast<std::size_t>(
            std::max(0, status.m_cbPendingReliable) + std::max(0, status.m_cbSentUnackedReliable));
        return true;
    }

    void apply_net_sim(const TransportNetSim& cfg) override
    {
        if (!utils_)
            return;
        const int send_lag = cfg.lag_ms / 2;
        const int recv_lag = cfg.lag_ms - send_lag;
        api_.SetGlobalConfigValueInt32(utils_, k_ESteamNetworkingConfig_FakePacketLag_Send, send_lag);
        api_.SetGlobalConfigValueInt32(utils_, k_ESteamNetworkingConfig_FakePacketLag_Recv, recv_lag);
        api_.SetGlobalConfigValueFloat(utils_, k_ESteamNetworkingConfig_FakePacketLoss_Send, cfg.loss_pct);
        api_.SetGlobalConfigValueFloat(utils_, k_ESteamNetworkingConfig_FakePacketLoss_Recv, 0.f);
        api_.SetGlobalConfigValueFloat(utils_, k_ESteamNetworkingConfig_FakePacketReorder_Send, cfg.reorder_pct);
        api_.SetGlobalConfigValueFloat(utils_, k_ESteamNetworkingConfig_FakePacketReorder_Recv, 0.f);
        api_.SetGlobalConfigValueInt32(utils_, k_ESteamNetworkingConfig_FakePacketReorder_Time,
            cfg.reorder_pct > 0.f ? cfg.reorder_ms : 0);
    }

    void set_rich_presence(std::string_view key, std::string_view value) override
    {
        if (!friends_)
            return;
        const std::string k(key);
        const std::string v(value);
        api_.ISteamFriends_SetRichPresence(friends_, k.c_str(), v.c_str());
    }

    void clear_rich_presence() override
    {
        if (friends_ && api_.ISteamFriends_ClearRichPresence)
            api_.ISteamFriends_ClearRichPresence(friends_);
    }

    std::optional<std::uint64_t> take_pending_steam_join() override
    {
        return std::exchange(pending_steam_join_, std::nullopt);
    }

    void poll(std::vector<TransportStatusEvent>& out_events) override
    {
        if (!initialized_)
            return;
        api_.ManualDispatch_RunFrame(pipe_);
        CallbackMsg_t cb{};
        while (api_.ManualDispatch_GetNextCallback(pipe_, &cb))
        {
            if (cb.m_iCallback == SteamNetConnectionStatusChangedCallback_t::k_iCallback &&
                cb.m_pubParam && cb.m_cubParam >= static_cast<int>(sizeof(SteamNetConnectionStatusChangedCallback_t)))
            {
                const auto* ev = reinterpret_cast<const SteamNetConnectionStatusChangedCallback_t*>(cb.m_pubParam);
                out_events.push_back({
                    .conn = static_cast<ConnHandle>(ev->m_hConn),
                    .listen = static_cast<ListenHandle>(ev->m_info.m_hListenSocket),
                    .state = translate_steam_state(ev->m_info.m_eState),
                    .end_reason = ev->m_info.m_eEndReason,
                });
            }
            else if (cb.m_iCallback == GameRichPresenceJoinRequested_t::k_iCallback &&
                     cb.m_pubParam && cb.m_cubParam >= static_cast<int>(sizeof(GameRichPresenceJoinRequested_t)))
            {
                const auto* ev = reinterpret_cast<const GameRichPresenceJoinRequested_t*>(cb.m_pubParam);
                auto target = parse_steam_connect_arg(ev->m_rgchConnect);
                if (!target)
                    target = static_cast<std::uint64_t>(ev->m_steamIDFriend.ConvertToUint64());
                if (target && *target != 0)
                    pending_steam_join_ = *target;
            }
            api_.ManualDispatch_FreeLastCallback(pipe_);
        }
    }

private:
    LibHandle lib_ = nullptr;
    SteamApiTable api_{};
    bool initialized_ = false;
    HSteamPipe pipe_ = 0;
    ISteamUser* user_ = nullptr;
    ISteamFriends* friends_ = nullptr;
    ISteamNetworkingSockets* sockets_ = nullptr;
    ISteamNetworkingUtils* utils_ = nullptr;
    std::uint64_t steam_id_ = 0;
    std::string persona_name_;
    std::optional<std::uint64_t> pending_steam_join_;
};
} // namespace

bool steamworks_support_compiled()
{
    return true;
}

bool is_steam_runtime_library_present()
{
    for (const auto& candidate : candidate_library_paths())
    {
        if (std::filesystem::exists(candidate))
            return true;
    }
    return false;
}

std::unique_ptr<ITransport> create_steam_transport(std::uint32_t app_id, std::string& out_error)
{
    auto transport = std::make_unique<SteamTransport>();
    if (!transport->init(app_id, out_error))
        return nullptr;
    return transport;
}
} // namespace xrr

#else

namespace xrr
{
bool steamworks_support_compiled()
{
    return false;
}

bool is_steam_runtime_library_present()
{
    return false;
}

std::unique_ptr<ITransport> create_steam_transport(std::uint32_t, std::string& out_error)
{
    out_error = "Steamworks SDK headers were not available at build time";
    return nullptr;
}
} // namespace xrr

#endif
