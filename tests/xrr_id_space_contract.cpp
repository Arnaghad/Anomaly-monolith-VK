#include "xrCore/xrCore.h"
#include "id_generator.h"
#include "core/xrr_id_space.h"

#include <array>
#include <iostream>
#include <vector>

namespace
{
using namespace xrr;
using EngineIdGenerator = CID_Generator<u32, u8, u16, u8, u16, 0, u16(-2), 256, u16(-1)>;

class GeneratorAdapter final : public IdAllocator
{
public:
    EngineIdGenerator gen;

    std::uint32_t free_count() const override { return gen.free_count(); }
    bool is_free(std::uint16_t id) const override { return gen.bIsFree(id); }
    std::uint16_t allocate() override { return gen.tfGetID(no_entity_id); }
    bool reserve(std::uint16_t id) override
    {
        if (!gen.bIsFree(id))
            return false;
        gen.tfGetID(id);
        return true;
    }
    void release(std::uint16_t id) override { gen.vfFreeID(id, 0); }
};

bool wire_codec_contract()
{
    constexpr std::array<std::uint16_t, 3> valid_ids{42, 100, 5000};
    const auto grant_wire = encode_id_lease_grant(valid_ids);
    if (!grant_wire)
        return false;
    const auto grant_decoded = decode_id_lease_grant(*grant_wire);
    if (!grant_decoded || grant_decoded->size() != valid_ids.size() ||
        (*grant_decoded)[0] != 42 || (*grant_decoded)[1] != 100 || (*grant_decoded)[2] != 5000)
        return false;

    auto with_trailing = *grant_wire;
    with_trailing.push_back(0);
    if (decode_id_lease_grant(with_trailing))
        return false;

    constexpr std::array<std::uint16_t, 1> zero_id{0};
    constexpr std::array<std::uint16_t, 1> no_id{no_entity_id};
    constexpr std::array<std::uint16_t, 1> sentinel{wire_sentinel_self};
    constexpr std::array<std::uint16_t, 2> duplicate{77, 77};
    std::vector<std::uint16_t> oversized(id_lease_max_grant + 1);
    for (std::size_t i = 0; i < oversized.size(); ++i)
        oversized[i] = static_cast<std::uint16_t>(i + 1);

    if (encode_id_lease_grant({}) || encode_id_lease_grant(zero_id) || encode_id_lease_grant(no_id) ||
        encode_id_lease_grant(sentinel) || encode_id_lease_grant(duplicate) || encode_id_lease_grant(oversized))
        return false;

    const IdLeaseRefill refill_req{.claimed_player_id = 0x0102030405060708ULL, .wanted = 256};
    const auto refill_wire = encode_id_lease_refill(refill_req);
    const auto refill_decoded = decode_id_lease_refill(refill_wire);
    if (!refill_decoded || refill_decoded->claimed_player_id != refill_req.claimed_player_id ||
        refill_decoded->wanted != refill_req.wanted)
        return false;

    auto refill_trailing = refill_wire;
    refill_trailing.push_back(1);
    const auto refill_zero = encode_id_lease_refill({.claimed_player_id = 1, .wanted = 0});
    const auto refill_big = encode_id_lease_refill({.claimed_player_id = 1, .wanted = id_lease_max_grant + 1});
    return !decode_id_lease_refill(refill_trailing) && !decode_id_lease_refill(refill_zero) &&
        !decode_id_lease_refill(refill_big);
}

bool host_lease_book_contract()
{
    GeneratorAdapter allocator;
    allocator.reserve(0); // Actor slot.
    HostIdLeaseBook book;
    if (book.reserve_wire_sentinels(allocator) != 3)
        return false;
    for (const std::uint16_t s : wire_sentinel_ids)
    {
        if (allocator.is_free(s))
            return false;
    }

    const auto granted = book.grant_lease(allocator, 1001, id_lease_initial);
    if (granted.size() != id_lease_initial || !book.has_lease(1001) || book.lease_size(1001) != id_lease_initial)
        return false;
    if (book.owner_of(granted.front()) != 1001 || allocator.is_free(granted.front()))
        return false;

    // Consume one ID without freeing it back to the generator.
    const std::uint16_t consumed = granted.front();
    if (!book.consume(1001, consumed) || book.owner_of(consumed) != 0 || allocator.is_free(consumed) ||
        book.lease_size(1001) != id_lease_initial - 1)
        return false;

    // Adopt a free leasable ID for the peer, reject duplicate/occupied/non-leasable, then free with lease.
    const std::uint16_t adopted = 42000;
    if (!allocator.is_free(adopted) || !book.adopt(allocator, 1001, adopted) ||
        allocator.is_free(adopted) || book.owner_of(adopted) != 1001 ||
        book.lease_size(1001) != id_lease_initial ||
        book.adopt(allocator, 1001, adopted) || book.adopt(allocator, 2002, adopted) ||
        book.adopt(allocator, 1001, 0) || book.adopt(allocator, 0, 42001))
        return false;
    // After consume, the ID is still occupied in allocator so adopt must refuse it until freed.
    if (!book.consume(1001, adopted) || allocator.is_free(adopted) || book.adopt(allocator, 1001, adopted))
        return false;
    allocator.release(adopted);
    if (!book.adopt(allocator, 1001, adopted) || book.owner_of(adopted) != 1001)
        return false;
    if (book.free_lease(allocator, 1001) != id_lease_initial || !allocator.is_free(adopted))
        return false;
    // Re-grant a 511-ID lease so the existing replace-lease assertions below stay intact.
    if (book.grant_lease(allocator, 1001, id_lease_initial - 1).size() != id_lease_initial - 1)
        return false;

    // Replace existing lease frees the remaining 511 IDs and mints a fresh small lease.
    const auto replaced = book.grant_lease(allocator, 1001, 4, true);
    if (replaced.size() != 4 || book.lease_size(1001) != 4 || allocator.is_free(consumed))
        return false;

    // Reconcile after load: occupy one leased ID as a saved entity, ensure the other 3 are re-reserved.
    GeneratorAdapter reloaded;
    reloaded.reserve(0);
    const std::uint16_t taken_by_save = replaced[0];
    reloaded.reserve(taken_by_save);
    if (book.reconcile_after_load(reloaded) != 1 || book.owner_of(taken_by_save) != 0 ||
        book.lease_size(1001) != 3 || reloaded.is_free(replaced[1]))
        return false;

    // Clamp at id_lease_host_reserve: reserve sentinels first, then drain down to reserve + 2.
    if (book.reserve_wire_sentinels(reloaded) != 3)
        return false;
    while (reloaded.free_count() > id_lease_host_reserve + 2)
        reloaded.allocate();
    const auto clamped = book.grant_lease(reloaded, 2002, 100);
    if (clamped.size() != 2 || book.available_for_lease(reloaded) != 0)
        return false;
    if (!book.grant_lease(reloaded, 3003, 10).empty())
        return false;

    return book.free_all(reloaded) == 5 && !book.has_lease(1001) && !book.has_lease(2002);
}

bool peer_lease_pool_contract()
{
    GeneratorAdapter world1;
    world1.reserve(0);
    PeerIdLeasePool pool;

    std::vector<std::uint16_t> initial_ids;
    initial_ids.reserve(id_lease_initial);
    for (std::uint16_t id = 100; id < 100 + id_lease_initial; ++id)
        initial_ids.push_back(id);
    pool.stash_lease(initial_ids);
    if (!pool.has_stash())
        return false;

    // Prepare world IDs once; second call must be latched.
    if (!pool.prepare_world_ids(world1) || pool.prepare_world_ids(world1))
        return false;
    if (pool.has_stash() || pool.world_generation() != 1 || pool.pool_generation() != 1 ||
        pool.size() != id_lease_initial)
        return false;

    // Draw down to the refill threshold: refill fires once when dropping below 256.
    std::uint16_t wanted = 0;
    for (std::uint32_t i = 0; i < id_lease_initial / 2 + 1; ++i)
    {
        const auto drawn = pool.draw(10);
        if (!drawn.id)
            return false;
        if (drawn.refill_wanted)
            wanted = drawn.refill_wanted;
    }
    if (wanted != id_lease_initial - (id_lease_refill_threshold - 1))
        return false;

    // Refill in flight suppresses repeat request within 1200 frames, retries after > 1200 frames.
    if (pool.draw(500).refill_wanted != 0)
        return false;
    const auto retry = pool.draw(10 + id_lease_refill_retry_frames + 1);
    if (!retry.id || retry.refill_wanted == 0)
        return false;

    // Withdraw frees the ID back into the current world generator.
    const std::uint16_t withdrawn = initial_ids.front();
    if (!pool.holds(withdrawn) || world1.is_free(withdrawn) || !pool.withdraw(world1, withdrawn) ||
        pool.holds(withdrawn) || !world1.is_free(withdrawn))
        return false;

    // Simulate world reload with a fresh generator: old pool IDs belong to gen 1 != gen 2 and must NOT be freed.
    pool.reset_world_latch();
    GeneratorAdapter world2;
    world2.reserve(0);
    if (!pool.prepare_world_ids(world2) || pool.world_generation() != 2 || pool.pool_generation() != 1)
        return false;
    if (pool.clear(world2) != 0 || pool.size() != 0)
        return false;

    // Verify starvation counter increments when drawing from an empty pool after a grant.
    if (!pool.apply_grant(world2, std::span{initial_ids}.first(1)) || !pool.draw(0).id)
        return false;
    if (pool.draw(0).id || pool.starved_mints() != 1)
        return false;
    return true;
}
}

int main()
{
    if (!wire_codec_contract())
    {
        std::cerr << "xrRazom ID space wire codec contract failed\n";
        return 1;
    }
    if (!host_lease_book_contract())
    {
        std::cerr << "xrRazom ID space host lease book contract failed\n";
        return 1;
    }
    if (!peer_lease_pool_contract())
    {
        std::cerr << "xrRazom ID space peer lease pool contract failed\n";
        return 1;
    }
    return 0;
}
