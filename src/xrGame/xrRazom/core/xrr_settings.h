#pragma once

#include "../sync/xrr_stage10_voice_wire.h"

#include <cstdint>
#include <string_view>

namespace xrr
{
inline constexpr std::uint32_t xrr_flag_online = (1u << 0);
inline constexpr std::uint32_t xrr_flag_steam = (1u << 1);
inline constexpr std::uint32_t xrr_flag_host_steam = (1u << 2);
inline constexpr std::uint32_t xrr_flag_show_names = (1u << 3);
inline constexpr std::uint32_t xrr_flag_show_party_hud = (1u << 4);
inline constexpr std::uint32_t xrr_flag_allow_save_load = (1u << 5);
inline constexpr std::uint32_t xrr_flag_allow_level_change = (1u << 6);
inline constexpr std::uint32_t xrr_flag_friendly_fire = (1u << 7);
inline constexpr std::uint32_t xrr_flag_voice_enable = (1u << 8);
inline constexpr std::uint32_t xrr_flag_voice_denoise = (1u << 9);
inline constexpr std::uint32_t xrr_flag_voice_radio = (1u << 10);
inline constexpr std::uint32_t xrr_flag_voice_interference = (1u << 11);

bool xrr_online_enabled();
bool xrr_steam_enabled();
bool xrr_host_steam_enabled();
bool xrr_allow_save_load();
bool xrr_allow_level_change();
bool xrr_friendly_fire_enabled();
bool xrr_show_names_enabled();
bool xrr_show_party_hud_enabled();
int xrr_nameplate_distance();
int xrr_ads_overlay_alpha();
int xrr_lan_port();
int xrr_max_players();

bool xrr_voice_enabled();
bool xrr_voice_denoise_enabled();
bool xrr_voice_radio_enabled();
bool xrr_voice_interference_enabled();
int xrr_voice_volume();
int xrr_voice_radio_volume();
int xrr_voice_radio_noise();
int xrr_voice_mic_volume();
int xrr_voice_sensitivity();
int xrr_voice_range();
VoiceMode xrr_voice_mode();
std::string_view xrr_voice_device();

void register_settings_commands(void (*on_changed)(), bool (*is_session_connected)() = nullptr);
void set_xrr_steam_initial_flag(bool enabled);
} // namespace xrr
