#include "../StdAfx.h"
#include "xrr_engine_session.h"
#include "bridge/xrr_bridge_world.h"
#include "net/xrr_content.h"
#include "net/xrr_lan_session.h"
#include "player/xrr_player_engine.h"
#include "sync/xrr_world_engine.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

#include <chrono>
#include <random>
#include <thread>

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
HostIdLeaseBook host_leases;
PeerIdLeasePool peer_leases;
std::optional<WorldRowsSnapshot> received_world;
std::optional<LoadLevelTarget> pending_load_level;
std::optional<WorldCreateBundle> pending_world_create;
std::optional<std::chrono::steady_clock::time_point> await_cut_deadline;
std::optional<std::chrono::steady_clock::time_point> await_create_deadline;
std::string last_target_level;
bool peer_boot_active = false;
bool peer_world_built = false;
std::uint32_t built_row_count = 0;
std::uint16_t remote_avatar_id = no_entity_id;
bool client_ready_sent = false;
bool host_saw_client_ready = false;
bool join_bulk_received = false;
bool peer_live_sent = false;
bool host_saw_peer_live = false;
std::uint16_t local_state_seq = 0;
std::uint32_t send_accum_ms = 0;
std::optional<PlayerState> deferred_avatar_state;
std::optional<PlayerEquipped> last_sent_equipped;
std::optional<PlayerEquipped> deferred_avatar_equipped;
bool pending_avatar_death = false;
bool local_death_sent = false;
std::uint32_t equipped_accum_ms = 0;
constexpr std::uint32_t player_state_period_ms = 60;
constexpr std::uint32_t equipped_poll_period_ms = 250;
constexpr auto cut_wait_timeout = std::chrono::seconds(30);
constexpr auto create_wait_timeout = std::chrono::seconds(15);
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

void reset_avatar_state()
{
    if (remote_avatar_id != no_entity_id)
    {
        despawn_peer_avatar(remote_avatar_id);
        remote_avatar_id = no_entity_id;
    }
    client_ready_sent = false;
    host_saw_client_ready = false;
    join_bulk_received = false;
    peer_live_sent = false;
    host_saw_peer_live = false;
    local_state_seq = 0;
    send_accum_ms = 0;
    deferred_avatar_state.reset();
    last_sent_equipped.reset();
    deferred_avatar_equipped.reset();
    pending_avatar_death = false;
    local_death_sent = false;
    equipped_accum_ms = 0;
}

void reset_join_state()
{
    reset_avatar_state();
    received_world.reset();
    pending_load_level.reset();
    pending_world_create.reset();
    await_cut_deadline.reset();
    await_create_deadline.reset();
    last_target_level.clear();
    peer_boot_active = false;
    peer_world_built = false;
    built_row_count = 0;
    logged_world = LanSession::WorldRowsState::waiting;
    release_host_leases(host_leases);
    clear_peer_lease_pool(peer_leases);
}

void sync_world_join()
{
    if (session.state() != LanSession::State::connected)
    {
        if (received_world || pending_load_level || pending_world_create || peer_boot_active || peer_world_built ||
            remote_avatar_id != no_entity_id || host_saw_client_ready || client_ready_sent || peer_live_sent ||
            host_saw_peer_live || logged_world != LanSession::WorldRowsState::waiting)
            reset_join_state();
        return;
    }

    if (auto load_level = session.take_load_level())
    {
        Msg("[xrRazom] LOAD_LEVEL received: %s (gvid=%u, lvid=%u)",
            load_level->level_name.c_str(), load_level->gvid, load_level->lvid);
        last_target_level = load_level->level_name;
        pending_load_level = std::move(*load_level);
        peer_boot_active = true;
        peer_world_built = false;
        built_row_count = 0;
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
    if (auto create = session.take_world_create())
    {
        Msg("[xrRazom] WORLD_CREATE received: %zu leased IDs, faction=%s",
            create->lease_ids.size(), create->faction.c_str());
        pending_world_create = std::move(*create);
    }
    if (auto grant = session.take_lease_grant())
        apply_peer_lease_grant_or_stash(peer_leases, *grant);
    if (auto refill = session.take_lease_refill())
    {
        const auto ids = grant_host_lease_refill(host_leases, session.peer_id(), refill->wanted);
        if (!ids.empty())
            session.send_lease_grant(ids);
    }

    const auto world_state = session.world_rows_state();
    if (world_state == LanSession::WorldRowsState::sent && logged_world != world_state)
        Msg("[xrRazom] WORLD_ROWS sent");
    logged_world = world_state;

    if (!session.is_host() || world_state != LanSession::WorldRowsState::waiting ||
        session.character_state() != LanSession::CharacterState::selected || !world_rows_capture_ready())
        return;

    auto captured = capture_world_join(host_leases, session.peer_id(), session.faction());
    if (!captured)
    {
        session.fail_world_rows(captured.error());
        return;
    }
    Msg("[xrRazom] WORLD_ROWS captured: %u bytes, %zu compressed, CRC %08x",
        captured->rows.raw_size, captured->rows.packed.size(), captured->rows.raw_crc);
    if (!session.send_world_join(captured->target, std::move(captured->rows), captured->create))
    {
        release_host_leases(host_leases);
        session.fail_world_rows("Cannot start sending the xrRazom world join bundle");
    }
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
    lua_pushinteger(lua, received_world ? received_world->row_count : built_row_count);
    return 2;
}

int lua_world_join_status(lua_State* lua)
{
    const char* status = peer_world_built ? "ready" : (peer_boot_active ? "loading" : "idle");
    lua_pushstring(lua, status);
    lua_pushlstring(lua, last_target_level.data(), last_target_level.size());
    lua_pushinteger(lua, built_row_count);
    return 3;
}

int lua_id_lease_status(lua_State* lua)
{
    const auto size = session.is_host() ? host_leases.lease_size(session.peer_id()) : peer_leases.size();
    lua_pushinteger(lua, static_cast<lua_Integer>(size));
    lua_pushinteger(lua, static_cast<lua_Integer>(peer_leases.world_generation()));
    return 2;
}

int lua_is_peering(lua_State* lua)
{
    const bool peering = !session.is_host() &&
        (session.state() == LanSession::State::connected || peer_boot_active || peer_world_built);
    lua_pushboolean(lua, peering ? 1 : 0);
    return 1;
}

int lua_avatar_status(lua_State* lua)
{
    const auto info = query_peer_avatar_telemetry(remote_avatar_id);
    lua_createtable(lua, 0, 12);
    lua_pushboolean(lua, info.spawned ? 1 : 0);
    lua_setfield(lua, -2, "spawned");
    lua_pushboolean(lua, info.online ? 1 : 0);
    lua_setfield(lua, -2, "online");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.id));
    lua_setfield(lua, -2, "id");
    lua_pushboolean(lua, info.alive ? 1 : 0);
    lua_setfield(lua, -2, "alive");
    lua_pushboolean(lua, info.third_person ? 1 : 0);
    lua_setfield(lua, -2, "third_person");
    lua_pushnumber(lua, info.pos.x);
    lua_setfield(lua, -2, "x");
    lua_pushnumber(lua, info.pos.y);
    lua_setfield(lua, -2, "y");
    lua_pushnumber(lua, info.pos.z);
    lua_setfield(lua, -2, "z");
    lua_pushnumber(lua, info.body_yaw);
    lua_setfield(lua, -2, "yaw");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.mstate));
    lua_setfield(lua, -2, "mstate");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.applied));
    lua_setfield(lua, -2, "applied");
    lua_pushboolean(lua, (session.is_host() ? host_saw_peer_live : peer_live_sent) ? 1 : 0);
    lua_setfield(lua, -2, "peer_live");
    lua_pushlstring(lua, info.visual.data(), info.visual.size());
    lua_setfield(lua, -2, "visual");
    lua_pushlstring(lua, info.weapon.data(), info.weapon.size());
    lua_setfield(lua, -2, "weapon");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.slot));
    lua_setfield(lua, -2, "slot");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.equipped_applied));
    lua_setfield(lua, -2, "equipped_applied");
    return 1;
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
        {"world_rows_status", lua_world_rows_status}, {"world_join_status", lua_world_join_status},
        {"id_lease_status", lua_id_lease_status}, {"is_peering", lua_is_peering},
        {"avatar_status", lua_avatar_status}, {nullptr, nullptr}};
    luaL_register(lua, "xrrazom_lan", methods);
    lua_pop(lua, 1);
}

void poll_lan()
{
    session.poll();
    sync_world_join();
    log_status();
    log_character_status();
}

void close_lan()
{
    session.stop();
    reset_join_state();
    log_status();
    log_character_status();
}

BootHold await_world_cut()
{
    if (session.state() != LanSession::State::connected || session.is_host())
        return BootHold::proceed;
    if (!peer_boot_active)
    {
        close_lan();
        return BootHold::proceed;
    }
    if ((received_world && pending_world_create) || peer_world_built)
    {
        await_cut_deadline.reset();
        return BootHold::proceed;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!await_cut_deadline)
        await_cut_deadline = now + cut_wait_timeout;
    if (now >= *await_cut_deadline)
    {
        Msg("![xrRazom] Timed out waiting for WORLD_ROWS snapshot");
        close_lan();
        return BootHold::abort;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return BootHold::wait;
}

BootHold await_world_create()
{
    if (session.state() != LanSession::State::connected || session.is_host() || !peer_boot_active)
        return BootHold::proceed;
    if (pending_world_create)
    {
        await_create_deadline.reset();
        return BootHold::proceed;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!await_create_deadline)
        await_create_deadline = now + create_wait_timeout;
    if (now >= *await_create_deadline)
    {
        Msg("![xrRazom] Timed out waiting for WORLD_CREATE");
        close_lan();
        return BootHold::abort;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return BootHold::wait;
}

void apply_world_create()
{
    if (!peer_boot_active || !pending_world_create)
        return;
    apply_peer_world_create_state(peer_leases, *pending_world_create);
    pending_world_create.reset();
    peer_boot_active = false;
    peer_world_built = true;
}

void peer_build_begin(xr_vector<u16>& spawns)
{
    if (peer_boot_active && pending_world_create)
        prepare_peer_lease_pool(peer_leases, pending_world_create->lease_ids);
    if (peer_boot_active && received_world)
        filter_peer_build_spawns(spawns);
}

void peer_build_end()
{
    if (peer_boot_active && received_world)
    {
        built_row_count = apply_peer_world_rows(*received_world);
        received_world.reset();
    }
}

bool relocate_join_actor(CSE_ALifeCreatureActor* actor)
{
    if (!peer_boot_active || !pending_load_level)
        return false;
    const bool relocated = apply_peer_actor_relocation(actor, *pending_load_level);
    pending_load_level.reset();
    return relocated;
}

bool peer_world_build_active()
{
    return peer_boot_active;
}

void tick_level()
{
    if (session.state() != LanSession::State::connected || !local_actor_ready())
        return;

    if (!session.is_host())
    {
        if (peer_world_built && !client_ready_sent)
        {
            if (auto ready = build_local_client_ready(session.local_player_id(), session.faction()))
            {
                if (session.send_client_ready(*ready))
                {
                    client_ready_sent = true;
                    Msg("[xrRazom] GUEST: CLIENT_READY sent (pos=%.2f,%.2f,%.2f lvid=%u gvid=%u)",
                        ready->pos.x, ready->pos.y, ready->pos.z, ready->lvid, ready->gvid);
                }
            }
        }
        if (session.take_join_bulk_complete())
        {
            join_bulk_received = true;
            if (!peer_live_sent)
            {
                if (session.send_peer_live())
                {
                    peer_live_sent = true;
                    Msg("[xrRazom] GUEST: JOIN_BULK_COMPLETE received, PEER_LIVE sent");
                    if (auto seed = sample_local_player_state(session.local_player_id(), ++local_state_seq, true))
                        session.send_player_state(*seed, true);
                    if (auto eq = sample_local_player_equipped(session.local_player_id()))
                    {
                        if (session.send_player_equipped(*eq))
                            last_sent_equipped = std::move(*eq);
                    }
                }
            }
        }
    }
    else
    {
        if (auto ready = session.take_client_ready())
        {
            if (!host_saw_client_ready)
            {
                host_saw_client_ready = true;
                if (remote_avatar_id != no_entity_id)
                {
                    despawn_peer_avatar(remote_avatar_id);
                    remote_avatar_id = no_entity_id;
                }
                remote_avatar_id = spawn_peer_avatar(ready->pos, ready->lvid, ready->gvid, ready->visual, "Guest");
                Msg("[xrRazom] HOST: CLIENT_READY received, avatar_id=%u", u32(remote_avatar_id));
                if (auto seed = sample_local_player_state(session.local_player_id(), ++local_state_seq, true))
                    session.send_player_state(*seed, true);
                if (auto eq = sample_local_player_equipped(session.local_player_id()))
                {
                    if (session.send_player_equipped(*eq))
                        last_sent_equipped = std::move(*eq);
                }
                session.send_join_bulk_complete();
            }
        }
        if (session.take_peer_live())
        {
            host_saw_peer_live = true;
            Msg("[xrRazom] HOST: PEER_LIVE received");
        }
    }

    for (const auto& state : session.take_player_states())
    {
        if (!session.is_host() && remote_avatar_id == no_entity_id)
            remote_avatar_id = spawn_peer_avatar(state.pos, static_cast<std::uint32_t>(-1),
                                                 current_local_gvid(), "", "Host");
        if (remote_avatar_id != no_entity_id && !apply_peer_avatar_state(remote_avatar_id, state))
            deferred_avatar_state = state;
    }
    if (deferred_avatar_state && remote_avatar_id != no_entity_id &&
        apply_peer_avatar_state(remote_avatar_id, *deferred_avatar_state))
        deferred_avatar_state.reset();

    if (auto eq = session.take_player_equipped())
    {
        if (remote_avatar_id == no_entity_id || !apply_peer_avatar_equipped(remote_avatar_id, *eq))
            deferred_avatar_equipped = std::move(*eq);
    }
    if (deferred_avatar_equipped && remote_avatar_id != no_entity_id &&
        apply_peer_avatar_equipped(remote_avatar_id, *deferred_avatar_equipped))
        deferred_avatar_equipped.reset();

    if (session.take_player_died())
        pending_avatar_death = true;
    if (pending_avatar_death && remote_avatar_id != no_entity_id &&
        apply_peer_avatar_death(remote_avatar_id))
        pending_avatar_death = false;

    const bool sync_active = (session.is_host() && host_saw_client_ready) || (!session.is_host() && peer_live_sent);
    if (sync_active)
    {
        if (local_actor_dead())
        {
            if (!local_death_sent && session.send_player_died())
                local_death_sent = true;
            return;
        }
        local_death_sent = false;

        const std::uint32_t dt_ms = current_time_delta_ms();
        send_accum_ms += dt_ms;
        if (send_accum_ms >= player_state_period_ms)
        {
            send_accum_ms %= player_state_period_ms;
            if (auto sample = sample_local_player_state(session.local_player_id(), ++local_state_seq, false))
                session.send_player_state(*sample, false);
        }

        equipped_accum_ms += dt_ms;
        if (equipped_accum_ms >= equipped_poll_period_ms)
        {
            equipped_accum_ms %= equipped_poll_period_ms;
            if (auto eq = sample_local_player_equipped(session.local_player_id()))
            {
                if (!last_sent_equipped || *eq != *last_sent_equipped)
                {
                    if (session.send_player_equipped(*eq))
                        last_sent_equipped = std::move(*eq);
                }
            }
        }
    }
}

u16 draw_leased_id()
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_world_built)
        return no_entity_id;
    const auto result = peer_leases.draw(current_device_frame());
    if (result.refill_wanted > 0)
        session.send_lease_refill(result.refill_wanted);
    return result.id.value_or(no_entity_id);
}

void on_level_unload()
{
    reset_avatar_state();
    release_host_leases(host_leases);
    clear_peer_lease_pool(peer_leases);
}
}
