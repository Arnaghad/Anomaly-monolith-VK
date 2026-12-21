#pragma once

#include <cstdint>

namespace xrr
{
inline constexpr std::uint32_t xrr_flag_online = (1u << 0);
inline constexpr std::uint32_t xrr_flag_steam = (1u << 1);
inline constexpr std::uint32_t xrr_flag_host_steam = (1u << 2);
inline constexpr std::uint32_t xrr_flag_show_names = (1u << 3);
inline constexpr std::uint32_t xrr_flag_show_party_hud = (1u << 4);

bool xrr_online_enabled();
bool xrr_steam_enabled();
bool xrr_host_steam_enabled();
bool xrr_show_names_enabled();
bool xrr_show_party_hud_enabled();
int xrr_lan_port();
int xrr_max_players();

void register_settings_commands(void (*on_changed)());
} // namespace xrr
