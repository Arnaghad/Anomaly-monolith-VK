#pragma once

#include "xrr_peer_db.h"
#include "../core/xrr_id_space.h"
#include "../sync/xrr_world_join.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

class xrServer;

namespace xrr
{
std::string peer_db_path_for_save(std::string_view scop_path);
bool save_peer_db_file(const PeerDb& db, std::string_view scop_path);
std::optional<PeerDb> load_peer_db_file(
    std::string_view scop_path, std::uint64_t expected_world_uid, std::uint32_t expected_world_crc);

std::uint64_t get_mdata_world_uid();
void set_mdata_world_uid(std::uint64_t uid);
std::uint64_t generate_world_uid();
std::uint32_t current_content_world_crc();
std::string current_level_name_str();

std::size_t reserve_sleeping_peer_ids(
    xrServer& server, const PeerDb& db, std::string_view exclude_nickname = {});
void reserve_sleeping_peer_ids_active_server(const PeerDb& db);
void release_sleeping_peer_ids_for(xrServer& server, std::span<const std::uint16_t> ids);
void clear_sleeping_peer_id_tracking();
void sync_peer_record_avatar_vertices(PeerRecord& record, std::uint16_t avatar_id);

std::optional<PeerProgress> capture_local_peer_progress();
bool apply_local_peer_progress(const PeerProgress& progress);

std::optional<PeerInventorySnapshot> capture_local_peer_inventory();
bool begin_local_peer_inventory_restore(const PeerInventorySnapshot& snapshot, PeerIdLeasePool& leases);
bool tick_local_peer_inventory_restore(std::uint32_t dt_ms);
void reset_local_peer_inventory_restore();
const char* peer_inventory_restore_status();

std::optional<LoadLevelTarget> make_returning_peer_spawn_target(const PeerRecord& record);

bool is_pistol_section(const char* section);
bool equip_local_pistol_if_holstered();
void strip_local_inventory_to_pistol(PeerIdLeasePool* guest_leases);
void strip_peer_record_to_pistol(PeerRecord& record);
}
