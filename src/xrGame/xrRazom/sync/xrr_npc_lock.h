#pragma once

#include "../net/xrr_messages.h"
#include "../core/xrr_wire.h"
#include <algorithm>
#include <optional>

namespace xrr
{
enum class NpcPurpose : std::uint8_t { talk = 1, trade = 2 };
struct NpcLock
{
    std::uint16_t npc = 0xffff;
    NpcPurpose purpose = NpcPurpose::talk;
    std::uint32_t token = 0;
    bool operator==(const NpcLock&) const = default;
};

struct NpcLockEvent
{
    MessageType type;
    NpcLock lock;
    bool granted = false;
};

inline WireBytes encode_npc_lock(const NpcLockEvent& event)
{
    WireWriter out;
    out.u8(static_cast<std::uint8_t>(event.type));
    out.u16(event.lock.npc);
    out.u8(static_cast<std::uint8_t>(event.lock.purpose));
    out.u32(event.lock.token);
    if (event.type == MessageType::NPC_LOCK_RESULT)
        out.u8(event.granted);
    return std::move(out).take();
}

inline std::optional<NpcLockEvent> decode_npc_lock(std::span<const std::uint8_t> bytes)
{
    WireReader in(bytes);
    const auto type = static_cast<MessageType>(in.u8());
    if (type != MessageType::NPC_LOCK && type != MessageType::NPC_UNLOCK && type != MessageType::NPC_LOCK_RESULT)
        return std::nullopt;
    NpcLock lock{in.u16(), static_cast<NpcPurpose>(in.u8()), in.u32()};
    const auto granted = type == MessageType::NPC_LOCK_RESULT ? in.u8() : 0;
    if (!in.finished() || lock.npc == 0 || lock.npc == 0xffff || !lock.token || granted > 1 ||
        (lock.purpose != NpcPurpose::talk && lock.purpose != NpcPurpose::trade))
        return std::nullopt;
    return NpcLockEvent{type, lock, granted != 0};
}

// Identity comes exclusively from the connection. A stale release cannot free a later claim.
class NpcLockBook
{
public:
    struct Claim { std::uint64_t owner; NpcLock lock; };
    bool acquire(std::uint64_t owner, NpcLock lock)
    {
        if (!owner || !lock.token || !lock.npc || lock.npc == 0xffff)
            return false;
        for (const auto& claim : entries_)
            if (claim.owner == owner || claim.lock.npc == lock.npc)
                return claim.owner == owner && claim.lock == lock;
        entries_.push_back({owner, lock});
        return true;
    }

    bool release(std::uint64_t owner, NpcLock lock)
    {
        return std::erase_if(entries_, [&](const auto& claim) {
            return claim.owner == owner && claim.lock == lock;
        }) != 0;
    }

    void disconnect(std::uint64_t owner)
    {
        std::erase_if(entries_, [owner](const auto& claim) { return claim.owner == owner; });
    }

    bool holds(std::uint64_t owner, std::uint16_t npc, NpcPurpose purpose) const
    {
        return std::any_of(entries_.begin(), entries_.end(), [&](const Claim& claim) {
            return claim.owner == owner && claim.lock.npc == npc && claim.lock.purpose == purpose;
        });
    }

    bool holds_npc(std::uint64_t owner, std::uint16_t npc) const
    {
        return std::any_of(entries_.begin(), entries_.end(), [&](const Claim& claim) {
            return claim.owner == owner && claim.lock.npc == npc;
        });
    }

    const std::vector<Claim>& entries() const { return entries_; }

private:
    std::vector<Claim> entries_;
};
}
