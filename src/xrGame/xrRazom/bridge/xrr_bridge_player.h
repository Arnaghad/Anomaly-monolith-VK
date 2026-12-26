#pragma once

#include "Include/xrRender/animation_motion.h"

#include <cstdint>

template <class T> struct _vector3;
class CActor;
class CWeapon;
class CObject;
class CEntityAlive;

namespace xrr
{
struct WeaponStateEdge;

void on_local_weapon_reload(const CWeapon& weapon, WeaponStateEdge edge);
void on_local_weapon_shot(const CWeapon& weapon, const _vector3<float>& origin, const _vector3<float>& dir);
void on_local_grenade_throw(const char* section, const _vector3<float>& origin, const _vector3<float>& dir, float force);
void on_local_actor_condition_clamp(float curr_health, float& in_out_delta_health,
                                    float& in_out_delta_rad, float& in_out_delta_psy,
                                    bool is_direct_hit, bool invuln_active);
bool intercept_local_actor_kill(std::uint16_t who_id);
bool is_local_actor_downed();
bool is_local_actor_respawning();
bool is_local_actor_incapacitated();
bool is_remote_authored(const CObject* object);
bool is_host_session();
bool any_live_player_matches(bool (*predicate)(const CEntityAlive*, void*), void* context);
bool on_set_camp_key_pressed();
void on_local_actor_death();

// Emotes / third-person camera glide
MotionID local_full_body_motion(const CActor* actor, const MotionID& current_legs);
void emote_keypress();
bool emote_playing(const CActor* actor);
float emote_pivot_drop(CActor* actor);
void emote_glide_camera(CActor* actor, float dt);
bool emote_camera_in_head(CActor* actor);
bool emote_takes_key(int action);
}
