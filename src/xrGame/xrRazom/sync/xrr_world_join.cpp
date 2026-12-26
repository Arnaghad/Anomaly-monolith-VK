#include "xrr_world_join.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"

#include <bitset>
#include <cmath>

namespace xrr
{
namespace
{
bool valid_text(std::string_view text, std::size_t max_size)
{
    return !text.empty() && text.size() <= max_size && text.find('\0') == std::string_view::npos;
}

bool valid_save_name(std::string_view name, bool allow_empty)
{
    if (name.empty())
        return allow_empty;
    if (name.size() > max_save_name_size)
        return false;
    if (name.find("..") != std::string_view::npos)
        return false;
    for (unsigned char ch : name)
    {
        if (ch < 0x20 || ch == 0x7f || ch == '/' || ch == '\\')
            return false;
    }
    return true;
}

bool valid_peer_level_request(const PeerLevelRequest& req)
{
    return std::isfinite(req.x) && std::isfinite(req.y) &&
        std::isfinite(req.z) && std::isfinite(req.yaw);
}

bool valid_lease_ids(std::span<const std::uint16_t> ids)
{
    if (ids.size() > id_lease_max_grant)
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

bool valid_load_level(const LoadLevelTarget& target)
{
    return valid_text(target.level_name, 128) &&
        target.kind <= load_level_save_load_detach &&
        std::isfinite(target.x) && std::isfinite(target.y) &&
        std::isfinite(target.z) && std::isfinite(target.yaw);
}

bool valid_world_create(const WorldCreateBundle& bundle)
{
    return valid_lease_ids(bundle.lease_ids) &&
        std::isfinite(bundle.host_time_factor) && bundle.host_time_factor > 0.f &&
        valid_text(bundle.faction, 64) &&
        std::isfinite(bundle.join_health) && bundle.join_health >= 0.f &&
        bundle.m_data.size() <= max_world_create_mdata_size;
}
}

std::expected<WireBytes, const char*> encode_load_level(const LoadLevelTarget& target)
{
    if (!valid_load_level(target))
        return std::unexpected("Invalid xrRazom LOAD_LEVEL target");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::LOAD_LEVEL));
    writer.string(target.level_name);
    writer.u32(target.lvid);
    writer.u32(target.gvid);
    writer.f32(target.x);
    writer.f32(target.y);
    writer.f32(target.z);
    writer.u8(target.kind);
    writer.f32(target.yaw);
    if (!writer.good())
        return std::unexpected("xrRazom LOAD_LEVEL exceeds wire limit");
    return std::move(writer).take();
}

std::expected<LoadLevelTarget, const char*> decode_load_level(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::LOAD_LEVEL))
        return std::unexpected("Expected an xrRazom LOAD_LEVEL packet");

    LoadLevelTarget target;
    target.level_name = reader.string();
    target.lvid = reader.u32();
    target.gvid = reader.u32();
    target.x = reader.f32();
    target.y = reader.f32();
    target.z = reader.f32();
    target.kind = reader.u8();
    target.yaw = reader.f32();
    if (!reader.finished() || !valid_load_level(target))
        return std::unexpected("Invalid xrRazom LOAD_LEVEL packet");
    return target;
}

std::expected<WireBytes, const char*> encode_world_create(const WorldCreateBundle& bundle)
{
    if (!valid_world_create(bundle))
        return std::unexpected("Invalid xrRazom WORLD_CREATE bundle");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WORLD_CREATE));
    writer.u16(static_cast<std::uint16_t>(bundle.lease_ids.size()));
    for (const std::uint16_t id : bundle.lease_ids)
        writer.u16(id);
    writer.u64(bundle.host_game_time_ms);
    writer.f32(bundle.host_time_factor);
    writer.string(bundle.faction);
    writer.f32(bundle.join_health);
    writer.u8(bundle.world_modes);
    writer.u32(static_cast<std::uint32_t>(bundle.m_data.size()));
    if (!bundle.m_data.empty())
        writer.bytes(bundle.m_data);
    writer.u64(bundle.mdata_at);
    writer.u8(bundle.restore_expected);
    if (!writer.good())
        return std::unexpected("xrRazom WORLD_CREATE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<WorldCreateBundle, const char*> decode_world_create(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::WORLD_CREATE))
        return std::unexpected("Expected an xrRazom WORLD_CREATE packet");

    const std::uint16_t lease_count = reader.u16();
    if (!reader.good() || lease_count > id_lease_max_grant)
        return std::unexpected("Invalid xrRazom WORLD_CREATE lease count");

    WorldCreateBundle bundle;
    bundle.lease_ids.reserve(lease_count);
    std::bitset<no_entity_id> seen;
    for (std::uint16_t i = 0; i < lease_count; ++i)
    {
        const std::uint16_t id = reader.u16();
        if (!reader.good() || !is_leasable_id(id) || seen[id])
            return std::unexpected("Invalid or duplicate lease ID in xrRazom WORLD_CREATE");
        seen.set(id);
        bundle.lease_ids.push_back(id);
    }
    bundle.host_game_time_ms = reader.u64();
    bundle.host_time_factor = reader.f32();
    bundle.faction = reader.string();
    bundle.join_health = reader.f32();
    bundle.world_modes = reader.u8();
    const std::uint32_t mdata_len = reader.u32();
    if (!reader.good() || mdata_len > max_world_create_mdata_size)
        return std::unexpected("Invalid xrRazom WORLD_CREATE m_data size");
    const auto mdata_bytes = reader.bytes(mdata_len);
    bundle.m_data.assign(mdata_bytes.begin(), mdata_bytes.end());
    bundle.mdata_at = reader.u64();
    const auto restore = reader.u8();
    bundle.restore_expected = restore == 1;
    if (!reader.finished() || restore > 1 || !valid_world_create(bundle))
        return std::unexpected("Invalid xrRazom WORLD_CREATE packet");
    return bundle;
}

std::expected<WireBytes, const char*> encode_session_reset(SessionResetKind kind)
{
    if (static_cast<std::uint8_t>(kind) > static_cast<std::uint8_t>(SessionResetKind::full_rejoin))
        return std::unexpected("Invalid xrRazom SESSION_RESET kind");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::SESSION_RESET));
    writer.u8(static_cast<std::uint8_t>(kind));
    if (!writer.good())
        return std::unexpected("xrRazom SESSION_RESET exceeds wire limit");
    return std::move(writer).take();
}

std::expected<SessionResetKind, const char*> decode_session_reset(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::SESSION_RESET))
        return std::unexpected("Expected an xrRazom SESSION_RESET packet");
    const std::uint8_t kind = reader.u8();
    if (!reader.finished() || kind > static_cast<std::uint8_t>(SessionResetKind::full_rejoin))
        return std::unexpected("Invalid xrRazom SESSION_RESET packet");
    return static_cast<SessionResetKind>(kind);
}

std::expected<WireBytes, const char*> encode_peer_level_request(const PeerLevelRequest& req)
{
    if (!valid_peer_level_request(req))
        return std::unexpected("Invalid xrRazom PEER_LEVEL_REQUEST");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_LEVEL_REQUEST));
    writer.u32(req.gvid);
    writer.u32(req.lvid);
    writer.f32(req.x);
    writer.f32(req.y);
    writer.f32(req.z);
    writer.f32(req.yaw);
    if (!writer.good())
        return std::unexpected("xrRazom PEER_LEVEL_REQUEST exceeds wire limit");
    return std::move(writer).take();
}

std::expected<PeerLevelRequest, const char*> decode_peer_level_request(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_LEVEL_REQUEST))
        return std::unexpected("Expected an xrRazom PEER_LEVEL_REQUEST packet");

    PeerLevelRequest req;
    req.gvid = reader.u32();
    req.lvid = reader.u32();
    req.x = reader.f32();
    req.y = reader.f32();
    req.z = reader.f32();
    req.yaw = reader.f32();
    if (!reader.finished() || !valid_peer_level_request(req))
        return std::unexpected("Invalid xrRazom PEER_LEVEL_REQUEST packet");
    return req;
}

std::expected<WireBytes, const char*> encode_peer_quicksave_request(const PeerSaveRequest& req)
{
    if (!valid_save_name(req.save_name, true))
        return std::unexpected("Invalid xrRazom PEER_QUICKSAVE_REQUEST save name");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_QUICKSAVE_REQUEST));
    writer.string(req.save_name);
    if (!writer.good())
        return std::unexpected("xrRazom PEER_QUICKSAVE_REQUEST exceeds wire limit");
    return std::move(writer).take();
}

std::expected<PeerSaveRequest, const char*> decode_peer_quicksave_request(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_QUICKSAVE_REQUEST))
        return std::unexpected("Expected an xrRazom PEER_QUICKSAVE_REQUEST packet");
    PeerSaveRequest req{std::string(reader.string())};
    if (!reader.finished() || !valid_save_name(req.save_name, true))
        return std::unexpected("Invalid xrRazom PEER_QUICKSAVE_REQUEST packet");
    return req;
}

std::expected<WireBytes, const char*> encode_peer_load_last_save_request(const PeerLoadRequest& req)
{
    if (!valid_save_name(req.save_name, true))
        return std::unexpected("Invalid xrRazom PEER_LOAD_LAST_SAVE_REQUEST save name");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_LOAD_LAST_SAVE_REQUEST));
    writer.string(req.save_name);
    if (!writer.good())
        return std::unexpected("xrRazom PEER_LOAD_LAST_SAVE_REQUEST exceeds wire limit");
    return std::move(writer).take();
}

std::expected<PeerLoadRequest, const char*> decode_peer_load_last_save_request(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_LOAD_LAST_SAVE_REQUEST))
        return std::unexpected("Expected an xrRazom PEER_LOAD_LAST_SAVE_REQUEST packet");
    PeerLoadRequest req{std::string(reader.string())};
    if (!reader.finished() || !valid_save_name(req.save_name, true))
        return std::unexpected("Invalid xrRazom PEER_LOAD_LAST_SAVE_REQUEST packet");
    return req;
}

std::expected<WireBytes, const char*> encode_host_game_saved(const HostGameSaved& saved)
{
    if (!valid_save_name(saved.save_name, false))
        return std::unexpected("Invalid xrRazom HOST_GAME_SAVED save name");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::HOST_GAME_SAVED));
    writer.string(saved.save_name);
    if (!writer.good())
        return std::unexpected("xrRazom HOST_GAME_SAVED exceeds wire limit");
    return std::move(writer).take();
}

std::expected<HostGameSaved, const char*> decode_host_game_saved(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::HOST_GAME_SAVED))
        return std::unexpected("Expected an xrRazom HOST_GAME_SAVED packet");
    HostGameSaved saved{std::string(reader.string())};
    if (!reader.finished() || !valid_save_name(saved.save_name, false))
        return std::unexpected("Invalid xrRazom HOST_GAME_SAVED packet");
    return saved;
}
}
