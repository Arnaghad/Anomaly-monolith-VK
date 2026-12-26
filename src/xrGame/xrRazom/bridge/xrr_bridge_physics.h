#pragma once

#include "xrCore/_vector3d.h"
#include <cstdint>

class CObject;
class CSE_Abstract;
class CSE_ALifeDynamicObject;
class CPhysicsShellHolder;
struct SHit;

namespace xrr
{
bool send_peer_destroyable_hit(std::uint16_t target_id, const SHit& hit);
void on_destroyable_destroyed(std::uint16_t object_id, const Fvector& hit_dir);
void on_explosive_exploded(std::uint16_t object_id, std::uint16_t initiator_id,
                           const Fvector& pos, const Fvector& normal);
bool is_peer_explosion();
void on_phys_impulse(std::uint16_t target_id, const Fvector& hit_pos,
                     const Fvector& dir, float impulse, std::uint16_t bone_id);
bool is_peer_kinematic_prop(std::uint16_t id);
bool corpse_drag_capture(CPhysicsShellHolder* obj, std::uint16_t element);
bool corpse_drag_release();
void on_world_object_online(CSE_ALifeDynamicObject& object);
void on_world_object_offline(CSE_ALifeDynamicObject& object);
void on_world_object_released(CSE_Abstract& object);
void on_alife_entity_spawned_id(std::uint16_t id);
void on_corpse_died(std::uint16_t id);

// Engine-side force helpers implemented in DestroyablePhysicsObject / BreakableObject / ExplosiveItem / HangingLamp.
bool force_destroy_object(CObject* obj, const Fvector& hit_dir);
bool force_break_object(CObject* obj);
bool force_explode_object(CObject* obj, std::uint16_t initiator_id,
                          const Fvector& pos, const Fvector& normal);
bool hide_explosive_object(CObject* obj);
bool force_kill_lamp(CObject* obj);
bool is_explosive_item(CObject* obj);
} // namespace xrr
