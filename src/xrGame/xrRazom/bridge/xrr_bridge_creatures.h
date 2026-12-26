#pragma once

#include "xrCore/_vector3d.h"
#include <cstdint>

class CSE_Abstract;
class CSE_ALifeDynamicObject;
struct SHit;

namespace xrr
{
// Set only on replicas spawned by the guest's own xrServer.
inline constexpr std::uint16_t creature_mirror_spawn_flag = 1u << 9;

bool blocks_local_creature(CSE_Abstract& object);
bool guest_within_switch_distance(const Fvector& position, float distance);
bool is_creature_mirror(std::uint16_t id);
void on_creature_online(CSE_ALifeDynamicObject& object);
void on_creature_offline(CSE_ALifeDynamicObject& object);
void on_creature_died(CSE_Abstract& object, std::uint16_t killer_id);
void on_creature_released(CSE_Abstract& object);
void on_peer_creature_hit(std::uint16_t target_id, const SHit& hit);
void on_host_avatar_hit(std::uint16_t avatar_id, const SHit& hit);
void on_host_npc_script_anim(std::uint16_t npc_id, std::uint8_t flags, const char* anim_name);
void on_host_npc_shot(std::uint16_t npc_id, const Fvector& origin, const Fvector& dir);
void on_host_npc_grenade_throw(std::uint16_t thrower_id, const char* section,
                               const Fvector& origin, const Fvector& dir, float force);
void on_host_npc_state_edge(std::uint16_t npc_id, std::uint8_t action, std::uint8_t substate);
void on_host_npc_sound(std::uint16_t entity_id, const char* sound_path, const Fvector& pos, float volume);
void on_host_npc_flags(std::uint16_t npc_id, bool talkable, bool tradeable);
void on_host_npc_info_portion(std::uint16_t npc_id, const char* info_id, bool enabled);
void on_host_npc_community_change(std::uint16_t npc_id, const char* community);
void on_host_community_relation_change(const char* from, const char* to, std::int32_t value);
bool on_host_monster_ability(std::uint16_t monster_id, std::uint16_t target_entity_id,
                             std::uint8_t kind, float intensity, std::uint32_t duration_ms);
bool on_host_tele_grab(std::uint16_t caster_id, std::uint16_t object_id, const Fvector& pos, const Fvector& vel);
void on_host_tele_release(std::uint16_t caster_id, std::uint16_t object_id, const Fvector& pos, const Fvector& vel);
bool on_host_controller_psy_hit(std::uint16_t monster_id, std::uint16_t target_entity_id,
                                float intensity, std::uint32_t duration_ms);
void forget_creature_mirror(CSE_ALifeDynamicObject& object);
}
