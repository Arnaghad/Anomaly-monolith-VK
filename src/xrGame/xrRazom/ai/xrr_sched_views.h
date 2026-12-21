#pragma once

#include <cstdint>
#include <span>

namespace xrr
{
void refresh_guest_switch_view(std::span<const std::uint16_t> avatar_ids);
inline void refresh_guest_switch_view(std::uint16_t avatar_id)
{
    refresh_guest_switch_view(std::span<const std::uint16_t>(&avatar_id, 1));
}
}
