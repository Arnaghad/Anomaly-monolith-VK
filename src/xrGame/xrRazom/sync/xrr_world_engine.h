#pragma once

#include "../core/xrr_id_space.h"
#include "../player/xrr_peer_db.h"
#include "xrr_world_join.h"
#include "xrr_world_rows_codec.h"
#include "xrCore/_stl_extensions.h"

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class CSE_ALifeCreatureActor;

namespace xrr
{
struct CapturedWorldJoin
{
    LoadLevelTarget target;
    PackedWorldRows rows;
    WorldCreateBundle create;
};

// GNS-free engine helpers called from xrr_engine_session.cpp.
std::expected<CapturedWorldJoin, const char*> capture_world_join(
    HostIdLeaseBook& leases, std::uint64_t peer_id, std::string_view faction,
    const PeerRecord* returning_record = nullptr, bool reset_tracking = true);
std::vector<std::uint16_t> grant_host_lease_refill(
    HostIdLeaseBook& leases, std::uint64_t peer_id, std::uint16_t wanted);
bool adopt_host_lease_id(HostIdLeaseBook& leases, std::uint64_t peer_id, std::uint16_t id);
bool consume_host_lease_id(HostIdLeaseBook& leases, std::uint64_t peer_id, std::uint16_t id);
void release_host_leases_for_peer(HostIdLeaseBook& leases, std::uint64_t peer_id);
void release_host_leases(HostIdLeaseBook& leases);

void filter_peer_build_spawns(xr_vector<u16>& spawns);
std::uint32_t apply_peer_world_rows(const WorldRowsSnapshot& snapshot);
bool apply_peer_actor_relocation(CSE_ALifeCreatureActor* actor, const LoadLevelTarget& target);
void prepare_peer_lease_pool(PeerIdLeasePool& pool, std::span<const std::uint16_t> lease_ids);
void apply_peer_world_create_state(PeerIdLeasePool& pool, const WorldCreateBundle& bundle);
void apply_peer_lease_grant_or_stash(PeerIdLeasePool& pool, std::span<const std::uint16_t> ids);
void clear_peer_lease_pool(PeerIdLeasePool& pool);
WireBytes capture_host_world_create_mdata();
void apply_peer_world_create_mdata(std::span<const std::uint8_t> blob);
std::vector<std::string> query_world_mdata_manifest();
std::optional<WireBytes> encode_host_world_mdata_key(std::string_view key);
bool apply_peer_world_mdata_key(std::string_view key, std::span<const std::uint8_t> blob);
std::uint32_t current_device_frame();
std::string lookup_level_name_for_gvid(std::uint16_t gvid);
bool send_host_change_level_packet(const PeerLevelRequest& req);
void show_guest_game_saved_notification(std::string_view save_name);
bool show_guest_rule_denied(const char* message_key);
}
