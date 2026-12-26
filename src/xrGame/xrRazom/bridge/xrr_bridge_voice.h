#pragma once

#include <cstdint>

namespace xrr
{
void on_voice_ptt_key(bool down);
std::uint8_t voice_talk_state(std::uint64_t player_id); // 0=none, 1=direct, 2=radio, 3=muted
bool is_voice_talking(std::uint64_t player_id);
} // namespace xrr
