#pragma once

#include "../core/xrr_wire.h"
#include "xrr_player_wire.h"

#include <array>
#include <cstdint>
#include <optional>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xrr
{
inline constexpr std::uint32_t peer_db_magic = 0x50525258u; // "XRRP" little-endian
inline constexpr std::uint32_t peer_db_version = 22;
inline constexpr std::size_t max_peer_db_records = 64;
inline constexpr std::size_t max_peer_saved_items = 512;
inline constexpr std::size_t max_peer_item_upgrades = 64;
inline constexpr std::size_t max_peer_claimed_rewards = 512;
inline constexpr std::size_t max_peer_reward_key_len = 160;
inline constexpr std::uint8_t peer_item_slot_ruck = 0xFF;
inline constexpr std::uint8_t peer_item_slot_belt = 0xFE;
inline constexpr std::string_view peer_var_inventory_restore_key = "__xrr_inv_restore";
inline constexpr std::size_t max_peer_db_file_size = 8 * 1024 * 1024;

constexpr bool is_steam_player_id(std::uint64_t player_id) noexcept
{
    return (player_id >> 48) != 0;
}

std::string normalize_peer_key(std::string_view name);
bool valid_peer_nickname(std::string_view name);

struct PeerWound
{
    std::uint16_t bone = 0xffff;
    std::array<float, 11> damage{};
    bool operator==(const PeerWound&) const = default;
};

struct PeerBooster
{
    std::uint8_t type = 0;
    float time = 0.f;
    float value = 0.f;
    bool operator==(const PeerBooster&) const = default;
};

struct PeerPersonalState
{
    static constexpr unsigned booster_count = 17;
    static constexpr std::size_t max_script_size = 32768;
    std::array<std::string, 4> quick_slots;
    float satiety = 1.f;
    float radiation = 0.f;
    float psy_health = 1.f;
    float power = 1.f;
    float max_power = 1.f;
    std::vector<PeerWound> wounds;
    std::vector<PeerBooster> boosters;
    std::string script_state;
    bool operator==(const PeerPersonalState&) const = default;
};

struct PeerProgress
{
    std::int32_t money = 0;
    std::int32_t rank = 0;
    std::int32_t reputation = 0;
    // Absent for a v20 record or a peer that has not reported yet.
    std::optional<PeerPersonalState> personal;
    // Claimed QUEST_REWARD idempotency keys (persisted in PeerDb v22+; omitted on wire when empty).
    std::vector<std::string> claimed_rewards;

    bool operator==(const PeerProgress&) const = default;
};

struct PeerSavedItem
{
    std::uint16_t id = 0xFFFF;
    std::string section;
    float condition = 1.f;
    std::uint8_t slot = peer_item_slot_ruck;
    std::uint16_t ammo_elapsed = 0;
    std::uint8_t ammo_type = 0;
    std::uint8_t addons = 0;
    std::uint8_t cur_scope = 0;
    std::uint16_t ammo_in_box = 0;
    std::uint8_t uses = 0;
    std::vector<std::string> upgrades;

    bool operator==(const PeerSavedItem&) const = default;
};

struct PeerInventorySnapshot
{
    std::string faction;
    std::string visual;
    std::uint8_t active_slot = peer_item_slot_ruck;
    std::vector<PeerSavedItem> items;

    bool operator==(const PeerInventorySnapshot&) const = default;
};

enum class NameChangeKind : std::uint8_t
{
    request = 0,
    notify = 1,
    reject = 2,
};

struct PlayerNameChange
{
    NameChangeKind kind = NameChangeKind::request;
    std::string name;

    bool operator==(const PlayerNameChange&) const = default;
};

struct PeerRecord
{
    std::string nickname;
    std::uint64_t last_player_id = 0;
    std::string faction;
    std::string visual;
    std::string level_name;
    std::uint32_t lvid = 0;
    std::uint32_t gvid = 0;
    Vec3 pos{};
    float yaw = 0.f;
    float health = 1.f;
    PeerProgress progress{};
    std::uint8_t active_slot = peer_item_slot_ruck;
    std::vector<PeerSavedItem> items;

    bool operator==(const PeerRecord&) const = default;
};

PeerInventorySnapshot snapshot_from_record(const PeerRecord& record);

class PeerDb
{
public:
    std::uint64_t world_uid() const { return world_uid_; }
    void set_world_uid(std::uint64_t uid) { world_uid_ = uid; }

    std::uint32_t world_crc() const { return world_crc_; }
    void set_world_crc(std::uint32_t crc) { world_crc_ = crc; }

    void clear();
    bool empty() const { return records_.empty(); }
    std::size_t size() const { return records_.size(); }
    const std::vector<PeerRecord>& records() const { return records_; }

    const PeerRecord* find(std::string_view nickname) const;
    PeerRecord* find(std::string_view nickname);
    const PeerRecord* find_by_id(std::uint64_t player_id) const;
    PeerRecord* find_by_id(std::uint64_t player_id);
    const PeerRecord* find_for_peer(std::uint64_t player_id, std::string_view nickname) const;
    PeerRecord* find_for_peer(std::uint64_t player_id, std::string_view nickname);
    bool upsert(PeerRecord record);
    std::expected<void, const char*> rename(
        std::string_view old_name, std::string_view new_name, std::string_view host_name);
    std::expected<void, const char*> rename_by_id(
        std::uint64_t player_id, std::string_view old_name, std::string_view new_name, std::string_view host_name);
    std::vector<std::uint16_t> all_reserved_item_ids(std::string_view exclude_nickname = {}) const;

private:
    std::uint64_t world_uid_ = 0;
    std::uint32_t world_crc_ = 0;
    std::vector<PeerRecord> records_;
};

// Wire codecs (pure C++23, no xrCore/GNS).
WireBytes encode_peer_progress(const PeerProgress& progress);
std::expected<PeerProgress, const char*> decode_peer_progress(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_player_inventory(const PeerInventorySnapshot& snapshot);
std::expected<PeerInventorySnapshot, const char*> decode_player_inventory(std::span<const std::uint8_t> packet);

WireBytes encode_request_inventory();
bool decode_request_inventory(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_peer_inventory_restore(const PeerInventorySnapshot& snapshot);
std::expected<PeerInventorySnapshot, const char*> decode_peer_inventory_restore(std::span<const std::uint8_t> packet);

std::expected<WireBytes, const char*> encode_player_name_change(const PlayerNameChange& change);
std::expected<PlayerNameChange, const char*> decode_player_name_change(std::span<const std::uint8_t> packet);

// File codec (<save>.xrr_peers). Reads v20, v21, and v22; writes v22.
std::expected<WireBytes, const char*> encode_peer_db(const PeerDb& db);
std::expected<PeerDb, const char*> decode_peer_db(
    std::span<const std::uint8_t> bytes, std::uint64_t expected_world_uid, std::uint32_t expected_world_crc);
}
