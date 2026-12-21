#include "../../StdAfx.h"
#include "../../Actor.h"
#include "../../Level.h"
#include "../../ai_space.h"
#include "../../alife_registry_wrappers.h"
#include "../../alife_simulator.h"
#include "../../alife_time_manager.h"
#include "../../xrEngine/Environment.h"
#include "../../xrEngine/IGame_Persistent.h"
#include "../bridge/xrr_bridge_env.h"
#include "xrr_env_sync.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <unordered_set>

namespace xrr
{
namespace
{
struct LocalInfoOp
{
    std::string info;
    bool add = true;
};

constexpr std::uint32_t time_sync_period_ms = 5000;
constexpr std::uint64_t time_sync_jump_threshold_ms = 5000;
constexpr std::uint64_t time_apply_threshold_ms = 2000;
constexpr float time_factor_epsilon = 1e-4f;
constexpr std::size_t max_pending_local_info_ops = 4096;
constexpr std::uint64_t ms_per_day = 86400000ULL;

bool env_sync_active = false;
int suppress_info_echo_depth = 0;

bool time_seeded = false;
std::uint64_t last_sent_time_ms = 0;
float last_sent_time_factor = 1.f;
std::uint32_t last_sent_wall_ms = 0;

std::string last_sent_weather;
std::deque<LocalInfoOp> pending_local_info_ops;

struct SuppressInfoEchoGuard
{
    SuppressInfoEchoGuard() { ++suppress_info_echo_depth; }
    ~SuppressInfoEchoGuard() { --suppress_info_echo_depth; }
};

std::uint64_t abs_diff_u64(std::uint64_t a, std::uint64_t b)
{
    return a > b ? a - b : b - a;
}
}

bool is_syncable_info_portion(std::string_view info_id)
{
    if (info_id.empty() || info_id.size() > max_info_portion_len ||
        info_id.find('\0') != std::string_view::npos)
        return false;
    if (info_id.starts_with("ui_"))
        return false;
    return true;
}

void on_local_info_portion_given(const char* info_id)
{
    if (!env_sync_active || suppress_info_echo_depth > 0 || !info_id)
        return;
    const std::string_view name(info_id);
    if (!is_syncable_info_portion(name) || pending_local_info_ops.size() >= max_pending_local_info_ops)
        return;
    pending_local_info_ops.push_back({std::string(name), true});
}

void on_local_info_portion_disabled(const char* info_id)
{
    if (!env_sync_active || suppress_info_echo_depth > 0 || !info_id)
        return;
    const std::string_view name(info_id);
    if (!is_syncable_info_portion(name) || pending_local_info_ops.size() >= max_pending_local_info_ops)
        return;
    pending_local_info_ops.push_back({std::string(name), false});
}

void set_env_sync_active(bool active)
{
    env_sync_active = active;
    if (!active)
        pending_local_info_ops.clear();
}

void reset_env_sync()
{
    env_sync_active = false;
    suppress_info_echo_depth = 0;
    time_seeded = false;
    last_sent_time_ms = 0;
    last_sent_time_factor = 1.f;
    last_sent_wall_ms = 0;
    last_sent_weather.clear();
    pending_local_info_ops.clear();
}

std::optional<TimeSync> sample_host_time_sync(bool force, std::uint32_t now_ms)
{
    const auto* alife = ai().get_alife();
    if (!alife || !g_pGameLevel)
        return std::nullopt;
    const std::uint64_t game_time_ms = alife->time_manager().game_time();
    const float time_factor = alife->time_manager().time_factor();
    if (game_time_ms == 0 || !std::isfinite(time_factor) || time_factor <= 0.f || time_factor > 10000.f)
        return std::nullopt;

    bool should_send = force || !time_seeded;
    if (!should_send)
    {
        const std::uint32_t elapsed_ms = now_ms - last_sent_wall_ms;
        const std::uint64_t expected_ms = last_sent_time_ms +
            static_cast<std::uint64_t>(std::max(0.f, last_sent_time_factor) * static_cast<float>(elapsed_ms));
        should_send = elapsed_ms >= time_sync_period_ms ||
            std::fabs(time_factor - last_sent_time_factor) > time_factor_epsilon ||
            abs_diff_u64(game_time_ms, expected_ms) > time_sync_jump_threshold_ms;
    }
    if (!should_send)
        return std::nullopt;

    time_seeded = true;
    last_sent_time_ms = game_time_ms;
    last_sent_time_factor = time_factor;
    last_sent_wall_ms = now_ms;
    return TimeSync{game_time_ms, time_factor};
}

void apply_peer_time_sync(const TimeSync& sync)
{
    const auto* alife_c = ai().get_alife();
    if (!alife_c || !g_pGameLevel || sync.game_time_ms == 0 ||
        !std::isfinite(sync.time_factor) || sync.time_factor <= 0.f || sync.time_factor > 10000.f)
        return;

    auto* alife = const_cast<CALifeSimulator*>(alife_c);
    auto& tm = alife->time_manager();
    const std::uint64_t local_time_ms = tm.game_time();
    const float local_factor = tm.time_factor();
    const bool factor_changed = std::fabs(sync.time_factor - local_factor) > time_factor_epsilon;
    const bool time_jumped = abs_diff_u64(sync.game_time_ms, local_time_ms) > time_apply_threshold_ms;

    if (factor_changed)
        tm.set_time_factor(sync.time_factor);
    if (!time_jumped)
        return;

    tm.set_game_time(sync.game_time_ms);
    tm.set_time_factor(sync.time_factor);
    Level().SetGameTimeFactor(sync.game_time_ms, sync.time_factor);
    Level().SetEnvironmentGameTimeFactor(sync.game_time_ms, sync.time_factor);
    if (g_pGamePersistent)
    {
        auto& env = g_pGamePersistent->Environment();
        const float seconds_of_day = static_cast<float>(sync.game_time_ms % ms_per_day) * 0.001f;
        env.SetGameTime(seconds_of_day, sync.time_factor);
        if (local_time_ms > sync.game_time_ms)
            env.Invalidate();
    }
}

std::optional<WeatherSync> sample_host_weather_sync(bool force)
{
    if (!g_pGamePersistent)
        return std::nullopt;
    const shared_str current = g_pGamePersistent->Environment().GetWeather();
    if (!current.size() || current.size() > max_weather_name_len)
        return std::nullopt;
    const std::string_view name(current.c_str(), current.size());
    if (name.find('\0') != std::string_view::npos)
        return std::nullopt;
    if (!force && name == last_sent_weather)
        return std::nullopt;
    last_sent_weather.assign(name);
    return WeatherSync{last_sent_weather, force};
}

void apply_peer_weather_sync(const WeatherSync& sync)
{
    if (!g_pGamePersistent || sync.weather.empty() || sync.weather.size() > max_weather_name_len)
        return;
    auto& env = g_pGamePersistent->Environment();
    const shared_str current = env.GetWeather();
    const std::string_view current_name = current.size() ? std::string_view(current.c_str(), current.size()) : std::string_view{};
    if (!sync.forced && current_name == sync.weather)
        return;
    env.SetWeather(shared_str(sync.weather.c_str()), sync.forced);
}

std::vector<InfoPortionBatch> capture_host_info_portion_batches()
{
    std::vector<InfoPortionBatch> batches;
    const auto* actor = Actor();
    if (!actor || actor->getDestroy())
        return batches;
    const auto* wrapper = actor->xrr_known_info_registry();
    if (!wrapper)
        return batches;
    const KNOWN_INFO_VECTOR* known = wrapper->registry().objects_ptr();
    if (!known || known->empty())
        return batches;

    std::unordered_set<std::string> seen;
    InfoPortionBatch current;
    for (const auto& entry : *known)
    {
        if (!entry.size())
            continue;
        const std::string_view name(entry.c_str(), entry.size());
        if (!is_syncable_info_portion(name))
            continue;
        std::string key(name);
        if (!seen.insert(key).second)
            continue;
        current.infos.push_back(std::move(key));
        if (current.infos.size() >= max_info_portions_per_packet)
        {
            batches.push_back(std::move(current));
            current = {};
        }
    }
    if (!current.infos.empty())
        batches.push_back(std::move(current));
    return batches;
}

std::vector<InfoPortionEvent> take_local_info_portion_events()
{
    std::vector<InfoPortionEvent> out;
    if (pending_local_info_ops.empty())
        return out;

    InfoPortionBatch batch;
    auto flush_batch = [&]()
    {
        if (!batch.infos.empty())
        {
            out.emplace_back(std::move(batch));
            batch = {};
        }
    };

    while (!pending_local_info_ops.empty())
    {
        auto op = std::move(pending_local_info_ops.front());
        pending_local_info_ops.pop_front();
        if (op.add)
        {
            batch.infos.push_back(std::move(op.info));
            if (batch.infos.size() >= max_info_portions_per_packet)
                flush_batch();
        }
        else
        {
            flush_batch();
            out.emplace_back(InfoPortionDisable{std::move(op.info)});
        }
    }
    flush_batch();
    return out;
}

void apply_remote_info_portion_event(const InfoPortionEvent& event)
{
    auto* actor = Actor();
    if (!actor || actor->getDestroy())
        return;

    SuppressInfoEchoGuard guard;
    if (const auto* batch = std::get_if<InfoPortionBatch>(&event))
    {
        for (const auto& info : batch->infos)
        {
            if (!is_syncable_info_portion(info))
                continue;
            const shared_str id(info.c_str());
            if (!actor->HasInfo(id))
                actor->TransferInfo(id, true);
        }
    }
    else if (const auto* disable = std::get_if<InfoPortionDisable>(&event))
    {
        if (!is_syncable_info_portion(disable->info))
            return;
        const shared_str id(disable->info.c_str());
        if (actor->HasInfo(id))
            actor->TransferInfo(id, false);
    }
}
}
