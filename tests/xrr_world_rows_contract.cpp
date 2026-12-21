#include "core/xrr_id_space.h"
#include "sync/xrr_world_rows_codec.h"
#include "sync/xrr_creation_rows.h"
#include "sync/xrr_env_wire.h"
#include "sync/xrr_item_wire.h"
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
    if (!st_wire || decode_item_state(*st_wire) != st)
        return false;
    if (encode_item_state({333, -0.1f}) || encode_item_state({333, 1.1f}) ||
        encode_item_state({333, std::numeric_limits<float>::quiet_NaN()}))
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

    const TaskSnapshotEntry task_a{"drx_task_a", 2, 1124, 0, "st_title", "st_descr"};
    const TaskSnapshotEntry task_b{"drx_task_b", 0, no_entity_id, no_entity_id, "", ""};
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
        encode_task_update({{"", 0, no_entity_id, no_entity_id, "", ""}}) ||
        encode_task_update({{"t", 0, 0xfffc, no_entity_id, "", ""}}) ||
        encode_task_update({{"t", 0, no_entity_id, 0xfffe, "", ""}}) ||
        encode_task_update({{"t", 0, no_entity_id, no_entity_id, std::string(max_task_text_len + 1, 'x'), ""}}) ||
        encode_task_update({{"t", 0, no_entity_id, no_entity_id, "", std::string(max_task_text_len + 1, 'y')}}))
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
