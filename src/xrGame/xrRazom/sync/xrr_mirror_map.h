#pragma once

#include <cstdint>

class CSE_ALifeDynamicObject;
class CALifeSimulator;

namespace xrr
{
class PeerIdLeasePool;

enum class MirrorClaim { claimed, pending_destroy, conflict };

MirrorClaim claim_mirror_id(const CALifeSimulator& alife, PeerIdLeasePool& leases, std::uint16_t id);
void remember_fixture_mirror(CSE_ALifeDynamicObject& object);
void forget_fixture_mirror(const CSE_ALifeDynamicObject& object);
CSE_ALifeDynamicObject* find_fixture_mirror(std::uint16_t id);
void reset_fixture_mirrors();
}
