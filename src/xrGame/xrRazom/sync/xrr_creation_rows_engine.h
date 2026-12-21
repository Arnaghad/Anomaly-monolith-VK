#pragma once

#include "xrr_creation_rows.h"

class CSE_ALifeDynamicObject;

namespace xrr
{
class PeerIdLeasePool;

void write_world_save_row(WireWriter& out, CSE_ALifeDynamicObject& object);
bool is_world_fixture(CSE_ALifeDynamicObject& object);
void begin_fixture_cut();
void include_fixture_in_cut(const CSE_ALifeDynamicObject& object);
void reset_fixture_sync();
std::expected<std::vector<WorldFixtureDelta>, const char*> take_host_fixture_deltas();

// false means the previous client object is still draining from the spawn queue.
std::expected<bool, const char*> apply_peer_fixture_delta(const WorldFixtureDelta& delta, PeerIdLeasePool& leases);
}
