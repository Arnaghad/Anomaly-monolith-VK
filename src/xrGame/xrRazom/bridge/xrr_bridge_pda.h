#pragma once

#include <cstdint>

namespace xrr
{
bool is_peer_session_for_marks();
bool forward_map_mark_edit(std::uint32_t id, const char* level, float x, float y, float z,
                           std::uint8_t icon, const char* text, std::uint32_t argb, bool remove);
void on_map_mark_applied_local(std::uint32_t id, const char* level, float x, float y, float z,
                               std::uint8_t icon, const char* text, std::uint64_t owner,
                               std::uint32_t argb, bool remove);

void on_lua_map_spot_added(std::uint16_t id, const char* spot_type, const char* hint, bool serializable);
void on_lua_map_spot_removed(std::uint16_t id, const char* spot_type);
void on_lua_map_spot_hint_changed(std::uint16_t id, const char* spot_type, const char* hint);
void on_lua_map_all_spots_removed(std::uint16_t id);
} // namespace xrr
