#include "core/xrr_id_space.h"
#include "sync/xrr_world_rows_codec.h"
#include "sync/xrr_creation_rows.h"
#include "sync/xrr_env_wire.h"
#include "sync/xrr_item_wire.h"
#include "sync/xrr_npc_lock.h"
#include "sync/xrr_trade_ledger.h"
#include "sync/xrr_world_sync_wire.h"
#include "mirror/xrr_creature_wire.h"
#include "xrCore/xrCore.h"
#include "xrCore/rt_compressor.h"
#include "xrServerEntities/xrMessages.h"

#include <array>
#include <iostream>
#include <limits>

namespace
{
using namespace xrr;

void row(WireWriter& rows, u16 id, u16 parent)
{
    constexpr std::array<u8, 8> names{'o', 'b', 'j', 'e', 'c', 't', 0, 0};
    constexpr std::array<u8, 28> placement{};
    WireWriter spawn;
    spawn.u16(M_SPAWN);
    spawn.bytes(names);
    spawn.bytes(placement);
    spawn.u16(id);
    spawn.u16(parent);
    spawn.u16(0xffff);
    spawn.u16(M_SPAWN_VERSION);
    spawn.u16(world_rows_spawn_version);
    spawn.u32(0); // Game type and script version.
    spawn.u16(0); // Client data size.
    spawn.u16(0xffff);
    spawn.u16(3); // State size including the size field.
    spawn.u8(1);
    const auto bytes = std::move(spawn).take();
    rows.u16(static_cast<u16>(bytes.size()));
    rows.bytes(bytes);
    rows.u16(2);
    rows.u16(M_UPDATE);
}

WireBytes fixture(u16 second_id, u16 second_parent)
{
    WireWriter rows;
    rows.u32(2);
    row(rows, 52, 0xffff);
    row(rows, second_id, second_parent);
    rows.u32(0);
    rows.u32(0);
    return std::move(rows).take();
}

bool transfer_contract(const PackedWorldRows& cut)
{
    const auto header = world_rows_begin();
    const auto chunk = world_rows_chunk(0, cut.packed);
    const auto end = world_rows_end(cut, 1);
    WorldRowsReceiver receiver;
    if (receiver.receive(chunk) || !receiver.receive(header) || !receiver.receiving() ||
        receiver.receive(world_rows_chunk(1, cut.packed)) ||
        !receiver.receive(chunk) || receiver.receive(chunk))
        return false;
    auto result = receiver.receive(end);
    if (!result || !*result || (*result)->packed != cut.packed || receiver.receiving())
        return false;

    WorldRowsReceiver incomplete;
    return incomplete.receive(header) && !incomplete.receive(end);
}

bool snapshot_contract()
{
    auto raw = fixture(7, 52);
    const auto cut = pack_world_rows(raw);
    if (!cut || !transfer_contract(*cut))
        return false;
    const auto result = unpack_world_rows(*cut);
    if (!result || result->row_count != 2 || result->raw != raw || result->crc != cut->raw_crc)
        return false;

    auto damaged = *cut;
    ++damaged.packed_crc;
    if (unpack_world_rows(damaged))
        return false;
    damaged = *cut;
    ++damaged.raw_crc;
    if (unpack_world_rows(damaged))
        return false;
    damaged = *cut;
    damaged.packed.pop_back();
    damaged.packed_crc = crc32_ieee(damaged.packed.data(), static_cast<u32>(damaged.packed.size()));
    if (unpack_world_rows(damaged))
        return false;
    damaged = *cut;
    damaged.raw_size = max_world_rows_size + 1;
    raw.push_back(0);
    return !unpack_world_rows(damaged) && !pack_world_rows(raw) &&
        !pack_world_rows(fixture(52, 0xffff)) && !pack_world_rows(fixture(7, 53));
}

bool fixture_delta_contract()
{
    WireWriter root;
    row(root, 52, 0xffff);
    const WorldFixtureDelta create{52, std::move(root).take()};
    const WorldFixtureDelta remove{52, {}};
    const auto creation = encode_fixture_delta(create);
    const auto removal = encode_fixture_delta(remove);
    if (!creation || !removal || decode_fixture_delta(*creation) != create || decode_fixture_delta(*removal) != remove ||
        !verify_root_save_row(create.row, create.id) || verify_root_save_row(create.row, 53))
        return false;

    auto invalid = *removal;
    invalid.push_back(1);
    if (decode_fixture_delta(invalid) || encode_fixture_delta({0xffff, {}}) ||
        verify_root_save_row(std::span(create.row).first(create.row.size() - 1), create.id))
        return false;

    WireWriter child;
    row(child, 52, 53);
    return !verify_root_save_row(std::move(child).take(), 52);
}

bool creature_edge_contract()
{
    WireWriter root;
    row(root, 52, 0xffff);
    const std::array edges{
        CreatureEdge{CreatureEdgeKind::online, 52, std::move(root).take()},
        CreatureEdge{CreatureEdgeKind::died, 52, {}, 0, {12.5f, -3.f, 44.f}},
        CreatureEdge{CreatureEdgeKind::died, 52, {}, 0xffff, {-1.25f, 0.5f, 7.75f}},
        CreatureEdge{CreatureEdgeKind::offline, 52, {}},
        CreatureEdge{CreatureEdgeKind::release, 52, {}},
    };
    for (const auto& edge : edges)
    {
        const auto wire = encode_creature_edge(edge);
        if (!wire || decode_creature_edge(*wire) != edge)
            return false;
        if (edge.kind == CreatureEdgeKind::died)
        {
            for (std::size_t len = 0; len < wire->size(); ++len)
                if (decode_creature_edge(std::span{*wire}.first(len)))
                    return false;
            auto trailing = *wire;
            trailing.push_back(0);
            if (decode_creature_edge(trailing))
                return false;
        }
        else
        {
            auto invalid_id = *wire;
            invalid_id[3] = 1; // IDs outside the engine's uint16_t range are invalid.
            if (decode_creature_edge(invalid_id))
                return false;
        }
    }
    return !encode_creature_edge({CreatureEdgeKind::online, 52, {}}) &&
        !encode_creature_edge({CreatureEdgeKind::offline, 52, {1}}) &&
        !encode_creature_edge({CreatureEdgeKind::died, 52, {1}, 0, {}}) &&
        !encode_creature_edge({CreatureEdgeKind::died, 52, {}, 0, {std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f}}) &&
        !encode_creature_edge({CreatureEdgeKind::died, 52, {}, 0, {0.f, std::numeric_limits<float>::infinity(), 0.f}}) &&
        !encode_creature_edge({CreatureEdgeKind::died, 0xfffe, {}, 0, {}}) &&
        !encode_creature_edge({CreatureEdgeKind::release, 0xfffe, {}});
}

bool creature_state_bulk_contract()
{
    CreatureStateSample stalker;
    stalker.id = 1124;
    stalker.pos = {12.5f, -3.25f, 44.75f};
    stalker.body_yaw = 1.2f;
    stalker.body_pitch = -0.1f;
    stalker.health = 0.85f;
    stalker.anim_mask = 0x07;
    stalker.part_motions[0] = 0x00010005u;
    stalker.part_speeds[0] = 1.1f;
    stalker.part_motions[1] = 0x00010012u;
    stalker.part_speeds[1] = 0.9f;
    stalker.part_motions[2] = 0x00010023u;
    stalker.part_speeds[2] = 1.0f;

    CreatureStateSample dog;
    dog.id = 1123;
    dog.pos = {88.0f, -5.0f, 120.5f};
    dog.body_yaw = -2.1f;
    dog.body_pitch = 0.05f;
    dog.health = 1.0f;
    dog.anim_mask = 0x01;
    dog.part_motions[0] = 0x00020001u;
    dog.part_speeds[0] = 1.25f;

    const CreatureStateBulk bulk{.seq = 42, .samples = {stalker, dog}};
    const auto wire = encode_creature_state_bulk(bulk);
    if (!wire)
        return false;
    const auto decoded = decode_creature_state_bulk(*wire);
    if (!decoded || *decoded != bulk)
        return false;

    for (std::size_t len = 0; len < wire->size(); ++len)
    {
        if (decode_creature_state_bulk(std::span{*wire}.first(len)))
            return false;
    }
    auto trailing = *wire;
    trailing.push_back(0);
    if (decode_creature_state_bulk(trailing))
        return false;

    // Empty and oversized bulks.
    if (encode_creature_state_bulk({1, {}}))
        return false;
    CreatureStateBulk too_many{.seq = 1};
    for (std::uint16_t i = 0; i < max_creatures_per_bulk + 1; ++i)
    {
        CreatureStateSample s = dog;
        s.id = static_cast<std::uint16_t>(100 + i);
        too_many.samples.push_back(s);
    }
    if (encode_creature_state_bulk(too_many))
        return false;

    // Duplicate IDs.
    if (encode_creature_state_bulk({1, {dog, dog}}))
        return false;

    // Invalid fields.
    auto bad = dog;
    bad.id = 0xfffe;
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.pos.x = std::numeric_limits<float>::quiet_NaN();
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.body_yaw = std::numeric_limits<float>::infinity();
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.health = 1.5f;
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.anim_mask = 0x20;
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.part_motions[0] = invalid_creature_motion;
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.part_speeds[0] = 16.5f;
    if (encode_creature_state_bulk({1, {bad}}))
        return false;
    bad = dog;
    bad.part_speeds[0] = std::numeric_limits<float>::quiet_NaN();
    return !encode_creature_state_bulk({1, {bad}});
}

bool creature_weapon_change_contract()
{
    const CreatureWeaponChange armed{1124, "wpn_ak74", 3, 0x05, true};
    const CreatureWeaponChange unarmed{1124, "", 0, 0, false};
    for (const auto& msg : {armed, unarmed})
    {
        const auto wire = encode_creature_weapon_change(msg);
        if (!wire || decode_creature_weapon_change(*wire) != msg)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_creature_weapon_change(std::span{*wire}.first(len)))
                return false;
        auto trailing = *wire;
        trailing.push_back(0);
        if (decode_creature_weapon_change(trailing))
            return false;
    }

    return !encode_creature_weapon_change({0xfffe, "wpn_ak74", 3, 0, false}) &&
        !encode_creature_weapon_change({1124, std::string(max_creature_weapon_section + 1, 'a'), 3, 0, false}) &&
        !encode_creature_weapon_change({1124, std::string("wpn\0ak", 6), 3, 0, false}) &&
        !encode_creature_weapon_change({1124, "", 2, 0, false}) &&
        !encode_creature_weapon_change({1124, "", 0, 1, false}) &&
        !encode_creature_weapon_change({1124, "", 0, 0, true});
}

bool creature_combat_hit_contract()
{
    const CreatureHit peer_hit{
        .entity_id = 1124,
        .bone_id = 12,
        .hit_type = 6,
        .power = 0.25f,
        .impulse = 15.f,
        .dir = {0.f, 0.f, 1.f},
        .pos_in_bone = {0.1f, -0.2f, 0.3f},
        .armor_piercing = 0.4f,
        .aim_bullet = true,
    };
    const auto hit_wire = encode_peer_npc_hit(peer_hit);
    if (!hit_wire || decode_peer_npc_hit(*hit_wire) != peer_hit)
        return false;
    for (std::size_t len = 0; len < hit_wire->size(); ++len)
        if (decode_peer_npc_hit(std::span{*hit_wire}.first(len)))
            return false;
    auto hit_trailing = *hit_wire;
    hit_trailing.push_back(0);
    if (decode_peer_npc_hit(hit_trailing))
        return false;
    if (decode_peer_npc_hit_echo(*hit_wire) || decode_npc_hit_peer(*hit_wire))
        return false;
    auto bad_aim = *hit_wire;
    bad_aim.back() = 2;
    if (decode_peer_npc_hit(bad_aim))
        return false;

    const CreatureHitEcho echo{peer_hit, 0.72f};
    const auto echo_wire = encode_peer_npc_hit_echo(echo);
    if (!echo_wire || decode_peer_npc_hit_echo(*echo_wire) != echo)
        return false;
    for (std::size_t len = 0; len < echo_wire->size(); ++len)
        if (decode_peer_npc_hit_echo(std::span{*echo_wire}.first(len)))
            return false;
    auto echo_trailing = *echo_wire;
    echo_trailing.push_back(0);
    if (decode_peer_npc_hit_echo(echo_trailing))
        return false;

    // NPC_HIT_PEER allows non-leasable attacker IDs (e.g. host actor 0 or unknown 0xffff).
    for (const std::uint16_t attacker : {std::uint16_t{0}, std::uint16_t{0xffff}, std::uint16_t{1124}})
    {
        auto actor_hit = peer_hit;
        actor_hit.entity_id = attacker;
        const auto wire = encode_npc_hit_peer(actor_hit);
        if (!wire || decode_npc_hit_peer(*wire) != actor_hit)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_npc_hit_peer(std::span{*wire}.first(len)))
                return false;
        auto trailing = *wire;
        trailing.push_back(0);
        if (decode_npc_hit_peer(trailing))
            return false;
    }

    auto bad = peer_hit;
    bad.entity_id = 0xffff;
    if (encode_peer_npc_hit(bad) || encode_peer_npc_hit_echo({bad, 0.5f}))
        return false;
    bad = peer_hit;
    bad.hit_type = max_creature_hit_type;
    if (encode_peer_npc_hit(bad) || encode_npc_hit_peer(bad))
        return false;
    bad = peer_hit;
    bad.power = 0.f;
    if (encode_peer_npc_hit(bad))
        return false;
    bad = peer_hit;
    bad.power = max_creature_hit_power + 1.f;
    if (encode_peer_npc_hit(bad))
        return false;
    bad = peer_hit;
    bad.impulse = -1.f;
    if (encode_peer_npc_hit(bad))
        return false;
    bad = peer_hit;
    bad.impulse = max_creature_hit_impulse + 1.f;
    if (encode_peer_npc_hit(bad))
        return false;
    bad = peer_hit;
    bad.dir = {0.f, 0.f, 0.f};
    if (encode_peer_npc_hit(bad))
        return false;
    bad = peer_hit;
    bad.pos_in_bone.x = std::numeric_limits<float>::quiet_NaN();
    if (encode_peer_npc_hit(bad))
        return false;
    if (encode_peer_npc_hit_echo({peer_hit, -0.01f}) ||
        encode_peer_npc_hit_echo({peer_hit, 1.01f}) ||
        encode_peer_npc_hit_echo({peer_hit, std::numeric_limits<float>::quiet_NaN()}))
        return false;
    return true;
}

bool item_sync_wire_contract()
{
    WireWriter rw;
    row(rw, 333, 555);
    const auto item_row = std::move(rw).take();
    if (!verify_item_save_row(item_row, 333, 555) ||
        verify_item_save_row(item_row, 333, no_entity_id) ||
        verify_root_save_row(item_row, 333))
        return false;

    const ItemIntent take_intent{ItemIntentOp::take, 333, 555, {}};
    const ItemIntent drop_intent{ItemIntentOp::drop, 333, 555, item_row};
    for (const auto& intent : {take_intent, drop_intent})
    {
        const auto wire = encode_item_intent(intent);
        if (!wire || decode_item_intent(*wire) != intent)
            return false;
        const std::size_t min_valid = intent.op == ItemIntentOp::take ? wire->size() : 7;
        for (std::size_t len = 0; len < min_valid; ++len)
            if (decode_item_intent(std::span{*wire}.first(len)))
                return false;
        if (intent.op == ItemIntentOp::take)
        {
            auto trailing = *wire;
            trailing.push_back(0);
            if (decode_item_intent(trailing))
                return false;
        }
    }
    if (encode_item_intent({ItemIntentOp::take, 333, no_entity_id, item_row}) ||
        encode_item_intent({ItemIntentOp::drop, 333, no_entity_id, {}}) ||
        encode_item_intent({ItemIntentOp::take, 0, no_entity_id, {}}) ||
        encode_item_intent({static_cast<ItemIntentOp>(9), 333, no_entity_id, {}}))
        return false;

    const ItemSpawn spawn{333, 555, item_row};
    const auto spawn_wire = encode_item_spawn(spawn);
    if (!spawn_wire || decode_item_spawn(*spawn_wire) != spawn)
        return false;
    for (std::size_t len = 0; len < 6; ++len)
        if (decode_item_spawn(std::span{*spawn_wire}.first(len)))
            return false;
    if (encode_item_spawn({333, no_entity_id, {}}) || encode_item_spawn({0, no_entity_id, item_row}))
        return false;

    const std::array moves{
        ItemMove{333, ItemMoveTarget::to_peer_actor, no_entity_id},
        ItemMove{333, ItemMoveTarget::to_world, no_entity_id},
        ItemMove{333, ItemMoveTarget::to_container, 555},
    };
    for (const auto& move : moves)
    {
        const auto wire = encode_item_move(move);
        if (!wire || decode_item_move(*wire) != move)
            return false;
    }
    if (encode_item_move({333, ItemMoveTarget::to_peer_actor, 555}) ||
        encode_item_move({333, ItemMoveTarget::to_world, 555}) ||
        encode_item_move({333, ItemMoveTarget::to_container, no_entity_id}))
        return false;

    for (const auto cause : {ItemRemoveCause::taken, ItemRemoveCause::destroyed, ItemRemoveCause::denied})
    {
        const ItemRemove rem{333, cause};
        const auto wire = encode_item_remove(rem);
        if (!wire || decode_item_remove(*wire) != rem)
            return false;
    }
    if (encode_item_remove({333, static_cast<ItemRemoveCause>(9)}))
        return false;

    const ItemState st{333, 0.55f};
    const auto st_wire = encode_item_state(st);
    if (!st_wire || st_wire->size() != 7 || decode_item_state(*st_wire) != st)
        return false;
    if (encode_item_state({333, -0.1f}) || encode_item_state({333, 1.1f}) ||
        encode_item_state({333, std::numeric_limits<float>::quiet_NaN()}))
        return false;

    const ItemState full_st{
        .item_id = 333,
        .condition = 0.72f,
        .field_mask = item_state_ammo | item_state_addons | item_state_uses |
            item_state_upgrades | item_state_se_data | item_state_scope,
        .ammo_elapsed = 27,
        .ammo_type = 2,
        .addons_state = 0x05,
        .remaining_uses = 3,
        .upgrades = {"up_firsta_ak74", "up_secona_ak74"},
        .se_data = {0xaa, 0xbb, 0xcc},
        .scope_section = "wpn_ak74_ps01",
    };
    const auto full_wire = encode_item_state(full_st);
    if (!full_wire || decode_item_state(*full_wire) != full_st)
        return false;
    for (std::size_t len = 8; len < full_wire->size(); ++len)
        if (decode_item_state(std::span{*full_wire}.first(len)))
            return false;
    auto invalid_scope = full_st;
    invalid_scope.scope_section.clear();
    if (encode_item_state(invalid_scope))
        return false;
    invalid_scope.scope_section.assign(max_item_scope_len + 1, 'a');
    if (encode_item_state(invalid_scope))
        return false;
    invalid_scope.scope_section = std::string("abc\0d", 5);
    if (encode_item_state(invalid_scope))
        return false;
    auto zero_mask = *st_wire;
    zero_mask.push_back(0x00);
    if (decode_item_state(zero_mask))
        return false;
    auto bad_mask = *st_wire;
    bad_mask.push_back(0x80);
    if (decode_item_state(bad_mask))
        return false;

    // Trade price bounds (anti-spoof)
    if (validate_trade_price(true, 1000, 1.f, 0) ||
        validate_trade_price(true, 1000, 1.f, 50) ||
        !validate_trade_price(true, 1000, 1.f, 100) ||
        !validate_trade_price(true, 1000, 0.f, 10) ||
        !validate_trade_price(false, 1000, 1.f, 2500) ||
        validate_trade_price(false, 1000, 1.f, 2501) ||
        !validate_trade_price(true, 0, 1.f, 0))
        return false;

    // Trade ItemIntent variants (buy / sell / gift)
    const ItemIntent buy_intent{ItemIntentOp::buy, 333, 555, {}, 42u, 1500u};
    const ItemIntent sell_intent{ItemIntentOp::sell, 333, 555, item_row, 43u, 800u};
    const ItemIntent gift_intent{ItemIntentOp::gift, 333, 555, item_row, 44u, 0u};
    for (const auto& intent : {buy_intent, sell_intent, gift_intent})
    {
        const auto wire = encode_item_intent(intent);
        if (!wire || decode_item_intent(*wire) != intent)
            return false;
        const std::size_t min_valid = intent.op == ItemIntentOp::buy ? wire->size() : 15;
        for (std::size_t len = 0; len < min_valid; ++len)
            if (decode_item_intent(std::span{*wire}.first(len)))
                return false;
    }
    if (encode_item_intent({ItemIntentOp::buy, 333, no_entity_id, {}, 1u, 100u}) ||
        encode_item_intent({ItemIntentOp::buy, 333, 555, {}, 0u, 100u}) ||
        encode_item_intent({ItemIntentOp::buy, 333, 555, item_row, 1u, 100u}) ||
        encode_item_intent({ItemIntentOp::sell, 333, 555, {}, 1u, 100u}) ||
        encode_item_intent({ItemIntentOp::gift, 333, 555, item_row, 1u, 10u}) ||
        encode_item_intent({ItemIntentOp::take, 333, 555, {}, 1u, 0u}))
        return false;

    // Peer-to-peer gift ItemIntent (peer_give)
    PeerGiftData wpn_gift;
    wpn_gift.target_player_id = 76561198000000042ULL;
    wpn_gift.sender_nick = "Strelok";
    wpn_gift.section = "wpn_ak74";
    wpn_gift.condition = 0.72f;
    wpn_gift.field_mask = item_state_ammo | item_state_addons | item_state_scope |
        item_state_upgrades | item_state_se_data;
    wpn_gift.ammo_elapsed = 24;
    wpn_gift.ammo_type = 1;
    wpn_gift.addons_state = 5;
    wpn_gift.scope_section = "wpn_addon_scope";
    wpn_gift.upgrades = {"up_firsta_ak74"};
    wpn_gift.se_data = {0x11, 0x22, 0x33};
    const ItemIntent wpn_give_intent{ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0u, 0u, wpn_gift};

    PeerGiftData ammo_gift;
    ammo_gift.target_player_id = 99ULL;
    ammo_gift.sender_nick = "Wolf";
    ammo_gift.section = "ammo_5.45x39_fmj";
    ammo_gift.condition = 1.f;
    ammo_gift.field_mask = peer_gift_ammo_box;
    ammo_gift.ammo_in_box = 17;
    const ItemIntent ammo_give_intent{ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0u, 0u, ammo_gift};

    for (const auto& intent : {wpn_give_intent, ammo_give_intent})
    {
        const auto wire = encode_item_intent(intent);
        if (!wire || decode_item_intent(*wire) != intent)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_item_intent(std::span{*wire}.first(len)))
                return false;
    }
    PeerGiftData bad_empty_sec = ammo_gift;
    bad_empty_sec.section.clear();
    PeerGiftData bad_scope = wpn_gift;
    bad_scope.field_mask &= ~item_state_addons;
    PeerGiftData bad_ammo_flag = ammo_gift;
    bad_ammo_flag.field_mask = 0;
    if (encode_item_intent({ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0u, 0u, bad_empty_sec}) ||
        encode_item_intent({ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0u, 0u, bad_scope}) ||
        encode_item_intent({ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0u, 0u, bad_ammo_flag}) ||
        encode_item_intent({ItemIntentOp::peer_give, no_entity_id, no_entity_id, item_row, 0u, 0u, ammo_gift}) ||
        encode_item_intent({ItemIntentOp::peer_give, no_entity_id, no_entity_id, {}, 0u, 0u, std::nullopt}) ||
        encode_item_intent({ItemIntentOp::take, 333, 555, {}, 0u, 0u, ammo_gift}))
        return false;

    // CONTAINER_OPEN & CONTAINER_READY
    for (const auto kind : {ContainerKind::box, ContainerKind::corpse, ContainerKind::npc})
    {
        const ContainerOpen open{kind, 555};
        const auto wire = encode_container_open(open);
        if (!wire || decode_container_open(*wire) != open)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_container_open(std::span{*wire}.first(len)))
                return false;
        auto trailing = *wire;
        trailing.push_back(0);
        if (decode_container_open(trailing))
            return false;
    }
    if (encode_container_open({ContainerKind::box, 0}) ||
        encode_container_open({ContainerKind::npc, no_entity_id}) ||
        encode_container_open({static_cast<ContainerKind>(9), 555}))
        return false;

    const ContainerReady box_ready{ContainerKind::box, container_ready_nonempty | container_ready_treasure, 555, 0, {}};
    const ContainerReady corpse_ready{ContainerKind::corpse, container_ready_nonempty, 556, 2500, {}};
    const ContainerReady npc_ready{ContainerKind::npc, container_ready_nonempty, 557, 9000, "[trader]"};
    for (const auto& ready : {box_ready, corpse_ready, npc_ready})
    {
        const auto wire = encode_container_ready(ready);
        if (!wire || decode_container_ready(*wire) != ready)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_container_ready(std::span{*wire}.first(len)))
                return false;
    }
    if (encode_container_ready({ContainerKind::box, 0, 555, 10, {}}) ||
        encode_container_ready({ContainerKind::box, 0, 555, 0, "cfg"}) ||
        encode_container_ready({ContainerKind::corpse, 0, 555, 0, "cfg"}) ||
        encode_container_ready({ContainerKind::npc, 0x80, 555, 0, {}}))
        return false;

    // MONEY_TRANSFER
    const std::array transfers{
        MoneyTransfer{1u, 22u, 500u, MoneyTransferKind::transfer_request, false},
        MoneyTransfer{2u, 22u, 300u, MoneyTransferKind::trade_debit, false},
        MoneyTransfer{3u, 33u, 450u, MoneyTransferKind::trade_credit, false},
        MoneyTransfer{1u, 22u, 500u, MoneyTransferKind::transfer_result, true},
        MoneyTransfer{4u, 22u, 0u, MoneyTransferKind::transfer_result, false},
    };
    for (const auto& xfer : transfers)
    {
        const auto wire = encode_money_transfer(xfer);
        if (!wire || decode_money_transfer(*wire) != xfer)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_money_transfer(std::span{*wire}.first(len)))
                return false;
    }
    if (encode_money_transfer({0u, 22u, 100u, MoneyTransferKind::transfer_request, false}) ||
        encode_money_transfer({1u, 22u, 0u, MoneyTransferKind::transfer_request, false}) ||
        encode_money_transfer({1u, 22u, 100u, MoneyTransferKind::transfer_request, true}) ||
        encode_money_transfer({1u, 22u, max_money_transfer_amount + 1u, MoneyTransferKind::transfer_request, false}) ||
        encode_money_transfer({1u, 22u, 100u, static_cast<MoneyTransferKind>(9), false}))
        return false;

    // Balance checks & idempotent ledgers
    if (!check_trade_balance(true, 1000, 0, false, 1000) ||
        check_trade_balance(true, 999, 5000, true, 1000) ||
        !check_trade_balance(false, 0, 500, false, 500) ||
        check_trade_balance(false, 5000, 499, false, 500) ||
        !check_trade_balance(false, 0, 0, true, 50000) ||
        check_trade_balance(true, 0x7fffffffu, 0, false, max_money_transfer_amount + 1u))
        return false;
    if (clamp_money_add(0x7ffffff0u, 100u) != 0x7fffffffu ||
        clamp_money_sub(100u, 500u) != 0u)
        return false;

    TradeRequestLedger ledger;
    ledger.record(2u, 7u, {true, 1500u, ItemRemoveCause::taken});
    if (ledger.find(2u, 7u) != TradeOutcome{true, 1500u, ItemRemoveCause::taken} ||
        ledger.find(3u, 7u).has_value())
        return false;
    ledger.clear_peer(2u);
    if (ledger.find(2u, 7u).has_value())
        return false;

    RequestLedger<MoneyOutcome, 2> bounded;
    bounded.record(1u, 1u, {true, 10u});
    bounded.record(1u, 2u, {false, 20u});
    bounded.record(1u, 3u, {true, 30u});
    if (bounded.size() != 2 || bounded.find(1u, 1u).has_value() ||
        bounded.find(1u, 2u) != MoneyOutcome{false, 20u} ||
        bounded.find(1u, 3u) != MoneyOutcome{true, 30u})
        return false;

    NpcLockBook book;
    const NpcLock talk_lock{555, NpcPurpose::talk, 1};
    if (!book.acquire(2u, talk_lock) ||
        !book.holds(2u, 555, NpcPurpose::talk) ||
        book.holds(2u, 555, NpcPurpose::trade) ||
        !book.holds_npc(2u, 555) ||
        book.holds_npc(3u, 555))
        return false;

    return true;
}

bool env_sync_wire_contract()
{
    const TimeSync ts{9876543210ULL, 6.f};
    const auto ts_wire = encode_time_sync(ts);
    if (!ts_wire || decode_time_sync(*ts_wire) != ts)
        return false;
    for (std::size_t n = 0; n < ts_wire->size(); ++n)
        if (decode_time_sync(std::span(*ts_wire).first(n)))
            return false;
    auto ts_trailing = *ts_wire;
    ts_trailing.push_back(0);
    if (decode_time_sync(ts_trailing))
        return false;
    if (encode_time_sync({0, 1.f}) || encode_time_sync({100, 0.f}) || encode_time_sync({100, -1.f}) ||
        encode_time_sync({100, 10001.f}) || encode_time_sync({100, std::numeric_limits<float>::quiet_NaN()}))
        return false;

    const WeatherSync ws{"w_storm1", true};
    const auto ws_wire = encode_weather_sync(ws);
    if (!ws_wire || decode_weather_sync(*ws_wire) != ws)
        return false;
    const WeatherSync ws_soft{"w_clear1", false};
    const auto ws_soft_wire = encode_weather_sync(ws_soft);
    if (!ws_soft_wire || decode_weather_sync(*ws_soft_wire) != ws_soft)
        return false;
    auto ws_bad_forced = *ws_wire;
    ws_bad_forced.back() = 2;
    if (decode_weather_sync(ws_bad_forced))
        return false;
    if (encode_weather_sync({"", false}) || encode_weather_sync({std::string(max_weather_name_len + 1, 'a'), false}) ||
        encode_weather_sync({std::string("a\0b", 3), false}))
        return false;

    const InfoPortionBatch batch{{"xrr_seed_a", "xrr_seed_b"}};
    const auto batch_wire = encode_info_portions(batch);
    if (!batch_wire || decode_info_portions(*batch_wire) != batch)
        return false;
    if (encode_info_portions({{}}))
        return false;
    InfoPortionBatch too_many;
    too_many.infos.assign(max_info_portions_per_packet + 1, "x");
    if (encode_info_portions(too_many))
        return false;
    if (encode_info_portions({{std::string(max_info_portion_len + 1, 'i')}}) ||
        encode_info_portions({{std::string("x\0y", 3)}}))
        return false;

    const InfoPortionDisable dis{"xrr_seed_a"};
    const auto dis_wire = encode_info_portion_disable(dis);
    if (!dis_wire || decode_info_portion_disable(*dis_wire) != dis)
        return false;
    if (encode_info_portion_disable({""}) ||
        encode_info_portion_disable({std::string(max_info_portion_len + 1, 'd')}) ||
        encode_info_portion_disable({std::string("d\0e", 3)}))
        return false;

    return true;
}

bool world_sync_wire_contract()
{
    const InteractEvent fire_on{8278, InteractKind::campfire, 1};
    const auto fire_wire = encode_interact(fire_on);
    if (!fire_wire || decode_interact(*fire_wire) != fire_on)
        return false;
    for (std::size_t n = 0; n < fire_wire->size(); ++n)
        if (decode_interact(std::span(*fire_wire).first(n)))
            return false;
    auto fire_trailing = *fire_wire;
    fire_trailing.push_back(0);
    if (decode_interact(fire_trailing))
        return false;
    if (encode_interact({0, InteractKind::campfire, 1}) ||
        encode_interact({no_entity_id, InteractKind::campfire, 1}) ||
        encode_interact({8278, static_cast<InteractKind>(2), 1}) ||
        encode_interact({8278, InteractKind::campfire, 2}))
        return false;

    const JoinInteractables fires{{fire_on, {8279, InteractKind::campfire, 0}}};
    const auto fires_wire = encode_join_interactables(fires);
    if (!fires_wire || decode_join_interactables(*fires_wire) != fires)
        return false;
    for (std::size_t n = 0; n < fires_wire->size(); ++n)
        if (decode_join_interactables(std::span(*fires_wire).first(n)))
            return false;
    auto fires_trailing = *fires_wire;
    fires_trailing.push_back(0);
    if (decode_join_interactables(fires_trailing) || encode_join_interactables({{}}))
        return false;
    JoinInteractables too_many_fires;
    too_many_fires.entries.assign(max_interactables_per_packet + 1, fire_on);
    if (encode_join_interactables(too_many_fires))
        return false;

    const LogicSectionEvent door{8430, "ph_door@open"};
    const auto door_wire = encode_logic_section(door);
    if (!door_wire || decode_logic_section(*door_wire) != door)
        return false;
    for (std::size_t n = 0; n < door_wire->size(); ++n)
        if (decode_logic_section(std::span(*door_wire).first(n)))
            return false;
    auto door_trailing = *door_wire;
    door_trailing.push_back(0);
    if (decode_logic_section(door_trailing) ||
        encode_logic_section({0, "ph_door@open"}) ||
        encode_logic_section({no_entity_id, "ph_door@open"}) ||
        encode_logic_section({8430, ""}) ||
        encode_logic_section({8430, std::string(max_logic_section_len + 1, 's')}) ||
        encode_logic_section({8430, std::string("a\0b", 3)}))
        return false;

    const TaskSnapshotEntry task_a{"drx_task_a", 2, 1124, 0, "st_title", "st_descr", "ui_iconsTotal_mutant", "storyline_task_location", 42, 10.5f, 1.25f, -33.0f};
    const TaskSnapshotEntry task_b{"drx_task_b", 0, no_entity_id, no_entity_id, "", "", "", "", no_entity_id, 0.0f, 0.0f, 0.0f};
    const JoinTaskBulk task_bulk{{task_a, task_b}};
    const auto bulk_wire = encode_join_task_bulk(task_bulk);
    if (!bulk_wire || decode_join_task_bulk(*bulk_wire) != task_bulk)
        return false;
    for (std::size_t n = 0; n < bulk_wire->size(); ++n)
        if (decode_join_task_bulk(std::span(*bulk_wire).first(n)))
            return false;
    auto bulk_trailing = *bulk_wire;
    bulk_trailing.push_back(0);
    if (decode_join_task_bulk(bulk_trailing) || encode_join_task_bulk({{}}))
        return false;
    JoinTaskBulk too_many_tasks;
    too_many_tasks.tasks.assign(max_tasks_per_bulk + 1, task_b);
    if (encode_join_task_bulk(too_many_tasks))
        return false;

    const TaskUpdate task_upd{task_a};
    const auto upd_wire = encode_task_update(task_upd);
    if (!upd_wire || decode_task_update(*upd_wire) != task_upd)
        return false;
    for (std::size_t n = 0; n < upd_wire->size(); ++n)
        if (decode_task_update(std::span(*upd_wire).first(n)))
            return false;
    auto upd_trailing = *upd_wire;
    upd_trailing.push_back(0);
    if (decode_task_update(upd_trailing) ||
        encode_task_update({{"", 0, no_entity_id, no_entity_id, "", "", "", "", no_entity_id, 0.0f, 0.0f, 0.0f}}) ||
        encode_task_update({{"t", 0, 0xfffc, no_entity_id, "", "", "", "", no_entity_id, 0.0f, 0.0f, 0.0f}}) ||
        encode_task_update({{"t", 0, no_entity_id, 0xfffe, "", "", "", "", no_entity_id, 0.0f, 0.0f, 0.0f}}) ||
        encode_task_update({{"t", 0, no_entity_id, no_entity_id, std::string(max_task_text_len + 1, 'x'), "", "", "", no_entity_id, 0.0f, 0.0f, 0.0f}}) ||
        encode_task_update({{"t", 0, no_entity_id, no_entity_id, "", std::string(max_task_text_len + 1, 'y'), "", "", no_entity_id, 0.0f, 0.0f, 0.0f}}) ||
        encode_task_update({{"t", 0, no_entity_id, no_entity_id, "", "", std::string(max_task_icon_len + 1, 'i'), "", no_entity_id, 0.0f, 0.0f, 0.0f}}) ||
        encode_task_update({{"t", 0, no_entity_id, no_entity_id, "", "", "", std::string(max_task_spot_len + 1, 's'), no_entity_id, 0.0f, 0.0f, 0.0f}}))
        return false;

    for (const auto status : {ForcedTaskStatus::completed, ForcedTaskStatus::failed, ForcedTaskStatus::cancelled})
    {
        const ForcedTaskEvent forced{"drx_task_a", status};
        const auto forced_wire = encode_forced_task(forced);
        if (!forced_wire || decode_forced_task(*forced_wire) != forced)
            return false;
        for (std::size_t n = 0; n < forced_wire->size(); ++n)
            if (decode_forced_task(std::span(*forced_wire).first(n)))
                return false;
        auto forced_trailing = *forced_wire;
        forced_trailing.push_back(0);
        if (decode_forced_task(forced_trailing))
            return false;
    }
    if (encode_forced_task({"", ForcedTaskStatus::completed}) ||
        encode_forced_task({"t", static_cast<ForcedTaskStatus>(4)}))
        return false;

    const QuestListRequest ql_req{500};
    const auto ql_req_wire = encode_quest_list_request(ql_req);
    if (!ql_req_wire || decode_quest_list_request(*ql_req_wire) != ql_req)
        return false;
    if (encode_quest_list_request({0}) || decode_quest_list_request(std::span{*ql_req_wire}.first(2)))
        return false;

    const QuestListResponse ql_rsp{500, {"esc_m_task_1", "esc_m_task_2"}, {"esc_main_1"}};
    const auto ql_rsp_wire = encode_quest_list_response(ql_rsp);
    if (!ql_rsp_wire || decode_quest_list_response(*ql_rsp_wire) != ql_rsp)
        return false;
    for (std::size_t n = 0; n < ql_rsp_wire->size(); ++n)
        if (decode_quest_list_response(std::span{*ql_rsp_wire}.first(n)))
            return false;

    const QuestAccept q_acc{500, "esc_m_task_1", 11u};
    const auto q_acc_wire = encode_quest_accept(q_acc);
    if (!q_acc_wire || decode_quest_accept(*q_acc_wire) != q_acc)
        return false;
    if (encode_quest_accept({500, "", 11u}) || encode_quest_accept({500, "esc_m_task_1", 0u}))
        return false;

    const QuestSkip q_skip{500, "esc_m_task_2", 12u};
    const auto q_skip_wire = encode_quest_skip(q_skip);
    if (!q_skip_wire || decode_quest_skip(*q_skip_wire) != q_skip)
        return false;

    const QuestReward q_rew{1u, 0u, "esc_m_task_1", 2500, {"medkit", "bandage"}};
    const auto q_rew_wire = encode_quest_reward(q_rew);
    if (!q_rew_wire || decode_quest_reward(*q_rew_wire) != q_rew)
        return false;
    for (std::size_t n = 0; n < q_rew_wire->size(); ++n)
        if (decode_quest_reward(std::span{*q_rew_wire}.first(n)))
            return false;
    if (encode_quest_reward({0u, 0u, "esc_m_task_1", 100, {}}) ||
        encode_quest_reward({1u, 0u, "", 100, {}}) ||
        encode_quest_reward({1u, 0u, "esc_m_task_1", max_quest_reward_money + 1, {}}))
        return false;

    QuestRewardLedger rew_ledger;
    if (!rew_ledger.claim("esc_m_task_1", 1u, 0u) ||
        rew_ledger.claim("esc_m_task_1", 1u, 0u) ||
        !rew_ledger.claim("esc_m_task_1", 1u, 1u) ||
        !rew_ledger.claim("esc_m_task_1", 2u, 0u))
        return false;
    const auto exported = rew_ledger.export_keys();
    if (exported.size() != 3)
        return false;
    QuestRewardLedger seeded;
    seeded.seed(exported);
    if (seeded.claim("esc_m_task_1", 1u, 0u) ||
        seeded.claim("esc_m_task_1", 2u, 0u) ||
        !seeded.claim("esc_m_task_1", 3u, 0u))
        return false;
    std::string parsed_task;
    std::uint32_t parsed_run = 0;
    if (!QuestRewardLedger::parse_key_run("esc_m_task_1#42#0", parsed_task, parsed_run) ||
        parsed_task != "esc_m_task_1" || parsed_run != 42u ||
        QuestRewardLedger::parse_key_run("bad_key", parsed_task, parsed_run) ||
        QuestRewardLedger::parse_key_run("esc#0#0", parsed_task, parsed_run))
        return false;

    return true;
}
}

int main()
{
    rtc_initialize();
    if (!snapshot_contract())
    {
        std::cerr << "xrRazom WORLD_ROWS contract failed\n";
        return 1;
    }
    if (!fixture_delta_contract())
    {
        std::cerr << "xrRazom WORLD_FIXTURE contract failed\n";
        return 1;
    }
    if (!creature_edge_contract())
    {
        std::cerr << "xrRazom creature edge contract failed\n";
        return 1;
    }
    if (!creature_state_bulk_contract())
    {
        std::cerr << "xrRazom ALIFE_NPC_STATE_BULK contract failed\n";
        return 1;
    }
    if (!creature_weapon_change_contract())
    {
        std::cerr << "xrRazom ALIFE_NPC_WEAPON_CHANGE contract failed\n";
        return 1;
    }
    if (!creature_combat_hit_contract())
    {
        std::cerr << "xrRazom combat hit contract failed\n";
        return 1;
    }
    if (!item_sync_wire_contract())
    {
        std::cerr << "xrRazom item sync wire contract failed\n";
        return 1;
    }
    if (!env_sync_wire_contract())
    {
        std::cerr << "xrRazom env sync wire contract failed\n";
        return 1;
    }
    if (!world_sync_wire_contract())
    {
        std::cerr << "xrRazom world sync wire contract failed\n";
        return 1;
    }
}
