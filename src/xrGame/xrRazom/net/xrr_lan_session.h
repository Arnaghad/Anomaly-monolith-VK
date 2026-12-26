#pragma once

#include "xrr_handshake.h"
#include "xrr_transport.h"
#include "../core/xrr_id_space.h"
#include "../mirror/xrr_creature_wire.h"
#include "../mirror/xrr_npc_behavior.h"
#include "../player/xrr_peer_db.h"
#include "../player/xrr_player_combat.h"
#include "../player/xrr_player_wire.h"
#include "../sync/xrr_creation_rows.h"
#include "../sync/xrr_env_wire.h"
#include "../sync/xrr_item_wire.h"
#include "../sync/xrr_npc_lock.h"
#include "../sync/xrr_stage6_wire.h"
#include "../sync/xrr_stage7_wire.h"
#include "../sync/xrr_stage8_wire.h"
#include "../sync/xrr_stage10_voice_wire.h"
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
    "renegade", "greh", "isg", "zombied",
};

inline constexpr std::uint16_t show_start_mode_story = 1u << 0;
inline constexpr std::uint16_t show_start_mode_hardcore = 1u << 1;
inline constexpr std::uint16_t show_start_mode_azazel = 1u << 2;
inline constexpr std::uint16_t show_start_mode_survival = 1u << 3;
inline constexpr std::uint16_t show_start_mode_warfare = 1u << 4;
inline constexpr std::uint16_t show_start_mode_campfire = 1u << 5;
inline constexpr std::uint16_t show_start_mode_routes = 1u << 6;
inline constexpr std::uint16_t show_start_mode_conditions = 1u << 7;
inline constexpr std::uint16_t show_start_mode_mask = 0x00FFu;

inline constexpr std::size_t max_character_loadout_items = 64;
inline constexpr std::size_t max_character_icon_len = 128;
inline constexpr std::size_t max_character_item_section_len = 128;
inline constexpr std::uint32_t max_character_money = 100000;

struct ShowStartInfo
{
    std::string level_name;
    std::string faction;
    std::uint8_t difficulty = 1;
    std::uint8_t economy = 1;
    std::uint16_t mode_flags = show_start_mode_story | show_start_mode_routes;
    std::uint8_t hardcore_lives = 1;
    std::uint16_t hardcore_regen_hrs = 0;
    std::uint16_t timer_minutes = 0;

    bool operator==(const ShowStartInfo&) const = default;
};

struct PeerCharacterChoice
{
    std::string faction;
    std::string name;
    std::string icon;
    std::uint32_t money = 0;
    std::vector<std::string> loadout;

    bool operator==(const PeerCharacterChoice&) const = default;
};

inline constexpr std::size_t max_lan_peers = 8;

struct HostRules
{
    bool allow_save_load = true;
    bool allow_level_change = true;
    bool friendly_fire = false;
    bool voice_radio = true;
    bool voice_interference = true;
    std::uint8_t voice_range = voice_default_range;

    bool operator==(const HostRules&) const = default;
    constexpr std::uint8_t clamped_voice_range() const
    {
        return voice_range < voice_min_range ? voice_min_range
            : (voice_range > voice_max_range ? voice_max_range : voice_range);
    }
    constexpr std::uint8_t flags() const
    {
        return (allow_save_load ? 1u : 0u) |
            (allow_level_change ? 2u : 0u) |
            (friendly_fire ? 4u : 0u) |
            (voice_radio ? 8u : 0u) |
            (voice_interference ? 16u : 0u);
    }
    static constexpr std::optional<HostRules> decode(std::uint8_t bits, std::uint8_t range = voice_default_range)
    {
        if (bits > 0x1Fu || range < voice_min_range || range > voice_max_range)
            return std::nullopt;
        return HostRules{
            bool(bits & 1u),
            bool(bits & 2u),
            bool(bits & 4u),
            bool(bits & 8u),
            bool(bits & 16u),
            range,
        };
    }
};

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
    enum class JoinMode { from_menu, join_trial };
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
    bool join(std::string_view address, const Hello& hello, JoinMode mode = JoinMode::from_menu);
    bool host_steam(const Hello& hello, int virtual_port = 0);
    bool join_steam(std::uint64_t host_steam64, const Hello& hello, int virtual_port = 0,
                    JoinMode mode = JoinMode::from_menu);
    bool is_connecting() const;
    bool cancel_connect();
    bool take_accepted_trial();
    bool needs_menu_level_frame() const;
    void set_max_peers(std::size_t max_peers);
    void set_local_rules(HostRules rules);
    HostRules rules() const { return remote_rules_.value_or(local_rules_); }
    std::size_t max_peers() const { return max_peers_; }
    TransportMode active_transport_mode() const;
    bool is_p2p_session() const { return p2p_session_; }
    void set_returning_peer_lookup(
        std::function<std::optional<std::string>(std::uint64_t player_id, std::string_view nickname)> lookup);
    void set_show_start_provider(std::function<ShowStartInfo()> provider);
    void set_character_validator(
        std::function<std::string(std::uint64_t player_id, std::string_view current_nick,
                                  const ShowStartInfo& start, const PeerCharacterChoice& choice)> validator);
    bool select_character(const PeerCharacterChoice& choice);
    bool select_character(std::string_view faction);
    bool send_npc_lock_event(NpcLockEvent event, std::uint64_t recipient = 0);
    std::vector<FromPeer<NpcLockEvent>> take_npc_lock_events();
    bool send_container_open(const ContainerOpen& open);
    bool send_container_ready_to(std::uint64_t peer_id, const ContainerReady& ready);
    std::vector<FromPeer<ContainerOpen>> take_container_opens();
    std::vector<ContainerReady> take_container_readies();
    bool send_money_transfer(const MoneyTransfer& transfer);
    bool send_money_transfer_to(std::uint64_t peer_id, const MoneyTransfer& transfer);
    std::vector<FromPeer<MoneyTransfer>> take_money_transfers();
    bool send_quest_list_request(const QuestListRequest& req);
    bool send_quest_list_response_to(std::uint64_t peer_id, const QuestListResponse& rsp);
    bool send_quest_accept(const QuestAccept& req);
    bool send_quest_skip(const QuestSkip& req);
    bool send_quest_reward(const QuestReward& reward, std::uint64_t exclude_peer_id = 0);
    bool send_quest_reward_to(std::uint64_t peer_id, const QuestReward& reward);
    std::vector<FromPeer<QuestListRequest>> take_quest_list_requests();
    std::vector<QuestListResponse> take_quest_list_responses();
    std::vector<FromPeer<QuestAccept>> take_quest_accepts();
    std::vector<FromPeer<QuestSkip>> take_quest_skips();
    std::vector<QuestReward> take_quest_rewards();
    bool send_actor_shots(const ActorShots& shots, std::uint64_t exclude_peer_id = 0);
    bool send_player_grenade_throw(const PlayerGrenadeThrow& grenade, std::uint64_t exclude_peer_id = 0);
    bool send_peer_actor_hit(const PeerActorHit& hit);
    bool send_peer_actor_hit_to(std::uint64_t peer_id, const PeerActorHit& hit);
    bool send_peer_anim(const PeerAnim& anim, std::uint64_t exclude_peer_id = 0);
    bool send_peer_push(const PeerPush& push);
    bool send_peer_push_to(std::uint64_t peer_id, const PeerPush& push);
    bool send_wounded_state(const WoundedStateEvent& event, std::uint64_t exclude_peer_id = 0);
    bool send_wounded_state_to(std::uint64_t peer_id, const WoundedStateEvent& event);
    std::vector<FromPeer<ActorShots>> take_actor_shots();
    std::vector<FromPeer<PlayerGrenadeThrow>> take_player_grenade_throws();
    std::vector<FromPeer<PeerActorHit>> take_peer_actor_hits();
    std::vector<FromPeer<PeerAnim>> take_peer_anims();
    std::vector<FromPeer<PeerPush>> take_peer_pushes();
    std::vector<FromPeer<WoundedStateEvent>> take_wounded_state_events();
    bool send_npc_script_anim(const NpcScriptAnim& anim, std::uint64_t exclude_peer_id = 0);
    bool send_npc_shots(const NpcShots& shots, std::uint64_t exclude_peer_id = 0);
    bool send_npc_grenade_throw(const NpcGrenadeThrow& grenade, std::uint64_t exclude_peer_id = 0);
    bool send_npc_state_edge(const NpcStateEdge& edge, std::uint64_t exclude_peer_id = 0);
    bool send_monster_ability(const MonsterAbilityEffect& effect);
    bool send_monster_ability_to(std::uint64_t peer_id, const MonsterAbilityEffect& effect);
    bool send_npc_sound(const NpcSound& sound, std::uint64_t exclude_peer_id = 0);
    bool send_npc_flags(const NpcFlags& flags, std::uint64_t exclude_peer_id = 0);
    bool send_npc_flags_to(std::uint64_t peer_id, const NpcFlags& flags);
    bool send_npc_info_portion(const NpcInfoPortion& portion, std::uint64_t exclude_peer_id = 0);
    bool send_community_relations(const CommunityRelations& rels, std::uint64_t exclude_peer_id = 0);
    bool send_community_relations_to(std::uint64_t peer_id, const CommunityRelations& rels);
    bool send_npc_community_change(const NpcCommunityChange& change, std::uint64_t exclude_peer_id = 0);
    bool send_npc_community_change_to(std::uint64_t peer_id, const NpcCommunityChange& change);
    bool send_peer_disguise(const PeerDisguise& disguise);
    bool send_disguise_mirror(const PeerDisguise& disguise, std::uint64_t exclude_peer_id = 0);
    bool send_disguise_expose_to(std::uint64_t peer_id, const DisguiseExpose& expose);
    bool send_peer_faction_change(const PeerFactionChange& change);
    bool send_tele_event(const TeleEvent& ev, std::uint64_t exclude_peer_id = 0);
    std::vector<NpcScriptAnim> take_npc_script_anims();
    std::vector<NpcShots> take_npc_shots();
    std::vector<NpcGrenadeThrow> take_npc_grenade_throws();
    std::vector<NpcStateEdge> take_npc_state_edges();
    std::vector<MonsterAbilityEffect> take_monster_abilities();
    std::vector<NpcSound> take_npc_sounds();
    std::vector<NpcFlags> take_npc_flags();
    std::vector<NpcInfoPortion> take_npc_info_portions();
    std::vector<CommunityRelations> take_community_relations();
    std::vector<NpcCommunityChange> take_npc_community_changes();
    std::vector<FromPeer<PeerDisguise>> take_peer_disguises();
    std::vector<PeerDisguise> take_disguise_mirrors();
    std::vector<DisguiseExpose> take_disguise_exposes();
    std::vector<FromPeer<PeerFactionChange>> take_peer_faction_changes();
    std::vector<TeleEvent> take_tele_events();
    // Stage 6: time, sleep, emissions, anomalies, artifacts, travel, routes, restrictors.
    bool send_time_advance_request(const TimeAdvanceRequest& req);
    bool send_sleep_request(const SleepRequest& req);
    bool send_sleep_begin(const SleepBegin& begin);
    bool send_emission(const EmissionState& state, std::uint64_t exclude_peer_id = 0);
    bool send_emission_sync_to(std::uint64_t peer_id, const EmissionState& state);
    bool send_anomaly_zones_sync(const AnomalyZonesSync& sync, std::uint64_t exclude_peer_id = 0);
    bool send_anomaly_zones_sync_to(std::uint64_t peer_id, const AnomalyZonesSync& sync);
    bool send_zone_state(const ZoneStateEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_pulse_anomaly(const PulseAnomalyEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_world_effector(const WorldEffectorEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_level_music(const LevelMusicEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_join_torrid_zones_to(std::uint64_t peer_id, const JoinTorridZones& tz);
    bool send_join_artifact_paths_to(std::uint64_t peer_id, const JoinArtifactPaths& ap);
    bool send_artifact_pos(const ArtifactPosEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_artifact_reveal(const ArtifactRevealEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_artifact_reveal_to(std::uint64_t peer_id, const ArtifactRevealEvent& ev);
    bool send_detector_beep(const DetectorBeepEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_peer_teleport_request(const PeerTeleportRequest& req);
    bool send_teleport_all(const TeleportAllEvent& ev);
    bool send_alife_teleport(const AlifeTeleportEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_restrictor_effect(const RestrictorEffectEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_join_routes_to(std::uint64_t peer_id, const JoinRoutes& jr);
    bool send_route_opened(const RoutePair& rp, std::uint64_t exclude_peer_id = 0);
    std::vector<FromPeer<TimeAdvanceRequest>> take_time_advance_requests();
    std::vector<FromPeer<SleepRequest>> take_sleep_requests();
    std::vector<SleepBegin> take_sleep_begins();
    std::vector<EmissionState> take_emissions();
    std::vector<EmissionState> take_emission_syncs();
    std::vector<AnomalyZonesSync> take_anomaly_zones_syncs();
    std::vector<ZoneStateEvent> take_zone_states();
    std::vector<FromPeer<PulseAnomalyEvent>> take_pulse_anomalies();
    std::vector<WorldEffectorEvent> take_world_effectors();
    std::vector<LevelMusicEvent> take_level_musics();
    std::vector<JoinTorridZones> take_join_torrid_zones();
    std::vector<JoinArtifactPaths> take_join_artifact_paths();
    std::vector<ArtifactPosEvent> take_artifact_positions();
    std::vector<FromPeer<ArtifactRevealEvent>> take_artifact_reveals();
    std::vector<FromPeer<DetectorBeepEvent>> take_detector_beeps();
    std::vector<FromPeer<PeerTeleportRequest>> take_peer_teleport_requests();
    std::vector<TeleportAllEvent> take_teleport_alls();
    std::vector<FromPeer<AlifeTeleportEvent>> take_alife_teleports();
    std::vector<RestrictorEffectEvent> take_restrictor_effects();
    std::vector<JoinRoutes> take_join_routes();
    std::vector<FromPeer<RoutePair>> take_route_openeds();
    // Stage 7: PDA map spots, stashes, squads, marks, pings, news, stats, rankings, achievements, encyclopedia, RF, Zone FM.
    bool send_join_map_spots_to(std::uint64_t peer_id, const JoinMapSpots& bulk);
    bool send_map_spot_delta(const MapSpotDelta& delta, std::uint64_t exclude_peer_id = 0);
    bool send_join_stash_spots_to(std::uint64_t peer_id, const JoinStashSpots& bulk);
    bool send_pda_stash_reveal(const PdaStashReveal& reveal);
    bool send_join_squad_registry_to(std::uint64_t peer_id, const JoinSquadRegistry& bulk);
    bool send_squad_registry(const SquadDelta& delta, std::uint64_t exclude_peer_id = 0);
    bool send_squad_registry_to(std::uint64_t peer_id, const SquadDelta& delta);
    bool send_map_mark(const MapMarkEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_map_mark_to(std::uint64_t peer_id, const MapMarkEvent& ev);
    bool send_player_tag(const PlayerTagEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_game_news(const GameNewsEvent& news, std::uint64_t exclude_peer_id = 0);
    bool send_peer_screen_msg_to(std::uint64_t peer_id, const PeerScreenMsgEvent& msg);
    bool send_stat_increment(const StatIncrementEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_stat_increment_to(std::uint64_t peer_id, const StatIncrementEvent& ev);
    bool send_ranking_request(const RankingRequest& req);
    bool send_ranking_response_to(std::uint64_t peer_id, const RankingResponse& rsp);
    bool send_join_achievements_to(std::uint64_t peer_id, const StringListBulk& bulk);
    bool send_achievement_earned(std::string_view name, std::uint64_t exclude_peer_id = 0);
    bool send_join_encyclopedia_to(std::uint64_t peer_id, const StringListBulk& bulk);
    bool send_encyclopedia_unlocked(std::string_view section, std::uint64_t exclude_peer_id = 0);
    bool send_rf_bind(const RfBindEvent& rf, std::uint64_t exclude_peer_id = 0);
    bool send_rf_bind_to(std::uint64_t peer_id, const RfBindEvent& rf);
    bool send_radio_channel_state(const RadioChannelState& ch, std::uint64_t exclude_peer_id = 0);
    bool send_radio_channel_state_to(std::uint64_t peer_id, const RadioChannelState& ch);
    std::vector<JoinMapSpots> take_join_map_spots();
    std::vector<FromPeer<MapSpotDelta>> take_map_spot_deltas();
    std::vector<JoinStashSpots> take_join_stash_spots();
    std::vector<FromPeer<PdaStashReveal>> take_pda_stash_reveals();
    std::vector<JoinSquadRegistry> take_join_squad_registries();
    std::vector<SquadDelta> take_squad_deltas();
    std::vector<FromPeer<MapMarkEvent>> take_map_marks();
    std::vector<FromPeer<PlayerTagEvent>> take_player_tags();
    std::vector<GameNewsEvent> take_game_news();
    std::vector<PeerScreenMsgEvent> take_peer_screen_msgs();
    std::vector<StatIncrementEvent> take_stat_increments();
    std::vector<FromPeer<RankingRequest>> take_ranking_requests();
    std::vector<RankingResponse> take_ranking_responses();
    std::vector<StringListBulk> take_join_achievements();
    std::vector<FromPeer<std::string>> take_achievement_earneds();
    std::vector<StringListBulk> take_join_encyclopedias();
    std::vector<FromPeer<std::string>> take_encyclopedia_unlockeds();
    std::vector<RfBindEvent> take_rf_binds();
    std::vector<RadioChannelState> take_radio_channel_states();
    // Stage 8: physics, destruction, corpses, world objects, static releases, despawn & mines.
    bool send_join_destroyed_objects_to(std::uint64_t peer_id, const JoinDestroyedObjects& bulk);
    bool send_destroyable_destroy(const DestroyableDestroy& ev, std::uint64_t exclude_peer_id = 0);
    bool send_explosive_explode(const ExplosiveExplode& ev, std::uint64_t exclude_peer_id = 0);
    bool send_peer_destroyable_hit(const PeerDestroyableHit& hit);
    bool send_phys_state_bulk(const PhysStateBulk& bulk, bool reliable = false);
    bool send_phys_impulse(const PhysImpulseEvent& ev, std::uint64_t exclude_peer_id = 0);
    bool send_corpse_pose(const CorpsePoseBulk& bulk, bool reliable = false);
    bool send_corpse_drag(const CorpseDragEvent& ev);
    bool send_world_object_spawn(const WorldObjectSpawn& ev, std::uint64_t exclude_peer_id = 0);
    bool send_world_object_remove(const WorldObjectRemove& ev, std::uint64_t exclude_peer_id = 0);
    bool send_static_released(const StaticReleasedBulk& bulk, std::uint64_t exclude_peer_id = 0);
    bool send_despawn_request(const DespawnRequest& req);
    bool send_peer_mine_plant(const PeerMinePlant& plant);
    std::vector<JoinDestroyedObjects> take_join_destroyed_objects();
    std::vector<DestroyableDestroy> take_destroyable_destroys();
    std::vector<ExplosiveExplode> take_explosive_explodes();
    std::vector<FromPeer<PeerDestroyableHit>> take_peer_destroyable_hits();
    std::vector<PhysStateBulk> take_phys_state_bulks();
    std::vector<FromPeer<PhysImpulseEvent>> take_phys_impulses();
    std::vector<CorpsePoseBulk> take_corpse_poses();
    std::vector<FromPeer<CorpseDragEvent>> take_corpse_drags();
    std::vector<WorldObjectSpawn> take_world_object_spawns();
    std::vector<WorldObjectRemove> take_world_object_removes();
    std::vector<StaticReleasedBulk> take_static_releaseds();
    std::vector<FromPeer<DespawnRequest>> take_despawn_requests();
    std::vector<FromPeer<PeerMinePlant>> take_peer_mine_plants();
    // Stage 10: proximity & radio voice chat (unreliable, Scope::LEVEL).
    bool send_voice(const VoicePacket& packet);
    bool send_voice_to(std::uint64_t peer_id, const VoicePacket& packet);
    std::vector<FromPeer<TimedVoicePacket>> take_host_voice_packets();
    std::vector<TimedVoicePacket> take_peer_voice_packets();
    std::uint64_t voice_invalid_count() const { return voice_rate_limiter_.invalid(); }
    std::uint64_t voice_capped_count() const { return voice_rate_limiter_.capped(); }

    // Multi-peer host queries & lifecycle.
    std::vector<PeerSnapshot> connected_peers() const;
    std::size_t connected_peer_count() const;
    std::vector<std::uint64_t> take_disconnected_peers();
    void set_peer_nickname(std::uint64_t peer_id, std::string_view nickname);
    void set_peer_faction(std::uint64_t peer_id, std::string_view faction);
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
    bool send_item_intent_to(std::uint64_t peer_id, const ItemIntent& intent);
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
    std::vector<ItemIntent> take_peer_gifts();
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
    void poll(bool hold_hello = false);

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
    const std::optional<ShowStartInfo>& show_start_info() const { return show_start_in_; }
    const std::optional<PeerCharacterChoice>& confirmed_character_choice() const { return confirmed_character_choice_; }
    std::optional<PeerCharacterChoice> take_confirmed_character_choice() { return std::exchange(confirmed_character_choice_, std::nullopt); }
    std::string_view character_error_key() const { return character_error_key_; }
    void clear_character_error_key() { character_error_key_.clear(); }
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
        ShowStartInfo show_start;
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
    HostRules local_rules_;
    std::optional<HostRules> remote_rules_;
    bool p2p_session_ = false;
    bool join_trial_ = false;
    ListenHandle listener_ = invalid_listen_handle;
    ConnHandle connection_ = invalid_conn_handle; // Guest connection.
    std::vector<HostPeerSlot> host_peers_;                             // Host connections.
    State state_ = State::idle;
    CharacterState character_state_ = CharacterState::unavailable;
    std::uint64_t peer_id_ = 0;
    std::string peer_nickname_;
    bool returning_peer_ = false;
    std::function<std::optional<std::string>(std::uint64_t player_id, std::string_view nickname)> returning_peer_lookup_;
    std::function<ShowStartInfo()> show_start_provider_;
    std::function<std::string(std::uint64_t player_id, std::string_view current_nick,
                              const ShowStartInfo& start, const PeerCharacterChoice& choice)> character_validator_;
    std::string faction_;
    std::optional<ShowStartInfo> show_start_in_;
    std::optional<PeerCharacterChoice> pending_character_choice_;
    std::optional<PeerCharacterChoice> confirmed_character_choice_;
    std::string character_error_key_;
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
    std::deque<ItemIntent> peer_gifts_in_;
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
    std::vector<FromPeer<NpcLockEvent>> npc_lock_events_;
    std::vector<FromPeer<ContainerOpen>> container_opens_in_;
    std::vector<ContainerReady> container_readies_in_;
    std::vector<FromPeer<MoneyTransfer>> money_transfers_in_;
    std::vector<FromPeer<QuestListRequest>> quest_list_requests_in_;
    std::vector<QuestListResponse> quest_list_responses_in_;
    std::vector<FromPeer<QuestAccept>> quest_accepts_in_;
    std::vector<FromPeer<QuestSkip>> quest_skips_in_;
    std::vector<QuestReward> quest_rewards_in_;
    std::vector<FromPeer<ActorShots>> actor_shots_in_;
    std::vector<FromPeer<PlayerGrenadeThrow>> player_grenades_in_;
    std::vector<FromPeer<PeerActorHit>> peer_actor_hits_in_;
    std::vector<FromPeer<PeerAnim>> peer_anims_in_;
    std::vector<FromPeer<PeerPush>> peer_pushes_in_;
    std::vector<FromPeer<WoundedStateEvent>> wounded_events_in_;
    std::vector<NpcScriptAnim> npc_script_anims_in_;
    std::vector<NpcShots> npc_shots_in_;
    std::vector<NpcGrenadeThrow> npc_grenades_in_;
    std::vector<NpcStateEdge> npc_state_edges_in_;
    std::vector<MonsterAbilityEffect> monster_abilities_in_;
    std::vector<NpcSound> npc_sounds_in_;
    std::vector<NpcFlags> npc_flags_in_;
    std::vector<NpcInfoPortion> npc_info_portions_in_;
    std::vector<CommunityRelations> community_relations_in_;
    std::vector<NpcCommunityChange> npc_community_changes_in_;
    std::vector<FromPeer<PeerDisguise>> peer_disguises_in_;
    std::vector<PeerDisguise> disguise_mirrors_in_;
    std::vector<DisguiseExpose> disguise_exposes_in_;
    std::vector<FromPeer<PeerFactionChange>> peer_faction_changes_in_;
    std::vector<TeleEvent> tele_events_in_;
    std::vector<FromPeer<TimeAdvanceRequest>> time_advance_reqs_in_;
    std::vector<FromPeer<SleepRequest>> sleep_reqs_in_;
    std::vector<SleepBegin> sleep_begins_in_;
    std::vector<EmissionState> emissions_in_;
    std::vector<EmissionState> emission_syncs_in_;
    std::vector<AnomalyZonesSync> anomaly_zones_in_;
    std::vector<ZoneStateEvent> zone_states_in_;
    std::vector<FromPeer<PulseAnomalyEvent>> pulse_anomalies_in_;
    std::vector<WorldEffectorEvent> world_effectors_in_;
    std::vector<LevelMusicEvent> level_musics_in_;
    std::vector<JoinTorridZones> join_torrid_zones_in_;
    std::vector<JoinArtifactPaths> join_artifact_paths_in_;
    std::vector<ArtifactPosEvent> artifact_positions_in_;
    std::vector<FromPeer<ArtifactRevealEvent>> artifact_reveals_in_;
    std::vector<FromPeer<DetectorBeepEvent>> detector_beeps_in_;
    std::vector<FromPeer<PeerTeleportRequest>> peer_teleport_reqs_in_;
    std::vector<TeleportAllEvent> teleport_alls_in_;
    std::vector<FromPeer<AlifeTeleportEvent>> alife_teleports_in_;
    std::vector<RestrictorEffectEvent> restrictor_effects_in_;
    std::vector<JoinRoutes> join_routes_in_;
    std::vector<FromPeer<RoutePair>> route_openeds_in_;
    std::vector<JoinMapSpots> join_map_spots_in_;
    std::vector<FromPeer<MapSpotDelta>> map_spot_deltas_in_;
    std::vector<JoinStashSpots> join_stash_spots_in_;
    std::vector<FromPeer<PdaStashReveal>> pda_stash_reveals_in_;
    std::vector<JoinSquadRegistry> join_squad_registry_in_;
    std::vector<SquadDelta> squad_deltas_in_;
    std::vector<FromPeer<MapMarkEvent>> map_marks_in_;
    std::vector<FromPeer<PlayerTagEvent>> player_tags_in_;
    std::vector<GameNewsEvent> game_news_in_;
    std::vector<PeerScreenMsgEvent> peer_screen_msgs_in_;
    std::vector<StatIncrementEvent> stat_increments_in_;
    std::vector<FromPeer<RankingRequest>> ranking_requests_in_;
    std::vector<RankingResponse> ranking_responses_in_;
    std::vector<StringListBulk> join_achievements_in_;
    std::vector<FromPeer<std::string>> achievement_earneds_in_;
    std::vector<StringListBulk> join_encyclopedia_in_;
    std::vector<FromPeer<std::string>> encyclopedia_unlockeds_in_;
    std::vector<RfBindEvent> rf_binds_in_;
    std::vector<RadioChannelState> radio_channel_states_in_;
    std::vector<JoinDestroyedObjects> join_destroyed_objects_in_;
    std::vector<DestroyableDestroy> destroyable_destroys_in_;
    std::vector<ExplosiveExplode> explosive_explodes_in_;
    std::vector<FromPeer<PeerDestroyableHit>> peer_destroyable_hits_in_;
    std::vector<PhysStateBulk> phys_state_bulks_in_;
    std::vector<FromPeer<PhysImpulseEvent>> phys_impulses_in_;
    std::vector<CorpsePoseBulk> corpse_poses_in_;
    std::vector<FromPeer<CorpseDragEvent>> corpse_drags_in_;
    std::vector<WorldObjectSpawn> world_object_spawns_in_;
    std::vector<WorldObjectRemove> world_object_removes_in_;
    std::vector<StaticReleasedBulk> static_releaseds_in_;
    std::vector<FromPeer<DespawnRequest>> despawn_requests_in_;
    std::vector<FromPeer<PeerMinePlant>> peer_mine_plants_in_;
    std::deque<FromPeer<TimedVoicePacket>> host_voice_packets_in_;
    std::deque<TimedVoicePacket> peer_voice_packets_in_;
    VoiceRateLimiter voice_rate_limiter_;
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
    bool guest_live_ = false;
    NetSimConfig net_sim_{};
};
}
