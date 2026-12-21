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

bool valid_utf8_no_ctrl(std::string_view s, std::size_t max_bytes)
{
    if (s.empty() || s.size() > max_bytes)
        return false;
    std::size_t i = 0;
    while (i < s.size())
    {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x20 || c == 0x7f)
            return false;
        if (c < 0x80)
        {
            ++i;
            continue;
        }
        std::uint32_t cp = 0;
        std::size_t len = 0;
        std::uint32_t min_cp = 0;
        if ((c & 0xe0) == 0xc0)
        {
            cp = c & 0x1f;
            len = 2;
            min_cp = 0x80;
        }
        else if ((c & 0xf0) == 0xe0)
        {
            cp = c & 0x0f;
            len = 3;
            min_cp = 0x800;
        }
        else if ((c & 0xf8) == 0xf0)
        {
            cp = c & 0x07;
            len = 4;
            min_cp = 0x10000;
        }
        else
            return false;
        if (i + len > s.size())
            return false;
        for (std::size_t j = 1; j < len; ++j)
        {
            const auto cc = static_cast<unsigned char>(s[i + j]);
            if ((cc & 0xc0) != 0x80)
                return false;
            cp = (cp << 6) | (cc & 0x3f);
        }
        if (cp < min_cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            return false;
        i += len;
    }
    return true;
}

bool valid_player_chat(const PlayerChat& chat)
{
    return chat.player_id != 0 &&
        valid_utf8_no_ctrl(chat.sender, max_chat_sender_bytes) &&
        valid_utf8_no_ctrl(chat.text, max_chat_text_bytes);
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

bool valid_weapon_state_edge(const WeaponStateEdge& edge)
{
    return edge.player_id && (edge.state == WeaponEdgeState::idle ||
        (edge.state == WeaponEdgeState::reload && edge.reload_substate <= 3));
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

std::expected<WireBytes, const char*> encode_weapon_state_edge(const WeaponStateEdge& edge)
{
    if (!valid_weapon_state_edge(edge))
        return std::unexpected("Invalid WPN_STATE_EDGE payload");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::WPN_STATE_EDGE));
    writer.u64(edge.player_id);
    writer.u8(static_cast<std::uint8_t>(edge.state));
    writer.u8(edge.reload_substate);
    writer.u8(edge.ammo_type);
    writer.u8(edge.ammo_elapsed);
    writer.u8(edge.next_ammo_type);
    return std::move(writer).take();
}

std::expected<WeaponStateEdge, const char*> decode_weapon_state_edge(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::WPN_STATE_EDGE))
        return std::unexpected("Unexpected message type for WPN_STATE_EDGE");

    WeaponStateEdge edge;
    edge.player_id = reader.u64();
    edge.state = static_cast<WeaponEdgeState>(reader.u8());
    edge.reload_substate = reader.u8();
    edge.ammo_type = reader.u8();
    edge.ammo_elapsed = reader.u8();
    edge.next_ammo_type = reader.u8();
    if (!reader.finished() || !valid_weapon_state_edge(edge))
        return std::unexpected("Malformed WPN_STATE_EDGE payload");
    return edge;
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

std::expected<WireBytes, const char*> encode_player_chat(const PlayerChat& chat)
{
    if (!valid_player_chat(chat))
        return std::unexpected("Invalid PLAYER_CHAT payload");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_CHAT));
    writer.u64(chat.player_id);
    writer.string(chat.sender);
    writer.string(chat.text);
    if (!writer.good())
        return std::unexpected("Cannot encode PLAYER_CHAT payload");
    return std::move(writer).take();
}

std::expected<PlayerChat, const char*> decode_player_chat(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_CHAT))
        return std::unexpected("Unexpected message type for PLAYER_CHAT");
    PlayerChat chat;
    chat.player_id = reader.u64();
    chat.sender = std::string(reader.string());
    chat.text = std::string(reader.string());
    if (!reader.finished() || !valid_player_chat(chat))
        return std::unexpected("Malformed PLAYER_CHAT payload");
    return chat;
}

namespace
{
bool valid_player_roster(const PlayerRoster& roster)
{
    if (roster.entries.size() > max_roster_entries)
        return false;
    for (std::size_t i = 0; i < roster.entries.size(); ++i)
    {
        const auto& e = roster.entries[i];
        if (e.player_id == 0 || !valid_utf8_no_ctrl(e.nickname, max_chat_sender_bytes) || e.faction.size() > 64)
            return false;
        for (std::size_t j = 0; j < i; ++j)
            if (roster.entries[j].player_id == e.player_id)
                return false;
    }
    return true;
}
} // namespace

std::expected<WireBytes, const char*> encode_player_roster(const PlayerRoster& roster)
{
    if (!valid_player_roster(roster))
        return std::unexpected("Invalid PLAYER_ROSTER payload");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_ROSTER));
    writer.u16(static_cast<std::uint16_t>(roster.entries.size()));
    for (const auto& e : roster.entries)
    {
        writer.u64(e.player_id);
        writer.string(e.nickname);
        writer.string(e.faction);
        writer.u8(e.is_host ? 1u : 0u);
    }
    if (!writer.good())
        return std::unexpected("Cannot encode PLAYER_ROSTER payload");
    return std::move(writer).take();
}

std::expected<PlayerRoster, const char*> decode_player_roster(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_ROSTER))
        return std::unexpected("Unexpected message type for PLAYER_ROSTER");
    const auto count = reader.u16();
    if (!reader.good() || count > max_roster_entries)
        return std::unexpected("Invalid PLAYER_ROSTER entry count");
    PlayerRoster roster;
    roster.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        RosterEntry e;
        e.player_id = reader.u64();
        e.nickname = std::string(reader.string());
        e.faction = std::string(reader.string());
        const auto flag = reader.u8();
        if (flag > 1)
            return std::unexpected("Invalid PLAYER_ROSTER host flag");
        e.is_host = (flag == 1);
        roster.entries.push_back(std::move(e));
    }
    if (!reader.finished() || !valid_player_roster(roster))
        return std::unexpected("Malformed PLAYER_ROSTER payload");
    return roster;
}
} // namespace xrr
