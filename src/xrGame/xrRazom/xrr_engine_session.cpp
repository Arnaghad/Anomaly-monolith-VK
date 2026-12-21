#include "../StdAfx.h"
#include "xrServerEntities/alife_space.h"
#include "../Hit.h"
#include "xrr_engine_session.h"
#include "ai/xrr_sched_views.h"
#include "bridge/xrr_bridge_creatures.h"
#include "bridge/xrr_bridge_player.h"
#include "bridge/xrr_bridge_world.h"
#include "core/xrr_settings.h"
#include "mirror/xrr_creature_mirrors.h"
#include "net/xrr_content.h"
#include "net/xrr_lan_session.h"
#include "net/xrr_transport.h"
#include "player/xrr_peer_db.h"
#include "player/xrr_peer_db_engine.h"
#include "player/xrr_player_engine.h"
#include "sync/xrr_creation_rows_engine.h"
#include "sync/xrr_env_sync.h"
#include "sync/xrr_item_sync.h"
#include "sync/xrr_world_engine.h"
#include "sync/xrr_world_mdata.h"
#include "sync/xrr_world_sync.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "xrCore/pal/cp1251.h"

#include <chrono>
#include <cmath>
#include <deque>
#include <random>
#include <thread>
#include <unordered_map>
#include <unordered_set>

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
constexpr const char* nickname_file = "xrrazom_name.txt";
constexpr std::uint64_t lan_id_mask = (std::uint64_t{1} << 48) - 1;
constexpr int default_port = 27015;
LanSession session;
std::unique_ptr<ITransport> steam_transport;
std::string steam_init_error;
bool steam_attempted = false;
std::optional<std::uint64_t> pending_steam_join;
bool cli_connect_checked = false;
HostIdLeaseBook host_leases;
PeerIdLeasePool peer_leases;
PeerDb host_peer_db;
std::string cached_nickname;
std::optional<PeerProgress> last_sent_progress;
std::optional<PeerInventorySnapshot> last_sent_inventory;
std::uint32_t peer_persist_accum_ms = 0;
std::uint32_t returning_restore_wait_ms = 0;
bool peer_restore_done = true;
bool peer_inventory_restore_started = false;
constexpr std::uint32_t peer_persist_period_ms = 1000;
constexpr std::uint32_t returning_restore_gate_timeout_ms = 3000;
WorldMDataRotator world_mdata_rotator;
std::optional<WorldRowsSnapshot> received_world;
std::optional<LoadLevelTarget> pending_load_level;
std::optional<WorldCreateBundle> pending_world_create;
std::optional<std::chrono::steady_clock::time_point> await_cut_deadline;
std::optional<std::chrono::steady_clock::time_point> await_create_deadline;
std::optional<std::chrono::steady_clock::time_point> fixture_destroy_deadline;
std::optional<std::chrono::steady_clock::time_point> creature_destroy_deadline;
std::optional<std::chrono::steady_clock::time_point> item_destroy_deadline;
std::optional<std::chrono::steady_clock::time_point> item_intent_retry_deadline;
std::string last_target_level;
bool peer_boot_active = false;
bool peer_world_built = false;
bool host_preserving_session = false;
bool host_world_load_pending = false;
bool peer_preserving_session = false;
bool peer_awaiting_transition_boot = false;
bool peer_start_dispatched = false;
std::uint32_t join_generation = 0;
std::string last_host_saved_name;
bool lease_exhausted_warned = false;
std::uint32_t built_row_count = 0;
struct HostPeerRuntime
{
    std::uint64_t peer_id = 0;
    std::string nickname;
    std::string faction;
    std::uint16_t avatar_id = no_entity_id;
    bool join_sent = false;
    bool saw_client_ready = false;
    bool join_bulk_sent = false;
    bool saw_peer_live = false;
    std::deque<std::uint16_t> creature_seed_queue;
    std::optional<PlayerState> deferred_avatar_state;
    std::optional<PlayerState> last_state;
    std::optional<PlayerEquipped> last_equipped;
    bool dead = false;
    std::vector<CreatureHit> pending_avatar_hits;
};

struct GuestRemotePlayer
{
    std::uint64_t player_id = 0;
    std::string nickname;
    std::string faction;
    bool is_host = false;
    std::uint16_t avatar_id = no_entity_id;
    std::optional<PlayerState> deferred_state;
    std::vector<PlayerAction> deferred_actions;
};

std::unordered_map<std::uint64_t, HostPeerRuntime> host_peers;
std::unordered_map<std::uint64_t, GuestRemotePlayer> remote_players;
std::vector<RosterEntry> current_roster;
std::deque<PlayerChat> local_chat_inbox;
constexpr std::size_t max_local_chat_inbox = 64;
bool host_world_tracking_active = false;
bool host_env_sync_active = false;
bool host_world_sync_active = false;
bool client_ready_sent = false;
bool join_bulk_received = false;
bool peer_live_sent = false;
std::uint16_t local_state_seq = 0;
std::uint32_t send_accum_ms = 0;
std::optional<PlayerEquipped> last_sent_equipped;
constexpr std::size_t max_buffered_host_avatar_hits = 256;
bool local_death_sent = false;
std::uint32_t equipped_accum_ms = 0;
std::uint32_t creature_state_accum_ms = 0;
std::uint32_t creature_weapon_accum_ms = 0;
std::uint32_t weather_poll_accum_ms = 0;
std::uint16_t creature_state_seq = 0;
constexpr std::uint32_t player_state_period_ms = 60;
constexpr std::uint32_t creature_state_period_ms = 50;
constexpr std::uint32_t creature_weapon_period_ms = 250;
constexpr std::uint32_t weather_poll_period_ms = 250;
constexpr std::uint32_t equipped_poll_period_ms = 250;
constexpr auto cut_wait_timeout = std::chrono::seconds(30);
constexpr auto create_wait_timeout = std::chrono::seconds(15);
LanSession::State logged_state = LanSession::State::idle;
LanSession::CharacterState logged_character = LanSession::CharacterState::unavailable;
LanSession::WorldRowsState logged_world = LanSession::WorldRowsState::waiting;
std::string logged_error;
std::string pending_ui_error_key;
std::string pending_ui_error_text;

std::string to_utf8_input(std::string_view raw)
{
    if (xray::pal::is_valid_utf8(raw))
        return std::string(raw);
    return xray::pal::cp1251_to_utf8(raw);
}

std::string sanitize_chat_text(std::string_view raw)
{
    std::string utf8 = to_utf8_input(raw);
    for (char& ch : utf8)
    {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '\r' || c == '\n' || c == '\t')
            ch = ' ';
    }
    const auto first = utf8.find_first_not_of(' ');
    if (first == std::string::npos)
        return {};
    const auto last = utf8.find_last_not_of(' ');
    return utf8.substr(first, last - first + 1);
}

std::string load_local_nickname(bool host);

bool any_host_peer_ready()
{
    for (const auto& [id, p] : host_peers)
        if (p.saw_client_ready)
            return true;
    return false;
}

bool any_host_peer_live()
{
    for (const auto& [id, p] : host_peers)
        if (p.saw_peer_live)
            return true;
    return false;
}

bool any_host_join_bulk_sent()
{
    for (const auto& [id, p] : host_peers)
        if (p.join_bulk_sent)
            return true;
    return false;
}

std::uint64_t action_player_id(const PlayerAction& action)
{
    if (const auto* eq = std::get_if<PlayerEquipped>(&action))
        return eq->player_id;
    if (const auto* edge = std::get_if<WeaponStateEdge>(&action))
        return edge->player_id;
    if (const auto* died = std::get_if<PlayerDied>(&action))
        return died->player_id;
    return 0;
}

void apply_remote_action(std::uint16_t avatar_id, const PlayerAction& action)
{
    if (const auto* equipped = std::get_if<PlayerEquipped>(&action))
        apply_peer_avatar_equipped(avatar_id, *equipped);
    else if (const auto* edge = std::get_if<WeaponStateEdge>(&action))
        apply_peer_avatar_weapon_state(avatar_id, *edge);
    else
        apply_peer_avatar_death(avatar_id);
}

std::uint16_t primary_remote_avatar_id()
{
    if (session.is_host())
    {
        std::uint64_t best_id = 0;
        std::uint16_t best_avatar = no_entity_id;
        for (const auto& [id, p] : host_peers)
        {
            if (best_id == 0 || id < best_id)
            {
                best_id = id;
                best_avatar = p.avatar_id;
            }
        }
        return best_avatar;
    }
    if (const auto it = remote_players.find(session.peer_id()); it != remote_players.end())
        return it->second.avatar_id;
    if (!remote_players.empty())
        return remote_players.begin()->second.avatar_id;
    return no_entity_id;
}

PlayerRoster build_host_roster()
{
    PlayerRoster roster;
    roster.entries.push_back({
        .player_id = session.local_player_id(),
        .nickname = load_local_nickname(true),
        .faction = "stalker",
        .is_host = true,
    });
    auto snaps = session.connected_peers();
    std::sort(snaps.begin(), snaps.end(),
        [](const auto& a, const auto& b) { return a.peer_id < b.peer_id; });
    for (const auto& snap : snaps)
    {
        if (roster.entries.size() >= max_roster_entries)
            break;
        roster.entries.push_back({
            .player_id = snap.peer_id,
            .nickname = snap.nickname,
            .faction = snap.faction,
            .is_host = false,
        });
    }
    return roster;
}

void broadcast_player_roster()
{
    if (!session.is_host() || session.connected_peer_count() == 0)
        return;
    const auto roster = build_host_roster();
    current_roster = roster.entries;
    session.send_player_roster(roster);
}

void pump_incoming_chats()
{
    auto chats = session.take_player_chats();
    for (auto& chat : chats)
    {
        if (session.is_host() && chat.player_id != session.local_player_id())
            session.send_player_chat(chat, chat.player_id);
        if (local_chat_inbox.size() >= max_local_chat_inbox)
            local_chat_inbox.pop_front();
        local_chat_inbox.push_back(std::move(chat));
    }
}

bool player_sync_active()
{
    return session.state() == LanSession::State::connected &&
        (session.is_host() ? any_host_peer_ready() : peer_live_sent);
}

bool send_equipped_if_changed(PlayerEquipped equipped)
{
    if (last_sent_equipped == equipped)
        return true;
    if (!session.send_player_equipped(equipped))
        return false;
    last_sent_equipped = std::move(equipped);
    return true;
}

void send_local_player_seed_to(std::uint64_t target_peer_id)
{
    const auto pid = session.local_player_id();
    const auto state = sample_local_player_state(pid, ++local_state_seq, true);
    if (state)
        session.send_player_state_to(target_peer_id, *state, true);

    if (auto equipped = sample_local_player_equipped(pid))
    {
        session.send_player_equipped_to(target_peer_id, *equipped);
        last_sent_equipped = *equipped;
        if (state && state->weapon_state == static_cast<std::uint8_t>(WeaponEdgeState::reload))
            session.send_weapon_state_edge_to(target_peer_id, {pid, WeaponEdgeState::reload, state->weapon_substate});
    }
}

void send_existing_peers_seed_to(std::uint64_t target_peer_id)
{
    for (const auto& [id, other] : host_peers)
    {
        if (id == target_peer_id || !other.saw_client_ready)
            continue;
        if (other.last_state)
            session.send_player_state_to(target_peer_id, *other.last_state, true);
        if (other.last_equipped)
            session.send_player_equipped_to(target_peer_id, *other.last_equipped);
        if (other.dead)
            session.send_player_died_to(target_peer_id, id);
    }
}

void send_local_player_seed()
{
    const auto pid = session.local_player_id();
    const auto state = sample_local_player_state(pid, ++local_state_seq, true);
    if (state)
        session.send_player_state(*state, true);

    if (auto equipped = sample_local_player_equipped(pid);
        equipped && send_equipped_if_changed(std::move(*equipped)) && state &&
        state->weapon_state == static_cast<std::uint8_t>(WeaponEdgeState::reload))
    {
        session.send_weapon_state_edge({pid, WeaponEdgeState::reload, state->weapon_substate});
    }
}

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

std::optional<std::uint64_t> active_player_id(bool use_steam)
{
    if ((use_steam || xrr_steam_enabled()) && steam_transport && steam_transport->steam_id() != 0)
        return steam_transport->steam_id();
    return player_id();
}

std::string load_local_nickname(bool host)
{
    if (!cached_nickname.empty() && valid_peer_nickname(cached_nickname))
        return cached_nickname;
    if (const char* env = std::getenv("XRAY_XRR_NICKNAME"); env && valid_peer_nickname(env))
    {
        cached_nickname = env;
        return cached_nickname;
    }
    if (IReader* reader = FS.r_open("$app_data_root$", nickname_file))
    {
        std::string loaded;
        if (reader->length() > 0 && reader->length() <= 63)
            loaded.assign(static_cast<const char*>(reader->pointer()), static_cast<std::size_t>(reader->length()));
        FS.r_close(reader);
        while (!loaded.empty() && (loaded.back() == '\n' || loaded.back() == '\r'))
            loaded.pop_back();
        if (valid_peer_nickname(loaded))
        {
            cached_nickname = loaded;
            return cached_nickname;
        }
    }
    if (steam_transport && valid_peer_nickname(steam_transport->persona_name()))
        return steam_transport->persona_name();
    return host ? "Host" : "Guest";
}

bool persist_local_nickname(std::string_view name)
{
    if (!valid_peer_nickname(name))
        return false;
    cached_nickname.assign(name);
    if (FS.path_exist("$app_data_root$"))
    {
        if (IWriter* writer = FS.w_open("$app_data_root$", nickname_file))
        {
            writer->w(name.data(), static_cast<u32>(name.size()));
            FS.w_close(writer);
        }
    }
    return true;
}

void log_status()
{
    const auto state = session.state();
    const auto error = session.error();
    if (state == logged_state && error == logged_error)
        return;
    logged_state = state;
    logged_error = error;
    if (!error.empty())
    {
        pending_ui_error_key = std::string(session.error_key());
        pending_ui_error_text = logged_error;
    }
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
    refresh_guest_switch_view(std::span<const std::uint16_t>{});
    for (auto& [id, p] : host_peers)
        if (p.avatar_id != no_entity_id)
            despawn_peer_avatar(p.avatar_id);
    host_peers.clear();
    for (auto& [id, p] : remote_players)
        if (p.avatar_id != no_entity_id)
            despawn_peer_avatar(p.avatar_id);
    remote_players.clear();
    client_ready_sent = false;
    join_bulk_received = false;
    peer_live_sent = false;
    local_state_seq = 0;
    send_accum_ms = 0;
    last_sent_equipped.reset();
    local_death_sent = false;
    equipped_accum_ms = 0;
    last_sent_progress.reset();
    last_sent_inventory.reset();
    peer_persist_accum_ms = 0;
    returning_restore_wait_ms = 0;
    peer_restore_done = true;
    peer_inventory_restore_started = false;
    reset_local_peer_inventory_restore();
}

void reset_join_state()
{
    reset_avatar_state();
    current_roster.clear();
    local_chat_inbox.clear();
    host_world_tracking_active = false;
    host_env_sync_active = false;
    host_world_sync_active = false;
    reset_creature_sync();
    creature_destroy_deadline.reset();
    reset_fixture_sync();
    fixture_destroy_deadline.reset();
    reset_item_sync();
    item_destroy_deadline.reset();
    item_intent_retry_deadline.reset();
    reset_env_sync();
    weather_poll_accum_ms = 0;
    reset_world_sync();
    received_world.reset();
    pending_load_level.reset();
    pending_world_create.reset();
    await_cut_deadline.reset();
    await_create_deadline.reset();
    last_target_level.clear();
    peer_boot_active = false;
    peer_world_built = false;
    host_preserving_session = false;
    host_world_load_pending = false;
    peer_preserving_session = false;
    peer_awaiting_transition_boot = false;
    peer_start_dispatched = false;
    last_host_saved_name.clear();
    lease_exhausted_warned = false;
    built_row_count = 0;
    logged_world = LanSession::WorldRowsState::waiting;
    release_host_leases(host_leases);
    if (!host_peer_db.empty())
        reserve_sleeping_peer_ids_active_server(host_peer_db);
    clear_peer_lease_pool(peer_leases);
    world_mdata_rotator.reset();
    creature_state_accum_ms = 0;
    creature_weapon_accum_ms = 0;
    creature_state_seq = 0;
}

void sync_world_join()
{
    if (session.is_host())
    {
        for (const auto dropped_id : session.take_disconnected_peers())
        {
            if (const auto it = host_peers.find(dropped_id); it != host_peers.end())
            {
                if (it->second.avatar_id != no_entity_id)
                    despawn_peer_avatar(it->second.avatar_id);
                host_peers.erase(it);
            }
            release_host_leases_for_peer(host_leases, dropped_id);
            clear_host_item_holds_for_peer(dropped_id);
            if (!host_peer_db.empty())
                reserve_sleeping_peer_ids_active_server(host_peer_db);
            Msg("[xrRazom] HOST: Peer id=%llu disconnected (remaining=%zu)",
                static_cast<unsigned long long>(dropped_id), session.connected_peer_count());
            if (session.connected_peer_count() > 0)
                broadcast_player_roster();
        }
    }

    if (session.state() != LanSession::State::connected)
    {
        if (received_world || pending_load_level || pending_world_create || peer_boot_active || peer_world_built ||
            !host_peers.empty() || !remote_players.empty() || client_ready_sent || peer_live_sent ||
            host_world_tracking_active || logged_world != LanSession::WorldRowsState::waiting)
            reset_join_state();
        return;
    }

    pump_incoming_chats();

    if (auto reset_kind = session.take_session_reset())
    {
        Msg("[xrRazom] GUEST: SESSION_RESET received (kind=%u)", u32(*reset_kind));
        received_world.reset();
        pending_load_level.reset();
        pending_world_create.reset();
        await_cut_deadline.reset();
        await_create_deadline.reset();
        peer_boot_active = false;
        peer_world_built = false;
        peer_start_dispatched = false;
        built_row_count = 0;
        reset_avatar_state();
        peer_preserving_session = true;
        peer_awaiting_transition_boot = true;
        if (g_pGameLevel && !Engine.Event.Peek("KERNEL:disconnect"))
            Engine.Event.Defer("KERNEL:disconnect");
    }

    if (auto load_level = session.take_load_level())
    {
        Msg("[xrRazom] LOAD_LEVEL received: %s (gvid=%u, lvid=%u)",
            load_level->level_name.c_str(), load_level->gvid, load_level->lvid);
        last_target_level = load_level->level_name;
        pending_load_level = std::move(*load_level);
        peer_boot_active = true;
        peer_world_built = false;
        peer_start_dispatched = false;
        built_row_count = 0;
        ++join_generation;
        if (!session.is_host() && g_pGameLevel && !Engine.Event.Peek("KERNEL:disconnect"))
        {
            peer_preserving_session = true;
            peer_awaiting_transition_boot = true;
            Engine.Event.Defer("KERNEL:disconnect");
        }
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
    for (const auto& refill : session.take_lease_refills())
    {
        const auto ids = grant_host_lease_refill(host_leases, refill.claimed_player_id, refill.wanted);
        if (!ids.empty())
            session.send_lease_grant_to(refill.claimed_player_id, ids);
    }

    if (!session.is_host() && peer_awaiting_transition_boot && peer_boot_active &&
        pending_load_level && received_world && pending_world_create &&
        !g_pGameLevel && !Engine.Event.Peek("KERNEL:disconnect") &&
        !Engine.Event.Peek("KERNEL:start") && !peer_start_dispatched)
    {
        peer_start_dispatched = true;
        if (Device.Paused())
            Device.Pause(FALSE, TRUE, TRUE, "xrr_transition_boot");
        Msg("[xrRazom] GUEST: Auto-booting transition level %s", pending_load_level->level_name.c_str());
        Console->Execute("start server(all/single/alife/new) client(localhost)");
    }

    const auto world_state = session.world_rows_state();
    if (world_state == LanSession::WorldRowsState::sent && logged_world != world_state)
        Msg("[xrRazom] WORLD_ROWS sent");
    logged_world = world_state;

    if (!session.is_host() || host_world_load_pending || !world_rows_capture_ready())
        return;

    for (const auto& snap : session.connected_peers())
    {
        auto& peer = host_peers[snap.peer_id];
        peer.peer_id = snap.peer_id;
        peer.nickname = snap.nickname;
        peer.faction = snap.faction;

        if (snap.character_state != LanSession::CharacterState::selected ||
            snap.world_rows_state != LanSession::WorldRowsState::waiting)
            continue;

        const PeerRecord* returning_rec = snap.returning_peer
            ? host_peer_db.find_for_peer(snap.peer_id, snap.nickname)
            : nullptr;
        const bool reset_tracking = !host_world_tracking_active;
        auto captured = capture_world_join(host_leases, snap.peer_id, snap.faction, returning_rec, reset_tracking);
        if (!captured)
        {
            if (reset_tracking)
            {
                reset_fixture_sync();
                reset_item_sync();
            }
            Msg("![xrRazom] HOST: Failed world join capture for peer %llu: %s",
                static_cast<unsigned long long>(snap.peer_id), captured.error());
            continue;
        }
        Msg("[xrRazom] WORLD_ROWS captured for peer=%llu (%s): %u bytes, %zu compressed, CRC %08x (reset=%d)",
            static_cast<unsigned long long>(snap.peer_id), snap.nickname.c_str(),
            captured->rows.raw_size, captured->rows.packed.size(), captured->rows.raw_crc, int(reset_tracking));
        if (!session.send_world_join_to(snap.peer_id, captured->target, std::move(captured->rows), captured->create))
        {
            if (reset_tracking)
            {
                reset_fixture_sync();
                reset_item_sync();
            }
            release_host_leases_for_peer(host_leases, snap.peer_id);
            Msg("![xrRazom] HOST: Cannot start sending world join bundle to peer %llu",
                static_cast<unsigned long long>(snap.peer_id));
            continue;
        }
        host_world_tracking_active = true;
        peer.join_sent = true;
        host_preserving_session = false;
    }
}

bool tick_world_fixtures()
{
    if (session.is_host())
    {
        if (!host_world_tracking_active)
            return true;
        const auto deltas = take_host_fixture_deltas();
        if (!deltas)
        {
            session.fail_world_fixtures(deltas.error());
            return false;
        }
        for (const auto& delta : *deltas)
            session.send_fixture_delta(delta);
        return true;
    }

    if (!peer_world_built)
        return true;
    constexpr auto destroy_timeout = std::chrono::seconds(5);
    for (int i = 0; i < 16; ++i)
    {
        const auto* queued_delta = session.next_fixture_delta();
        if (!queued_delta)
            break;
        // ALife registration callbacks can close the session from Lua.
        const auto delta = *queued_delta;
        const auto applied = apply_peer_fixture_delta(delta, peer_leases);
        if (session.state() != LanSession::State::connected)
            return false;
        if (!applied)
        {
            Msg("![xrRazom] Fixture id=%u: %s", u32(delta.id), applied.error());
            session.fail_world_fixtures(applied.error());
            return false;
        }
        if (!*applied)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!fixture_destroy_deadline)
                fixture_destroy_deadline = now + destroy_timeout;
            if (now < *fixture_destroy_deadline)
                return true;
            Msg("![xrRazom] Skipped world fixture id=%u: previous object is still registered on the client", u32(delta.id));
        }
        fixture_destroy_deadline.reset();
        session.pop_fixture_delta();
    }
    return true;
}

bool send_host_item_event(const HostItemEvent& ev)
{
    if (const auto* spawn = std::get_if<ItemSpawn>(&ev))
        return session.send_item_spawn(*spawn);
    if (const auto* move = std::get_if<ItemMove>(&ev))
        return session.send_item_move(*move);
    if (const auto* remove = std::get_if<ItemRemove>(&ev))
        return session.send_item_remove(*remove);
    if (const auto* state = std::get_if<ItemState>(&ev))
        return session.send_item_state(*state);
    return false;
}

bool send_info_portion_event(const InfoPortionEvent& ev)
{
    if (const auto* batch = std::get_if<InfoPortionBatch>(&ev))
        return session.send_info_portions(*batch);
    if (const auto* disable = std::get_if<InfoPortionDisable>(&ev))
        return session.send_info_portion_disable(*disable);
    return false;
}

bool send_task_sync_event(const TaskSyncEvent& ev)
{
    if (const auto* bulk = std::get_if<JoinTaskBulk>(&ev))
        return session.send_join_task_bulk(*bulk);
    if (const auto* update = std::get_if<TaskUpdate>(&ev))
        return session.send_task_update(*update);
    if (const auto* forced = std::get_if<ForcedTaskEvent>(&ev))
        return session.send_forced_task(*forced);
    return false;
}

bool tick_item_sync()
{
    constexpr auto retry_timeout = std::chrono::seconds(5);
    if (session.is_host())
    {
        if (!host_world_tracking_active)
            return true;
        tick_host_item_holds(host_leases);
        for (int i = 0; i < 16; ++i)
        {
            const auto* queued_intent = session.next_peer_item_intent();
            if (!queued_intent)
                break;
            const std::uint64_t sender_id = queued_intent->peer_id;
            const auto intent = queued_intent->value;
            std::vector<HostItemEvent> replies;
            const bool done = apply_host_item_intent(intent, host_leases, sender_id, replies);
            if (!done)
            {
                const auto now = std::chrono::steady_clock::now();
                if (!item_intent_retry_deadline)
                    item_intent_retry_deadline = now + retry_timeout;
                if (now < *item_intent_retry_deadline)
                    break;
                Msg("![xrRazom] Skipped item intent op=%u id=%u: previous object is still registered on the host",
                    u32(intent.op), u32(intent.item_id));
                replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
            }
            item_intent_retry_deadline.reset();
            for (const auto& reply : replies)
            {
                if (const auto* move = std::get_if<ItemMove>(&reply);
                    move && move->target == ItemMoveTarget::to_peer_actor)
                {
                    session.send_item_move_to(sender_id, *move);
                    session.send_item_remove({move->item_id, ItemRemoveCause::taken}, sender_id);
                }
                else if (const auto* remove = std::get_if<ItemRemove>(&reply);
                         remove && remove->cause == ItemRemoveCause::denied)
                {
                    session.send_item_remove_to(sender_id, *remove);
                }
                else
                {
                    send_host_item_event(reply);
                }
            }
            session.pop_item_intent();
        }
        for (const auto& ev : take_host_item_events())
            send_host_item_event(ev);
        return true;
    }

    if (!peer_world_built)
        return true;
    for (int i = 0; i < 16; ++i)
    {
        const auto* queued_event = session.next_item_event();
        if (!queued_event)
            break;
        const auto ev = *queued_event;
        const bool applied = apply_peer_item_event(ev, peer_leases);
        if (session.state() != LanSession::State::connected)
            return false;
        if (!applied)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!item_destroy_deadline)
                item_destroy_deadline = now + retry_timeout;
            if (now < *item_destroy_deadline)
                break;
            Msg("![xrRazom] Skipped item event: previous object is still registered on the client");
        }
        item_destroy_deadline.reset();
        session.pop_item_event();
    }
    if (peer_live_sent)
    {
        for (const auto& intent : take_guest_item_intents())
        {
            if (!session.send_item_intent(intent))
            {
                session.fail_item_sync("Cannot send xrRazom ITEM_INTENT");
                return false;
            }
        }
    }
    return true;
}

bool tick_creature_sync()
{
    if (session.is_host())
    {
        if (!any_host_peer_ready())
            return true;
        constexpr std::size_t seed_edges_per_frame = 4;
        for (auto& [pid, peer] : host_peers)
        {
            if (!peer.saw_client_ready || peer.join_bulk_sent)
                continue;
            for (std::size_t i = 0; i < seed_edges_per_frame && !peer.creature_seed_queue.empty(); ++i)
            {
                const std::uint16_t cid = peer.creature_seed_queue.front();
                peer.creature_seed_queue.pop_front();
                const auto edge = capture_host_creature_seed_edge(cid);
                if (!edge)
                {
                    Msg("![xrRazom] HOST: Failed creature seed id=%u for peer %llu: %s",
                        u32(cid), static_cast<unsigned long long>(pid), edge.error());
                    continue;
                }
                if (*edge)
                    session.send_creature_edge_to(pid, **edge);
            }
            if (peer.creature_seed_queue.empty())
            {
                if (session.send_join_bulk_complete_to(pid))
                    peer.join_bulk_sent = true;
            }
        }
        const auto edges = take_host_creature_edges();
        if (!edges)
        {
            session.fail_creature_sync(edges.error());
            return false;
        }
        for (const auto& edge : *edges)
        {
            for (const auto& [pid, peer] : host_peers)
                if (peer.join_bulk_sent)
                    session.send_creature_edge_to(pid, edge);
        }
        return true;
    }

    if (!client_ready_sent)
        return true;
    constexpr auto destroy_timeout = std::chrono::seconds(5);
    for (int i = 0; i < 4; ++i)
    {
        const auto* queued_edge = session.next_creature_edge();
        if (!queued_edge)
            break;
        const auto edge = *queued_edge;
        const auto applied = apply_peer_creature_edge(edge, peer_leases);
        if (session.state() != LanSession::State::connected)
            return false;
        if (!applied)
        {
            Msg("![xrRazom] Creature id=%u: %s", u32(edge.id), applied.error());
            session.fail_creature_sync(applied.error());
            return false;
        }
        if (!*applied)
        {
            const auto now = std::chrono::steady_clock::now();
            if (!creature_destroy_deadline)
                creature_destroy_deadline = now + destroy_timeout;
            if (now < *creature_destroy_deadline)
                return true;
            Msg("![xrRazom] Skipped passive creature id=%u: previous object is still registered on the client", u32(edge.id));
        }
        creature_destroy_deadline.reset();
        session.pop_creature_edge();
    }
    return true;
}

void sync_runtime_settings()
{
    session.set_max_peers(static_cast<std::size_t>(std::clamp(xrr_max_players() - 1, 1, static_cast<int>(max_lan_peers))));

    if (!xrr_online_enabled())
    {
        if (session.state() != LanSession::State::idle)
            close_lan();
        if (steam_transport)
        {
            session.attach_external_transport(nullptr);
            steam_transport.reset();
            Msg("[xrRazom] Online disabled: Steam runtime shut down");
        }
        steam_attempted = false;
        steam_init_error.clear();
        pending_steam_join.reset();
        return;
    }

    if (xrr_steam_enabled())
    {
        if (!steam_transport && !steam_attempted)
        {
            steam_attempted = true;
            steam_init_error.clear();
            steam_transport = create_steam_transport(steam_cop_app_id, steam_init_error);
            if (steam_transport)
            {
                session.attach_external_transport(steam_transport.get());
                Msg("[xrRazom] Steam runtime ready (AppID %u, steam64=%llu, persona='%s')",
                    steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()),
                    steam_transport->persona_name().c_str());
            }
            else
            {
                session.attach_external_transport(nullptr);
                Msg("![xrRazom] Steam runtime unavailable (falling back to LAN): %s",
                    steam_init_error.c_str());
            }
        }
    }
    else
    {
        if (steam_transport)
        {
            if (session.state() != LanSession::State::idle &&
                session.active_transport_mode() == TransportMode::steam)
                close_lan();
            session.attach_external_transport(nullptr);
            steam_transport.reset();
            Msg("[xrRazom] Steam runtime shut down (LAN mode)");
        }
        steam_attempted = false;
        steam_init_error.clear();
    }
}

void on_settings_changed()
{
    sync_runtime_settings();
}

void install_returning_peer_lookup(bool host)
{
    if (host)
    {
        session.set_returning_peer_lookup([](std::uint64_t peer_id, std::string_view peer_nick) -> std::optional<std::string>
        {
            if (const auto* rec = host_peer_db.find_for_peer(peer_id, peer_nick); rec && !rec->faction.empty())
                return rec->faction;
            return std::nullopt;
        });
    }
    else
    {
        session.set_returning_peer_lookup(nullptr);
    }
}

std::string set_ui_error(std::string_view key, std::string text)
{
    pending_ui_error_key.assign(key);
    pending_ui_error_text = std::move(text);
    return pending_ui_error_text;
}

std::string start_lan(bool host, std::string_view address)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    if (session.state() != LanSession::State::idle)
        return "Close the current xrRazom session first";
    if (!pSettings || !pGameIni || !FS.path_exist("$app_data_root$"))
        return "xrRazom needs a mounted Anomaly profile and game data";
    const auto id = active_player_id(false);
    if (!id)
        return "Cannot save the xrRazom LAN ID in appdata";
    const auto nick = load_local_nickname(host);
    const auto hello = make_content_hello(*pSettings, *pGameIni, *id, nick);
    if (!hello)
        return hello.error();

    install_returning_peer_lookup(host);

    if (host ? !session.host(address, *hello) : !session.join(address, *hello))
        return set_ui_error(session.error_key(), std::string(session.error()));
    pending_ui_error_key.clear();
    pending_ui_error_text.clear();
    log_status();
    return {};
}

std::string start_steam(bool host, std::uint64_t host_steam64)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    if (session.state() != LanSession::State::idle)
        return "Close the current xrRazom session first";
    if (!pSettings || !pGameIni || !FS.path_exist("$app_data_root$"))
        return "xrRazom needs a mounted Anomaly profile and game data";
    if (!steam_transport && xrr_steam_enabled())
    {
        steam_attempted = false;
        sync_runtime_settings();
    }
    if (!steam_transport || !steam_transport->has_p2p())
        return set_ui_error("ui_xrr_err_steam_unavailable",
            steam_init_error.empty() ? "Steam P2P transport is unavailable" : steam_init_error);

    const auto id = active_player_id(true);
    if (!id)
        return "Cannot obtain player ID for Steam session";
    const auto nick = load_local_nickname(host);
    const auto hello = make_content_hello(*pSettings, *pGameIni, *id, nick);
    if (!hello)
        return hello.error();

    install_returning_peer_lookup(host);

    if (host ? !session.host_steam(*hello, 0) : !session.join_steam(host_steam64, *hello, 0))
        return set_ui_error(session.error_key(), std::string(session.error()));
    if (host)
    {
        steam_transport->set_rich_presence("status", "Hosting xrRazom co-op");
        const std::string connect_str = "+connect " + std::to_string(steam_transport->steam_id());
        steam_transport->set_rich_presence("connect", connect_str);
        Msg("[xrRazom] Steam P2P host started (AppID %u, steam64=%llu)",
            steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()));
    }
    else
    {
        steam_transport->set_rich_presence("status", "Joining xrRazom co-op");
        Msg("[xrRazom] Steam P2P join started -> host=%llu",
            static_cast<unsigned long long>(host_steam64));
    }
    pending_ui_error_key.clear();
    pending_ui_error_text.clear();
    log_status();
    return {};
}

std::string start_host_auto(int port, const char*& out_mode)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
    {
        out_mode = "offline";
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    }
    if (xrr_steam_enabled() && xrr_host_steam_enabled() && steam_transport && steam_transport->has_p2p())
    {
        const auto err = start_steam(true, 0);
        out_mode = err.empty() ? "steam" : "none";
        return err;
    }
    if (xrr_steam_enabled() && xrr_host_steam_enabled() && !steam_transport)
        Msg("![xrRazom] Steam host requested but unavailable; falling back to LAN port %d", port);
    const auto err = start_lan(true, "0.0.0.0:" + std::to_string(port));
    out_mode = err.empty() ? "lan" : "none";
    return err;
}

std::string start_join_auto(std::string_view target)
{
    sync_runtime_settings();
    if (!xrr_online_enabled())
        return set_ui_error("ui_xrr_err_online_disabled", "Online mode is disabled in settings");
    if (const auto steam64 = parse_steam_connect_arg(target))
        return start_steam(false, *steam64);
    return start_lan(false, target);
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
    const char* status = peer_world_built
        ? "ready"
        : ((peer_start_dispatched || (peer_preserving_session && Engine.Event.Peek("KERNEL:disconnect")))
            ? "booting"
            : (peer_boot_active ? "loading" : "idle"));
    lua_pushstring(lua, status);
    lua_pushlstring(lua, last_target_level.data(), last_target_level.size());
    lua_pushinteger(lua, built_row_count);
    lua_pushinteger(lua, static_cast<lua_Integer>(join_generation));
    return 4;
}

int lua_last_host_saved(lua_State* lua)
{
    lua_pushlstring(lua, last_host_saved_name.data(), last_host_saved_name.size());
    return 1;
}

int lua_request_level_change(lua_State* lua)
{
    const auto gvid = static_cast<u16>(luaL_checkinteger(lua, 1));
    const auto lvid = static_cast<u32>(luaL_checkinteger(lua, 2));
    const Fvector pos{
        static_cast<float>(luaL_checknumber(lua, 3)),
        static_cast<float>(luaL_checknumber(lua, 4)),
        static_cast<float>(luaL_checknumber(lua, 5)),
    };
    const Fvector angles{0.f, static_cast<float>(luaL_optnumber(lua, 6, 0.0)), 0.f};
    const bool ok = request_guest_level_change(gvid, lvid, pos, angles);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_id_lease_status(lua_State* lua)
{
    const auto size = session.is_host() ? host_leases.lease_size(session.peer_id()) : peer_leases.size();
    lua_pushinteger(lua, static_cast<lua_Integer>(size));
    lua_pushinteger(lua, static_cast<lua_Integer>(peer_leases.world_generation()));
    return 2;
}

int lua_connected_count(lua_State* lua)
{
    lua_pushinteger(lua, static_cast<lua_Integer>(session.connected_peer_count()));
    return 1;
}

int lua_roster(lua_State* lua)
{
    const auto entries = session.is_host() ? build_host_roster().entries : current_roster;
    lua_createtable(lua, static_cast<int>(entries.size()), 0);
    int idx = 1;
    for (const auto& entry : entries)
    {
        lua_createtable(lua, 0, 4);
        lua_pushnumber(lua, static_cast<lua_Number>(entry.player_id));
        lua_setfield(lua, -2, "player_id");
        lua_pushlstring(lua, entry.nickname.data(), entry.nickname.size());
        lua_setfield(lua, -2, "nickname");
        lua_pushlstring(lua, entry.faction.data(), entry.faction.size());
        lua_setfield(lua, -2, "faction");
        lua_pushboolean(lua, entry.is_host ? 1 : 0);
        lua_setfield(lua, -2, "is_host");
        lua_rawseti(lua, -2, idx++);
    }
    return 1;
}

int lua_is_peering(lua_State* lua)
{
    lua_pushboolean(lua, is_lan_guest());
    return 1;
}

int lua_is_host(lua_State* lua)
{
    lua_pushboolean(lua, session.is_host());
    return 1;
}

int lua_is_guest(lua_State* lua)
{
    lua_pushboolean(lua, is_lan_guest());
    return 1;
}

int lua_touch_world_mdata(lua_State* lua)
{
    std::size_t len = 0;
    const char* key = luaL_checklstring(lua, 1, &len);
    if (session.is_host() && session.state() == LanSession::State::connected && len > 0)
        world_mdata_rotator.touch(std::string_view(key, len));
    return 0;
}

int lua_notify_logic_section(lua_State* lua)
{
    const auto id = luaL_checkinteger(lua, 1);
    std::size_t len = 0;
    const char* section = luaL_checklstring(lua, 2, &len);
    if (id > 0 && id < no_entity_id && len > 0)
        queue_local_logic_section(static_cast<std::uint16_t>(id), std::string_view(section, len));
    return 0;
}

int lua_notify_task_update(lua_State* lua)
{
    std::size_t id_len = 0, title_len = 0, descr_len = 0;
    const char* task_id = luaL_checklstring(lua, 1, &id_len);
    const auto stage = luaL_checkinteger(lua, 2);
    const auto target_id = luaL_checkinteger(lua, 3);
    const auto giver_id = luaL_checkinteger(lua, 4);
    const char* title = luaL_optlstring(lua, 5, "", &title_len);
    const char* descr = luaL_optlstring(lua, 6, "", &descr_len);
    if (id_len > 0 && stage >= 0 && stage <= 0xffff && target_id >= 0 && target_id <= 0xffff &&
        giver_id >= 0 && giver_id <= 0xffff)
    {
        queue_local_task_update({
            std::string(task_id, id_len),
            static_cast<std::uint16_t>(stage),
            static_cast<std::uint16_t>(target_id),
            static_cast<std::uint16_t>(giver_id),
            std::string(title, title_len),
            std::string(descr, descr_len),
        });
    }
    return 0;
}

int lua_notify_forced_task(lua_State* lua)
{
    std::size_t id_len = 0, status_len = 0;
    const char* task_id = luaL_checklstring(lua, 1, &id_len);
    const char* status_s = luaL_checklstring(lua, 2, &status_len);
    const std::string_view status(status_s, status_len);
    if (id_len > 0)
    {
        if (status == "completed")
            queue_local_forced_task({std::string(task_id, id_len), ForcedTaskStatus::completed});
        else if (status == "failed")
            queue_local_forced_task({std::string(task_id, id_len), ForcedTaskStatus::failed});
        else if (status == "cancelled")
            queue_local_forced_task({std::string(task_id, id_len), ForcedTaskStatus::cancelled});
    }
    return 0;
}

void push_avatar_telemetry_table(
    lua_State* lua, const AvatarTelemetry& info, std::uint64_t pid, bool is_host_entry,
    std::string_view nick, std::string_view fac, bool peer_live_flag)
{
    lua_createtable(lua, 0, 24);
    lua_pushnumber(lua, static_cast<lua_Number>(pid));
    lua_setfield(lua, -2, "player_id");
    lua_pushboolean(lua, is_host_entry ? 1 : 0);
    lua_setfield(lua, -2, "is_host");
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
    lua_pushnumber(lua, info.health);
    lua_setfield(lua, -2, "health");
    lua_pushnumber(lua, info.radiation);
    lua_setfield(lua, -2, "radiation");
    lua_pushlstring(lua, nick.data(), nick.size());
    lua_setfield(lua, -2, "nickname");
    lua_pushlstring(lua, fac.data(), fac.size());
    lua_setfield(lua, -2, "faction");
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
    lua_pushboolean(lua, peer_live_flag ? 1 : 0);
    lua_setfield(lua, -2, "peer_live");
    lua_pushlstring(lua, info.visual.data(), info.visual.size());
    lua_setfield(lua, -2, "visual");
    lua_pushlstring(lua, info.weapon.data(), info.weapon.size());
    lua_setfield(lua, -2, "weapon");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.slot));
    lua_setfield(lua, -2, "slot");
    lua_pushinteger(lua, static_cast<lua_Integer>(info.equipped_applied));
    lua_setfield(lua, -2, "equipped_applied");
    lua_pushinteger(lua, info.weapon_state);
    lua_setfield(lua, -2, "weapon_state");
    lua_pushinteger(lua, info.weapon_reload_substate);
    lua_setfield(lua, -2, "weapon_reload_substate");
}

int lua_avatar_status(lua_State* lua)
{
    const std::uint16_t av_id = primary_remote_avatar_id();
    const auto info = query_peer_avatar_telemetry(av_id);
    std::uint64_t pid = session.peer_id();
    bool is_host_entry = !session.is_host();
    std::string_view nick = session.peer_nickname();
    std::string_view fac = session.faction();
    bool live_flag = peer_live_sent;
    if (session.is_host())
    {
        live_flag = any_host_peer_live();
        for (const auto& [id, p] : host_peers)
        {
            if (p.avatar_id == av_id)
            {
                pid = id;
                nick = p.nickname;
                fac = p.faction;
                live_flag = p.saw_peer_live;
                break;
            }
        }
    }
    else if (const auto it = remote_players.find(pid); it != remote_players.end())
    {
        nick = it->second.nickname;
        fac = it->second.faction;
        is_host_entry = it->second.is_host;
    }
    push_avatar_telemetry_table(lua, info, pid, is_host_entry, nick, fac, live_flag);
    return 1;
}

int lua_remote_players(lua_State* lua)
{
    lua_newtable(lua);
    int idx = 1;
    if (session.is_host())
    {
        std::vector<std::uint64_t> ids;
        ids.reserve(host_peers.size());
        for (const auto& [id, _] : host_peers)
            ids.push_back(id);
        std::sort(ids.begin(), ids.end());
        for (const auto id : ids)
        {
            const auto& p = host_peers.at(id);
            const auto info = query_peer_avatar_telemetry(p.avatar_id);
            push_avatar_telemetry_table(lua, info, id, false, p.nickname, p.faction, p.saw_peer_live);
            lua_rawseti(lua, -2, idx++);
        }
    }
    else
    {
        std::vector<std::uint64_t> ids;
        ids.reserve(remote_players.size());
        for (const auto& [id, _] : remote_players)
            ids.push_back(id);
        std::sort(ids.begin(), ids.end(), [](std::uint64_t a, std::uint64_t b)
        {
            const bool ah = remote_players.at(a).is_host;
            const bool bh = remote_players.at(b).is_host;
            if (ah != bh)
                return ah;
            return a < b;
        });
        for (const auto id : ids)
        {
            const auto& rp = remote_players.at(id);
            const auto info = query_peer_avatar_telemetry(rp.avatar_id);
            push_avatar_telemetry_table(lua, info, id, rp.is_host, rp.nickname, rp.faction, peer_live_sent);
            lua_rawseti(lua, -2, idx++);
        }
    }
    return 1;
}

int lua_nickname(lua_State* lua)
{
    const auto name = load_local_nickname(session.is_host());
    lua_pushlstring(lua, name.data(), name.size());
    return 1;
}

int lua_set_nickname(lua_State* lua)
{
    std::size_t len = 0;
    const char* name = luaL_checklstring(lua, 1, &len);
    const std::string utf8_name = to_utf8_input(std::string_view(name, len));
    const std::string_view view(utf8_name);
    if (!valid_peer_nickname(view))
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Invalid nickname");
        return 2;
    }
    if (!session.is_host() && session.state() == LanSession::State::connected)
    {
        const bool ok = session.send_player_name_change({NameChangeKind::request, std::string(view)});
        lua_pushboolean(lua, ok ? 1 : 0);
        return 1;
    }
    const bool ok = persist_local_nickname(view);
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_peer_nickname(lua_State* lua)
{
    const auto nick = session.peer_nickname();
    lua_pushlstring(lua, nick.data(), nick.size());
    return 1;
}

int lua_utf8_to_ui(lua_State* lua)
{
    std::size_t len = 0;
    const char* raw = luaL_checklstring(lua, 1, &len);
    const std::string_view view(raw, len);
    std::string cp1251;
    if (xray::pal::try_convert_utf8_to_cp1251_lossless(view, cp1251))
        lua_pushlstring(lua, cp1251.data(), cp1251.size());
    else
        lua_pushlstring(lua, view.data(), view.size());
    return 1;
}

int lua_error_key(lua_State* lua)
{
    const auto key = session.error_key();
    const std::string_view chosen = key.empty() ? std::string_view(pending_ui_error_key) : key;
    lua_pushlstring(lua, chosen.data(), chosen.size());
    return 1;
}

int lua_consume_error(lua_State* lua)
{
    lua_pushlstring(lua, pending_ui_error_key.data(), pending_ui_error_key.size());
    lua_pushlstring(lua, pending_ui_error_text.data(), pending_ui_error_text.size());
    pending_ui_error_key.clear();
    pending_ui_error_text.clear();
    return 2;
}

int lua_send_chat(lua_State* lua)
{
    std::size_t len = 0;
    const char* raw = luaL_checklstring(lua, 1, &len);
    if (session.state() != LanSession::State::connected)
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Not connected");
        return 2;
    }
    const std::string text = sanitize_chat_text(std::string_view(raw, len));
    if (text.empty() || text.size() > max_chat_text_bytes)
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Invalid chat message");
        return 2;
    }
    const std::string sender = load_local_nickname(session.is_host());
    const PlayerChat chat{session.local_player_id(), sender, text};
    if (!session.send_player_chat(chat))
    {
        lua_pushboolean(lua, 0);
        lua_pushstring(lua, "Failed to send chat message");
        return 2;
    }
    Msg("[xrRazom][Chat] %s: %s", sender.c_str(), text.c_str());
    lua_pushboolean(lua, 1);
    lua_pushlstring(lua, sender.data(), sender.size());
    lua_pushlstring(lua, text.data(), text.size());
    return 3;
}

int lua_take_chat(lua_State* lua)
{
    pump_incoming_chats();
    auto chats = std::exchange(local_chat_inbox, {});
    lua_createtable(lua, static_cast<int>(chats.size()), 0);
    int idx = 1;
    for (const auto& chat : chats)
    {
        Msg("[xrRazom][Chat] %s: %s", chat.sender.c_str(), chat.text.c_str());
        lua_createtable(lua, 0, 3);
        lua_pushnumber(lua, static_cast<lua_Number>(chat.player_id));
        lua_setfield(lua, -2, "player_id");
        lua_pushlstring(lua, chat.sender.data(), chat.sender.size());
        lua_setfield(lua, -2, "sender");
        lua_pushlstring(lua, chat.text.data(), chat.text.size());
        lua_setfield(lua, -2, "text");
        lua_rawseti(lua, -2, idx++);
    }
    return 1;
}

int lua_request_save(lua_State* lua)
{
    const char* name = luaL_optstring(lua, 1, "");
    lua_pushboolean(lua, request_guest_save(name) ? 1 : 0);
    return 1;
}

int lua_request_load_last_save(lua_State* lua)
{
    const char* name = luaL_optstring(lua, 1, "");
    lua_pushboolean(lua, request_guest_load_last_save(name) ? 1 : 0);
    return 1;
}

int lua_set_net_sim(lua_State* lua)
{
    NetSimConfig cfg{};
    if (!lua_isnoneornil(lua, 1))
        cfg.lag_ms = static_cast<int>(luaL_checkinteger(lua, 1));
    if (!lua_isnoneornil(lua, 2))
        cfg.loss_pct = static_cast<float>(luaL_checknumber(lua, 2));
    if (!lua_isnoneornil(lua, 3))
        cfg.reorder_pct = static_cast<float>(luaL_checknumber(lua, 3));
    if (!lua_isnoneornil(lua, 4))
        cfg.reorder_ms = static_cast<int>(luaL_checkinteger(lua, 4));
    const bool ok = session.set_net_sim(cfg);
    if (ok)
    {
        if (!cfg.active())
            Msg("[xrRazom] net_sim: off");
        else
            Msg("[xrRazom] net_sim: lag=%dms loss=%.1f%% reorder=%.1f%% (%dms)",
                cfg.lag_ms, cfg.loss_pct, cfg.reorder_pct, cfg.reorder_ms);
    }
    lua_pushboolean(lua, ok ? 1 : 0);
    return 1;
}

int lua_net_sim_status(lua_State* lua)
{
    const auto& cfg = session.net_sim();
    lua_createtable(lua, 0, 5);
    lua_pushboolean(lua, cfg.active() ? 1 : 0);
    lua_setfield(lua, -2, "active");
    lua_pushinteger(lua, cfg.lag_ms);
    lua_setfield(lua, -2, "lag_ms");
    lua_pushnumber(lua, cfg.loss_pct);
    lua_setfield(lua, -2, "loss_pct");
    lua_pushnumber(lua, cfg.reorder_pct);
    lua_setfield(lua, -2, "reorder_pct");
    lua_pushinteger(lua, cfg.reorder_ms);
    lua_setfield(lua, -2, "reorder_ms");
    return 1;
}

int lua_peer_db_count(lua_State* lua)
{
    lua_pushinteger(lua, static_cast<lua_Integer>(host_peer_db.size()));
    return 1;
}

int lua_peer_restore_status(lua_State* lua)
{
    lua_pushstring(lua, peer_inventory_restore_status());
    return 1;
}

int lua_is_returning_peer(lua_State* lua)
{
    lua_pushboolean(lua, session.is_returning_peer() ? 1 : 0);
    return 1;
}

int lua_host_auto(lua_State* lua)
{
    const auto port = luaL_optinteger(lua, 1, xrr_lan_port());
    luaL_argcheck(lua, port >= 1 && port <= 65535, 1, "expected a valid UDP port");
    const char* mode = "none";
    const auto error = start_host_auto(static_cast<int>(port), mode);
    lua_pushboolean(lua, error.empty());
    if (error.empty())
    {
        lua_pushstring(lua, mode);
        return 2;
    }
    lua_pushlstring(lua, error.data(), error.size());
    return 2;
}

int lua_join_auto(lua_State* lua)
{
    size_t size = 0;
    const char* target = luaL_checklstring(lua, 1, &size);
    const auto error = start_join_auto(std::string_view(target, size));
    lua_pushboolean(lua, error.empty());
    if (error.empty())
        return 1;
    lua_pushlstring(lua, error.data(), error.size());
    return 2;
}

int lua_online_enabled(lua_State* lua)
{
    lua_pushboolean(lua, xrr_online_enabled() ? 1 : 0);
    return 1;
}

int lua_steam_enabled(lua_State* lua)
{
    lua_pushboolean(lua, xrr_steam_enabled() ? 1 : 0);
    return 1;
}

int lua_host_steam_enabled(lua_State* lua)
{
    lua_pushboolean(lua, xrr_host_steam_enabled() ? 1 : 0);
    return 1;
}

int lua_show_names(lua_State* lua)
{
    lua_pushboolean(lua, xrr_show_names_enabled() ? 1 : 0);
    return 1;
}

int lua_show_party_hud(lua_State* lua)
{
    lua_pushboolean(lua, xrr_show_party_hud_enabled() ? 1 : 0);
    return 1;
}

int lua_retry_steam(lua_State* lua)
{
    steam_attempted = false;
    steam_init_error.clear();
    sync_runtime_settings();
    lua_pushboolean(lua, (steam_transport && steam_transport->has_p2p()) ? 1 : 0);
    return 1;
}

int lua_transport_info(lua_State* lua)
{
    sync_runtime_settings();
    const bool online = xrr_online_enabled();
    const bool steam_on = xrr_steam_enabled();
    const bool steam_ready = steam_transport && steam_transport->has_p2p();
    const char* mode = !online ? "offline" : (steam_ready ? "steam" : "lan");
    const char* session_mode = "none";
    if (session.state() != LanSession::State::idle)
        session_mode = session.is_p2p_session() ? "steam" : "lan";
    const std::string sid = steam_ready ? std::to_string(steam_transport->steam_id()) : std::string{};
    const std::string sname = steam_ready ? steam_transport->persona_name() : std::string{};

    lua_createtable(lua, 0, 12);
    lua_pushboolean(lua, online ? 1 : 0);
    lua_setfield(lua, -2, "online");
    lua_pushboolean(lua, steam_on ? 1 : 0);
    lua_setfield(lua, -2, "steam_enabled");
    lua_pushboolean(lua, steam_ready ? 1 : 0);
    lua_setfield(lua, -2, "steam_ready");
    lua_pushboolean(lua, steamworks_support_compiled() ? 1 : 0);
    lua_setfield(lua, -2, "steam_compiled");
    lua_pushboolean(lua, is_steam_runtime_library_present() ? 1 : 0);
    lua_setfield(lua, -2, "steam_lib_present");
    lua_pushlstring(lua, sid.data(), sid.size());
    lua_setfield(lua, -2, "steam_id");
    lua_pushlstring(lua, sname.data(), sname.size());
    lua_setfield(lua, -2, "steam_name");
    lua_pushlstring(lua, steam_init_error.data(), steam_init_error.size());
    lua_setfield(lua, -2, "steam_error");
    lua_pushstring(lua, mode);
    lua_setfield(lua, -2, "mode");
    lua_pushstring(lua, session_mode);
    lua_setfield(lua, -2, "session_transport");
    lua_pushboolean(lua, xrr_host_steam_enabled() ? 1 : 0);
    lua_setfield(lua, -2, "host_steam");
    lua_pushinteger(lua, xrr_lan_port());
    lua_setfield(lua, -2, "lan_port");
    lua_pushinteger(lua, xrr_max_players());
    lua_setfield(lua, -2, "max_players");
    return 1;
}

int lua_take_pending_steam_join(lua_State* lua)
{
    if (!pending_steam_join)
    {
        lua_pushnil(lua);
        return 1;
    }
    const std::string sid = std::to_string(*pending_steam_join);
    pending_steam_join.reset();
    lua_pushlstring(lua, sid.data(), sid.size());
    return 1;
}

int lua_flush_peer_state(lua_State* lua)
{
    bool sent = false;
    if (!session.is_host() && session.state() == LanSession::State::connected && peer_live_sent)
    {
        if (auto prog = capture_local_peer_progress())
        {
            sent = session.send_peer_progress(*prog) || sent;
            last_sent_progress = *prog;
        }
        if (auto inv = capture_local_peer_inventory())
        {
            sent = session.send_player_inventory(*inv) || sent;
            last_sent_inventory = std::move(*inv);
        }
    }
    lua_pushboolean(lua, sent ? 1 : 0);
    return 1;
}
}

void register_lan_commands()
{
    register_settings_commands(on_settings_changed);
    static LanCommand host("xrr_host", "[steam | UDP port]", [](LPCSTR args)
    {
        std::string_view raw(args ? args : "");
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
            raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
            raw.remove_suffix(1);
        if (raw.empty())
        {
            const char* mode = "none";
            report_start(start_host_auto(xrr_lan_port(), mode));
            return;
        }
        if (raw == "steam" || raw == "STEAM")
        {
            report_start(start_steam(true, 0));
            return;
        }
        report_start(start_lan(true, "0.0.0.0:" + std::string(raw)));
    });
    static LanCommand join("xrr_join", "IPv4:port | SteamID64", [](LPCSTR args)
    {
        report_start(start_join_auto(args ? args : ""));
    });
    static LanCommand steam_retry("xrr_steam_retry", "(no arguments)", [](LPCSTR)
    {
        steam_attempted = false;
        steam_init_error.clear();
        sync_runtime_settings();
        if (steam_transport && steam_transport->has_p2p())
            Msg("[xrRazom] Steam ready (AppID %u, steam64=%llu)",
                steam_cop_app_id, static_cast<unsigned long long>(steam_transport->steam_id()));
        else
            Msg("![xrRazom] Steam unavailable: %s",
                steam_init_error.empty() ? "Steam mode disabled or client not running" : steam_init_error.c_str());
    });
    static LanCommand leave("xrr_leave", "(no arguments)", [](LPCSTR) { close_lan(); });
    static LanCommand status("xrr_status", "(no arguments)", [](LPCSTR)
    {
        const auto error = session.error();
        const char* transport_label = !xrr_online_enabled() ? "Offline"
            : (session.is_p2p_session() ? "Steam" : (session.is_host() ? "Host" : "LAN"));
        Msg("[xrRazom] %s %s%s%.*s (online=%d steam=%d ready=%d max_players=%d)",
            transport_label, state_name(session.state()),
            error.empty() ? "" : ": ", static_cast<int>(error.size()), error.data(),
            int(xrr_online_enabled()), int(xrr_steam_enabled()),
            int(steam_transport != nullptr), xrr_max_players());
        if (session.character_state() == LanSession::CharacterState::selected)
            Msg("[xrRazom] WORLD_ROWS %s", world_rows_status_name());
    });
    static LanCommand name("xrr_name", "[nickname]", [](LPCSTR args)
    {
        if (!args || !*args)
        {
            const auto current = load_local_nickname(session.is_host());
            Msg("[xrRazom] Nickname: %s", current.c_str());
            return;
        }
        const std::string utf8_name = to_utf8_input(args);
        if (!valid_peer_nickname(utf8_name))
        {
            Msg("![xrRazom] Invalid nickname");
            return;
        }
        if (!session.is_host() && session.state() == LanSession::State::connected)
            session.send_player_name_change({NameChangeKind::request, utf8_name});
        else
            persist_local_nickname(utf8_name);
    });
    static LanCommand say("xrr_say", "<message>", [](LPCSTR args)
    {
        if (!args || !*args)
            return;
        if (session.state() != LanSession::State::connected)
        {
            Msg("![xrRazom] Not connected");
            return;
        }
        const std::string text = sanitize_chat_text(args);
        if (text.empty() || text.size() > max_chat_text_bytes)
        {
            Msg("![xrRazom] Invalid chat message");
            return;
        }
        const std::string sender = load_local_nickname(session.is_host());
        if (session.send_player_chat({session.local_player_id(), sender, text}))
            Msg("[xrRazom][Chat] %s: %s", sender.c_str(), text.c_str());
    });
    static LanCommand net_sim("xrr_net_sim", "off | <lag_ms> [loss_pct] [reorder_pct] [reorder_ms]", [](LPCSTR args)
    {
        std::string_view raw(args ? args : "");
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
            raw.remove_prefix(1);
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t'))
            raw.remove_suffix(1);
        if (raw.empty())
        {
            const auto& cfg = session.net_sim();
            if (!cfg.active())
                Msg("[xrRazom] net_sim: off");
            else
                Msg("[xrRazom] net_sim: lag=%dms loss=%.1f%% reorder=%.1f%% (%dms)",
                    cfg.lag_ms, cfg.loss_pct, cfg.reorder_pct, cfg.reorder_ms);
            return;
        }
        if (raw == "off" || raw == "OFF" || raw == "Off" || raw == "0")
        {
            session.set_net_sim({});
            Msg("[xrRazom] net_sim: off");
            return;
        }
        NetSimConfig cfg{};
        char extra = 0;
        const std::string buf(raw);
        const int parsed = std::sscanf(buf.c_str(), "%d %f %f %d %c",
            &cfg.lag_ms, &cfg.loss_pct, &cfg.reorder_pct, &cfg.reorder_ms, &extra);
        if (parsed < 1 || parsed > 4 || !session.set_net_sim(cfg))
        {
            Msg("![xrRazom] Usage: xrr_net_sim off | <lag_ms> [loss_pct] [reorder_pct] [reorder_ms]");
            return;
        }
        if (!cfg.active())
            Msg("[xrRazom] net_sim: off");
        else
            Msg("[xrRazom] net_sim: lag=%dms loss=%.1f%% reorder=%.1f%% (%dms)",
                cfg.lag_ms, cfg.loss_pct, cfg.reorder_pct, cfg.reorder_ms);
    });
    Console->AddCommand(&host);
    Console->AddCommand(&join);
    Console->AddCommand(&steam_retry);
    Console->AddCommand(&leave);
    Console->AddCommand(&status);
    Console->AddCommand(&name);
    Console->AddCommand(&say);
    Console->AddCommand(&net_sim);
}

void register_lan_lua(lua_State* lua)
{
    const luaL_Reg methods[]{{"host", lua_host}, {"join", lua_join}, {"leave", lua_leave},
        {"host_auto", lua_host_auto}, {"join_auto", lua_join_auto},
        {"online_enabled", lua_online_enabled}, {"steam_enabled", lua_steam_enabled},
        {"host_steam_enabled", lua_host_steam_enabled}, {"show_names", lua_show_names},
        {"show_party_hud", lua_show_party_hud}, {"retry_steam", lua_retry_steam},
        {"transport_info", lua_transport_info}, {"take_pending_steam_join", lua_take_pending_steam_join},
        {"status", lua_status}, {"character_status", lua_character_status},
        {"select_character", lua_select_character}, {"factions", lua_factions},
        {"world_rows_status", lua_world_rows_status}, {"world_join_status", lua_world_join_status},
        {"id_lease_status", lua_id_lease_status}, {"is_peering", lua_is_peering},
        {"is_host", lua_is_host}, {"is_guest", lua_is_guest},
        {"touch_world_mdata", lua_touch_world_mdata},
        {"notify_logic_section", lua_notify_logic_section},
        {"notify_task_update", lua_notify_task_update},
        {"notify_forced_task", lua_notify_forced_task},
        {"nickname", lua_nickname},
        {"set_nickname", lua_set_nickname},
        {"peer_nickname", lua_peer_nickname},
        {"utf8_to_ui", lua_utf8_to_ui},
        {"error_key", lua_error_key},
        {"consume_error", lua_consume_error},
        {"send_chat", lua_send_chat},
        {"take_chat", lua_take_chat},
        {"request_save", lua_request_save},
        {"request_load_last_save", lua_request_load_last_save},
        {"set_net_sim", lua_set_net_sim},
        {"net_sim_status", lua_net_sim_status},
        {"peer_db_count", lua_peer_db_count},
        {"peer_restore_status", lua_peer_restore_status},
        {"is_returning_peer", lua_is_returning_peer},
        {"flush_peer_state", lua_flush_peer_state},
        {"last_host_saved", lua_last_host_saved},
        {"request_level_change", lua_request_level_change},
        {"connected_count", lua_connected_count},
        {"roster", lua_roster},
        {"remote_players", lua_remote_players},
        {"avatar_status", lua_avatar_status}, {nullptr, nullptr}};
    luaL_register(lua, "xrrazom_lan", methods);
    lua_pop(lua, 1);
}

void poll_lan()
{
    sync_runtime_settings();
    if (!cli_connect_checked && xrr_online_enabled() && Core.Params)
    {
        cli_connect_checked = true;
        if (auto target = parse_steam_connect_arg(Core.Params))
        {
            pending_steam_join = *target;
            Msg("[xrRazom] Detected command-line Steam +connect %llu",
                static_cast<unsigned long long>(*target));
        }
    }
    if (steam_transport && session.state() == LanSession::State::idle)
    {
        std::vector<TransportStatusEvent> ignored;
        steam_transport->poll(ignored);
    }
    if (steam_transport)
    {
        if (auto join_id = steam_transport->take_pending_steam_join())
        {
            pending_steam_join = *join_id;
            Msg("[xrRazom] Steam overlay join requested -> host=%llu",
                static_cast<unsigned long long>(*join_id));
        }
    }
    session.poll();
    sync_world_join();
    log_status();
    log_character_status();
}

void close_lan()
{
    const bool was_host_or_idle = session.is_host() || session.state() == LanSession::State::idle;
    if (steam_transport)
        steam_transport->clear_rich_presence();
    session.stop();
    reset_join_state();
    if (!was_host_or_idle)
        host_peer_db.clear();
    log_status();
    log_character_status();
}

void shutdown_lan()
{
    close_lan();
    if (steam_transport)
    {
        session.attach_external_transport(nullptr);
        steam_transport.reset();
    }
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
    peer_preserving_session = false;
    peer_awaiting_transition_boot = false;
    peer_start_dispatched = false;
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

bool is_lan_guest()
{
    return !session.is_host() &&
        (session.state() == LanSession::State::connected || peer_boot_active || peer_world_built);
}

bool is_preserving_session_across_unload()
{
    return session.state() == LanSession::State::connected &&
        (session.is_host() ? host_preserving_session : peer_preserving_session);
}

void on_local_weapon_reload(const CWeapon& weapon, WeaponStateEdge edge)
{
    if (!player_sync_active())
        return;

    edge.player_id = session.local_player_id();
    if (auto equipped = sample_local_player_equipped(edge.player_id, &weapon);
        equipped && send_equipped_if_changed(std::move(*equipped)))
        session.send_weapon_state_edge(edge);
}

void on_host_avatar_hit(std::uint16_t avatar_id, const SHit& hit)
{
    if (!session.is_host() || session.state() != LanSession::State::connected ||
        avatar_id == no_entity_id || hit.whoID == avatar_id)
        return;
    HostPeerRuntime* target_peer = nullptr;
    for (auto& [id, p] : host_peers)
    {
        if (p.saw_peer_live && p.avatar_id == avatar_id)
        {
            target_peer = &p;
            break;
        }
    }
    if (!target_peer || target_peer->pending_avatar_hits.size() >= max_buffered_host_avatar_hits)
        return;
    if (static_cast<std::uint32_t>(hit.hit_type) >= static_cast<std::uint32_t>(ALife::eHitTypeMax) ||
        !std::isfinite(hit.power) || hit.power <= 0.f)
        return;

    Fvector dir = hit.dir;
    if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) || dir.square_magnitude() <= 1e-8f)
        dir.set(0.f, 0.f, 1.f);
    else
        dir.normalize();

    const bool pos_ok = std::isfinite(hit.p_in_bone_space.x) &&
        std::isfinite(hit.p_in_bone_space.y) && std::isfinite(hit.p_in_bone_space.z);
    CreatureHit wire;
    wire.entity_id = hit.whoID;
    wire.bone_id = hit.boneID;
    wire.hit_type = static_cast<std::uint16_t>(hit.hit_type);
    wire.power = std::clamp(hit.power, 0.f, max_creature_hit_power);
    wire.impulse = std::isfinite(hit.impulse) ? std::clamp(hit.impulse, 0.f, max_creature_hit_impulse) : 0.f;
    wire.dir = {dir.x, dir.y, dir.z};
    wire.pos_in_bone = pos_ok
        ? CreatureVec3{hit.p_in_bone_space.x, hit.p_in_bone_space.y, hit.p_in_bone_space.z}
        : CreatureVec3{};
    wire.armor_piercing = std::isfinite(hit.armor_piercing)
        ? std::clamp(hit.armor_piercing, 0.f, max_creature_hit_ap) : 0.f;
    wire.aim_bullet = hit.aim_bullet;
    target_peer->pending_avatar_hits.push_back(wire);
}

void tick_level()
{
    if (session.state() != LanSession::State::connected || !local_actor_ready())
    {
        refresh_guest_switch_view(std::span<const std::uint16_t>{});
        return;
    }
    if (!tick_world_fixtures())
        return;
    if (!tick_item_sync())
        return;
    if (!tick_creature_sync())
        return;

    pump_incoming_chats();

    if (!session.is_host())
    {
        if (auto roster = session.take_player_roster())
        {
            current_roster = std::move(roster->entries);
            std::unordered_set<std::uint64_t> active_remote_ids;
            for (const auto& entry : current_roster)
            {
                if (entry.player_id == session.local_player_id())
                    continue;
                active_remote_ids.insert(entry.player_id);
                auto& rp = remote_players[entry.player_id];
                rp.player_id = entry.player_id;
                rp.nickname = entry.nickname;
                rp.faction = entry.faction;
                rp.is_host = entry.is_host;
            }
            for (auto it = remote_players.begin(); it != remote_players.end();)
            {
                if (!active_remote_ids.contains(it->first))
                {
                    if (it->second.avatar_id != no_entity_id)
                        despawn_peer_avatar(it->second.avatar_id);
                    Msg("[xrRazom] GUEST: Remote peer '%s' left, despawned avatar=%u",
                        it->second.nickname.c_str(), u32(it->second.avatar_id));
                    it = remote_players.erase(it);
                }
                else
                    ++it;
            }
        }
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
            join_bulk_received = true;
        if (auto prog = session.take_peer_progress())
            apply_local_peer_progress(*prog);
        if (auto inv = session.take_peer_inventory_restore())
        {
            begin_local_peer_inventory_restore(*inv, peer_leases);
            peer_inventory_restore_started = true;
            peer_restore_done = false;
            returning_restore_wait_ms = 0;
        }
        if (!peer_restore_done)
            peer_restore_done = tick_local_peer_inventory_restore(current_time_delta_ms());
        if (join_bulk_received && !peer_live_sent && !session.next_creature_edge())
        {
            bool restore_ready = peer_restore_done;
            if (session.is_returning_peer() && !peer_inventory_restore_started)
            {
                returning_restore_wait_ms += current_time_delta_ms();
                restore_ready = returning_restore_wait_ms >= returning_restore_gate_timeout_ms;
            }
            if (restore_ready && session.send_peer_live())
            {
                peer_live_sent = true;
                set_env_sync_active(true);
                set_world_sync_active(true);
                Msg("[xrRazom] GUEST: JOIN_BULK_COMPLETE received, PEER_LIVE sent (returning=%d)",
                    int(session.is_returning_peer()));
                send_local_player_seed();
            }
        }
    }
    else
    {
        for (const auto& ready : session.take_client_readies())
        {
            auto& peer = host_peers[ready.player_id];
            peer.peer_id = ready.player_id;
            if (peer.saw_client_ready)
                continue;
            peer.saw_client_ready = true;
            if (peer.avatar_id != no_entity_id)
            {
                despawn_peer_avatar(peer.avatar_id);
                peer.avatar_id = no_entity_id;
            }
            const std::string peer_nick = peer.nickname.empty() ? std::string("Guest") : peer.nickname;
            const bool is_ret = [&]()
            {
                for (const auto& snap : session.connected_peers())
                    if (snap.peer_id == ready.player_id)
                        return snap.returning_peer;
                return false;
            }();
            peer.avatar_id = spawn_peer_avatar(ready.pos, ready.lvid, ready.gvid, ready.visual, peer_nick);
            Msg("[xrRazom] HOST: CLIENT_READY received id=%llu nick=%s avatar_id=%u returning=%d",
                static_cast<unsigned long long>(ready.player_id), peer_nick.c_str(), u32(peer.avatar_id), int(is_ret));

            PeerRecord* rec = host_peer_db.find_for_peer(ready.player_id, peer_nick);
            if (!rec)
            {
                PeerRecord created{
                    .nickname = peer_nick,
                    .last_player_id = ready.player_id,
                    .faction = ready.faction.empty() ? peer.faction : ready.faction,
                    .visual = ready.visual,
                    .level_name = current_level_name_str(),
                    .lvid = ready.lvid,
                    .gvid = ready.gvid,
                    .pos = ready.pos,
                    .yaw = 0.f,
                    .health = 1.f,
                    .progress = {0, ready.rank, ready.reputation},
                };
                host_peer_db.upsert(std::move(created));
            }
            else
            {
                rec->last_player_id = ready.player_id;
                if (valid_peer_nickname(peer_nick) &&
                    normalize_peer_key(rec->nickname) != normalize_peer_key(peer_nick))
                {
                    Msg("[xrRazom] HOST: Synced peer nickname for id=%llu: '%s' -> '%s'",
                        static_cast<unsigned long long>(ready.player_id), rec->nickname.c_str(), peer_nick.c_str());
                    rec->nickname = peer_nick;
                }
                if (is_ret)
                {
                    session.send_peer_progress_to(ready.player_id, rec->progress);
                    session.send_peer_inventory_restore_to(ready.player_id, snapshot_from_record(*rec));
                    Msg("[xrRazom] HOST: Sent returning peer restore for '%s' (money=%d items=%zu)",
                        rec->nickname.c_str(), rec->progress.money, rec->items.size());
                }
            }

            send_local_player_seed_to(ready.player_id);
            send_existing_peers_seed_to(ready.player_id);

            start_host_creature_tracking();
            auto online_cids = snapshot_host_online_creature_ids();
            peer.creature_seed_queue.assign(online_cids.begin(), online_cids.end());
            Msg("[xrRazom] Queued %zu online creatures for joining peer '%s'",
                peer.creature_seed_queue.size(), peer_nick.c_str());

            if (!host_env_sync_active)
            {
                set_env_sync_active(true);
                host_env_sync_active = true;
            }
            for (const auto& batch : capture_host_info_portion_batches())
                session.send_info_portions_to(ready.player_id, batch);
            if (auto sync = sample_host_time_sync(true, Device.dwTimeGlobal))
                session.send_time_sync_to(ready.player_id, *sync);
            if (auto weather = sample_host_weather_sync(true))
                session.send_weather_sync_to(ready.player_id, *weather);

            if (!host_world_sync_active)
            {
                set_world_sync_active(true);
                host_world_sync_active = true;
                auto manifest = query_world_mdata_manifest();
                world_mdata_rotator.set_manifest(manifest);
                for (const auto& key : manifest)
                    if (auto blob = encode_host_world_mdata_key(key))
                        world_mdata_rotator.seed_cache(key, std::move(*blob));
            }
            for (const auto& bulk : capture_host_interactables())
                session.send_join_interactables_to(ready.player_id, bulk);
            for (const auto& logic : capture_host_logic_sections())
                session.send_logic_section_to(ready.player_id, logic);
            for (const auto& bulk : capture_host_task_bulks())
                session.send_join_task_bulk_to(ready.player_id, bulk);

            broadcast_player_roster();
        }
        for (const auto live_id : session.take_peer_lives())
        {
            if (auto it = host_peers.find(live_id); it != host_peers.end())
            {
                it->second.saw_peer_live = true;
                Msg("[xrRazom] HOST: PEER_LIVE received id=%llu nick=%s",
                    static_cast<unsigned long long>(live_id), it->second.nickname.c_str());
                broadcast_player_roster();
            }
        }
    }

    for (const auto& state : session.take_player_states())
    {
        if (session.is_host())
        {
            auto it = host_peers.find(state.player_id);
            if (it == host_peers.end())
                continue;
            auto& peer = it->second;
            peer.last_state = state;
            if (peer.avatar_id != no_entity_id && !apply_peer_avatar_state(peer.avatar_id, state))
                peer.deferred_avatar_state = state;
            if (peer.saw_peer_live)
            {
                if (auto* rec = host_peer_db.find_for_peer(peer.peer_id, peer.nickname))
                {
                    if (state.mask & ai_pos)
                    {
                        rec->pos = state.pos;
                        rec->level_name = current_level_name_str();
                        sync_peer_record_avatar_vertices(*rec, peer.avatar_id);
                    }
                    if (state.mask & ai_yaw)
                        rec->yaw = state.body_yaw;
                    if (state.mask & ai_health)
                        rec->health = state.health;
                }
            }
            session.send_player_state(state, false, state.player_id);
        }
        else
        {
            auto& rp = remote_players[state.player_id];
            rp.player_id = state.player_id;
            if (rp.nickname.empty())
            {
                if (state.player_id == session.peer_id())
                {
                    rp.is_host = true;
                    rp.nickname = session.peer_nickname().empty()
                        ? std::string("Host") : std::string(session.peer_nickname());
                }
                else
                {
                    rp.nickname = "Guest";
                }
            }
            if (rp.avatar_id == no_entity_id)
                rp.avatar_id = spawn_peer_avatar(state.pos, static_cast<std::uint32_t>(-1),
                                                 current_local_gvid(), "", rp.nickname);
            if (rp.avatar_id != no_entity_id && !apply_peer_avatar_state(rp.avatar_id, state))
                rp.deferred_state = state;
        }
    }

    if (session.is_host())
    {
        for (auto& [pid, peer] : host_peers)
        {
            if (peer.deferred_avatar_state && peer.avatar_id != no_entity_id &&
                apply_peer_avatar_state(peer.avatar_id, *peer.deferred_avatar_state))
                peer.deferred_avatar_state.reset();
        }
        for (const auto& action : session.take_player_actions())
        {
            const auto pid = action_player_id(action);
            auto it = host_peers.find(pid);
            if (it == host_peers.end())
                continue;
            auto& peer = it->second;
            if (const auto* eq = std::get_if<PlayerEquipped>(&action))
            {
                peer.last_equipped = *eq;
                if (peer_avatar_online(peer.avatar_id))
                    apply_peer_avatar_equipped(peer.avatar_id, *eq);
                session.send_player_equipped(*eq, pid);
            }
            else if (const auto* edge = std::get_if<WeaponStateEdge>(&action))
            {
                if (peer_avatar_online(peer.avatar_id))
                    apply_peer_avatar_weapon_state(peer.avatar_id, *edge);
                session.send_weapon_state_edge(*edge, pid);
            }
            else
            {
                peer.dead = true;
                if (peer_avatar_online(peer.avatar_id))
                    apply_peer_avatar_death(peer.avatar_id);
                session.send_player_died_for(pid, pid);
            }
        }
    }
    else
    {
        for (auto& [pid, rp] : remote_players)
        {
            if (rp.deferred_state && rp.avatar_id != no_entity_id &&
                apply_peer_avatar_state(rp.avatar_id, *rp.deferred_state))
                rp.deferred_state.reset();
        }
        for (const auto& action : session.take_player_actions())
        {
            const auto pid = action_player_id(action);
            if (pid == 0)
                continue;
            auto& rp = remote_players[pid];
            rp.player_id = pid;
            if (peer_avatar_online(rp.avatar_id))
            {
                for (const auto& queued : std::exchange(rp.deferred_actions, {}))
                    apply_remote_action(rp.avatar_id, queued);
                apply_remote_action(rp.avatar_id, action);
            }
            else
            {
                if (rp.deferred_actions.size() < 64)
                    rp.deferred_actions.push_back(action);
            }
        }
        for (auto& [pid, rp] : remote_players)
        {
            if (!rp.deferred_actions.empty() && peer_avatar_online(rp.avatar_id))
            {
                for (const auto& queued : std::exchange(rp.deferred_actions, {}))
                    apply_remote_action(rp.avatar_id, queued);
            }
        }
    }

    if (session.is_host())
    {
        if (any_host_peer_ready())
        {
            if (auto sync = sample_host_time_sync(false, Device.dwTimeGlobal))
                session.send_time_sync(*sync);
            weather_poll_accum_ms += current_time_delta_ms();
            if (weather_poll_accum_ms >= weather_poll_period_ms)
            {
                weather_poll_accum_ms %= weather_poll_period_ms;
                if (auto weather = sample_host_weather_sync(false))
                    session.send_weather_sync(*weather);
            }
            for (const auto& ev : session.take_peer_info_portion_events())
            {
                apply_remote_info_portion_event(ev.value);
                if (const auto* batch = std::get_if<InfoPortionBatch>(&ev.value))
                    session.send_info_portions(*batch, ev.peer_id);
                else if (const auto* disable = std::get_if<InfoPortionDisable>(&ev.value))
                    session.send_info_portion_disable(*disable, ev.peer_id);
            }
            for (const auto& ev : take_local_info_portion_events())
                send_info_portion_event(ev);
            for (const auto& ev : session.take_peer_interact_events())
            {
                apply_remote_interact(ev.value);
                session.send_interact(ev.value, ev.peer_id);
            }
            for (const auto& ev : session.take_peer_logic_sections())
            {
                apply_remote_logic_section(ev.value);
                session.send_logic_section(ev.value, ev.peer_id);
            }
            for (const auto& ev : session.take_peer_task_events())
            {
                apply_remote_task_event(ev.value, true);
                if (const auto* forced = std::get_if<ForcedTaskEvent>(&ev.value))
                    session.send_forced_task(*forced, ev.peer_id);
            }
            for (const auto& ev : take_local_interact_events())
                session.send_interact(ev);
            for (const auto& ev : take_local_logic_sections())
                session.send_logic_section(ev);
            for (const auto& ev : take_local_task_events())
                send_task_sync_event(ev);
        }
        std::vector<std::uint16_t> live_avatars;
        live_avatars.reserve(host_peers.size());
        for (const auto& [pid, peer] : host_peers)
            if (peer.saw_peer_live && peer.avatar_id != no_entity_id)
                live_avatars.push_back(peer.avatar_id);
        refresh_guest_switch_view(live_avatars);
        if (any_host_peer_live())
        {
            if (auto key = world_mdata_rotator.next_due_key(Device.dwTimeGlobal))
            {
                if (auto blob = encode_host_world_mdata_key(*key))
                {
                    if (auto entry = world_mdata_rotator.commit_if_changed(*key, std::move(*blob)))
                        session.send_world_mdata(*entry);
                }
            }
            const std::uint32_t creature_dt_ms = current_time_delta_ms();
            creature_state_accum_ms += creature_dt_ms;
            if (creature_state_accum_ms >= creature_state_period_ms)
            {
                creature_state_accum_ms %= creature_state_period_ms;
                for (const auto& bulk : sample_host_creature_states(creature_state_seq, Device.dwTimeGlobal))
                    session.send_creature_state_bulk(bulk);
            }
            creature_weapon_accum_ms += creature_dt_ms;
            if (creature_weapon_accum_ms >= creature_weapon_period_ms)
            {
                creature_weapon_accum_ms %= creature_weapon_period_ms;
                for (const auto& change : sample_host_creature_weapons())
                    session.send_creature_weapon_change(change);
            }
            for (const auto& hit : session.take_peer_npc_hits_from())
            {
                std::uint16_t av_id = no_entity_id;
                if (const auto it = host_peers.find(hit.peer_id); it != host_peers.end())
                    av_id = it->second.avatar_id;
                if (auto echo = apply_host_peer_npc_hit(hit.value, av_id))
                    session.send_peer_npc_hit_echo(*echo);
            }
            for (auto& [pid, peer] : host_peers)
            {
                for (const auto& hit : std::exchange(peer.pending_avatar_hits, {}))
                    session.send_npc_hit_peer_to(pid, hit);
            }
            for (const auto& prog : session.take_peer_progresses())
            {
                if (const auto it = host_peers.find(prog.peer_id); it != host_peers.end())
                    if (auto* rec = host_peer_db.find_for_peer(prog.peer_id, it->second.nickname))
                        rec->progress = prog.value;
            }
            for (auto& inv : session.take_player_inventories())
            {
                if (const auto it = host_peers.find(inv.peer_id); it != host_peers.end())
                {
                    if (auto* rec = host_peer_db.find_for_peer(inv.peer_id, it->second.nickname))
                    {
                        if (!inv.value.faction.empty())
                            rec->faction = inv.value.faction;
                        if (!inv.value.visual.empty())
                            rec->visual = inv.value.visual;
                        rec->active_slot = inv.value.active_slot;
                        rec->items = std::move(inv.value.items);
                    }
                }
            }
            for (const auto& entry : session.take_peer_name_changes())
            {
                const auto& change = entry.value;
                if (change.kind != NameChangeKind::request)
                    continue;
                auto it = host_peers.find(entry.peer_id);
                if (it == host_peers.end())
                    continue;
                const auto old_nick = it->second.nickname;
                const std::string new_key = normalize_peer_key(change.name);
                bool collision = false;
                for (const auto& [other_id, other_peer] : host_peers)
                {
                    if (other_id != entry.peer_id && !new_key.empty() &&
                        normalize_peer_key(other_peer.nickname) == new_key)
                    {
                        collision = true;
                        break;
                    }
                }
                if (collision)
                {
                    session.send_player_name_change_to(entry.peer_id, {NameChangeKind::reject, "Nickname already in use"});
                    continue;
                }
                const auto res = host_peer_db.rename_by_id(entry.peer_id, old_nick, change.name, session.local_nickname());
                if (res)
                {
                    session.set_peer_nickname(entry.peer_id, change.name);
                    it->second.nickname = change.name;
                    session.send_player_name_change_to(entry.peer_id, {NameChangeKind::notify, change.name});
                    broadcast_player_roster();
                    Msg("[xrRazom] HOST: Renamed peer '%s' -> '%s'", old_nick.c_str(), change.name.c_str());
                }
                else
                {
                    session.send_player_name_change_to(entry.peer_id, {NameChangeKind::reject, res.error()});
                }
            }
            if (auto save_req = session.take_peer_quicksave_request())
            {
                Msg("[xrRazom] HOST: Executing guest save request '%s'", save_req->save_name.c_str());
                if (save_req->save_name.empty())
                    Console->Execute("save");
                else
                    Console->Execute(("save " + save_req->save_name).c_str());
            }
            if (auto load_req = session.take_peer_load_last_save_request())
            {
                Msg("[xrRazom] HOST: Executing guest load request '%s'", load_req->save_name.c_str());
                if (load_req->save_name.empty())
                    Console->Execute("load_last_save");
                else
                    Console->Execute(("load " + load_req->save_name).c_str());
            }
            if (auto lvl_req = session.take_peer_level_request())
            {
                if (send_host_change_level_packet(*lvl_req))
                    Msg("[xrRazom] HOST: Executing guest level change request gvid=%u lvid=%u",
                        lvl_req->gvid, lvl_req->lvid);
            }
        }
    }
    else
    {
        if (auto sync = session.take_time_sync())
            apply_peer_time_sync(*sync);
        if (auto weather = session.take_weather_sync())
            apply_peer_weather_sync(*weather);
        for (const auto& ev : session.take_info_portion_events())
            apply_remote_info_portion_event(ev);
        if (peer_live_sent)
        {
            for (const auto& ev : take_local_info_portion_events())
                send_info_portion_event(ev);
        }
        for (const auto& ev : session.take_interact_events())
            apply_remote_interact(ev);
        if (peer_live_sent && Device.dwPrecacheFrame == 0)
        {
            for (const auto& ev : session.take_logic_sections())
                apply_remote_logic_section(ev);
            for (const auto& ev : session.take_task_events())
                apply_remote_task_event(ev, false);
        }
        if (peer_live_sent)
        {
            for (const auto& ev : take_local_interact_events())
                session.send_interact(ev);
            for (const auto& ev : take_local_logic_sections())
                session.send_logic_section(ev);
            for (const auto& ev : take_local_task_events())
                if (const auto* forced = std::get_if<ForcedTaskEvent>(&ev))
                    session.send_forced_task(*forced);
        }
        while (auto entry = session.take_world_mdata())
            apply_peer_world_mdata_key(entry->key, entry->blob);
        for (const auto& bulk : session.take_creature_state_bulks())
            apply_peer_creature_state_bulk(bulk);
        for (const auto& change : session.take_creature_weapon_changes())
            apply_peer_creature_weapon_change(change);
        for (const auto& echo : session.take_peer_npc_hit_echoes())
            apply_peer_npc_hit_echo(echo);
        std::uint16_t host_avatar_id = no_entity_id;
        if (const auto it = remote_players.find(session.peer_id()); it != remote_players.end())
            host_avatar_id = it->second.avatar_id;
        for (const auto& hit : session.take_npc_hit_peers())
            apply_peer_actor_hit(hit, host_avatar_id);
        if (peer_live_sent)
        {
            for (const auto& hit : take_pending_peer_npc_hits())
                session.send_peer_npc_hit(hit);
            for (const auto& change : session.take_player_name_changes())
            {
                if (change.kind == NameChangeKind::notify)
                {
                    persist_local_nickname(change.name);
                    Msg("[xrRazom] GUEST: Nickname changed to '%s'", change.name.c_str());
                }
                else if (change.kind == NameChangeKind::reject)
                {
                    Msg("![xrRazom] GUEST: Nickname change rejected: %s", change.name.c_str());
                }
            }
            if (auto saved = session.take_host_game_saved())
            {
                last_host_saved_name = saved->save_name;
                Msg("[xrRazom] GUEST: Host saved game '%s'", saved->save_name.c_str());
                show_guest_game_saved_notification(saved->save_name);
            }
            const bool forced_inv = session.take_request_inventory();
            peer_persist_accum_ms += current_time_delta_ms();
            if (forced_inv || peer_persist_accum_ms >= peer_persist_period_ms)
            {
                peer_persist_accum_ms = 0;
                if (auto prog = capture_local_peer_progress())
                {
                    if (forced_inv || last_sent_progress != prog)
                    {
                        if (session.send_peer_progress(*prog))
                            last_sent_progress = *prog;
                    }
                }
                if (auto inv = capture_local_peer_inventory())
                {
                    if (forced_inv || last_sent_inventory != inv)
                    {
                        if (session.send_player_inventory(*inv))
                            last_sent_inventory = std::move(*inv);
                    }
                }
            }
        }
        tick_creature_mirror_interpolation(current_time_delta_ms());
    }

    if (player_sync_active())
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
                send_equipped_if_changed(std::move(*eq));
        }
    }
}

u16 draw_leased_id()
{
    // Guest-local spawns during the world build (level-load scripts) must also use host leases:
    // host creature IDs are absent from WORLD_ROWS and look free to the local generator.
    if (session.is_host() || session.state() != LanSession::State::connected || !(peer_world_built || peer_boot_active))
        return no_entity_id;
    const auto result = peer_leases.draw(current_device_frame());
    if (!result.id && !std::exchange(lease_exhausted_warned, true))
        Msg("![xrRazom] Guest ID lease pool exhausted; falling back to the local ID generator (may collide with host IDs)");
    if (result.refill_wanted > 0)
        session.send_lease_refill(result.refill_wanted);
    return result.id.value_or(no_entity_id);
}

void on_level_unload()
{
    reset_avatar_state();
    host_world_tracking_active = false;
    host_env_sync_active = false;
    host_world_sync_active = false;
    reset_creature_sync();
    creature_destroy_deadline.reset();
    reset_fixture_sync();
    fixture_destroy_deadline.reset();
    reset_item_sync();
    item_destroy_deadline.reset();
    item_intent_retry_deadline.reset();
    reset_env_sync();
    weather_poll_accum_ms = 0;
    reset_world_sync();
    release_host_leases(host_leases);
    clear_peer_lease_pool(peer_leases);
    world_mdata_rotator.reset();
    creature_state_accum_ms = 0;
    creature_weapon_accum_ms = 0;
    creature_state_seq = 0;
    lease_exhausted_warned = false;
    clear_sleeping_peer_id_tracking();
}

void on_host_change_level(u16 dest_gvid, u32 dest_lvid, const Fvector& dest_pos, float dest_yaw)
{
    if (!session.is_host() || session.state() != LanSession::State::connected)
        return;
    const std::string dest_level = lookup_level_name_for_gvid(dest_gvid);
    const auto snaps = session.connected_peers();
    for (const auto& snap : snaps)
    {
        if (auto* rec = host_peer_db.find_for_peer(snap.peer_id, snap.nickname))
        {
            if (!dest_level.empty())
                rec->level_name = dest_level;
            rec->gvid = dest_gvid;
            rec->lvid = dest_lvid;
            rec->pos = {dest_pos.x, dest_pos.y, dest_pos.z};
            rec->yaw = dest_yaw;
        }
    }
    host_preserving_session = true;
    host_world_load_pending = true;
    on_level_unload();
    for (const auto& snap : snaps)
        session.set_returning_peer(snap.peer_id, host_peer_db.find_for_peer(snap.peer_id, snap.nickname) != nullptr);
    session.send_session_reset(SessionResetKind::level_transition);
    Msg("[xrRazom] HOST: Transitioning to %s, SESSION_RESET sent",
        dest_level.empty() ? "?" : dest_level.c_str());
}

void on_host_load_game()
{
    if (!session.is_host() || session.state() != LanSession::State::connected || host_preserving_session)
        return;
    host_preserving_session = true;
    host_world_load_pending = true;
    on_level_unload();
    session.send_session_reset(SessionResetKind::save_load);
    Msg("[xrRazom] HOST: Loading save, SESSION_RESET sent");
}

void on_host_quick_load_begin()
{
    if (!session.is_host() || session.state() != LanSession::State::connected || host_preserving_session)
        return;
    host_preserving_session = true;
    host_world_load_pending = true;
    on_level_unload();
    session.send_session_reset(SessionResetKind::save_load);
    Msg("[xrRazom] HOST: Quick-loading save, SESSION_RESET sent");
}

bool request_guest_level_change(u16 dest_gvid, u32 dest_lvid, const Fvector& dest_pos, const Fvector& dest_angles)
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
        return false;
    PeerLevelRequest req{
        .gvid = dest_gvid,
        .lvid = dest_lvid,
        .x = dest_pos.x,
        .y = dest_pos.y,
        .z = dest_pos.z,
        .yaw = dest_angles.y,
    };
    const bool ok = session.send_peer_level_request(req);
    if (ok)
        Msg("[xrRazom] GUEST: Sent PEER_LEVEL_REQUEST gvid=%u lvid=%u", req.gvid, req.lvid);
    return ok;
}

bool request_guest_save(const char* save_name)
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
        return false;
    if (auto prog = capture_local_peer_progress())
    {
        if (session.send_peer_progress(*prog))
            last_sent_progress = *prog;
    }
    if (auto inv = capture_local_peer_inventory())
    {
        if (session.send_player_inventory(*inv))
            last_sent_inventory = std::move(*inv);
    }
    std::string name = save_name ? save_name : "";
    const bool ok = session.send_peer_quicksave_request({name});
    if (ok)
        Msg("[xrRazom] GUEST: Sent PEER_QUICKSAVE_REQUEST '%s'", name.c_str());
    else
        Msg("![xrRazom] GUEST: Invalid or rejected save request '%s'", name.c_str());
    return ok;
}

bool request_guest_load_last_save(const char* save_name)
{
    if (session.is_host() || session.state() != LanSession::State::connected || !peer_live_sent)
        return false;
    std::string name = save_name ? save_name : "";
    const bool ok = session.send_peer_load_last_save_request({name});
    if (ok)
        Msg("[xrRazom] GUEST: Sent PEER_LOAD_LAST_SAVE_REQUEST '%s'", name.c_str());
    else
        Msg("![xrRazom] GUEST: Invalid or rejected load request '%s'", name.c_str());
    return ok;
}

void on_alife_before_save()
{
    if (is_lan_guest())
        return;
    if (host_peer_db.empty() && session.state() != LanSession::State::connected)
        return;
    if (host_peer_db.world_uid() == 0)
    {
        std::uint64_t uid = get_mdata_world_uid();
        if (!uid)
            uid = generate_world_uid();
        host_peer_db.set_world_uid(uid);
    }
    set_mdata_world_uid(host_peer_db.world_uid());
    if (const std::uint32_t crc = current_content_world_crc())
        host_peer_db.set_world_crc(crc);
}

void on_alife_after_save(const char* scop_path)
{
    if (is_lan_guest() || !scop_path || !*scop_path || host_peer_db.empty())
        return;
    if (host_peer_db.world_uid() == 0)
    {
        std::uint64_t uid = get_mdata_world_uid();
        if (!uid)
            uid = generate_world_uid();
        host_peer_db.set_world_uid(uid);
    }
    if (host_peer_db.world_crc() == 0)
        host_peer_db.set_world_crc(current_content_world_crc());
    save_peer_db_file(host_peer_db, scop_path);
    if (session.is_host() && session.state() == LanSession::State::connected &&
        (any_host_peer_live() || host_preserving_session))
    {
        std::string_view stem(scop_path);
        if (const auto slash = stem.find_last_of("/\\"); slash != std::string_view::npos)
            stem.remove_prefix(slash + 1);
        if (stem.size() > 5 && stem.substr(stem.size() - 5) == ".scop")
            stem.remove_suffix(5);
        if (!stem.empty())
            session.send_host_game_saved({std::string(stem)});
    }
}

void on_alife_ids_restored(const char* scop_path, xrServer& server)
{
    if (is_lan_guest())
        return;
    // The old level can still be active when the transition request is handled.
    host_world_load_pending = false;
    host_peer_db.clear();
    clear_sleeping_peer_id_tracking();
    if (!scop_path || !*scop_path)
        return;
    const std::uint64_t uid = get_mdata_world_uid();
    const std::uint32_t world_crc = current_content_world_crc();
    if (auto loaded = load_peer_db_file(scop_path, uid, world_crc))
    {
        host_peer_db = std::move(*loaded);
        reserve_sleeping_peer_ids(server, host_peer_db);
    }
    if (session.is_host() && session.state() == LanSession::State::connected)
    {
        for (const auto& snap : session.connected_peers())
        {
            const bool has_rec = host_peer_db.find_for_peer(snap.peer_id, snap.nickname) != nullptr;
            session.set_returning_peer(snap.peer_id, has_rec);
            Msg("[xrRazom] HOST: Save restored with connected peer '%s' (returning=%d)",
                snap.nickname.c_str(), int(has_rec));
        }
    }
}

void on_alife_new_game()
{
    host_world_load_pending = false;
    host_peer_db.clear();
    clear_sleeping_peer_id_tracking();
}
}
