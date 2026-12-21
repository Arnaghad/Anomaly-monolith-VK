#include "xrr_creature_wire.h"
#include "../core/xrr_id_space.h"
#include "../net/xrr_messages.h"
#include "../sync/xrr_creation_rows.h"

#include <bitset>
#include <cmath>

namespace xrr
{
namespace
{
constexpr std::uint8_t valid_anim_mask = (1u << creature_anim_parts) - 1u;

bool valid_state_sample(const CreatureStateSample& s)
{
    if (!is_leasable_id(s.id) ||
        !std::isfinite(s.pos.x) || !std::isfinite(s.pos.y) || !std::isfinite(s.pos.z) ||
        !std::isfinite(s.body_yaw) || !std::isfinite(s.body_pitch) ||
        !std::isfinite(s.health) || s.health < 0.f || s.health > 1.f ||
        (s.anim_mask & ~valid_anim_mask) != 0)
        return false;

    for (std::size_t p = 0; p < creature_anim_parts; ++p)
    {
        if ((s.anim_mask & (1u << p)) == 0)
            continue;
        if (s.part_motions[p] == invalid_creature_motion ||
            !std::isfinite(s.part_speeds[p]) || s.part_speeds[p] < 0.f || s.part_speeds[p] > 16.f)
            return false;
    }
    return true;
}

bool valid_state_bulk(const CreatureStateBulk& bulk)
{
    if (bulk.samples.empty() || bulk.samples.size() > max_creatures_per_bulk)
        return false;
    std::bitset<no_entity_id> seen;
    for (const auto& sample : bulk.samples)
    {
        if (!valid_state_sample(sample) || seen[sample.id])
            return false;
        seen.set(sample.id);
    }
    return true;
}

bool valid_weapon_change(const CreatureWeaponChange& c)
{
    if (!is_leasable_id(c.id) || c.weapon.size() > max_creature_weapon_section ||
        c.weapon.find('\0') != std::string::npos)
        return false;
    if (c.weapon.empty() && (c.slot != 0 || c.addons != 0 || c.strapped))
        return false;
    return true;
}

bool valid_creature_hit(const CreatureHit& h, bool require_leasable_id)
{
    if (require_leasable_id && !is_leasable_id(h.entity_id))
        return false;
    if (h.hit_type >= max_creature_hit_type ||
        !std::isfinite(h.power) || h.power <= 0.f || h.power > max_creature_hit_power ||
        !std::isfinite(h.impulse) || h.impulse < 0.f || h.impulse > max_creature_hit_impulse ||
        !std::isfinite(h.armor_piercing) || h.armor_piercing < 0.f || h.armor_piercing > max_creature_hit_ap ||
        !std::isfinite(h.dir.x) || !std::isfinite(h.dir.y) || !std::isfinite(h.dir.z) ||
        !std::isfinite(h.pos_in_bone.x) || !std::isfinite(h.pos_in_bone.y) || !std::isfinite(h.pos_in_bone.z))
        return false;
    const float mag_sqr = h.dir.x * h.dir.x + h.dir.y * h.dir.y + h.dir.z * h.dir.z;
    return std::isfinite(mag_sqr) && mag_sqr > 1e-8f;
}

void write_hit_fields(WireWriter& writer, const CreatureHit& h)
{
    writer.u16(h.entity_id);
    writer.u16(h.bone_id);
    writer.u16(h.hit_type);
    writer.f32(h.power);
    writer.f32(h.impulse);
    writer.f32(h.dir.x);
    writer.f32(h.dir.y);
    writer.f32(h.dir.z);
    writer.f32(h.pos_in_bone.x);
    writer.f32(h.pos_in_bone.y);
    writer.f32(h.pos_in_bone.z);
    writer.f32(h.armor_piercing);
    writer.u8(h.aim_bullet ? 1 : 0);
}

bool read_hit_fields(WireReader& reader, CreatureHit& h)
{
    h.entity_id = reader.u16();
    h.bone_id = reader.u16();
    h.hit_type = reader.u16();
    h.power = reader.f32();
    h.impulse = reader.f32();
    h.dir.x = reader.f32();
    h.dir.y = reader.f32();
    h.dir.z = reader.f32();
    h.pos_in_bone.x = reader.f32();
    h.pos_in_bone.y = reader.f32();
    h.pos_in_bone.z = reader.f32();
    h.armor_piercing = reader.f32();
    const std::uint8_t aim = reader.u8();
    if (!reader.good() || aim > 1)
        return false;
    h.aim_bullet = aim != 0;
    return true;
}
}
std::expected<WireBytes, const char*> encode_creature_edge(const CreatureEdge& edge)
{
    if (!is_leasable_id(edge.id) || edge.row.size() > max_fixture_row_size)
        return std::unexpected("Invalid xrRazom creature edge");

    if (edge.kind == CreatureEdgeKind::died)
    {
        if (!edge.row.empty() || !std::isfinite(edge.pos.x) || !std::isfinite(edge.pos.y) || !std::isfinite(edge.pos.z))
            return std::unexpected("Invalid xrRazom NPC_DIED edge");
        WireWriter writer;
        writer.u8(static_cast<std::uint8_t>(MessageType::NPC_DIED));
        writer.u16(edge.id);
        writer.u16(edge.killer_id);
        writer.f32(edge.pos.x);
        writer.f32(edge.pos.y);
        writer.f32(edge.pos.z);
        return std::move(writer).take();
    }

    if ((edge.kind == CreatureEdgeKind::online) == edge.row.empty())
        return std::unexpected("Invalid xrRazom creature edge");

    const auto type = edge.kind == CreatureEdgeKind::online ? MessageType::ALIFE_ENTITY_ONLINE :
        edge.kind == CreatureEdgeKind::offline ? MessageType::ENTITY_OFFLINE : MessageType::ENTITY_RELEASED;
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(type));
    writer.u32(edge.id);
    writer.bytes(edge.row);
    return std::move(writer).take();
}

std::expected<CreatureEdge, const char*> decode_creature_edge(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    const auto type = static_cast<MessageType>(reader.u8());
    if (type == MessageType::NPC_DIED)
    {
        const std::uint16_t id = reader.u16();
        const std::uint16_t killer_id = reader.u16();
        CreatureVec3 pos{reader.f32(), reader.f32(), reader.f32()};
        if (!reader.finished() || !is_leasable_id(id) ||
            !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return std::unexpected("Invalid xrRazom NPC_DIED packet");
        return CreatureEdge{CreatureEdgeKind::died, id, {}, killer_id, pos};
    }

    const auto id = reader.u32();
    if (!reader.good() || id >= no_entity_id || !is_leasable_id(static_cast<std::uint16_t>(id)))
        return std::unexpected("Invalid xrRazom creature ID");

    const auto entity = static_cast<std::uint16_t>(id);
    if (type == MessageType::ALIFE_ENTITY_ONLINE && reader.remaining() > 0 && reader.remaining() <= max_fixture_row_size)
    {
        const auto row = reader.bytes(reader.remaining());
        return CreatureEdge{CreatureEdgeKind::online, entity, WireBytes(row.begin(), row.end())};
    }
    if (reader.finished() && (type == MessageType::ENTITY_OFFLINE || type == MessageType::ENTITY_RELEASED))
        return CreatureEdge{type == MessageType::ENTITY_OFFLINE ? CreatureEdgeKind::offline : CreatureEdgeKind::release, entity, {}};
    return std::unexpected("Invalid xrRazom creature edge type or size");
}

std::expected<WireBytes, const char*> encode_creature_state_bulk(const CreatureStateBulk& bulk)
{
    if (!valid_state_bulk(bulk))
        return std::unexpected("Invalid xrRazom ALIFE_NPC_STATE_BULK");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ALIFE_NPC_STATE_BULK));
    writer.u16(bulk.seq);
    writer.u16(static_cast<std::uint16_t>(bulk.samples.size()));
    for (const auto& s : bulk.samples)
    {
        writer.u16(s.id);
        writer.f32(s.pos.x);
        writer.f32(s.pos.y);
        writer.f32(s.pos.z);
        writer.f32(s.body_yaw);
        writer.f32(s.body_pitch);
        writer.f32(s.health);
        writer.u8(s.anim_mask);
        for (std::size_t p = 0; p < creature_anim_parts; ++p)
        {
            if ((s.anim_mask & (1u << p)) != 0)
            {
                writer.u32(s.part_motions[p]);
                writer.f32(s.part_speeds[p]);
            }
        }
    }
    if (!writer.good())
        return std::unexpected("xrRazom ALIFE_NPC_STATE_BULK exceeds wire limit");
    return std::move(writer).take();
}

std::expected<CreatureStateBulk, const char*> decode_creature_state_bulk(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ALIFE_NPC_STATE_BULK))
        return std::unexpected("Expected an xrRazom ALIFE_NPC_STATE_BULK packet");

    CreatureStateBulk bulk;
    bulk.seq = reader.u16();
    const std::uint16_t count = reader.u16();
    if (!reader.good() || count == 0 || count > max_creatures_per_bulk)
        return std::unexpected("Invalid xrRazom ALIFE_NPC_STATE_BULK count");

    bulk.samples.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        CreatureStateSample s;
        s.id = reader.u16();
        s.pos.x = reader.f32();
        s.pos.y = reader.f32();
        s.pos.z = reader.f32();
        s.body_yaw = reader.f32();
        s.body_pitch = reader.f32();
        s.health = reader.f32();
        s.anim_mask = reader.u8();
        if (!reader.good() || (s.anim_mask & ~valid_anim_mask) != 0)
            return std::unexpected("Invalid xrRazom ALIFE_NPC_STATE_BULK sample");
        for (std::size_t p = 0; p < creature_anim_parts; ++p)
        {
            if ((s.anim_mask & (1u << p)) != 0)
            {
                s.part_motions[p] = reader.u32();
                s.part_speeds[p] = reader.f32();
            }
        }
        bulk.samples.push_back(s);
    }
    if (!reader.finished() || !valid_state_bulk(bulk))
        return std::unexpected("Invalid xrRazom ALIFE_NPC_STATE_BULK packet");
    return bulk;
}

std::expected<WireBytes, const char*> encode_creature_weapon_change(const CreatureWeaponChange& change)
{
    if (!valid_weapon_change(change))
        return std::unexpected("Invalid xrRazom ALIFE_NPC_WEAPON_CHANGE");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::ALIFE_NPC_WEAPON_CHANGE));
    writer.u16(change.id);
    writer.string(change.weapon);
    writer.u8(change.slot);
    writer.u8(change.addons);
    writer.u8(change.strapped ? 1 : 0);
    if (!writer.good())
        return std::unexpected("xrRazom ALIFE_NPC_WEAPON_CHANGE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<CreatureWeaponChange, const char*> decode_creature_weapon_change(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::ALIFE_NPC_WEAPON_CHANGE))
        return std::unexpected("Expected an xrRazom ALIFE_NPC_WEAPON_CHANGE packet");

    CreatureWeaponChange change;
    change.id = reader.u16();
    change.weapon = reader.string();
    change.slot = reader.u8();
    change.addons = reader.u8();
    const std::uint8_t strapped = reader.u8();
    if (!reader.finished() || strapped > 1)
        return std::unexpected("Invalid xrRazom ALIFE_NPC_WEAPON_CHANGE packet");
    change.strapped = strapped != 0;
    if (!valid_weapon_change(change))
        return std::unexpected("Invalid xrRazom ALIFE_NPC_WEAPON_CHANGE fields");
    return change;
}

std::expected<WireBytes, const char*> encode_peer_npc_hit(const CreatureHit& hit)
{
    if (!valid_creature_hit(hit, true))
        return std::unexpected("Invalid xrRazom PEER_NPC_HIT");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_NPC_HIT));
    write_hit_fields(writer, hit);
    if (!writer.good())
        return std::unexpected("xrRazom PEER_NPC_HIT exceeds wire limit");
    return std::move(writer).take();
}

std::expected<CreatureHit, const char*> decode_peer_npc_hit(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_NPC_HIT))
        return std::unexpected("Expected an xrRazom PEER_NPC_HIT packet");
    CreatureHit hit;
    if (!read_hit_fields(reader, hit) || !reader.finished() || !valid_creature_hit(hit, true))
        return std::unexpected("Invalid xrRazom PEER_NPC_HIT packet");
    return hit;
}

std::expected<WireBytes, const char*> encode_peer_npc_hit_echo(const CreatureHitEcho& echo)
{
    if (!valid_creature_hit(echo.hit, true) ||
        !std::isfinite(echo.health_after) || echo.health_after < 0.f || echo.health_after > 1.f)
        return std::unexpected("Invalid xrRazom PEER_NPC_HIT_ECHO");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_NPC_HIT_ECHO));
    write_hit_fields(writer, echo.hit);
    writer.f32(echo.health_after);
    if (!writer.good())
        return std::unexpected("xrRazom PEER_NPC_HIT_ECHO exceeds wire limit");
    return std::move(writer).take();
}

std::expected<CreatureHitEcho, const char*> decode_peer_npc_hit_echo(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_NPC_HIT_ECHO))
        return std::unexpected("Expected an xrRazom PEER_NPC_HIT_ECHO packet");
    CreatureHitEcho echo;
    if (!read_hit_fields(reader, echo.hit))
        return std::unexpected("Invalid xrRazom PEER_NPC_HIT_ECHO packet");
    echo.health_after = reader.f32();
    if (!reader.finished() || !valid_creature_hit(echo.hit, true) ||
        !std::isfinite(echo.health_after) || echo.health_after < 0.f || echo.health_after > 1.f)
        return std::unexpected("Invalid xrRazom PEER_NPC_HIT_ECHO packet");
    return echo;
}

std::expected<WireBytes, const char*> encode_npc_hit_peer(const CreatureHit& hit)
{
    if (!valid_creature_hit(hit, false))
        return std::unexpected("Invalid xrRazom NPC_HIT_PEER");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::NPC_HIT_PEER));
    write_hit_fields(writer, hit);
    if (!writer.good())
        return std::unexpected("xrRazom NPC_HIT_PEER exceeds wire limit");
    return std::move(writer).take();
}

std::expected<CreatureHit, const char*> decode_npc_hit_peer(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::NPC_HIT_PEER))
        return std::unexpected("Expected an xrRazom NPC_HIT_PEER packet");
    CreatureHit hit;
    if (!read_hit_fields(reader, hit) || !reader.finished() || !valid_creature_hit(hit, false))
        return std::unexpected("Invalid xrRazom NPC_HIT_PEER packet");
    return hit;
}
}
