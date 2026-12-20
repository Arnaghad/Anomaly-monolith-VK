#include "xrr_player_wire.h"

#include <cmath>

namespace xrr
{
namespace
{
bool finite_vec3(const Vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finite_quat(const Quat& q)
{
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

void write_vec3(WireWriter& w, const Vec3& v)
{
    w.f32(v.x);
    w.f32(v.y);
    w.f32(v.z);
}

Vec3 read_vec3(WireReader& r)
{
    Vec3 v;
    v.x = r.f32();
    v.y = r.f32();
    v.z = r.f32();
    return v;
}

void write_quat(WireWriter& w, const Quat& q)
{
    w.f32(q.x);
    w.f32(q.y);
    w.f32(q.z);
    w.f32(q.w);
}

Quat read_quat(WireReader& r)
{
    Quat q;
    q.x = r.f32();
    q.y = r.f32();
    q.z = r.f32();
    q.w = r.f32();
    return q;
}
} // namespace

std::expected<WireBytes, const char*> encode_client_ready(const ClientReady& ready)
{
    if (!ready.player_id || !finite_vec3(ready.pos))
        return std::unexpected("Invalid CLIENT_READY payload");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::CLIENT_READY));
    writer.u64(ready.player_id);
    writer.string(ready.visual);
    writer.string(ready.faction);
    write_vec3(writer, ready.pos);
    writer.u32(ready.lvid);
    writer.u32(ready.gvid);
    writer.string(ready.weapon);
    writer.u8(ready.slot);
    writer.s32(ready.reputation);
    writer.s32(ready.rank);
    if (!writer.good())
        return std::unexpected("Cannot encode CLIENT_READY payload");
    return std::move(writer).take();
}

std::expected<ClientReady, const char*> decode_client_ready(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::CLIENT_READY))
        return std::unexpected("Unexpected message type for CLIENT_READY");

    ClientReady ready;
    ready.player_id = reader.u64();
    ready.visual = std::string(reader.string());
    ready.faction = std::string(reader.string());
    ready.pos = read_vec3(reader);
    ready.lvid = reader.u32();
    ready.gvid = reader.u32();
    ready.weapon = std::string(reader.string());
    ready.slot = reader.u8();
    ready.reputation = reader.s32();
    ready.rank = reader.s32();
    if (!reader.finished() || !ready.player_id || !finite_vec3(ready.pos))
        return std::unexpected("Malformed CLIENT_READY payload");
    return ready;
}

WireBytes encode_join_bulk_complete()
{
    return {static_cast<std::uint8_t>(MessageType::JOIN_BULK_COMPLETE)};
}

std::expected<void, const char*> decode_join_bulk_complete(std::span<const std::uint8_t> packet)
{
    if (packet.size() != 1 || packet.front() != static_cast<std::uint8_t>(MessageType::JOIN_BULK_COMPLETE))
        return std::unexpected("Malformed JOIN_BULK_COMPLETE payload");
    return {};
}

WireBytes encode_peer_live()
{
    return {static_cast<std::uint8_t>(MessageType::PEER_LIVE)};
}

std::expected<void, const char*> decode_peer_live(std::span<const std::uint8_t> packet)
{
    if (packet.size() != 1 || packet.front() != static_cast<std::uint8_t>(MessageType::PEER_LIVE))
        return std::unexpected("Malformed PEER_LIVE payload");
    return {};
}

std::expected<WireBytes, const char*> encode_player_state(const PlayerState& state)
{
    if (!state.player_id || (state.mask & ~player_state_supported_mask) != 0)
        return std::unexpected("Invalid PLAYER_STATE header or mask");
    if ((state.mask & ai_pos) && !finite_vec3(state.pos))
        return std::unexpected("Invalid PLAYER_STATE position");
    if ((state.mask & ai_yaw) && !std::isfinite(state.body_yaw))
        return std::unexpected("Invalid PLAYER_STATE body yaw");
    if ((state.mask & ai_aim) && (!std::isfinite(state.torso_yaw) || !std::isfinite(state.torso_pitch)))
        return std::unexpected("Invalid PLAYER_STATE aim");
    if ((state.mask & ai_health) && !std::isfinite(state.health))
        return std::unexpected("Invalid PLAYER_STATE health");
    if ((state.mask & player_radiation) && !std::isfinite(state.radiation))
        return std::unexpected("Invalid PLAYER_STATE radiation");
    if ((state.mask & player_lean) && !std::isfinite(state.torso_roll))
        return std::unexpected("Invalid PLAYER_STATE lean");
    if ((state.mask & player_vel) && !finite_vec3(state.vel))
        return std::unexpected("Invalid PLAYER_STATE velocity");
    if ((state.mask & player_phys) && (!finite_vec3(state.phys_lin_vel) || !finite_quat(state.phys_quat)))
        return std::unexpected("Invalid PLAYER_STATE physics");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_STATE));
    writer.u64(state.player_id);
    writer.u16(state.seq);
    writer.u16(state.mask);
    if (state.mask & ai_pos)
        write_vec3(writer, state.pos);
    if (state.mask & ai_yaw)
        writer.f32(state.body_yaw);
    if (state.mask & ai_aim)
    {
        writer.f32(state.torso_yaw);
        writer.f32(state.torso_pitch);
    }
    if (state.mask & ai_health)
        writer.f32(state.health);
    if (state.mask & ai_flags)
    {
        writer.u8(state.flags);
        writer.u8(state.slot);
        writer.u32(state.mstate);
    }
    if (state.mask & ai_weapon_state)
    {
        writer.u8(state.weapon_state);
        writer.u8(state.weapon_substate);
    }
    if (state.mask & player_radiation)
        writer.f32(state.radiation);
    if (state.mask & player_lean)
        writer.f32(state.torso_roll);
    if (state.mask & player_vel)
        write_vec3(writer, state.vel);
    if (state.mask & player_phys)
    {
        write_vec3(writer, state.phys_lin_vel);
        write_quat(writer, state.phys_quat);
    }
    writer.u16(state.lag_ms);
    if (!writer.good())
        return std::unexpected("Cannot encode PLAYER_STATE payload");
    return std::move(writer).take();
}

std::expected<PlayerState, const char*> decode_player_state(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_STATE))
        return std::unexpected("Unexpected message type for PLAYER_STATE");

    PlayerState state;
    state.player_id = reader.u64();
    state.seq = reader.u16();
    state.mask = reader.u16();
    if (!state.player_id || (state.mask & ~player_state_supported_mask) != 0)
        return std::unexpected("Invalid PLAYER_STATE header or mask");

    if (state.mask & ai_pos)
    {
        state.pos = read_vec3(reader);
        if (!finite_vec3(state.pos))
            return std::unexpected("Invalid PLAYER_STATE position");
    }
    if (state.mask & ai_yaw)
    {
        state.body_yaw = reader.f32();
        if (!std::isfinite(state.body_yaw))
            return std::unexpected("Invalid PLAYER_STATE body yaw");
    }
    if (state.mask & ai_aim)
    {
        state.torso_yaw = reader.f32();
        state.torso_pitch = reader.f32();
        if (!std::isfinite(state.torso_yaw) || !std::isfinite(state.torso_pitch))
            return std::unexpected("Invalid PLAYER_STATE aim");
    }
    if (state.mask & ai_health)
    {
        state.health = reader.f32();
        if (!std::isfinite(state.health))
            return std::unexpected("Invalid PLAYER_STATE health");
    }
    if (state.mask & ai_flags)
    {
        state.flags = reader.u8();
        state.slot = reader.u8();
        state.mstate = reader.u32();
    }
    if (state.mask & ai_weapon_state)
    {
        state.weapon_state = reader.u8();
        state.weapon_substate = reader.u8();
    }
    if (state.mask & player_radiation)
    {
        state.radiation = reader.f32();
        if (!std::isfinite(state.radiation))
            return std::unexpected("Invalid PLAYER_STATE radiation");
    }
    if (state.mask & player_lean)
    {
        state.torso_roll = reader.f32();
        if (!std::isfinite(state.torso_roll))
            return std::unexpected("Invalid PLAYER_STATE lean");
    }
    if (state.mask & player_vel)
    {
        state.vel = read_vec3(reader);
        if (!finite_vec3(state.vel))
            return std::unexpected("Invalid PLAYER_STATE velocity");
    }
    if (state.mask & player_phys)
    {
        state.phys_lin_vel = read_vec3(reader);
        state.phys_quat = read_quat(reader);
        if (!finite_vec3(state.phys_lin_vel) || !finite_quat(state.phys_quat))
            return std::unexpected("Invalid PLAYER_STATE physics");
    }
    state.lag_ms = reader.u16();
    if (!reader.finished())
        return std::unexpected("Malformed PLAYER_STATE payload");
    return state;
}

std::expected<WireBytes, const char*> encode_player_equipped(const PlayerEquipped& equipped)
{
    if (!equipped.player_id)
        return std::unexpected("Invalid PLAYER_EQUIPPED player_id");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_EQUIPPED));
    writer.u64(equipped.player_id);
    writer.string(equipped.visual);
    writer.string(equipped.armor);
    writer.string(equipped.weapon);
    writer.u8(equipped.active_slot);
    writer.u8(equipped.addon_state);
    writer.u16(equipped.device_id);
    writer.u8(equipped.fire_mode);
    writer.u8(equipped.gl_mode);
    writer.u8(equipped.lights);
    writer.string(equipped.helmet);
    writer.u16(equipped.weapon_item_id);
    writer.u16(equipped.outfit_item_id);
    writer.u16(equipped.helmet_item_id);
    writer.u16(equipped.torch_item_id);
    writer.u16(equipped.worn_light_id);
    if (!writer.good())
        return std::unexpected("Cannot encode PLAYER_EQUIPPED payload");
    return std::move(writer).take();
}

std::expected<PlayerEquipped, const char*> decode_player_equipped(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_EQUIPPED))
        return std::unexpected("Unexpected message type for PLAYER_EQUIPPED");

    PlayerEquipped equipped;
    equipped.player_id = reader.u64();
    equipped.visual = std::string(reader.string());
    equipped.armor = std::string(reader.string());
    equipped.weapon = std::string(reader.string());
    equipped.active_slot = reader.u8();
    equipped.addon_state = reader.u8();
    equipped.device_id = reader.u16();
    equipped.fire_mode = reader.u8();
    equipped.gl_mode = reader.u8();
    equipped.lights = reader.u8();
    equipped.helmet = std::string(reader.string());
    equipped.weapon_item_id = reader.u16();
    equipped.outfit_item_id = reader.u16();
    equipped.helmet_item_id = reader.u16();
    equipped.torch_item_id = reader.u16();
    equipped.worn_light_id = reader.u16();
    if (!reader.finished() || !equipped.player_id)
        return std::unexpected("Malformed PLAYER_EQUIPPED payload");
    return equipped;
}

std::expected<WireBytes, const char*> encode_player_died(std::uint64_t player_id)
{
    if (!player_id)
        return std::unexpected("Invalid PLAYER_DIED player_id");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_DIED));
    writer.u64(player_id);
    if (!writer.good())
        return std::unexpected("Cannot encode PLAYER_DIED payload");
    return std::move(writer).take();
}

std::expected<std::uint64_t, const char*> decode_player_died(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_DIED))
        return std::unexpected("Unexpected message type for PLAYER_DIED");
    const auto player_id = reader.u64();
    if (!reader.finished() || !player_id)
        return std::unexpected("Malformed PLAYER_DIED payload");
    return player_id;
}
} // namespace xrr
