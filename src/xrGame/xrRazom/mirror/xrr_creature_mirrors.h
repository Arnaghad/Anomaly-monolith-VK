#pragma once

#include "xrr_creature_wire.h"
#include "xrr_npc_behavior.h"

#include <optional>
#include <string_view>

namespace xrr
{
class PeerIdLeasePool;

void seed_host_creatures();
void start_host_creature_tracking();
std::vector<std::uint16_t> snapshot_host_online_creature_ids();
std::expected<std::optional<CreatureEdge>, const char*> capture_host_creature_seed_edge(std::uint16_t id);
bool host_creature_edges_pending();
std::expected<std::vector<CreatureEdge>, const char*> take_host_creature_edges();
// false means an earlier client spawn at this ID is still being destroyed.
std::expected<bool, const char*> apply_peer_creature_edge(const CreatureEdge& edge, PeerIdLeasePool& leases);
std::vector<CreatureStateBulk> sample_host_creature_states(std::uint16_t& next_seq, std::uint32_t now_ms);
void apply_peer_creature_state_bulk(const CreatureStateBulk& bulk);
std::vector<CreatureWeaponChange> sample_host_creature_weapons();
void apply_peer_creature_weapon_change(const CreatureWeaponChange& change);
std::vector<CreatureHit> take_pending_peer_npc_hits();
std::optional<CreatureHitEcho> apply_host_peer_npc_hit(const CreatureHit& hit, std::uint16_t avatar_id);
void apply_peer_npc_hit_echo(const CreatureHitEcho& echo);
void apply_peer_actor_hit(const CreatureHit& hit, std::uint16_t host_avatar_id);
void apply_peer_npc_script_anim(const NpcScriptAnim& anim);
void apply_peer_npc_shots(const NpcShots& shots);
void apply_peer_npc_grenade_throw(const NpcGrenadeThrow& grenade);
void apply_peer_npc_state_edge(const NpcStateEdge& edge);
void apply_peer_monster_ability(const MonsterAbilityEffect& effect);
void apply_peer_npc_sound(const NpcSound& sound);
void apply_peer_npc_flags(const NpcFlags& flags);
void apply_peer_npc_info_portion(const NpcInfoPortion& portion);
void apply_peer_community_relations(const CommunityRelations& rels);
void apply_peer_npc_community_change(const NpcCommunityChange& change);
void apply_peer_tele_event(const TeleEvent& ev);
void apply_peer_avatar_community(std::uint16_t avatar_id, std::string_view community);
void tick_peer_npc_behavior();
void tick_creature_mirror_interpolation(std::uint32_t dt_ms);
void reset_creature_sync();
}
