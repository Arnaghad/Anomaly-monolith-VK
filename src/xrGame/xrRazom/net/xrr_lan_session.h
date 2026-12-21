#pragma once

#include "xrr_handshake.h"
#include "xrr_transport.h"
#include "../core/xrr_id_space.h"
#include "../mirror/xrr_creature_wire.h"
#include "../player/xrr_peer_db.h"
#include "../player/xrr_player_wire.h"
#include "../sync/xrr_creation_rows.h"
#include "../sync/xrr_env_wire.h"
#include "../sync/xrr_item_wire.h"
#include "../sync/xrr_world_join.h"
#include "../sync/xrr_world_mdata.h"
#include "../sync/xrr_world_rows.h"
#include "../sync/xrr_world_sync_wire.h"

#include <chrono>
#include <deque>
#include <functional>
#include <memory>

namespace xrr
{
inline constexpr std::string_view lobby_factions[]{
    "stalker", "bandit", "csky", "dolg", "freedom", "killer", "army", "ecolog", "monolith",
};

inline constexpr std::size_t max_lan_peers = 8;

template <typename T>
struct FromPeer
{
    std::uint64_t peer_id = 0;
    T value;

    bool operator==(const FromPeer&) const = default;
};

using NetSimConfig = TransportNetSim;

// Owned and pumped by one thread. Host supports up to max_lan_peers concurrent guests;
// guest maintains a single connection to the host.
class LanSession
{
public:
    enum class State { idle, listening, connecting, checking, connected };
    enum class CharacterState { unavailable, choosing, submitting, selected };
    enum class WorldRowsState { waiting, sending, sent, receiving, received };

    struct PeerSnapshot
    {
        std::uint64_t peer_id = 0;
        std::string nickname;
        std::string faction;
        CharacterState character_state = CharacterState::unavailable;
        WorldRowsState world_rows_state = WorldRowsState::waiting;
        bool returning_peer = false;
    };

    LanSession() = default;
    ~LanSession();
    LanSession(const LanSession&) = delete;
    LanSession& operator=(const LanSession&) = delete;

    void attach_external_transport(ITransport* transport);
    bool host(std::string_view address, const Hello& hello);
    bool join(std::string_view address, const Hello& hello);
    bool host_steam(const Hello& hello, int virtual_port = 0);
    bool join_steam(std::uint64_t host_steam64, const Hello& hello, int virtual_port = 0);
    void set_max_peers(std::size_t max_peers);
    std::size_t max_peers() const { return max_peers_; }
    TransportMode active_transport_mode() const;
    bool is_p2p_session() const { return p2p_session_; }
    void set_returning_peer_lookup(
        std::function<std::optional<std::string>(std::uint64_t player_id, std::string_view nickname)> lookup);
    bool select_character(std::string_view faction);

    // Multi-peer host queries & lifecycle.
    std::vector<PeerSnapshot> connected_peers() const;
    std::size_t connected_peer_count() const;
    std::vector<std::uint64_t> take_disconnected_peers();
    void set_peer_nickname(std::uint64_t peer_id, std::string_view nickname);
    void set_returning_peer(std::uint64_t peer_id, bool returning);

    // Roster broadcast (host -> connected peers).
    bool send_player_roster(const PlayerRoster& roster);
    bool send_player_roster_to(std::uint64_t peer_id, const PlayerRoster& roster);
    std::optional<PlayerRoster> take_player_roster();

    // Directed sends (host -> specific peer_id).
    bool send_world_join_to(std::uint64_t peer_id, const LoadLevelTarget& target, PackedWorldRows cut,
                            const WorldCreateBundle& create);
    bool send_lease_grant_to(std::uint64_t peer_id, std::span<const std::uint16_t> ids);
    bool send_join_bulk_complete_to(std::uint64_t peer_id);
    bool send_peer_inventory_restore_to(std::uint64_t peer_id, const PeerInventorySnapshot& snapshot);
    bool send_request_inventory_to(std::uint64_t peer_id);
    bool send_player_name_change_to(std::uint64_t peer_id, const PlayerNameChange& change);
    bool send_npc_hit_peer_to(std::uint64_t peer_id, const CreatureHit& hit);
    bool send_creature_edge_to(std::uint64_t peer_id, const CreatureEdge& edge);
    bool send_item_move_to(std::uint64_t peer_id, const ItemMove& move);
    bool send_item_remove_to(std::uint64_t peer_id, const ItemRemove& remove);
    bool send_item_state_to(std::uint64_t peer_id, const ItemState& state);
    bool send_join_interactables_to(std::uint64_t peer_id, const JoinInteractables& bulk);
    bool send_logic_section_to(std::uint64_t peer_id, const LogicSectionEvent& event);
    bool send_join_task_bulk_to(std::uint64_t peer_id, const JoinTaskBulk& bulk);
    bool send_info_portions_to(std::uint64_t peer_id, const InfoPortionBatch& batch);
    bool send_world_mdata_to(std::uint64_t peer_id, const WorldMDataEntry& entry);
    bool send_time_sync_to(std::uint64_t peer_id, const TimeSync& sync);
    bool send_weather_sync_to(std::uint64_t peer_id, const WeatherSync& sync);
    bool send_player_state_to(std::uint64_t peer_id, const PlayerState& state, bool reliable = false);
    bool send_player_equipped_to(std::uint64_t peer_id, const PlayerEquipped& equipped);
    bool send_weapon_state_edge_to(std::uint64_t peer_id, const WeaponStateEdge& edge);
    bool send_player_died_to(std::uint64_t peer_id, std::uint64_t dead_player_id);
    bool send_peer_progress_to(std::uint64_t peer_id, const PeerProgress& progress);

    // Broadcast / single-peer sends (host broadcasts to ready peers unless exclude_peer_id matches).
    bool send_world_rows(PackedWorldRows cut);
    bool send_world_join(const LoadLevelTarget& target, PackedWorldRows cut, const WorldCreateBundle& create);
    bool send_fixture_delta(const WorldFixtureDelta& delta);
    bool send_creature_edge(const CreatureEdge& edge);
    bool send_creature_state_bulk(const CreatureStateBulk& bulk);
    bool send_creature_weapon_change(const CreatureWeaponChange& change);
    bool send_peer_npc_hit(const CreatureHit& hit);
    bool send_peer_npc_hit_echo(const CreatureHitEcho& echo, std::uint64_t exclude_peer_id = 0);
    bool send_npc_hit_peer(const CreatureHit& hit);
    bool send_item_intent(const ItemIntent& intent);
    bool send_item_spawn(const ItemSpawn& spawn, std::uint64_t exclude_peer_id = 0);
    bool send_item_move(const ItemMove& move, std::uint64_t exclude_peer_id = 0);
    bool send_item_remove(const ItemRemove& remove, std::uint64_t exclude_peer_id = 0);
    bool send_item_state(const ItemState& state, std::uint64_t exclude_peer_id = 0);
    bool send_time_sync(const TimeSync& sync);
    bool send_weather_sync(const WeatherSync& sync);
    bool send_info_portions(const InfoPortionBatch& batch, std::uint64_t exclude_peer_id = 0);
    bool send_info_portion_disable(const InfoPortionDisable& disable, std::uint64_t exclude_peer_id = 0);
    bool send_join_interactables(const JoinInteractables& bulk);
    bool send_interact(const InteractEvent& event, std::uint64_t exclude_peer_id = 0);
    bool send_logic_section(const LogicSectionEvent& event, std::uint64_t exclude_peer_id = 0);
    bool send_join_task_bulk(const JoinTaskBulk& bulk);
    bool send_task_update(const TaskUpdate& update);
    bool send_forced_task(const ForcedTaskEvent& event, std::uint64_t exclude_peer_id = 0);
    bool send_world_mdata(const WorldMDataEntry& entry);
    bool send_lease_grant(std::span<const std::uint16_t> ids);
    bool send_lease_refill(std::uint16_t wanted);
    bool send_client_ready(const ClientReady& ready);
    bool send_join_bulk_complete();
    bool send_peer_live();
    bool send_player_state(const PlayerState& state, bool reliable = false, std::uint64_t exclude_peer_id = 0);
    bool send_player_equipped(const PlayerEquipped& equipped, std::uint64_t exclude_peer_id = 0);
    bool send_weapon_state_edge(const WeaponStateEdge& edge, std::uint64_t exclude_peer_id = 0);
    bool send_player_died();
    bool send_player_died_for(std::uint64_t dead_player_id, std::uint64_t exclude_peer_id = 0);
    bool send_peer_progress(const PeerProgress& progress);
    bool send_player_inventory(const PeerInventorySnapshot& snapshot);
    bool send_request_inventory();
    bool send_peer_inventory_restore(const PeerInventorySnapshot& snapshot);
    bool send_player_name_change(const PlayerNameChange& change);
    bool send_player_chat(const PlayerChat& chat, std::uint64_t exclude_peer_id = 0);
    bool send_session_reset(SessionResetKind kind);
    bool send_peer_level_request(const PeerLevelRequest& req);
    bool send_peer_quicksave_request(const PeerSaveRequest& req);
    bool send_peer_load_last_save_request(const PeerLoadRequest& req);
    bool send_host_game_saved(const HostGameSaved& saved);

    // Multi-peer tagged receivers.
    std::vector<ClientReady> take_client_readies();
    std::vector<std::uint64_t> take_peer_lives();
    std::vector<IdLeaseRefill> take_lease_refills();
    std::vector<FromPeer<PeerProgress>> take_peer_progresses();
    std::vector<FromPeer<PeerInventorySnapshot>> take_player_inventories();
    std::vector<FromPeer<PlayerNameChange>> take_peer_name_changes();
    std::vector<FromPeer<CreatureHit>> take_peer_npc_hits_from();
    const FromPeer<ItemIntent>* next_peer_item_intent() const;
    std::vector<FromPeer<InfoPortionEvent>> take_peer_info_portion_events();
    std::vector<FromPeer<InteractEvent>> take_peer_interact_events();
    std::vector<FromPeer<LogicSectionEvent>> take_peer_logic_sections();
    std::vector<FromPeer<TaskSyncEvent>> take_peer_task_events();

    // Legacy / single-peer compatible receivers.
    std::optional<LoadLevelTarget> take_load_level();
    std::optional<PackedWorldRows> take_world_rows();
    std::optional<WorldCreateBundle> take_world_create();
    const WorldFixtureDelta* next_fixture_delta() const;
    void pop_fixture_delta();
    const CreatureEdge* next_creature_edge() const;
    void pop_creature_edge();
    std::vector<CreatureStateBulk> take_creature_state_bulks();
    std::vector<CreatureWeaponChange> take_creature_weapon_changes();
    std::vector<CreatureHit> take_peer_npc_hits();
    std::vector<CreatureHitEcho> take_peer_npc_hit_echoes();
    std::vector<CreatureHit> take_npc_hit_peers();
    const ItemIntent* next_item_intent() const;
    void pop_item_intent();
    const HostItemEvent* next_item_event() const;
    void pop_item_event();
    std::optional<TimeSync> take_time_sync();
    std::optional<WeatherSync> take_weather_sync();
    std::vector<InfoPortionEvent> take_info_portion_events();
    std::vector<InteractEvent> take_interact_events();
    std::vector<LogicSectionEvent> take_logic_sections();
    std::vector<TaskSyncEvent> take_task_events();
    std::optional<WorldMDataEntry> take_world_mdata();
    std::optional<IdLeaseRefill> take_lease_refill();
    std::optional<std::vector<std::uint16_t>> take_lease_grant();
    std::optional<ClientReady> take_client_ready();
    bool take_join_bulk_complete();
    bool take_peer_live();
    std::vector<PlayerState> take_player_states();
    std::vector<PlayerAction> take_player_actions();
    std::optional<PeerProgress> take_peer_progress();
    std::optional<PeerInventorySnapshot> take_player_inventory();
    bool take_request_inventory();
    std::optional<PeerInventorySnapshot> take_peer_inventory_restore();
    std::vector<PlayerNameChange> take_player_name_changes();
    std::vector<PlayerChat> take_player_chats();
    std::optional<SessionResetKind> take_session_reset();
    std::optional<PeerLevelRequest> take_peer_level_request();
    std::optional<PeerSaveRequest> take_peer_quicksave_request();
    std::optional<PeerLoadRequest> take_peer_load_last_save_request();
    std::optional<HostGameSaved> take_host_game_saved();

    void fail_world_rows(std::string_view reason);
    void fail_world_fixtures(std::string_view reason);
    void fail_creature_sync(std::string_view reason);
    void fail_item_sync(std::string_view reason);
    void fail_env_sync(std::string_view reason);
    bool set_net_sim(const NetSimConfig& cfg);
    const NetSimConfig& net_sim() const { return net_sim_; }
    void stop();
    void poll();

    State state() const { return state_; }
    CharacterState character_state() const;
    WorldRowsState world_rows_state() const;
    std::uint64_t peer_id() const;
    std::uint64_t local_player_id() const { return local_hello_.player_id; }
    std::string_view local_nickname() const { return local_hello_.nickname; }
    std::string_view peer_nickname() const;
    void set_peer_nickname(std::string_view nickname);
    bool is_returning_peer() const;
    void set_returning_peer(bool returning);
    std::string_view faction() const;
    bool is_host() const { return listener_ != invalid_listen_handle; }
    std::string_view error() const { return error_; }
    std::string_view error_key() const { return error_key_; }
    const std::optional<HelloModsDiff>& mods_diff() const { return diff_; }

private:
    using Clock = std::chrono::steady_clock;

    struct HostPeerSlot
    {
        ConnHandle connection = invalid_conn_handle;
        State state = State::checking;
        CharacterState character_state = CharacterState::unavailable;
        std::uint64_t peer_id = 0;
        std::string peer_nickname;
        std::string faction;
        bool returning_peer = false;
        std::optional<int> remote_close;
        Clock::time_point deadline{};
        WorldRowsState world_rows_state = WorldRowsState::waiting;
        std::optional<PackedWorldRows> world_rows_out;
        std::optional<WireBytes> world_create_out;
        std::uint16_t world_rows_chunk = 0;
    };

    HostPeerSlot* find_peer(std::uint64_t peer_id);
    const HostPeerSlot* find_peer(std::uint64_t peer_id) const;
    HostPeerSlot* find_peer_by_conn(ConnHandle conn);
    HostPeerSlot* primary_peer();
    const HostPeerSlot* primary_peer() const;
    void sync_host_aggregate_state();
    bool broadcast_ready(std::span<const std::uint8_t> bytes, bool reliable, std::uint64_t exclude_peer_id = 0);
    bool broadcast_connected(std::span<const std::uint8_t> bytes, bool reliable, std::uint64_t exclude_peer_id = 0);
    bool send_to_peer(std::uint64_t peer_id, std::span<const std::uint8_t> bytes, bool reliable);

    ITransport* active_transport();
    const ITransport* active_transport() const;
    bool start(std::string_view address, const Hello& hello, bool hosting);
    bool start_p2p(std::uint64_t host_steam64, const Hello& hello, bool hosting, int virtual_port);
    void apply_net_sim();
    bool send_reliable(ConnHandle conn, std::span<const std::uint8_t> bytes);
    bool send_unreliable(ConnHandle conn, std::span<const std::uint8_t> bytes);
    void drop(std::string reason, int close_reason, bool linger = false, std::string_view key = {});
    void drop_host_peer(ConnHandle conn, std::string reason, int close_reason,
                        bool linger = false, std::string_view key = {});
    void release_transport();
    void clear_level_scoped_queues();
    void clear_all_world_queues();
    void reset_world_rows();
    void pump_host_world_rows(ConnHandle conn);
    void receive_host(ConnHandle conn, std::span<const std::uint8_t> packet, bool reliable);
    void receive_guest(std::span<const std::uint8_t> packet, bool reliable);
    void receive_player_action(std::uint64_t expected_peer_id, std::uint64_t player_id, PlayerAction action);
    bool receive_host_character(ConnHandle conn, std::span<const std::uint8_t> packet);
    bool receive_guest_character(std::span<const std::uint8_t> packet);
    void receive_world_rows(std::span<const std::uint8_t> packet);
    void receive_fixture_delta(std::span<const std::uint8_t> packet);
    void receive_creature_edge(std::span<const std::uint8_t> packet);
    void receive_world_mdata(std::span<const std::uint8_t> packet);
    void accept_hello(ConnHandle conn, std::span<const std::uint8_t> packet);
    void on_status(const TransportStatusEvent& event);

    std::unique_ptr<ITransport> owned_transport_;
    ITransport* external_transport_ = nullptr;
    std::vector<TransportStatusEvent> status_events_;
    std::size_t max_peers_ = max_lan_peers;
    bool p2p_session_ = false;
    ListenHandle listener_ = invalid_listen_handle;
    ConnHandle connection_ = invalid_conn_handle; // Guest connection.
    std::vector<HostPeerSlot> host_peers_;                             // Host connections.
    State state_ = State::idle;
    CharacterState character_state_ = CharacterState::unavailable;
    std::uint64_t peer_id_ = 0;
    std::string peer_nickname_;
    bool returning_peer_ = false;
    std::function<std::optional<std::string>(std::uint64_t player_id, std::string_view nickname)> returning_peer_lookup_;
    std::string faction_;
    Hello local_hello_;
    WireBytes outgoing_hello_;
    std::string error_;
    std::string error_key_;
    std::optional<HelloModsDiff> diff_;
    std::optional<int> remote_close_;
    Clock::time_point deadline_{};
    WorldRowsState world_rows_state_ = WorldRowsState::waiting;
    WorldRowsReceiver world_rows_receiver_;
    std::optional<PackedWorldRows> world_rows_in_;
    std::optional<LoadLevelTarget> load_level_in_;
    std::optional<WorldCreateBundle> world_create_in_;
    std::deque<WorldFixtureDelta> fixture_deltas_in_;
    std::size_t fixture_bytes_in_ = 0;
    std::deque<CreatureEdge> creature_edges_in_;
    std::size_t creature_bytes_in_ = 0;
    std::vector<CreatureStateBulk> creature_states_in_;
    std::vector<CreatureWeaponChange> creature_weapons_in_;
    std::vector<FromPeer<CreatureHit>> peer_npc_hits_in_;
    std::vector<CreatureHitEcho> peer_npc_hit_echoes_in_;
    std::vector<CreatureHit> npc_hit_peers_in_;
    std::deque<FromPeer<ItemIntent>> item_intents_in_;
    std::size_t item_intent_bytes_in_ = 0;
    std::deque<HostItemEvent> item_events_in_;
    std::size_t item_event_bytes_in_ = 0;
    std::optional<TimeSync> time_sync_in_;
    std::optional<WeatherSync> weather_sync_in_;
    std::deque<FromPeer<InfoPortionEvent>> info_events_in_;
    std::deque<FromPeer<InteractEvent>> interact_events_in_;
    std::deque<FromPeer<LogicSectionEvent>> logic_sections_in_;
    std::deque<FromPeer<TaskSyncEvent>> task_events_in_;
    std::deque<WorldMDataEntry> world_mdata_in_;
    std::size_t world_mdata_bytes_in_ = 0;
    std::vector<IdLeaseRefill> lease_refills_in_;
    std::optional<std::vector<std::uint16_t>> lease_grant_in_;
    std::vector<ClientReady> client_readies_in_;
    bool join_bulk_complete_in_ = false;
    std::vector<std::uint64_t> peer_lives_in_;
    struct BufferedPlayerState
    {
        PlayerState state;
        bool reliable = false;
    };
    std::vector<BufferedPlayerState> player_states_in_;
    std::vector<PlayerAction> player_actions_in_;
    std::vector<FromPeer<PeerProgress>> peer_progresses_in_;
    std::vector<FromPeer<PeerInventorySnapshot>> player_inventories_in_;
    bool request_inventory_in_ = false;
    std::optional<PeerInventorySnapshot> peer_inventory_restore_in_;
    std::vector<FromPeer<PlayerNameChange>> name_changes_in_;
    std::deque<PlayerChat> player_chats_in_;
    std::optional<SessionResetKind> session_reset_in_;
    std::optional<PeerLevelRequest> peer_level_request_in_;
    std::optional<PeerSaveRequest> peer_save_request_in_;
    std::optional<PeerLoadRequest> peer_load_request_in_;
    std::optional<HostGameSaved> host_game_saved_in_;
    std::optional<PlayerRoster> player_roster_in_;
    std::vector<std::uint64_t> disconnected_peers_in_;
    bool load_level_seen_ = false;
    bool world_create_seen_ = false;
    NetSimConfig net_sim_{};
};
}
