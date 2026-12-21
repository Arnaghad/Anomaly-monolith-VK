#pragma once

#include "xrr_env_wire.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace xrr
{
bool is_syncable_info_portion(std::string_view info_id);

void set_env_sync_active(bool active);
void reset_env_sync();

std::optional<TimeSync> sample_host_time_sync(bool force, std::uint32_t now_ms);
void apply_peer_time_sync(const TimeSync& sync);

std::optional<WeatherSync> sample_host_weather_sync(bool force);
void apply_peer_weather_sync(const WeatherSync& sync);

std::vector<InfoPortionBatch> capture_host_info_portion_batches();
std::vector<InfoPortionEvent> take_local_info_portion_events();
void apply_remote_info_portion_event(const InfoPortionEvent& event);
}
