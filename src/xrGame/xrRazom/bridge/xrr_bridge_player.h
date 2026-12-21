#pragma once

class CWeapon;

namespace xrr
{
struct WeaponStateEdge;

void on_local_weapon_reload(const CWeapon& weapon, WeaponStateEdge edge);
}
