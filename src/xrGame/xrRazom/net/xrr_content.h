#pragma once

#include "xrr_handshake.h"

class CInifile;

namespace xrr
{
// Call after mounting the game's VFS and loading system.ltx and game.ltx.
std::expected<Hello, std::string> make_content_hello(const CInifile& system, const CInifile& game,
    std::uint64_t player_id, std::string_view nickname);
}
