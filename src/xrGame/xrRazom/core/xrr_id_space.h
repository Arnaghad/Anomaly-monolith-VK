#pragma once

#include "xrr_wire.h"

#include <array>
#include <expected>
#include <optional>
#include <unordered_map>
#include <vector>

namespace xrr
{
inline constexpr std::uint16_t no_entity_id = 0xFFFF;
inline constexpr std::uint16_t wire_sentinel_self = 0xFFFE;
inline constexpr std::uint16_t wire_sentinel_host_actor = 0xFFFD;
inline constexpr std::uint16_t wire_sentinel_own_actor = 0xFFFC;
inline constexpr std::array<std::uint16_t, 3> wire_sentinel_ids{
    wire_sentinel_own_actor, wire_sentinel_host_actor, wire_sentinel_self};

inline constexpr std::uint32_t id_lease_initial = 512;
inline constexpr std::uint32_t id_lease_refill_threshold = id_lease_initial / 2;
inline constexpr std::uint32_t id_lease_host_reserve = 1024;
inline constexpr std::uint16_t id_lease_max_grant = 2048;
inline constexpr std::uint32_t id_lease_refill_retry_frames = 1200;

constexpr bool is_wire_sentinel_id(std::uint16_t id)
{
    return id >= wire_sentinel_own_actor && id <= wire_sentinel_self;
}

constexpr bool is_leasable_id(std::uint16_t id)
{
    return id != 0 && id != no_entity_id && !is_wire_sentinel_id(id);
}

struct IdLeaseRefill
{
    std::uint64_t claimed_player_id = 0;
    std::uint16_t wanted = 0;
};

std::expected<WireBytes, const char*> encode_id_lease_grant(std::span<const std::uint16_t> ids);
std::expected<std::vector<std::uint16_t>, const char*> decode_id_lease_grant(std::span<const std::uint8_t> packet);
WireBytes encode_id_lease_refill(const IdLeaseRefill& request);
std::expected<IdLeaseRefill, const char*> decode_id_lease_refill(std::span<const std::uint8_t> packet);

// Pure C++ wrapper around CID_Generator / xrServer so xrr_protocol stays free of xrCore and steamtypes.h.
struct IdAllocator
{
    virtual ~IdAllocator() = default;
    virtual std::uint32_t free_count() const = 0;
    virtual bool is_free(std::uint16_t id) const = 0;
    virtual std::uint16_t allocate() = 0;
    virtual bool reserve(std::uint16_t id) = 0;
    virtual void release(std::uint16_t id) = 0;
};

class HostIdLeaseBook
{
public:
    std::size_t reserve_wire_sentinels(IdAllocator& allocator);
    std::uint32_t available_for_lease(const IdAllocator& allocator) const;
    std::vector<std::uint16_t> grant_lease(
        IdAllocator& allocator, std::uint64_t peer_id, std::uint32_t wanted, bool replace_existing = false);

    std::uint64_t owner_of(std::uint16_t id) const;
    bool has_lease(std::uint64_t peer_id) const;
    std::size_t lease_size(std::uint64_t peer_id) const;

    bool consume(std::uint64_t peer_id, std::uint16_t id);
    bool adopt(IdAllocator& allocator, std::uint64_t peer_id, std::uint16_t id);
    std::size_t free_lease(IdAllocator& allocator, std::uint64_t peer_id);
    std::size_t free_all(IdAllocator& allocator);
    std::size_t reconcile_after_load(IdAllocator& allocator);

private:
    std::unordered_map<std::uint64_t, std::vector<std::uint16_t>> leases_;
    std::unordered_map<std::uint16_t, std::uint64_t> owner_by_id_;
};

class PeerIdLeasePool
{
public:
    struct DrawResult
    {
        std::optional<std::uint16_t> id;
        std::uint16_t refill_wanted = 0;
    };

    void stash_lease(std::span<const std::uint16_t> ids);
    void drop_stash();

    bool prepare_world_ids(IdAllocator& allocator);
    void reset_world_latch();

    std::size_t apply_grant(IdAllocator& allocator, std::span<const std::uint16_t> ids);
    DrawResult draw(std::uint32_t current_frame);

    bool holds(std::uint16_t id) const;
    bool withdraw(IdAllocator& allocator, std::uint16_t id);
    std::size_t clear(IdAllocator& allocator);

    std::size_t size() const { return pool_.size(); }
    std::uint32_t world_generation() const { return world_generation_; }
    std::uint32_t pool_generation() const { return pool_generation_; }
    std::uint32_t starved_mints() const { return starved_mints_; }
    bool has_stash() const { return !stash_.empty(); }

private:
    std::vector<std::uint16_t> pool_;
    std::vector<std::uint16_t> stash_;
    std::uint32_t world_generation_ = 0;
    std::uint32_t pool_generation_ = 0;
    std::uint32_t granted_total_ = 0;
    std::uint32_t starved_mints_ = 0;
    std::uint32_t refill_asked_frame_ = 0;
    bool world_ids_prepared_ = false;
    bool refill_in_flight_ = false;
};
}
