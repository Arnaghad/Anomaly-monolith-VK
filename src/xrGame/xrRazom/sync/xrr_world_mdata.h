#pragma once

#include "../core/xrr_wire.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace xrr
{
inline constexpr std::size_t max_world_mdata_key_size = 128;
inline constexpr std::size_t max_world_mdata_blob_size = 256 * 1024;
inline constexpr std::uint64_t world_mdata_rotation_period_ms = 5000;

struct WorldMDataEntry
{
    std::string key;
    WireBytes blob;

    bool operator==(const WorldMDataEntry&) const = default;
};

std::expected<WireBytes, const char*> encode_world_mdata(const WorldMDataEntry& entry);
std::expected<WorldMDataEntry, const char*> decode_world_mdata(std::span<const std::uint8_t> packet);

// Pure C++ host-side scheduler and byte-diff cache for WORLD_MDATA manifest rotation.
class WorldMDataRotator
{
public:
    void set_manifest(std::vector<std::string> keys);
    void seed_cache(std::string_view key, WireBytes blob);
    void touch(std::string_view key);
    std::optional<std::string> next_due_key(std::uint64_t now_ms);
    std::optional<WorldMDataEntry> commit_if_changed(std::string_view key, WireBytes blob);
    void reset();

private:
    bool in_manifest(std::string_view key) const;

    std::vector<std::string> manifest_;
    std::vector<std::string> pending_touches_;
    std::unordered_map<std::string, WireBytes> cache_;
    std::size_t cursor_ = 0;
    std::uint64_t last_tick_ms_ = 0;
};
}
