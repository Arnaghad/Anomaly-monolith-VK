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
void forget_creature_mirror(CSE_ALifeDynamicObject& object);
}
