#include "xrr_world_mdata.h"
#include "../net/xrr_messages.h"

#include <algorithm>

namespace xrr
{
namespace
{
bool valid_world_mdata_key(std::string_view key)
{
    if (key.empty() || key.size() > max_world_mdata_key_size)
        return false;
    for (const char ch : key)
    {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x21 || byte > 0x7e)
            return false;
    }
    return true;
}

bool valid_world_mdata_entry(const WorldMDataEntry& entry)
{
    return valid_world_mdata_key(entry.key) && entry.blob.size() <= max_world_mdata_blob_size;
}
}

std::expected<WireBytes, const char*> encode_world_mdata(const WorldMDataEntry& entry)
{
    if (!valid_world_mdata_entry(entry))
        return std::unexpected("Invalid xrRazom WORLD_MDATA entry");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WORLD_MDATA));
    writer.string(entry.key);
    writer.u32(static_cast<std::uint32_t>(entry.blob.size()));
    if (!entry.blob.empty())
        writer.bytes(entry.blob);
    if (!writer.good())
        return std::unexpected("xrRazom WORLD_MDATA exceeds wire limit");
    return std::move(writer).take();
}

std::expected<WorldMDataEntry, const char*> decode_world_mdata(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::WORLD_MDATA))
        return std::unexpected("Expected an xrRazom WORLD_MDATA packet");

    WorldMDataEntry entry;
    entry.key = reader.string();
    const std::uint32_t blob_len = reader.u32();
    if (!reader.good() || blob_len > max_world_mdata_blob_size)
        return std::unexpected("Invalid xrRazom WORLD_MDATA blob size");
    const auto blob_bytes = reader.bytes(blob_len);
    entry.blob.assign(blob_bytes.begin(), blob_bytes.end());
    if (!reader.finished() || !valid_world_mdata_entry(entry))
        return std::unexpected("Invalid xrRazom WORLD_MDATA packet");
    return entry;
}

void WorldMDataRotator::set_manifest(std::vector<std::string> keys)
{
    manifest_.clear();
    manifest_.reserve(keys.size());
    for (auto& key : keys)
    {
        if (valid_world_mdata_key(key) && !in_manifest(key))
            manifest_.push_back(std::move(key));
    }
    pending_touches_.clear();
    cache_.clear();
    cursor_ = 0;
    last_tick_ms_ = 0;
}

void WorldMDataRotator::seed_cache(std::string_view key, WireBytes blob)
{
    if (!in_manifest(key) || blob.size() > max_world_mdata_blob_size)
        return;
    cache_[std::string(key)] = std::move(blob);
}

void WorldMDataRotator::touch(std::string_view key)
{
    if (!in_manifest(key))
        return;
    if (std::ranges::find(pending_touches_, key) == pending_touches_.end())
        pending_touches_.emplace_back(key);
}

std::optional<std::string> WorldMDataRotator::next_due_key(std::uint64_t now_ms)
{
    if (!pending_touches_.empty())
    {
        std::string key = std::move(pending_touches_.front());
        pending_touches_.erase(pending_touches_.begin());
        return key;
    }
    if (manifest_.empty())
        return std::nullopt;
    if (last_tick_ms_ != 0 && now_ms - last_tick_ms_ < world_mdata_rotation_period_ms)
        return std::nullopt;

    last_tick_ms_ = now_ms;
    std::string key = manifest_[cursor_];
    cursor_ = (cursor_ + 1) % manifest_.size();
    return key;
}

std::optional<WorldMDataEntry> WorldMDataRotator::commit_if_changed(std::string_view key, WireBytes blob)
{
    if (!valid_world_mdata_key(key) || blob.size() > max_world_mdata_blob_size)
        return std::nullopt;
    if (const auto found = cache_.find(std::string(key)); found != cache_.end() && found->second == blob)
        return std::nullopt;

    cache_[std::string(key)] = blob;
    return WorldMDataEntry{std::string(key), std::move(blob)};
}

void WorldMDataRotator::reset()
{
    manifest_.clear();
    pending_touches_.clear();
    cache_.clear();
    cursor_ = 0;
    last_tick_ms_ = 0;
}

bool WorldMDataRotator::in_manifest(std::string_view key) const
{
    return std::ranges::find(manifest_, key) != manifest_.end();
}
}
