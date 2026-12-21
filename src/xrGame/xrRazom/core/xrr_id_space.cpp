#include "xrr_id_space.h"
#include "../net/xrr_messages.h"

#include <algorithm>
#include <bitset>

namespace xrr
{
namespace
{
bool validate_grant_ids(std::span<const std::uint16_t> ids)
{
    if (ids.empty() || ids.size() > id_lease_max_grant)
        return false;
    std::bitset<no_entity_id> seen;
    for (const std::uint16_t id : ids)
    {
        if (!is_leasable_id(id) || seen[id])
            return false;
        seen.set(id);
    }
    return true;
}
}

std::expected<WireBytes, const char*> encode_id_lease_grant(std::span<const std::uint16_t> ids)
{
    if (!validate_grant_ids(ids))
        return std::unexpected("Invalid xrRazom ID lease grant");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ID_LEASE_GRANT));
    writer.u16(static_cast<std::uint16_t>(ids.size()));
    for (const std::uint16_t id : ids)
        writer.u16(id);
    if (!writer.good())
        return std::unexpected("xrRazom ID lease grant exceeds wire limit");
    return std::move(writer).take();
}

std::expected<std::vector<std::uint16_t>, const char*> decode_id_lease_grant(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ID_LEASE_GRANT))
        return std::unexpected("Expected an xrRazom ID_LEASE_GRANT packet");
    const std::uint16_t count = reader.u16();
    if (!reader.good() || count == 0 || count > id_lease_max_grant)
        return std::unexpected("Invalid xrRazom ID lease grant count");

    std::vector<std::uint16_t> ids;
    ids.reserve(count);
    std::bitset<no_entity_id> seen;
    for (std::uint16_t i = 0; i < count; ++i)
    {
        const std::uint16_t id = reader.u16();
        if (!reader.good() || !is_leasable_id(id) || seen[id])
            return std::unexpected("Invalid or duplicate ID in xrRazom ID_LEASE_GRANT");
        seen.set(id);
        ids.push_back(id);
    }
    if (!reader.finished())
        return std::unexpected("Trailing bytes in xrRazom ID_LEASE_GRANT");
    return ids;
}

WireBytes encode_id_lease_refill(const IdLeaseRefill& request)
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ID_LEASE_REFILL));
    writer.u64(request.claimed_player_id);
    writer.u16(request.wanted);
    return std::move(writer).take();
}

std::expected<IdLeaseRefill, const char*> decode_id_lease_refill(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ID_LEASE_REFILL))
        return std::unexpected("Expected an xrRazom ID_LEASE_REFILL packet");
    IdLeaseRefill request;
    request.claimed_player_id = reader.u64();
    request.wanted = reader.u16();
    if (!reader.finished() || request.wanted == 0 || request.wanted > id_lease_max_grant)
        return std::unexpected("Invalid xrRazom ID_LEASE_REFILL packet");
    return request;
}

std::size_t HostIdLeaseBook::reserve_wire_sentinels(IdAllocator& allocator)
{
    std::size_t reserved = 0;
    for (const std::uint16_t sentinel : wire_sentinel_ids)
    {
        if (allocator.is_free(sentinel) && allocator.reserve(sentinel))
            ++reserved;
    }
    return reserved;
}

std::uint32_t HostIdLeaseBook::available_for_lease(const IdAllocator& allocator) const
{
    const std::uint32_t free_ids = allocator.free_count();
    return free_ids > id_lease_host_reserve ? free_ids - id_lease_host_reserve : 0;
}

std::vector<std::uint16_t> HostIdLeaseBook::grant_lease(
    IdAllocator& allocator, std::uint64_t peer_id, std::uint32_t wanted, bool replace_existing)
{
    if (replace_existing)
        free_lease(allocator, peer_id);

    reserve_wire_sentinels(allocator);
    const std::uint32_t grant = std::min<std::uint32_t>({wanted, id_lease_max_grant, available_for_lease(allocator)});
    if (grant == 0)
        return {};

    auto& lease = leases_[peer_id];
    lease.reserve(lease.size() + grant);
    std::vector<std::uint16_t> granted;
    granted.reserve(grant);
    for (std::uint32_t i = 0; i < grant; ++i)
    {
        const std::uint16_t id = allocator.allocate();
        if (!is_leasable_id(id))
            continue;
        lease.push_back(id);
        owner_by_id_[id] = peer_id;
        granted.push_back(id);
    }
    if (lease.empty())
        leases_.erase(peer_id);
    return granted;
}

std::uint64_t HostIdLeaseBook::owner_of(std::uint16_t id) const
{
    const auto it = owner_by_id_.find(id);
    return it == owner_by_id_.end() ? 0 : it->second;
}

bool HostIdLeaseBook::has_lease(std::uint64_t peer_id) const
{
    const auto it = leases_.find(peer_id);
    return it != leases_.end() && !it->second.empty();
}

std::size_t HostIdLeaseBook::lease_size(std::uint64_t peer_id) const
{
    const auto it = leases_.find(peer_id);
    return it == leases_.end() ? 0 : it->second.size();
}

bool HostIdLeaseBook::consume(std::uint64_t peer_id, std::uint16_t id)
{
    const auto owner = owner_by_id_.find(id);
    if (owner == owner_by_id_.end() || owner->second != peer_id)
        return false;
    owner_by_id_.erase(owner);

    const auto lease = leases_.find(peer_id);
    if (lease == leases_.end())
        return false;
    auto& ids = lease->second;
    const auto pos = std::ranges::find(ids, id);
    if (pos == ids.end())
        return false;
    ids.erase(pos);
    if (ids.empty())
        leases_.erase(lease);
    return true;
}

bool HostIdLeaseBook::adopt(IdAllocator& allocator, std::uint64_t peer_id, std::uint16_t id)
{
    if (peer_id == 0 || !is_leasable_id(id) || owner_by_id_.contains(id) || !allocator.reserve(id))
        return false;
    leases_[peer_id].push_back(id);
    owner_by_id_.emplace(id, peer_id);
    return true;
}

std::size_t HostIdLeaseBook::free_lease(IdAllocator& allocator, std::uint64_t peer_id)
{
    const auto lease = leases_.find(peer_id);
    if (lease == leases_.end())
        return 0;
    std::size_t released = 0;
    for (const std::uint16_t id : lease->second)
    {
        owner_by_id_.erase(id);
        if (!allocator.is_free(id))
        {
            allocator.release(id);
            ++released;
        }
    }
    leases_.erase(lease);
    return released;
}

std::size_t HostIdLeaseBook::free_all(IdAllocator& allocator)
{
    std::size_t released = 0;
    for (const auto& [peer_id, ids] : leases_)
    {
        for (const std::uint16_t id : ids)
        {
            if (!allocator.is_free(id))
            {
                allocator.release(id);
                ++released;
            }
        }
    }
    leases_.clear();
    owner_by_id_.clear();
    return released;
}

std::size_t HostIdLeaseBook::reconcile_after_load(IdAllocator& allocator)
{
    std::size_t dropped = 0;
    for (auto lease = leases_.begin(); lease != leases_.end();)
    {
        auto& ids = lease->second;
        std::erase_if(ids, [&](std::uint16_t id)
        {
            if (is_leasable_id(id) && allocator.is_free(id) && allocator.reserve(id))
                return false;
            owner_by_id_.erase(id);
            ++dropped;
            return true;
        });
        if (ids.empty())
            lease = leases_.erase(lease);
        else
            ++lease;
    }
    return dropped;
}

void PeerIdLeasePool::stash_lease(std::span<const std::uint16_t> ids)
{
    std::bitset<no_entity_id> seen;
    for (const std::uint16_t id : stash_)
        seen.set(id);
    for (const std::uint16_t id : ids)
    {
        if (!is_leasable_id(id) || seen[id])
            continue;
        seen.set(id);
        stash_.push_back(id);
    }
}

void PeerIdLeasePool::drop_stash()
{
    stash_.clear();
}

bool PeerIdLeasePool::prepare_world_ids(IdAllocator& allocator)
{
    if (world_ids_prepared_)
        return false;
    world_ids_prepared_ = true;
    ++world_generation_;
    if (!stash_.empty())
    {
        std::vector<std::uint16_t> ids;
        ids.swap(stash_);
        apply_grant(allocator, ids);
    }
    return true;
}

void PeerIdLeasePool::reset_world_latch()
{
    world_ids_prepared_ = false;
}

std::size_t PeerIdLeasePool::apply_grant(IdAllocator& allocator, std::span<const std::uint16_t> ids)
{
    if (pool_.empty())
        pool_generation_ = world_generation_;

    std::size_t applied = 0;
    for (const std::uint16_t id : ids)
    {
        if (!is_leasable_id(id) || !allocator.is_free(id) || !allocator.reserve(id))
            continue;
        pool_.push_back(id);
        ++applied;
    }
    if (applied > 0)
    {
        granted_total_ += static_cast<std::uint32_t>(applied);
        refill_in_flight_ = false;
    }
    return applied;
}

PeerIdLeasePool::DrawResult PeerIdLeasePool::draw(std::uint32_t current_frame)
{
    DrawResult result;
    if (pool_.empty())
    {
        if (granted_total_ > 0)
            ++starved_mints_;
        return result;
    }

    result.id = pool_.back();
    pool_.pop_back();

    const bool refill_unanswered = refill_in_flight_ && (current_frame - refill_asked_frame_ > id_lease_refill_retry_frames);
    if ((!refill_in_flight_ || refill_unanswered) && pool_.size() < id_lease_refill_threshold)
    {
        refill_in_flight_ = true;
        refill_asked_frame_ = current_frame;
        result.refill_wanted = static_cast<std::uint16_t>(id_lease_initial - pool_.size());
    }
    return result;
}

bool PeerIdLeasePool::holds(std::uint16_t id) const
{
    return std::ranges::find(pool_, id) != pool_.end();
}

bool PeerIdLeasePool::withdraw(IdAllocator& allocator, std::uint16_t id)
{
    const auto it = std::ranges::find(pool_, id);
    if (it == pool_.end())
        return false;
    pool_.erase(it);
    if (pool_generation_ == world_generation_ && !allocator.is_free(id))
        allocator.release(id);
    return true;
}

std::size_t PeerIdLeasePool::clear(IdAllocator& allocator)
{
    std::size_t released = 0;
    if (pool_generation_ == world_generation_)
    {
        for (const std::uint16_t id : pool_)
        {
            if (!allocator.is_free(id))
            {
                allocator.release(id);
                ++released;
            }
        }
    }
    pool_.clear();
    granted_total_ = 0;
    starved_mints_ = 0;
    refill_in_flight_ = false;
    return released;
}
}
