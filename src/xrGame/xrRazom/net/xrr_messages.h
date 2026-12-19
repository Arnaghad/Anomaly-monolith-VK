#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace xrr
{
enum class MessageType : std::uint8_t
{
#define XRR_MSG(name, jf, dir, reach, scope, short_name) name,
#include "xrr_msg_table.h"
#undef XRR_MSG
};

enum class Direction { UP, DOWN, ANY };
enum class Reach { NONE, READY, WORLD, CONNECTED };
enum class Scope { LEVEL, WORLD };
enum class Role { host, peer };

struct Message
{
    std::string_view name;
    bool join_flow;
    Direction direction;
    Reach reach;
    Scope scope;
};

inline constexpr Message messages[]{
#define XRR_MSG(name, jf, dir, reach, scope, short_name) {short_name, jf, Direction::dir, Reach::reach, Scope::scope},
#include "xrr_msg_table.h"
#undef XRR_MSG
};

inline constexpr auto message_count = sizeof(messages) / sizeof(*messages);
static_assert(message_count <= 256);
static_assert(static_cast<std::uint8_t>(MessageType::HELLO) == 0);

constexpr const Message* message_info(std::uint8_t type)
{
    return type < message_count ? &messages[type] : nullptr;
}

constexpr bool accepts_message(Role receiver, std::uint8_t type)
{
    return type < message_count &&
        messages[type].direction != (receiver == Role::host ? Direction::DOWN : Direction::UP);
}

constexpr std::uint32_t message_table_fingerprint()
{
    std::uint32_t fingerprint = 2166136261u;
    const auto add = [&fingerprint](std::string_view text)
    {
        for (const unsigned char byte : text)
            fingerprint = (fingerprint ^ byte) * 16777619u;
    };

    // Keep the donor's row order and hash inputs, including the join-flow marker.
#define XRR_MSG(name, jf, dir, reach, scope, short_name) add(jf ? #name "+" : #name); add(#dir); add(#reach); add(#scope);
#include "xrr_msg_table.h"
#undef XRR_MSG
    return fingerprint;
}
}
