#include "../StdAfx.h"
#include "xrr_engine_session.h"
#include "net/xrr_content.h"
#include "net/xrr_lan_session.h"
#include "sync/xrr_world_rows_codec.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

#include <random>

extern "C"
{
#include "lua.h"
#include "lauxlib.h"
}

namespace xrr
{
namespace
{
constexpr const char* lan_id_file = "xrrazom_lan_id.bin";
constexpr std::uint64_t lan_id_mask = (std::uint64_t{1} << 48) - 1;
constexpr int default_port = 27015;
LanSession session;
std::optional<WorldRowsSnapshot> received_world;
LanSession::State logged_state = LanSession::State::idle;
LanSession::CharacterState logged_character = LanSession::CharacterState::unavailable;
LanSession::WorldRowsState logged_world = LanSession::WorldRowsState::waiting;
std::string logged_error;

const char* state_name(LanSession::State state)
{
    switch (state)
    {
    case LanSession::State::idle: return "idle";
    case LanSession::State::listening: return "listening";
    case LanSession::State::connecting: return "connecting";
    case LanSession::State::checking: return "checking";
    case LanSession::State::connected: return "connected";
    }
    return "idle";
}

const char* character_state_name(LanSession::CharacterState state)
{
    switch (state)
    {
    case LanSession::CharacterState::unavailable: return "unavailable";
    case LanSession::CharacterState::choosing: return "choosing";
    case LanSession::CharacterState::submitting: return "submitting";
    case LanSession::CharacterState::selected: return "selected";
    }
    return "unavailable";
}

std::optional<std::uint64_t> player_id()
{
    if (IReader* reader = FS.r_open("$app_data_root$", lan_id_file))
    {
        std::uint64_t id = 0;
        if (reader->length() == sizeof(id))
        {
            const auto* data = static_cast<const std::uint8_t*>(reader->pointer());
            WireReader wire({data, sizeof(id)});
            id = wire.u64();
        }
        FS.r_close(reader);
        if (id && id <= lan_id_mask)
            return id;
    }

    std::random_device random;
    std::uint64_t id = ((static_cast<std::uint64_t>(random()) << 32) | random()) & lan_id_mask;
    if (!id)
        id = 1;

    IWriter* writer = FS.w_open("$app_data_root$", lan_id_file);
    if (!writer)
        return std::nullopt;
    WireWriter wire;
    wire.u64(id);
    const auto bytes = std::move(wire).take();
    writer->w(bytes.data(), static_cast<u32>(bytes.size()));
    FS.w_close(writer);
    return id;
}

void log_status()
{
    const auto state = session.state();
    const auto error = session.error();
    if (state == logged_state && error == logged_error)
        return;
    logged_state = state;
    logged_error = error;
    Msg("[xrRazom] LAN %s%s%s", state_name(state), error.empty() ? "" : ": ", logged_error.c_str());
    if (const auto& diff = session.mods_diff(); diff)
    {
        if (diff->kind == DiffKind::world_rejected)
            Msg("[xrRazom] Host world CRC: %08x", diff->world_crc);
        else
            Msg("[xrRazom] Received the host config manifest (%zu files)", diff->config_files.size());
    }
}

void log_character_status()
{
    const auto state = session.character_state();
    if (state == logged_character)
        return;
    logged_character = state;
    if (state == LanSession::CharacterState::selected)
    {
        const auto faction = session.faction();
        Msg("[xrRazom] LAN character selected: %.*s", static_cast<int>(faction.size()), faction.data());
    }
}

const char* world_rows_status_name()
{
    switch (session.world_rows_state())
    {
    case LanSession::WorldRowsState::waiting: return "waiting";
    case LanSession::WorldRowsState::sending: return "sending";
    case LanSession::WorldRowsState::sent: return "sent";
    case LanSession::WorldRowsState::receiving: return "receiving";
    case LanSession::WorldRowsState::received: return received_world ? "verified" : "receiving";
    }
    return "waiting";
}

void sync_world_rows()
{
    if (session.state() != LanSession::State::connected)
    {
        received_world.reset();
        logged_world = LanSession::WorldRowsState::waiting;
        return;
    }

    if (auto packed = session.take_world_rows())
    {
        auto snapshot = unpack_world_rows(*packed);
        if (!snapshot)
        {
            session.fail_world_rows(snapshot.error());
            return;
        }
        Msg("[xrRazom] WORLD_ROWS verified: %u rows, %zu bytes, CRC %08x",
            snapshot->row_count, snapshot->raw.size(), snapshot->crc);
        received_world = std::move(*snapshot);
    }
    const auto world_state = session.world_rows_state();
    if (world_state == LanSession::WorldRowsState::sent && logged_world != world_state)
        Msg("[xrRazom] WORLD_ROWS sent");
    logged_world = world_state;

    if (!session.is_host() || world_state != LanSession::WorldRowsState::waiting ||
        session.character_state() != LanSession::CharacterState::selected || !world_rows_capture_ready())
        return;

    auto snapshot = capture_world_rows();
    if (!snapshot)
    {
        session.fail_world_rows(snapshot.error());
        return;
    }
    Msg("[xrRazom] WORLD_ROWS captured: %u bytes, %zu compressed, CRC %08x",
        snapshot->raw_size, snapshot->packed.size(), snapshot->raw_crc);
    if (!session.send_world_rows(std::move(*snapshot)))
        session.fail_world_rows("Cannot start sending the xrRazom world snapshot");
}

std::string start_lan(bool host, std::string_view address)
{
    if (session.state() != LanSession::State::idle)
        return "Close the current xrRazom LAN session first";
    if (!pSettings || !pGameIni || !FS.path_exist("$app_data_root$"))
        return "xrRazom needs a mounted Anomaly profile and game data";
    const auto id = player_id();
    if (!id)
        return "Cannot save the xrRazom LAN ID in appdata";
    const auto hello = make_content_hello(*pSettings, *pGameIni, *id, host ? "Host" : "Guest");
    if (!hello)
        return hello.error();

    if (host ? !session.host(address, *hello) : !session.join(address, *hello))
        return std::string(session.error());
    log_status();
    return {};
}

void report_start(const std::string& error)
{
    if (error.empty())
        return;
    if (error != session.error())
        Msg("![xrRazom] %s", error.c_str());
    else
        log_status();
}

class LanCommand final : public IConsole_Command
{
public:
    using Action = void (*)(LPCSTR);

    LanCommand(LPCSTR name, LPCSTR help, Action action)
        : IConsole_Command(name), help_(help), action_(action)
    {
        bEmptyArgsHandled = true;
    }

    void Execute(LPCSTR args) override { action_(args); }
    void Info(TInfo& text) override { xr_strcpy(text, help_); }

private:
    LPCSTR help_;
    Action action_;
};

int lua_start(lua_State* lua, bool hosting, std::string_view address)
{
    const auto error = start_lan(hosting, address);
    lua_pushboolean(lua, error.empty());
    if (error.empty())
        return 1;
    lua_pushlstring(lua, error.data(), error.size());
    return 2;
}

int lua_host(lua_State* lua)
{
    const auto port = luaL_optinteger(lua, 1, default_port);
    luaL_argcheck(lua, port >= 1 && port <= 65535, 1, "expected a valid UDP port");
    return lua_start(lua, true, "0.0.0.0:" + std::to_string(port));
}

int lua_join(lua_State* lua)
{
    size_t size = 0;
    const char* address = luaL_checklstring(lua, 1, &size);
    return lua_start(lua, false, std::string_view(address, size));
}

int lua_leave(lua_State*)
{
    close_lan();
    return 0;
}

int lua_status(lua_State* lua)
{
    lua_pushstring(lua, state_name(session.state()));
    lua_pushboolean(lua, session.is_host());
    const auto error = session.error();
    lua_pushlstring(lua, error.data(), error.size());
    return 3;
}

int lua_character_status(lua_State* lua)
{
    lua_pushstring(lua, character_state_name(session.character_state()));
    const auto faction = session.faction();
    lua_pushlstring(lua, faction.data(), faction.size());
    lua_pushboolean(lua, session.is_host());
    return 3;
}

int lua_select_character(lua_State* lua)
{
    size_t size = 0;
    const char* faction = luaL_checklstring(lua, 1, &size);
    lua_pushboolean(lua, session.select_character({faction, size}));
    return 1;
}

int lua_factions(lua_State* lua)
{
    lua_createtable(lua, static_cast<int>(std::size(lobby_factions)), 0);
    int index = 1;
    for (const auto faction : lobby_factions)
    {
        lua_pushlstring(lua, faction.data(), faction.size());
        lua_rawseti(lua, -2, index++);
    }
    return 1;
}

int lua_world_rows_status(lua_State* lua)
{
    lua_pushstring(lua, world_rows_status_name());
    lua_pushinteger(lua, received_world ? received_world->row_count : 0);
    return 2;
}
}

void register_lan_commands()
{
    static LanCommand host("xrr_host", "[UDP port, default 27015]", [](LPCSTR args)
    {
        const auto port = *args ? std::string(args) : std::to_string(default_port);
        report_start(start_lan(true, "0.0.0.0:" + port));
    });
    static LanCommand join("xrr_join", "IPv4:port", [](LPCSTR args)
    {
        report_start(start_lan(false, args));
    });
    static LanCommand leave("xrr_leave", "(no arguments)", [](LPCSTR) { close_lan(); });
    static LanCommand status("xrr_status", "(no arguments)", [](LPCSTR)
    {
        const auto error = session.error();
        Msg("[xrRazom] %s %s%s%.*s", session.is_host() ? "Host" : "LAN", state_name(session.state()),
            error.empty() ? "" : ": ", static_cast<int>(error.size()), error.data());
        if (session.character_state() == LanSession::CharacterState::selected)
            Msg("[xrRazom] WORLD_ROWS %s", world_rows_status_name());
    });
    Console->AddCommand(&host);
    Console->AddCommand(&join);
    Console->AddCommand(&leave);
    Console->AddCommand(&status);
}

void register_lan_lua(lua_State* lua)
{
    const luaL_Reg methods[]{{"host", lua_host}, {"join", lua_join}, {"leave", lua_leave},
        {"status", lua_status}, {"character_status", lua_character_status},
        {"select_character", lua_select_character}, {"factions", lua_factions},
        {"world_rows_status", lua_world_rows_status}, {nullptr, nullptr}};
    luaL_register(lua, "xrrazom_lan", methods);
    lua_pop(lua, 1);
}

void poll_lan()
{
    session.poll();
    sync_world_rows();
    log_status();
    log_character_status();
}

void close_lan()
{
    session.stop();
    sync_world_rows();
    log_status();
    log_character_status();
}
}
