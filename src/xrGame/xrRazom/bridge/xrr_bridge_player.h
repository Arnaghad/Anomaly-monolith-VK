#pragma once

template <class T> struct _vector3;
class CWeapon;

namespace xrr
{
struct WeaponStateEdge;

void on_local_weapon_reload(const CWeapon& weapon, WeaponStateEdge edge);
void on_local_weapon_shot(const CWeapon& weapon, const _vector3<float>& origin, const _vector3<float>& dir);
void on_local_grenade_throw(const char* section, const _vector3<float>& origin, const _vector3<float>& dir, float force);
bool on_local_actor_hit_clamp(float current_hp, float& in_out_power);
void on_local_actor_death();
}
