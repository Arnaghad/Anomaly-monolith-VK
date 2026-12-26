#include "../../StdAfx.h"

#include "xrr_voice_engine.h"

#include "../../Actor.h"
#include "../../ActorCondition.h"
#include "../../CustomZone.h"
#include "../../Level.h"
#include "alife_space.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace xrr
{
namespace
{
constexpr u32 kPassPeriodMs = 250u;
constexpr float kElectricRangeM = 15.0f;

std::atomic<bool> g_surge_active{false};
std::atomic<bool> g_psi_active{false};
std::atomic<float> g_own_interference{0.0f};
u32 g_last_pass_ms = 0;
bool g_pass_primed = false;

float sample_zone_interference(CActor* actor)
{
    if (!actor || !g_pGameLevel || actor->getDestroy() || !actor->g_Alive())
        return 0.0f;

    float level = 0.0f;
    const float rad_scale = actor->conditions().GetZoneMaxPower(ALife::infl_rad);
    if (rad_scale > 1.0e-5f && !actor->Holder())
    {
        const float ground_rad = actor->conditions().GetInjuriousMaterialDamage() / rad_scale;
        if (std::isfinite(ground_rad))
            level = std::max(level, ground_rad);
    }

    xr_vector<CObject*> nearest;
    Level().ObjectSpace.GetNearest(nearest, actor->Position(), kElectricRangeM, nullptr);
    const Fvector pos = actor->Position();
    for (CObject* obj : nearest)
    {
        if (!obj || obj->getDestroy())
            continue;
        CCustomZone* zone = smart_cast<CCustomZone*>(obj);
        if (!zone || !zone->IsEnabled() || !zone->CFORM())
            continue;

        float dist = 0.0f;
        float radius = 0.0f;
        zone->CalcDistanceTo(pos, dist, radius);
        const ALife::EHitType ht = zone->GetHitType();
        if (ht == ALife::eHitTypeRadiation && rad_scale > 1.0e-5f)
        {
            const float p = zone->Power(dist, radius) / rad_scale;
            if (std::isfinite(p))
                level = std::max(level, p);
        }
        else if (ht == ALife::eHitTypeShock)
        {
            const float e = 1.0f - dist / kElectricRangeM;
            if (std::isfinite(e))
                level = std::max(level, e);
        }
    }

    return std::clamp(level, 0.0f, 1.0f);
}
} // namespace

void voice_set_emission(bool is_psi, bool active)
{
    if (is_psi)
        g_psi_active.store(active, std::memory_order_release);
    else
        g_surge_active.store(active, std::memory_order_release);
}

void voice_interference_tick(bool rule_enabled, u32 now_ms)
{
    if (!rule_enabled)
    {
        g_own_interference.store(0.0f, std::memory_order_release);
        g_pass_primed = false;
        return;
    }

    if (g_surge_active.load(std::memory_order_acquire) || g_psi_active.load(std::memory_order_acquire))
    {
        g_own_interference.store(1.0f, std::memory_order_release);
        g_last_pass_ms = now_ms;
        g_pass_primed = true;
        return;
    }

    if (g_pass_primed && (now_ms - g_last_pass_ms) < kPassPeriodMs)
        return;

    g_last_pass_ms = now_ms;
    g_pass_primed = true;
    g_own_interference.store(sample_zone_interference(Actor()), std::memory_order_release);
}

float voice_own_interference()
{
    return g_own_interference.load(std::memory_order_acquire);
}

void voice_interference_reset()
{
    g_surge_active.store(false, std::memory_order_release);
    g_psi_active.store(false, std::memory_order_release);
    g_own_interference.store(0.0f, std::memory_order_release);
    g_last_pass_ms = 0;
    g_pass_primed = false;
}
} // namespace xrr
