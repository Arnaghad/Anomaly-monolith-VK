#include "../../StdAfx.h"
#include "../../Level.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../bridge/xrr_bridge_fixtures.h"
#include "xrr_mirror_map.h"
#include "xrr_server_ids.h"

#include <unordered_map>

namespace xrr
{
namespace
{
std::unordered_map<u16, CSE_ALifeDynamicObject*> fixture_mirrors;
}

MirrorClaim claim_mirror_id(const CALifeSimulator& alife, PeerIdLeasePool& leases, std::uint16_t id)
{
    auto& server = alife.server();
    if (!is_leasable_id(id) || alife.objects().object(id, true) || server.ID_to_entity(id))
        return MirrorClaim::conflict;
    if (Level().Objects.net_Find(id))
        return MirrorClaim::pending_destroy;

    ServerIdAllocator allocator(server);
    if (leases.holds(id))
        leases.withdraw(allocator, id);
    return allocator.reserve(id) ? MirrorClaim::claimed : MirrorClaim::conflict;
}

void remember_fixture_mirror(CSE_ALifeDynamicObject& object)
{
    fixture_mirrors.emplace(object.ID, &object);
}

void forget_fixture_mirror(const CSE_ALifeDynamicObject& object)
{
    if (const auto found = fixture_mirrors.find(object.ID); found != fixture_mirrors.end() && found->second == &object)
        fixture_mirrors.erase(found);
}

CSE_ALifeDynamicObject* find_fixture_mirror(std::uint16_t id)
{
    const auto found = fixture_mirrors.find(id);
    return found == fixture_mirrors.end() ? nullptr : found->second;
}

bool is_fixture_mirror(const CSE_Abstract& object)
{
    return find_fixture_mirror(object.ID) == &object;
}

void reset_fixture_mirrors()
{
    fixture_mirrors.clear();
}
}
