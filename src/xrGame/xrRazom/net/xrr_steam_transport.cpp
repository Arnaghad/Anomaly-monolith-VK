#include "xrr_transport.h"
#include "xrr_wine_steam_overlay.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace xrr
{
namespace
{
void set_env_str_impl(const char* key, const char* val)
{
#ifdef _WIN32
    _putenv_s(key, val);
#else
    setenv(key, val, 1);
#endif
}

std::string get_env_str_impl(const char* key)
{
    const char* v = std::getenv(key);
    return v ? std::string(v) : std::string{};
}

#ifndef _WIN32
std::string extract_json_library_path(const std::filesystem::path& json_path)
{
    std::ifstream in(json_path);
    if (!in)
        return {};
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string key = "\"library_path\"";
    auto pos = content.find(key);
    if (pos == std::string::npos)
        return {};
    pos = content.find(':', pos + key.size());
    if (pos == std::string::npos)
        return {};
    pos = content.find('"', pos + 1);
    if (pos == std::string::npos)
        return {};
    const auto end = content.find('"', pos + 1);
    if (end == std::string::npos || end <= pos + 1)
        return {};
    return content.substr(pos + 1, end - pos - 1);
}
#endif
} // namespace

void prepare_steam_overlay_env(std::uint32_t app_id)
{
#ifdef _WIN32
    wine_overlay::prepare_env_for_steam_overlay(
        app_id, /*set_app_id=*/true, /*inject_ld_preload_for_child=*/false);
#else
    const std::string app_str = std::to_string(app_id);
    const auto updates = overlay_detail::resolve_steam_env_values(
        app_str,
        /*set_app_id=*/true,
        get_env_str_impl("SteamAppId"),
        get_env_str_impl("SteamGameId"),
        get_env_str_impl("SteamOverlayGameId"));
    if (updates.steam_app_id)
        set_env_str_impl("SteamAppId", updates.steam_app_id->c_str());
    if (updates.steam_game_id)
        set_env_str_impl("SteamGameId", updates.steam_game_id->c_str());
    if (updates.steam_overlay_game_id)
        set_env_str_impl("SteamOverlayGameId", updates.steam_overlay_game_id->c_str());
    if (get_env_str_impl("DISABLE_VK_LAYER_VALVE_steam_overlay_1") != "1")
        set_env_str_impl("ENABLE_VK_LAYER_VALVE_steam_overlay_1", "1");
#endif
}

std::string find_linux_steam_overlay_so()
{
#ifdef _WIN32
    return {};
#else
    std::error_code ec;
    const std::string home = get_env_str_impl("HOME");
    if (home.empty())
        return {};
    const std::filesystem::path home_path(home);

    const std::filesystem::path manifest = home_path / ".local/share/vulkan/implicit_layer.d/steamoverlay_x86_64.json";
    if (std::filesystem::is_regular_file(manifest, ec))
    {
        const std::string lib_path = extract_json_library_path(manifest);
        if (!lib_path.empty())
        {
            const std::filesystem::path sibling = std::filesystem::path(lib_path).parent_path() / "gameoverlayrenderer.so";
            if (std::filesystem::is_regular_file(sibling, ec))
                return sibling.string();
        }
    }

    const std::filesystem::path candidates[]{
        home_path / ".local/share/Steam/steamrt64/gameoverlayrenderer.so",
        home_path / ".local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
        home_path / ".steam/steam/steamrt64/gameoverlayrenderer.so",
        home_path / ".steam/steam/ubuntu12_64/gameoverlayrenderer.so",
        home_path / ".steam/debian-installation/steamrt64/gameoverlayrenderer.so",
        home_path / ".steam/debian-installation/ubuntu12_64/gameoverlayrenderer.so",
        home_path / ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamrt64/gameoverlayrenderer.so",
        home_path / ".var/app/com.valvesoftware.Steam/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
    };
    for (const auto& candidate : candidates)
    {
        if (std::filesystem::is_regular_file(candidate, ec))
            return candidate.string();
    }
    return {};
#endif
}

bool try_load_steam_overlay_runtime(std::string& out_detail)
{
#ifdef _WIN32
    if (wine_overlay::is_running_under_wine())
    {
        if (wine_overlay::has_linux_overlay_preloaded())
        {
            out_detail = "gameoverlayrenderer.so preloaded (Wine/Proton)";
            return true;
        }
        out_detail = "gameoverlayrenderer.so not preloaded in Wine/Proton (restart required)";
        return false;
    }

    if (GetModuleHandleW(L"GameOverlayRenderer64.dll") != nullptr)
    {
        out_detail = "GameOverlayRenderer64.dll already loaded";
        return true;
    }

    auto read_reg_path = [](HKEY root, const wchar_t* subkey, const wchar_t* value_name) -> std::wstring
    {
        wchar_t buf[1024]{};
        DWORD bytes = sizeof(buf) - sizeof(wchar_t);
        DWORD type = 0;
        if (RegGetValueW(root, subkey, value_name, RRF_RT_REG_SZ, &type, buf, &bytes) != ERROR_SUCCESS)
            return {};
        std::wstring result(buf);
        for (auto& ch : result)
        {
            if (ch == L'/')
                ch = L'\\';
        }
        while (!result.empty() && result.back() == L'\\')
            result.pop_back();
        return result;
    };

    const std::wstring roots[]{
        read_reg_path(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"),
        read_reg_path(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"),
        read_reg_path(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath"),
    };
    std::error_code ec;
    for (const auto& dir : roots)
    {
        if (dir.empty())
            continue;
        const std::filesystem::path dll_path = std::filesystem::path(dir) / L"GameOverlayRenderer64.dll";
        if (!std::filesystem::is_regular_file(dll_path, ec))
            continue;
        if (LoadLibraryW(dll_path.c_str()) != nullptr)
        {
            out_detail = dll_path.string();
            return true;
        }
        out_detail = "LoadLibraryW failed for " + dll_path.string();
        return false;
    }
    out_detail = "GameOverlayRenderer64.dll not found in Steam install path";
    return false;
#else
    if (dlsym(RTLD_DEFAULT, "VulkanSteamOverlayPresent") != nullptr ||
        dlsym(RTLD_DEFAULT, "IsOverlayEnabled") != nullptr)
    {
        out_detail = "gameoverlayrenderer.so preloaded";
        return true;
    }
    out_detail = "gameoverlayrenderer.so not preloaded (restart required)";
    return false;
#endif
}
} // namespace xrr

#ifdef XRAY_HAS_STEAMWORKS_HEADERS

#include <steam/isteamapps.h>
#include <steam/isteamfriends.h>
#include <steam/isteammatchmaking.h>
#include <steam/isteamnetworkingsockets.h>
#include <steam/isteamnetworkingutils.h>
#include <steam/isteamutils.h>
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

bool ci_less(const std::string& a, const std::string& b)
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i)
    {
        const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb)
            return ca < cb;
    }
    return a.size() < b.size();
}

int friend_state_rank(int state)
{
    if (state == k_EPersonaStateOnline || state == k_EPersonaStateLookingToPlay || state == k_EPersonaStateLookingToTrade)
        return 0;
    if (state == k_EPersonaStateBusy || state == k_EPersonaStateAway || state == k_EPersonaStateSnooze)
        return 1;
    return 2;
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
    bool (S_CALLTYPE *ManualDispatch_GetAPICallResult)(HSteamPipe, SteamAPICall_t, void*, int, int, bool*) = nullptr;

    ISteamUser* (S_CALLTYPE *SteamUser_v023)() = nullptr;
    uint64_steamid (S_CALLTYPE *ISteamUser_GetSteamID)(ISteamUser*) = nullptr;

    ISteamFriends* (S_CALLTYPE *SteamFriends_v018)() = nullptr;
    const char* (S_CALLTYPE *ISteamFriends_GetPersonaName)(ISteamFriends*) = nullptr;
    bool (S_CALLTYPE *ISteamFriends_SetRichPresence)(ISteamFriends*, const char*, const char*) = nullptr;
    void (S_CALLTYPE *ISteamFriends_ClearRichPresence)(ISteamFriends*) = nullptr;
    int (S_CALLTYPE *ISteamFriends_GetFriendCount)(ISteamFriends*, int) = nullptr;
    uint64_steamid (S_CALLTYPE *ISteamFriends_GetFriendByIndex)(ISteamFriends*, int, int) = nullptr;
    EPersonaState (S_CALLTYPE *ISteamFriends_GetFriendPersonaState)(ISteamFriends*, uint64_steamid) = nullptr;
    const char* (S_CALLTYPE *ISteamFriends_GetFriendPersonaName)(ISteamFriends*, uint64_steamid) = nullptr;
    bool (S_CALLTYPE *ISteamFriends_GetFriendGamePlayed)(ISteamFriends*, uint64_steamid, FriendGameInfo_t*) = nullptr;
    void (S_CALLTYPE *ISteamFriends_ActivateGameOverlay)(ISteamFriends*, const char*) = nullptr;
    void (S_CALLTYPE *ISteamFriends_ActivateGameOverlayInviteDialog)(ISteamFriends*, uint64_steamid) = nullptr;
    void (S_CALLTYPE *ISteamFriends_ActivateGameOverlayInviteDialogConnectString)(ISteamFriends*, const char*) = nullptr;
    bool (S_CALLTYPE *ISteamFriends_InviteUserToGame)(ISteamFriends*, uint64_steamid, const char*) = nullptr;

    ISteamClient* (S_CALLTYPE *SteamClient)() = nullptr;
    ISteamUtils* (S_CALLTYPE *ISteamClient_GetISteamUtils)(ISteamClient*, HSteamPipe, const char*) = nullptr;

    ISteamUtils* (S_CALLTYPE *SteamUtils_v011)() = nullptr;
    bool (S_CALLTYPE *ISteamUtils_IsOverlayEnabled)(ISteamUtils*) = nullptr;
    void (S_CALLTYPE *ISteamUtils_SetOverlayNotificationPosition)(ISteamUtils*, ENotificationPosition) = nullptr;

    ISteamMatchmaking* (S_CALLTYPE *SteamMatchmaking_v009)() = nullptr;
    SteamAPICall_t (S_CALLTYPE *ISteamMatchmaking_CreateLobby)(ISteamMatchmaking*, ELobbyType, int) = nullptr;
    SteamAPICall_t (S_CALLTYPE *ISteamMatchmaking_JoinLobby)(ISteamMatchmaking*, uint64_steamid) = nullptr;
    void (S_CALLTYPE *ISteamMatchmaking_LeaveLobby)(ISteamMatchmaking*, uint64_steamid) = nullptr;
    bool (S_CALLTYPE *ISteamMatchmaking_InviteUserToLobby)(ISteamMatchmaking*, uint64_steamid, uint64_steamid) = nullptr;
    const char* (S_CALLTYPE *ISteamMatchmaking_GetLobbyData)(ISteamMatchmaking*, uint64_steamid, const char*) = nullptr;
    bool (S_CALLTYPE *ISteamMatchmaking_SetLobbyData)(ISteamMatchmaking*, uint64_steamid, const char*, const char*) = nullptr;
    uint64_steamid (S_CALLTYPE *ISteamMatchmaking_GetLobbyOwner)(ISteamMatchmaking*, uint64_steamid) = nullptr;

    ISteamApps* (S_CALLTYPE *SteamApps_v009)() = nullptr;
    int (S_CALLTYPE *ISteamApps_GetLaunchCommandLine)(ISteamApps*, char*, int) = nullptr;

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
        {
            out_error = "Steamworks runtime library is missing required flat API exports";
            return false;
        }

        // Optional lobby, friends, overlay, and launch command-line exports.
        bind(lib, "SteamAPI_ManualDispatch_GetAPICallResult", ManualDispatch_GetAPICallResult);
        bind(lib, "SteamAPI_ISteamFriends_GetFriendCount", ISteamFriends_GetFriendCount);
        bind(lib, "SteamAPI_ISteamFriends_GetFriendByIndex", ISteamFriends_GetFriendByIndex);
        bind(lib, "SteamAPI_ISteamFriends_GetFriendPersonaState", ISteamFriends_GetFriendPersonaState);
        bind(lib, "SteamAPI_ISteamFriends_GetFriendPersonaName", ISteamFriends_GetFriendPersonaName);
        bind(lib, "SteamAPI_ISteamFriends_GetFriendGamePlayed", ISteamFriends_GetFriendGamePlayed);
        bind(lib, "SteamAPI_ISteamFriends_ActivateGameOverlay", ISteamFriends_ActivateGameOverlay);
        bind(lib, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog", ISteamFriends_ActivateGameOverlayInviteDialog);
        bind(lib, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialogConnectString", ISteamFriends_ActivateGameOverlayInviteDialogConnectString);
        bind(lib, "SteamAPI_ISteamFriends_InviteUserToGame", ISteamFriends_InviteUserToGame);
        bind(lib, "SteamClient", SteamClient);
        bind(lib, "SteamAPI_ISteamClient_GetISteamUtils", ISteamClient_GetISteamUtils);
        bind(lib, "SteamAPI_SteamUtils_v011", SteamUtils_v011);
        bind(lib, "SteamAPI_ISteamUtils_IsOverlayEnabled", ISteamUtils_IsOverlayEnabled);
        bind(lib, "SteamAPI_ISteamUtils_SetOverlayNotificationPosition", ISteamUtils_SetOverlayNotificationPosition);
        bind(lib, "SteamAPI_SteamMatchmaking_v009", SteamMatchmaking_v009);
        bind(lib, "SteamAPI_ISteamMatchmaking_CreateLobby", ISteamMatchmaking_CreateLobby);
        bind(lib, "SteamAPI_ISteamMatchmaking_JoinLobby", ISteamMatchmaking_JoinLobby);
        bind(lib, "SteamAPI_ISteamMatchmaking_LeaveLobby", ISteamMatchmaking_LeaveLobby);
        bind(lib, "SteamAPI_ISteamMatchmaking_InviteUserToLobby", ISteamMatchmaking_InviteUserToLobby);
        bind(lib, "SteamAPI_ISteamMatchmaking_GetLobbyData", ISteamMatchmaking_GetLobbyData);
        bind(lib, "SteamAPI_ISteamMatchmaking_SetLobbyData", ISteamMatchmaking_SetLobbyData);
        bind(lib, "SteamAPI_ISteamMatchmaking_GetLobbyOwner", ISteamMatchmaking_GetLobbyOwner);
        bind(lib, "SteamAPI_SteamApps_v009", SteamApps_v009);
        bind(lib, "SteamAPI_ISteamApps_GetLaunchCommandLine", ISteamApps_GetLaunchCommandLine);
        return true;
    }
};

class SteamTransport final : public ITransport
{
public:
    ~SteamTransport() override
    {
        if (initialized_)
        {
            leave_lobby();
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
        app_id_ = app_id;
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

        prepare_steam_overlay_env(app_id);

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

#ifdef _WIN32
        if (!wine_overlay::is_running_under_wine())
        {
            std::string overlay_detail;
            try_load_steam_overlay_runtime(overlay_detail);
        }
#endif

        api_.ManualDispatch_Init();
        pipe_ = api_.GetHSteamPipe();
        user_ = api_.SteamUser_v023();
        friends_ = api_.SteamFriends_v018();
        sockets_ = api_.SteamNetworkingSockets_v013();
        utils_ = api_.SteamNetworkingUtils_v004();
        steam_utils_ = api_.SteamUtils_v011 ? api_.SteamUtils_v011() : nullptr;
        if (!steam_utils_ && api_.SteamClient && api_.ISteamClient_GetISteamUtils)
        {
            if (ISteamClient* client = api_.SteamClient())
                steam_utils_ = api_.ISteamClient_GetISteamUtils(client, pipe_, "SteamUtils010");
        }
        matchmaking_ = api_.SteamMatchmaking_v009 ? api_.SteamMatchmaking_v009() : nullptr;
        apps_ = api_.SteamApps_v009 ? api_.SteamApps_v009() : nullptr;
        if (!sockets_ || !utils_)
        {
            out_error = "Steamworks networking interfaces are unavailable";
            return false;
        }
        api_.InitRelayNetworkAccess(utils_);

        if (steam_utils_ && api_.ISteamUtils_SetOverlayNotificationPosition)
            api_.ISteamUtils_SetOverlayNotificationPosition(steam_utils_, k_EPositionBottomRight);

        if (user_)
            steam_id_ = static_cast<std::uint64_t>(api_.ISteamUser_GetSteamID(user_));
        if (friends_)
        {
            if (const char* name = api_.ISteamFriends_GetPersonaName(friends_))
                persona_name_ = name;
        }

        if (apps_ && api_.ISteamApps_GetLaunchCommandLine)
        {
            char launch_cmd[512]{};
            if (api_.ISteamApps_GetLaunchCommandLine(apps_, launch_cmd, static_cast<int>(sizeof(launch_cmd))) > 0)
            {
                const std::string_view cmd_view(launch_cmd);
                if (auto lobby = parse_steam_lobby_arg(cmd_view))
                    join_lobby(*lobby);
                else if (auto target = parse_steam_connect_arg(cmd_view))
                    pending_steam_join_ = *target;
            }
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

    SendResult send_message(ConnHandle conn, std::span<const std::uint8_t> bytes, bool reliable) override
    {
        if (!sockets_ || conn == invalid_conn_handle)
            return SendResult::failed;
        const int flags = reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle;
        const auto result = api_.SendMessageToConnection(
                   sockets_, static_cast<HSteamNetConnection>(conn), bytes.data(),
                   static_cast<uint32>(bytes.size()), flags, nullptr);
        if (result == k_EResultLimitExceeded)
            return SendResult::limit_exceeded;
        return result == k_EResultOK ? SendResult::sent : SendResult::failed;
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

    bool create_lobby(int max_members) override
    {
        if (!matchmaking_ || !api_.ISteamMatchmaking_CreateLobby)
            return false;
        leave_lobby();
        const int clamped = std::clamp(max_members, 2, 8);
        const SteamAPICall_t call = api_.ISteamMatchmaking_CreateLobby(
            matchmaking_, k_ELobbyTypeFriendsOnly, clamped);
        if (call == k_uAPICallInvalid)
            return false;
        pending_create_lobby_call_ = call;
        return true;
    }

    bool join_lobby(std::uint64_t lobby_id) override
    {
        if (!matchmaking_ || !api_.ISteamMatchmaking_JoinLobby || lobby_id == 0)
            return false;
        if (active_lobby_id_ != 0 && active_lobby_id_ != lobby_id)
            leave_lobby();
        const SteamAPICall_t call = api_.ISteamMatchmaking_JoinLobby(
            matchmaking_, static_cast<uint64_steamid>(lobby_id));
        if (call == k_uAPICallInvalid)
            return false;
        pending_join_lobby_call_ = call;
        return true;
    }

    void leave_lobby() override
    {
        if (matchmaking_ && api_.ISteamMatchmaking_LeaveLobby && active_lobby_id_ != 0)
            api_.ISteamMatchmaking_LeaveLobby(matchmaking_, static_cast<uint64_steamid>(active_lobby_id_));
        active_lobby_id_ = 0;
        pending_create_lobby_call_ = k_uAPICallInvalid;
        pending_join_lobby_call_ = k_uAPICallInvalid;
        pending_lobby_inviter_ = 0;
        pending_open_invite_overlay_ = false;
    }

    std::uint64_t active_lobby_id() const override
    {
        return active_lobby_id_;
    }

    bool invite_user(std::uint64_t friend_steam64, std::string_view connect_str) override
    {
        if (friend_steam64 == 0)
            return false;
        if (active_lobby_id_ != 0 && matchmaking_ && api_.ISteamMatchmaking_InviteUserToLobby)
        {
            if (api_.ISteamMatchmaking_InviteUserToLobby(
                    matchmaking_, static_cast<uint64_steamid>(active_lobby_id_),
                    static_cast<uint64_steamid>(friend_steam64)))
                return true;
        }
        if (friends_ && api_.ISteamFriends_InviteUserToGame && !connect_str.empty())
        {
            const std::string connect(connect_str);
            return api_.ISteamFriends_InviteUserToGame(
                friends_, static_cast<uint64_steamid>(friend_steam64), connect.c_str());
        }
        return false;
    }

    bool open_invite_overlay(std::string_view connect_str) override
    {
        if (!friends_ || !is_overlay_enabled())
            return false;
        if (active_lobby_id_ != 0 && api_.ISteamFriends_ActivateGameOverlayInviteDialog)
        {
            api_.ISteamFriends_ActivateGameOverlayInviteDialog(
                friends_, static_cast<uint64_steamid>(active_lobby_id_));
            return true;
        }
        if (!connect_str.empty() && api_.ISteamFriends_ActivateGameOverlayInviteDialogConnectString)
        {
            const std::string connect(connect_str);
            api_.ISteamFriends_ActivateGameOverlayInviteDialogConnectString(friends_, connect.c_str());
            return true;
        }
        if (pending_create_lobby_call_ != k_uAPICallInvalid)
        {
            pending_open_invite_overlay_ = true;
            return true;
        }
        if (api_.ISteamFriends_ActivateGameOverlay)
        {
            api_.ISteamFriends_ActivateGameOverlay(friends_, "Friends");
            return true;
        }
        return false;
    }

    bool open_overlay(std::string_view dialog) override
    {
        if (!friends_ || !api_.ISteamFriends_ActivateGameOverlay || !is_overlay_enabled())
            return false;
        const std::string dlg = dialog.empty() ? std::string("Friends") : std::string(dialog);
        api_.ISteamFriends_ActivateGameOverlay(friends_, dlg.c_str());
        return true;
    }

    bool is_overlay_enabled() const override
    {
        return steam_utils_ && api_.ISteamUtils_IsOverlayEnabled &&
            api_.ISteamUtils_IsOverlayEnabled(steam_utils_);
    }

    bool is_overlay_active() const override
    {
        return overlay_active_;
    }

    std::vector<SteamFriendInfo> list_friends() const override
    {
        std::vector<SteamFriendInfo> out;
        if (!friends_ || !api_.ISteamFriends_GetFriendCount || !api_.ISteamFriends_GetFriendByIndex)
            return out;
        const int count = api_.ISteamFriends_GetFriendCount(friends_, k_EFriendFlagImmediate);
        if (count <= 0)
            return out;
        out.reserve(static_cast<std::size_t>(std::min(count, 256)));
        for (int i = 0; i < count; ++i)
        {
            const uint64_steamid fid = api_.ISteamFriends_GetFriendByIndex(friends_, i, k_EFriendFlagImmediate);
            if (fid == 0)
                continue;
            SteamFriendInfo info;
            info.steam_id = static_cast<std::uint64_t>(fid);
            if (api_.ISteamFriends_GetFriendPersonaName)
            {
                if (const char* name = api_.ISteamFriends_GetFriendPersonaName(friends_, fid))
                    info.name = name;
            }
            if (api_.ISteamFriends_GetFriendPersonaState)
                info.persona_state = static_cast<int>(api_.ISteamFriends_GetFriendPersonaState(friends_, fid));
            if (api_.ISteamFriends_GetFriendGamePlayed)
            {
                FriendGameInfo_t gi{};
                if (api_.ISteamFriends_GetFriendGamePlayed(friends_, fid, &gi))
                    info.in_same_game = (gi.m_gameID.AppID() == app_id_);
            }
            out.push_back(std::move(info));
        }
        std::sort(out.begin(), out.end(), [](const SteamFriendInfo& a, const SteamFriendInfo& b)
        {
            if (a.in_same_game != b.in_same_game)
                return a.in_same_game;
            const bool a_online = (a.persona_state != k_EPersonaStateOffline);
            const bool b_online = (b.persona_state != k_EPersonaStateOffline);
            if (a_online != b_online)
                return a_online;
            const int ra = friend_state_rank(a.persona_state);
            const int rb = friend_state_rank(b.persona_state);
            if (ra != rb)
                return ra < rb;
            return ci_less(a.name, b.name);
        });
        if (out.size() > 128)
            out.resize(128);
        return out;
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
            else if (cb.m_iCallback == GameOverlayActivated_t::k_iCallback &&
                     cb.m_pubParam && cb.m_cubParam >= static_cast<int>(sizeof(GameOverlayActivated_t)))
            {
                const auto* ev = reinterpret_cast<const GameOverlayActivated_t*>(cb.m_pubParam);
                overlay_active_ = (ev->m_bActive != 0);
            }
            else if (cb.m_iCallback == GameRichPresenceJoinRequested_t::k_iCallback &&
                     cb.m_pubParam && cb.m_cubParam >= static_cast<int>(sizeof(GameRichPresenceJoinRequested_t)))
            {
                const auto* ev = reinterpret_cast<const GameRichPresenceJoinRequested_t*>(cb.m_pubParam);
                if (auto lobby = parse_steam_lobby_arg(ev->m_rgchConnect))
                {
                    pending_lobby_inviter_ = static_cast<std::uint64_t>(ev->m_steamIDFriend.ConvertToUint64());
                    join_lobby(*lobby);
                }
                else
                {
                    auto target = parse_steam_connect_arg(ev->m_rgchConnect);
                    if (!target)
                        target = static_cast<std::uint64_t>(ev->m_steamIDFriend.ConvertToUint64());
                    if (target && *target != 0)
                        pending_steam_join_ = *target;
                }
            }
            else if (cb.m_iCallback == GameLobbyJoinRequested_t::k_iCallback &&
                     cb.m_pubParam && cb.m_cubParam >= static_cast<int>(sizeof(GameLobbyJoinRequested_t)))
            {
                const auto* ev = reinterpret_cast<const GameLobbyJoinRequested_t*>(cb.m_pubParam);
                pending_lobby_inviter_ = static_cast<std::uint64_t>(ev->m_steamIDFriend.ConvertToUint64());
                const std::uint64_t lobby_id = static_cast<std::uint64_t>(ev->m_steamIDLobby.ConvertToUint64());
                if (!join_lobby(lobby_id) && pending_lobby_inviter_ != 0 && pending_lobby_inviter_ != steam_id_)
                {
                    pending_steam_join_ = pending_lobby_inviter_;
                    pending_lobby_inviter_ = 0;
                }
            }
            else if (cb.m_iCallback == SteamAPICallCompleted_t::k_iCallback &&
                     api_.ManualDispatch_GetAPICallResult &&
                     cb.m_pubParam && cb.m_cubParam >= static_cast<int>(sizeof(SteamAPICallCompleted_t)))
            {
                const auto* completed = reinterpret_cast<const SteamAPICallCompleted_t*>(cb.m_pubParam);
                if (completed->m_hAsyncCall == pending_create_lobby_call_ &&
                    completed->m_iCallback == LobbyCreated_t::k_iCallback)
                {
                    pending_create_lobby_call_ = k_uAPICallInvalid;
                    LobbyCreated_t res{};
                    bool failed = false;
                    if (api_.ManualDispatch_GetAPICallResult(
                            pipe_, completed->m_hAsyncCall, &res,
                            static_cast<int>(sizeof(res)), LobbyCreated_t::k_iCallback, &failed) &&
                        !failed && res.m_eResult == k_EResultOK && res.m_ulSteamIDLobby != 0)
                    {
                        active_lobby_id_ = static_cast<std::uint64_t>(res.m_ulSteamIDLobby);
                        if (matchmaking_ && api_.ISteamMatchmaking_SetLobbyData)
                        {
                            const std::string host_str = std::to_string(steam_id_);
                            api_.ISteamMatchmaking_SetLobbyData(
                                matchmaking_, res.m_ulSteamIDLobby, "host_steam64", host_str.c_str());
                            api_.ISteamMatchmaking_SetLobbyData(
                                matchmaking_, res.m_ulSteamIDLobby, "xrrazom", "1");
                        }
                        if (std::exchange(pending_open_invite_overlay_, false) &&
                            is_overlay_enabled() && api_.ISteamFriends_ActivateGameOverlayInviteDialog)
                        {
                            api_.ISteamFriends_ActivateGameOverlayInviteDialog(friends_, res.m_ulSteamIDLobby);
                        }
                    }
                    else
                    {
                        pending_open_invite_overlay_ = false;
                    }
                }
                else if (completed->m_hAsyncCall == pending_join_lobby_call_ &&
                         completed->m_iCallback == LobbyEnter_t::k_iCallback)
                {
                    pending_join_lobby_call_ = k_uAPICallInvalid;
                    LobbyEnter_t res{};
                    bool failed = false;
                    std::uint64_t resolved_host = 0;
                    if (api_.ManualDispatch_GetAPICallResult(
                            pipe_, completed->m_hAsyncCall, &res,
                            static_cast<int>(sizeof(res)), LobbyEnter_t::k_iCallback, &failed) &&
                        !failed && res.m_EChatRoomEnterResponse == k_EChatRoomEnterResponseSuccess &&
                        res.m_ulSteamIDLobby != 0)
                    {
                        active_lobby_id_ = static_cast<std::uint64_t>(res.m_ulSteamIDLobby);
                        if (matchmaking_ && api_.ISteamMatchmaking_GetLobbyData)
                        {
                            if (const char* host_str = api_.ISteamMatchmaking_GetLobbyData(
                                    matchmaking_, res.m_ulSteamIDLobby, "host_steam64"))
                            {
                                if (const auto parsed = parse_steam_id64(host_str))
                                    resolved_host = *parsed;
                            }
                        }
                        if (resolved_host == 0 && matchmaking_ && api_.ISteamMatchmaking_GetLobbyOwner)
                        {
                            resolved_host = static_cast<std::uint64_t>(
                                api_.ISteamMatchmaking_GetLobbyOwner(matchmaking_, res.m_ulSteamIDLobby));
                        }
                        if (resolved_host == 0)
                            resolved_host = pending_lobby_inviter_;
                    }
                    else
                    {
                        resolved_host = pending_lobby_inviter_;
                    }
                    pending_lobby_inviter_ = 0;
                    if (resolved_host != 0 && resolved_host != steam_id_)
                        pending_steam_join_ = resolved_host;
                }
            }
            api_.ManualDispatch_FreeLastCallback(pipe_);
        }
    }

private:
    std::uint32_t app_id_ = steam_cop_app_id;
    LibHandle lib_ = nullptr;
    SteamApiTable api_{};
    bool initialized_ = false;
    HSteamPipe pipe_ = 0;
    ISteamUser* user_ = nullptr;
    ISteamFriends* friends_ = nullptr;
    ISteamNetworkingSockets* sockets_ = nullptr;
    ISteamNetworkingUtils* utils_ = nullptr;
    ISteamUtils* steam_utils_ = nullptr;
    ISteamMatchmaking* matchmaking_ = nullptr;
    ISteamApps* apps_ = nullptr;
    std::uint64_t steam_id_ = 0;
    std::string persona_name_;
    std::uint64_t active_lobby_id_ = 0;
    SteamAPICall_t pending_create_lobby_call_ = k_uAPICallInvalid;
    SteamAPICall_t pending_join_lobby_call_ = k_uAPICallInvalid;
    std::uint64_t pending_lobby_inviter_ = 0;
    bool pending_open_invite_overlay_ = false;
    bool overlay_active_ = false;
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
