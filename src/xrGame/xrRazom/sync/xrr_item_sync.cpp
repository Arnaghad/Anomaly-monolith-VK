#include "../../StdAfx.h"
#include "../../Actor.h"
#include "../../GameObject.h"
#include "../../InventoryOwner.h"
#include "../../Level.h"
#include "../../Weapon.h"
#include "../../eatable_item.h"
#include "../../ai_object_location.h"
#include "../../ai_space.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../../game_graph.h"
#include "../../inventory_item.h"
#include "../../level_graph.h"
#include "../../xrServer.h"
#include "../bridge/xrr_bridge_items.h"
#include "../core/xrr_id_space.h"
#include "xrr_creation_rows.h"
#include "xrr_creation_rows_engine.h"
#include "xrr_item_sync.h"
#include "xrr_mirror_map.h"
#include "xrr_world_engine.h"
#include "xrr_world_rows_codec.h"
#include "xrServerEntities/xrMessages.h"
#include "xrServerEntities/xrServer_Objects_ALife.h"
#include "xrServerEntities/xrServer_Objects_ALife_Items.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <deque>
#include <unordered_map>
#include <unordered_set>

namespace xrr
{
namespace
{
bool host_item_capture = false;
std::bitset<no_entity_id> host_shared_items;
std::unordered_map<u16, u16> host_item_parents;
std::deque<u16> host_pending_items;
std::bitset<no_entity_id> host_queued_items;
std::unordered_map<u16, float> host_pending_conditions;
std::unordered_map<u16, std::uint64_t> host_pending_peer_holds;

std::bitset<no_entity_id> guest_shared_items;
std::bitset<no_entity_id> authorized_item_takes;
std::bitset<no_entity_id> authorized_item_rejects;
std::bitset<no_entity_id> guest_sent_take_intents;
std::deque<ItemIntent> guest_pending_take_intents;
std::deque<u16> guest_pending_drop_ids;
std::bitset<no_entity_id> guest_queued_drops;

constexpr std::size_t host_items_per_frame = 16;

bool is_shared_world_item_record(const CALifeSimulator& alife, const CSE_ALifeDynamicObject& obj)
{
    if (!is_leasable_id(obj.ID) || !smart_cast<const CSE_ALifeInventoryItem*>(&obj) ||
        obj.ID_Phantom != no_entity_id || obj.RespawnTime != 0 || !obj.can_save() ||
        obj.s_flags.test(M_SPAWN_OBJECT_ASPLAYER | M_SPAWN_OBJECT_PHANTOM))
        return false;
    if (obj.ID_Parent == no_entity_id)
        return true;
    const auto* parent = alife.objects().object(obj.ID_Parent, true);
    if (!parent)
        return false;
    if (smart_cast<const CSE_ALifeInventoryBox*>(parent) != nullptr)
        return true;
    const auto* creature = smart_cast<const CSE_ALifeCreatureAbstract*>(parent);
    return creature && creature->get_health() <= 0.f &&
        !parent->s_flags.test(M_SPAWN_OBJECT_ASPLAYER);
}

void sync_client_item_to_server(CALifeSimulator& alife, CSE_ALifeDynamicObject& se);

ItemState capture_item_state(CALifeSimulator& alife, CSE_ALifeDynamicObject& se)
{
    sync_client_item_to_server(alife, se);
    ItemState st;
    st.item_id = se.ID;
    if (const auto* se_item = smart_cast<const CSE_ALifeInventoryItem*>(&se))
    {
        st.condition = std::isfinite(se_item->m_fCondition)
            ? std::clamp(se_item->m_fCondition, 0.f, 1.f) : 1.f;
        for (const auto& upg : se_item->m_upgrades)
        {
            if (st.upgrades.size() >= max_item_state_upgrades)
                break;
            if (upg.size() > 0 && upg.size() <= max_item_upgrade_len)
                st.upgrades.emplace_back(upg.c_str());
        }
        if (!st.upgrades.empty())
            st.field_mask |= item_state_upgrades;
    }
    if (const auto* se_wpn = smart_cast<const CSE_ALifeItemWeapon*>(&se))
    {
        st.field_mask |= item_state_ammo | item_state_addons;
        st.ammo_elapsed = se_wpn->a_elapsed;
        st.ammo_type = se_wpn->ammo_type;
        st.addons_state = se_wpn->m_addon_flags.get();
    }
    if (g_pGameLevel)
    {
        if (auto* cli = smart_cast<CInventoryItem*>(Level().Objects.net_Find(se.ID)))
        {
            const float cond = cli->GetCondition();
            if (std::isfinite(cond))
                st.condition = std::clamp(cond, 0.f, 1.f);
            if (auto* wpn = smart_cast<CWeapon*>(cli))
            {
                st.field_mask |= item_state_ammo | item_state_addons;
                const int elapsed = wpn->GetAmmoElapsed();
                st.ammo_elapsed = static_cast<std::uint16_t>(std::clamp(elapsed, 0, 0xffff));
                st.ammo_type = wpn->GetAmmoType();
                st.addons_state = wpn->GetAddonsState();
            }
            if (auto* eatable = cli->cast_eatable_item(); eatable && eatable->GetMaxUses() > 0)
            {
                st.field_mask |= item_state_uses;
                st.remaining_uses = eatable->GetRemainingUses();
            }
            if (cli->xrr_upgrades().size() > 0)
            {
                st.upgrades.clear();
                for (const auto& upg : cli->xrr_upgrades())
                {
                    if (st.upgrades.size() >= max_item_state_upgrades)
                        break;
                    if (upg.size() > 0 && upg.size() <= max_item_upgrade_len)
                        st.upgrades.emplace_back(upg.c_str());
                }
                if (!st.upgrades.empty())
                    st.field_mask |= item_state_upgrades;
            }
        }
    }
    return st;
}

void queue_host_item(u16 id)
{
    if (host_item_capture && is_leasable_id(id) && !host_queued_items[id] && !host_pending_peer_holds.contains(id))
    {
        host_queued_items.set(id);
        host_pending_items.push_back(id);
    }
}

void queue_guest_drop(u16 id)
{
    if (is_leasable_id(id) && !guest_queued_drops[id])
    {
        guest_queued_drops.set(id);
        guest_pending_drop_ids.push_back(id);
    }
}

void sync_client_item_to_server(CALifeSimulator& alife, CSE_ALifeDynamicObject& se)
{
    if (!g_pGameLevel)
        return;
    if (auto* client = smart_cast<CGameObject*>(Level().Objects.net_Find(se.ID)); client && !client->getDestroy())
    {
        NET_Packet pkt;
        pkt.write_start();
        client->net_Export(pkt);
        pkt.r_pos = 0;
        se.UPDATE_Read(pkt);

        if (auto* cli_item = smart_cast<CInventoryItem*>(client))
        {
            if (auto* se_item = smart_cast<CSE_ALifeInventoryItem*>(&se))
            {
                const float cond = cli_item->GetCondition();
                if (std::isfinite(cond))
                    se_item->m_fCondition = std::clamp(cond, 0.f, 1.f);
                se_item->m_upgrades = cli_item->xrr_upgrades();
            }
        }

        if (se.ID_Parent != no_entity_id)
        {
            if (const auto* parent = std::as_const(alife).objects().object(se.ID_Parent, true))
            {
                se.o_Position = parent->o_Position;
                se.m_tNodeID = parent->m_tNodeID;
                se.m_tGraphID = parent->m_tGraphID;
            }
        }
        else
        {
            se.o_Position = client->Position();
            se.m_tNodeID = client->ai_location().level_vertex_id();
            se.m_tGraphID = client->ai_location().game_vertex_id();
        }
    }
    else if (se.ID_Parent != no_entity_id)
    {
        if (const auto* parent = std::as_const(alife).objects().object(se.ID_Parent, true))
        {
            se.o_Position = parent->o_Position;
            se.m_tNodeID = parent->m_tNodeID;
            se.m_tGraphID = parent->m_tGraphID;
        }
    }
}

bool capture_item_row(CALifeSimulator& alife, CSE_ALifeDynamicObject& se, WireBytes& out)
{
    sync_client_item_to_server(alife, se);
    WireWriter writer(max_fixture_row_size);
    write_world_save_row(writer, se);
    if (!writer.good())
    {
        Msg("![xrRazom] Skipped item id=%u: save row exceeds size limit", u32(se.ID));
        return false;
    }
    out = std::move(writer).take();
    return true;
}

void remove_alife_item(CALifeSimulator& alife, CSE_ALifeDynamicObject& se)
{
    if (!g_pGameLevel)
        return;
    if (!se.m_bOnline)
    {
        alife.release(&se, true);
        return;
    }
    if (se.ID_Parent != no_entity_id)
    {
        NET_Packet reject;
        reject.w_begin(M_EVENT);
        reject.w_u32(Level().timeServer());
        reject.w_u16(GE_OWNERSHIP_REJECT);
        reject.w_u16(se.ID_Parent);
        reject.w_u16(se.ID);
        reject.w_u8(1); // just_before_destroy
        Level().Send(reject, net_flags(TRUE, TRUE));
    }
    NET_Packet destroy;
    destroy.w_begin(M_EVENT);
    destroy.w_u32(Level().timeServer());
    destroy.w_u16(GE_DESTROY);
    destroy.w_u16(se.ID);
    Level().Send(destroy, net_flags(TRUE, TRUE));
}

bool spawn_item_from_row(
    CALifeSimulator& alife, std::uint16_t id, std::uint16_t parent_id,
    std::span<const std::uint8_t> row, bool allow_npc_parent = false)
{
    const auto parsed = verify_item_save_row(row, id, parent_id);
    if (!parsed)
    {
        Msg("![xrRazom] Rejected invalid item row id=%u parent=%u: %s", u32(id), u32(parent_id), parsed.error());
        return false;
    }

    CSE_ALifeDynamicObject* parent_box = nullptr;
    if (parent_id != no_entity_id)
    {
        parent_box = std::as_const(alife).objects().object(parent_id, true);
        const bool valid_parent = parent_box &&
            (smart_cast<CSE_ALifeInventoryBox*>(parent_box) != nullptr ||
             (allow_npc_parent && smart_cast<CSE_ALifeCreatureAbstract*>(parent_box) != nullptr));
        if (!valid_parent)
        {
            Msg("![xrRazom] Skipped item id=%u: parent id=%u is missing or invalid", u32(id), u32(parent_id));
            return false;
        }
    }

    NET_Packet packet;
    packet.construct(parsed->spawn.data(), static_cast<unsigned>(parsed->spawn.size()));
    u16 type = 0;
    packet.r_begin(type);
    string64 section;
    packet.r_stringZ(section);
    if (!pSettings || !pSettings->section_exist(section))
    {
        Msg("![xrRazom] Skipped item id=%u: unknown section '%s'", u32(id), section);
        return false;
    }

    auto* entity = F_entity_Create(section);
    auto* se = smart_cast<CSE_ALifeDynamicObject*>(entity);
    if (!se || !smart_cast<CSE_ALifeInventoryItem*>(se))
    {
        if (entity)
            F_entity_Destroy(entity);
        Msg("![xrRazom] Skipped item id=%u: unsupported section '%s'", u32(id), section);
        return false;
    }

    se->Spawn_Read(packet);
    packet.construct(parsed->update.data(), static_cast<unsigned>(parsed->update.size()));
    packet.r_begin(type);
    se->UPDATE_Read(packet);
    se->client_data.clear();
    se->m_story_id = INVALID_STORY_ID;

    if (parent_box)
    {
        se->o_Position = parent_box->o_Position;
        se->m_tNodeID = parent_box->m_tNodeID;
        se->m_tGraphID = parent_box->m_tGraphID;
    }

    const auto& graph = ai().game_graph();
    if (!graph.valid_vertex_id(se->m_tGraphID))
    {
        F_entity_Destroy(entity);
        Msg("![xrRazom] Skipped item id=%u: invalid graph vertex %u", u32(id), u32(se->m_tGraphID));
        return false;
    }

    alife.register_object(se, true);

    const bool should_online = parent_box
        ? parent_box->m_bOnline
        : (graph.vertex(se->m_tGraphID)->level_id() == ai().level_graph().level_id());
    if (should_online && !se->m_bOnline)
        alife.switch_online(se);

    return true;
}

void send_ownership_reject(u16 parent_id, u16 item_id, bool trade_sell)
{
    NET_Packet pkt;
    pkt.w_begin(M_EVENT);
    pkt.w_u32(Level().timeServer());
    pkt.w_u16(trade_sell ? GE_TRADE_SELL : GE_OWNERSHIP_REJECT);
    pkt.w_u16(parent_id);
    pkt.w_u16(item_id);
    if (!trade_sell)
        pkt.w_u8(0);
    Level().Send(pkt, net_flags(TRUE, TRUE));
}

void send_ownership_take(u16 parent_id, u16 item_id, bool trade_buy)
{
    NET_Packet pkt;
    pkt.w_begin(M_EVENT);
    pkt.w_u32(Level().timeServer());
    pkt.w_u16(trade_buy ? GE_TRADE_BUY : GE_OWNERSHIP_TAKE);
    pkt.w_u16(parent_id);
    pkt.w_u16(item_id);
    Level().Send(pkt, net_flags(TRUE, TRUE));
}
}

void include_shared_item_in_cut(const CSE_ALifeDynamicObject& object)
{
    const auto* alife = ai().get_alife();
    if (alife && is_shared_world_item_record(*alife, object))
    {
        host_shared_items.set(object.ID);
        host_item_parents[object.ID] = object.ID_Parent;
    }
}

void remember_guest_shared_item(const CSE_ALifeDynamicObject& object)
{
    const auto* alife = ai().get_alife();
    if (alife && is_shared_world_item_record(*alife, object))
        guest_shared_items.set(object.ID);
}

bool intercept_guest_item_take(CSE_Abstract& entity)
{
    if (!is_leasable_id(entity.ID) || !smart_cast<CSE_ALifeInventoryItem*>(&entity))
        return false;
    if (authorized_item_takes[entity.ID])
    {
        authorized_item_takes.reset(entity.ID);
        return false;
    }
    if (!guest_shared_items[entity.ID])
        return false;
    if (!guest_sent_take_intents[entity.ID])
    {
        guest_sent_take_intents.set(entity.ID);
        guest_pending_take_intents.push_back({ItemIntentOp::take, entity.ID, entity.ID_Parent, {}});
    }
    return true;
}

bool intercept_guest_item_reject(CSE_Abstract& parent, CSE_Abstract& entity)
{
    if (!is_leasable_id(entity.ID) || !smart_cast<CSE_ALifeInventoryItem*>(&entity) ||
        !smart_cast<CSE_ALifeInventoryBox*>(&parent))
        return false;
    if (authorized_item_rejects[entity.ID])
    {
        authorized_item_rejects.reset(entity.ID);
        return false;
    }
    if (!guest_shared_items[entity.ID])
        return false;
    if (!guest_sent_take_intents[entity.ID])
    {
        guest_sent_take_intents.set(entity.ID);
        guest_pending_take_intents.push_back({ItemIntentOp::take, entity.ID, parent.ID, {}});
    }
    return true;
}

void on_item_ownership_changed(CSE_Abstract& entity, std::uint16_t new_parent)
{
    if (!is_leasable_id(entity.ID) || !smart_cast<CSE_ALifeInventoryItem*>(&entity))
        return;
    if (host_item_capture)
    {
        queue_host_item(entity.ID);
        return;
    }
    if (new_parent == 0)
    {
        guest_shared_items.reset(entity.ID);
        guest_sent_take_intents.reset(entity.ID);
        return;
    }
    if (!guest_shared_items[entity.ID])
        queue_guest_drop(entity.ID);
}

void on_item_registered(CSE_ALifeDynamicObject& object)
{
    if (!is_leasable_id(object.ID) || !smart_cast<CSE_ALifeInventoryItem*>(&object))
        return;
    if (host_item_capture)
        queue_host_item(object.ID);
}

void on_item_unregistered(CSE_ALifeDynamicObject& object)
{
    if (!is_leasable_id(object.ID))
        return;
    if (host_item_capture && host_shared_items[object.ID])
        queue_host_item(object.ID);
    guest_shared_items.reset(object.ID);
    authorized_item_takes.reset(object.ID);
    authorized_item_rejects.reset(object.ID);
    guest_sent_take_intents.reset(object.ID);
}

void on_item_condition_set(std::uint16_t item_id, float condition)
{
    if (host_item_capture && is_leasable_id(item_id) && host_shared_items[item_id] && std::isfinite(condition))
        host_pending_conditions[item_id] = std::clamp(condition, 0.f, 1.f);
}

void begin_item_cut()
{
    reset_item_sync();
    host_item_capture = true;
}

void reset_item_sync()
{
    host_item_capture = false;
    host_shared_items.reset();
    host_item_parents.clear();
    host_pending_items.clear();
    host_queued_items.reset();
    host_pending_conditions.clear();
    host_pending_peer_holds.clear();

    guest_shared_items.reset();
    authorized_item_takes.reset();
    authorized_item_rejects.reset();
    guest_sent_take_intents.reset();
    guest_pending_take_intents.clear();
    guest_pending_drop_ids.clear();
    guest_queued_drops.reset();
}

std::vector<HostItemEvent> take_host_item_events()
{
    std::vector<HostItemEvent> events;
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife)
        return events;

    for (std::size_t i = 0; i < host_items_per_frame && !host_pending_items.empty(); ++i)
    {
        const u16 id = host_pending_items.front();
        host_pending_items.pop_front();
        host_queued_items.reset(id);
        if (host_pending_peer_holds.contains(id))
            continue;

        auto* se = std::as_const(*alife).objects().object(id, true);
        const bool was_shared = host_shared_items[id];
        const bool now_shared = se && is_shared_world_item_record(*alife, *se);

        if (was_shared && !now_shared)
        {
            host_shared_items.reset(id);
            host_item_parents.erase(id);
            events.emplace_back(ItemRemove{id, se ? ItemRemoveCause::taken : ItemRemoveCause::destroyed});
            continue;
        }
        if (!was_shared && now_shared)
        {
            WireBytes row;
            if (!capture_item_row(*alife, *se, row))
                continue;
            host_shared_items.set(id);
            host_item_parents[id] = se->ID_Parent;
            events.emplace_back(ItemSpawn{id, se->ID_Parent, std::move(row)});
            continue;
        }
        if (was_shared && now_shared)
        {
            const u16 prev_parent = host_item_parents[id];
            if (prev_parent != se->ID_Parent)
            {
                host_item_parents[id] = se->ID_Parent;
                const auto target = se->ID_Parent == no_entity_id
                    ? ItemMoveTarget::to_world : ItemMoveTarget::to_container;
                events.emplace_back(ItemMove{id, target, se->ID_Parent});
            }
        }
    }

    for (const auto& [id, cond] : host_pending_conditions)
    {
        if (host_shared_items[id])
            events.emplace_back(ItemState{id, cond});
    }
    host_pending_conditions.clear();
    return events;
}

bool apply_host_item_intent(
    const ItemIntent& intent, HostIdLeaseBook& leases, std::uint64_t peer_id,
    std::vector<HostItemEvent>& out_replies)
{
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife || !g_pGameLevel || !Level().Server)
        return true;

    if (intent.op == ItemIntentOp::take)
    {
        auto* se = std::as_const(*alife).objects().object(intent.item_id, true);
        const bool valid = se && is_shared_world_item_record(*alife, *se) &&
            (intent.container_id == no_entity_id || se->ID_Parent == intent.container_id);
        if (!valid)
        {
            out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
            return true;
        }

        out_replies.emplace_back(capture_item_state(*alife, *se));
        out_replies.emplace_back(ItemMove{intent.item_id, ItemMoveTarget::to_peer_actor, no_entity_id});

        host_shared_items.reset(intent.item_id);
        host_item_parents.erase(intent.item_id);
        host_pending_conditions.erase(intent.item_id);
        host_pending_peer_holds[intent.item_id] = peer_id;
        remove_alife_item(*alife, *se);
        return true;
    }

    // ItemIntentOp::drop
    if (std::as_const(*alife).objects().object(intent.item_id, true) ||
        Level().Server->ID_to_entity(intent.item_id))
        return false;

    host_pending_peer_holds.erase(intent.item_id);
    consume_host_lease_id(leases, peer_id, intent.item_id);
    if (Level().Server->xrr_id_is_free(intent.item_id))
        Level().Server->PerformIDgen(intent.item_id);

    host_shared_items.set(intent.item_id);
    host_item_parents[intent.item_id] = intent.container_id;
    if (!spawn_item_from_row(*alife, intent.item_id, intent.container_id, intent.row))
    {
        host_shared_items.reset(intent.item_id);
        host_item_parents.erase(intent.item_id);
        out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
    }
    return true;
}

bool apply_host_trade_intent(
    const ItemIntent& intent, HostIdLeaseBook& leases, std::uint64_t peer_id,
    std::uint32_t peer_money, TradeOutcome& out_outcome,
    std::vector<HostItemEvent>& out_replies)
{
    out_outcome = TradeOutcome{false, 0, ItemRemoveCause::denied};
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife || !g_pGameLevel || !Level().Server)
        return true;

    auto* npc_obj = Level().Objects.net_Find(intent.container_id);
    auto* npc_owner = (npc_obj && !npc_obj->getDestroy() && !smart_cast<CActor*>(npc_obj))
        ? smart_cast<CInventoryOwner*>(npc_obj) : nullptr;
    if (!npc_owner || !npc_owner->is_alive())
    {
        out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
        return true;
    }

    const bool npc_inf = npc_owner->InfinitiveMoney();
    const std::uint32_t npc_money = npc_owner->get_money();

    if (intent.op == ItemIntentOp::buy)
    {
        auto* se = std::as_const(*alife).objects().object(intent.item_id, true);
        if (!se || !smart_cast<CSE_ALifeInventoryItem*>(se) || se->ID_Parent != intent.container_id)
        {
            out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
            return true;
        }
        const ItemState item_state = capture_item_state(*alife, *se);
        std::uint32_t base_cost = 0;
        if (auto* cli = smart_cast<CInventoryItem*>(Level().Objects.net_Find(intent.item_id)))
            base_cost = cli->Cost();
        if (!validate_trade_price(true, base_cost, item_state.condition, intent.price) ||
            !check_trade_balance(true, peer_money, npc_money, npc_inf, intent.price))
        {
            out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
            return true;
        }

        if (!npc_inf && intent.price > 0)
            npc_owner->set_money(clamp_money_add(npc_money, intent.price), false);

        out_replies.emplace_back(item_state);
        out_replies.emplace_back(ItemMove{intent.item_id, ItemMoveTarget::to_peer_actor, no_entity_id});
        host_shared_items.reset(intent.item_id);
        host_item_parents.erase(intent.item_id);
        host_pending_conditions.erase(intent.item_id);
        host_pending_peer_holds[intent.item_id] = peer_id;
        remove_alife_item(*alife, *se);
        out_outcome = TradeOutcome{true, intent.price, ItemRemoveCause::taken};
        return true;
    }

    // ItemIntentOp::sell or ItemIntentOp::gift
    const std::uint32_t price = intent.op == ItemIntentOp::gift ? 0u : intent.price;
    if (std::as_const(*alife).objects().object(intent.item_id, true) ||
        Level().Server->ID_to_entity(intent.item_id))
        return false;

    if (!check_trade_balance(false, peer_money, npc_money, npc_inf, price))
    {
        out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
        return true;
    }

    host_pending_peer_holds.erase(intent.item_id);
    consume_host_lease_id(leases, peer_id, intent.item_id);
    if (Level().Server->xrr_id_is_free(intent.item_id))
        Level().Server->PerformIDgen(intent.item_id);

    if (!spawn_item_from_row(*alife, intent.item_id, intent.container_id, intent.row, true))
    {
        out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
        return true;
    }

    if (intent.op == ItemIntentOp::sell && price > 0)
    {
        std::uint32_t base_cost = 0;
        float cond = 1.f;
        if (auto* cli = smart_cast<CInventoryItem*>(Level().Objects.net_Find(intent.item_id)))
        {
            base_cost = cli->Cost();
            cond = cli->GetCondition();
        }
        if (!validate_trade_price(false, base_cost, cond, price))
        {
            if (auto* spawned = std::as_const(*alife).objects().object(intent.item_id, true))
                remove_alife_item(*alife, *spawned);
            out_replies.emplace_back(ItemRemove{intent.item_id, ItemRemoveCause::denied});
            return true;
        }
    }

    if (!npc_inf && price > 0)
        npc_owner->set_money(clamp_money_sub(npc_money, price), false);
    out_replies.emplace_back(ItemSpawn{intent.item_id, intent.container_id, intent.row});
    out_outcome = TradeOutcome{true, price, ItemRemoveCause::taken};
    return true;
}

bool inspect_host_container(
    ContainerKind kind, std::uint16_t id,
    std::uint32_t& out_money, std::uint8_t& out_flags)
{
    out_money = 0;
    out_flags = 0;
    const auto* alife = ai().get_alife();
    if (!alife || !g_pGameLevel)
        return false;
    const auto* se = alife->objects().object(id, true);
    if (!se)
    {
        out_flags = container_ready_denied;
        return false;
    }
    if (kind == ContainerKind::box)
    {
        if (!smart_cast<const CSE_ALifeInventoryBox*>(se))
        {
            out_flags = container_ready_denied;
            return false;
        }
    }
    else if (kind == ContainerKind::corpse)
    {
        const auto* creature = smart_cast<const CSE_ALifeCreatureAbstract*>(se);
        if (!creature || creature->get_health() > 0.f)
        {
            out_flags = container_ready_denied;
            return false;
        }
        if (const auto* owner = smart_cast<const CInventoryOwner*>(Level().Objects.net_Find(id)))
            out_money = owner->get_money();
    }
    else if (kind == ContainerKind::npc)
    {
        auto* obj = Level().Objects.net_Find(id);
        auto* owner = (obj && !obj->getDestroy() && !smart_cast<CActor*>(obj))
            ? smart_cast<CInventoryOwner*>(obj) : nullptr;
        if (!owner || !owner->is_alive())
        {
            out_flags = container_ready_denied;
            return false;
        }
        out_money = owner->InfinitiveMoney() ? 0u : owner->get_money();
    }
    else
    {
        out_flags = container_ready_denied;
        return false;
    }
    if (!se->children.empty())
        out_flags |= container_ready_nonempty;
    return true;
}

void tick_host_item_holds(HostIdLeaseBook& leases)
{
    if (host_pending_peer_holds.empty() || !g_pGameLevel || !Level().Server)
        return;
    const auto* alife = ai().get_alife();
    if (!alife)
        return;

    for (auto it = host_pending_peer_holds.begin(); it != host_pending_peer_holds.end();)
    {
        const u16 id = it->first;
        const std::uint64_t owner_peer_id = it->second;
        if (!leases.has_lease(owner_peer_id))
        {
            it = host_pending_peer_holds.erase(it);
            continue;
        }
        if (!alife->objects().object(id, true) && !Level().Server->ID_to_entity(id) &&
            Level().Server->xrr_id_is_free(id))
        {
            adopt_host_lease_id(leases, owner_peer_id, id);
            it = host_pending_peer_holds.erase(it);
        }
        else
            ++it;
    }
}

void clear_host_item_holds_for_peer(std::uint64_t peer_id)
{
    if (peer_id == 0)
        return;
    for (auto it = host_pending_peer_holds.begin(); it != host_pending_peer_holds.end();)
    {
        if (it->second == peer_id)
            it = host_pending_peer_holds.erase(it);
        else
            ++it;
    }
}

std::vector<ItemIntent> take_guest_item_intents()
{
    std::vector<ItemIntent> out;
    while (!guest_pending_take_intents.empty())
    {
        out.push_back(std::move(guest_pending_take_intents.front()));
        guest_pending_take_intents.pop_front();
    }

    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife)
        return out;

    while (!guest_pending_drop_ids.empty())
    {
        const u16 id = guest_pending_drop_ids.front();
        guest_pending_drop_ids.pop_front();
        guest_queued_drops.reset(id);

        if (guest_shared_items[id])
            continue;
        auto* se = std::as_const(*alife).objects().object(id, true);
        if (!se || !is_shared_world_item_record(*alife, *se))
            continue;
        if (const auto* cli = Level().Objects.net_Find(id); cli && cli->getDestroy())
            continue;

        WireBytes row;
        if (!capture_item_row(*alife, *se, row))
            continue;
        guest_shared_items.set(id);
        out.push_back({ItemIntentOp::drop, id, se->ID_Parent, std::move(row)});
    }
    return out;
}

bool capture_guest_item_row_for_parent(
    std::uint16_t item_id, std::uint16_t target_parent_id, WireBytes& out)
{
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife || !is_leasable_id(item_id) || !is_leasable_id(target_parent_id))
        return false;
    auto* se = std::as_const(*alife).objects().object(item_id, true);
    if (!se || !smart_cast<CSE_ALifeInventoryItem*>(se) || se->ID_Parent != 0)
        return false;
    sync_client_item_to_server(*alife, *se);
    const u16 saved_parent = se->ID_Parent;
    se->ID_Parent = target_parent_id;
    WireWriter writer(max_fixture_row_size);
    write_world_save_row(writer, *se);
    se->ID_Parent = saved_parent;
    if (!writer.good())
        return false;
    out = std::move(writer).take();
    return true;
}

void move_guest_sold_item_to_npc(std::uint16_t item_id, std::uint16_t npc_id)
{
    auto* alife = ai().get_alife();
    if (!alife || !g_pGameLevel)
        return;
    auto* se = alife->objects().object(item_id, true);
    if (!se || se->ID_Parent != 0)
        return;
    guest_shared_items.set(item_id);
    authorized_item_rejects.set(item_id);
    send_ownership_reject(0, item_id, true);
    send_ownership_take(npc_id, item_id, true);
}

bool apply_peer_item_event(const HostItemEvent& event, PeerIdLeasePool& leases)
{
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife || !g_pGameLevel)
        return true;

    if (const auto* spawn = std::get_if<ItemSpawn>(&event))
    {
        if (std::as_const(*alife).objects().object(spawn->item_id, true))
        {
            guest_shared_items.set(spawn->item_id);
            return true;
        }
        const auto claim = claim_mirror_id(*alife, leases, spawn->item_id);
        if (claim == MirrorClaim::pending_destroy)
            return false;
        if (claim != MirrorClaim::claimed)
        {
            Msg("![xrRazom] Skipped shared item id=%u: ID is already in use", u32(spawn->item_id));
            return true;
        }
        if (spawn_item_from_row(*alife, spawn->item_id, spawn->parent_id, spawn->row))
            guest_shared_items.set(spawn->item_id);
        return true;
    }

    if (const auto* move = std::get_if<ItemMove>(&event))
    {
        auto* se = std::as_const(*alife).objects().object(move->item_id, true);
        if (move->target == ItemMoveTarget::to_peer_actor)
        {
            guest_sent_take_intents.reset(move->item_id);
            guest_shared_items.reset(move->item_id);
            if (!se || se->ID_Parent == 0)
                return true;
            if (!Level().Objects.net_Find(move->item_id))
            {
                if (!se->m_bOnline)
                    alife->switch_online(se);
                return false;
            }
            authorized_item_takes.set(move->item_id);
            if (se->ID_Parent != no_entity_id)
            {
                authorized_item_rejects.set(move->item_id);
                send_ownership_reject(se->ID_Parent, move->item_id, true);
                send_ownership_take(0, move->item_id, true);
            }
            else
            {
                send_ownership_take(0, move->item_id, false);
            }
            return true;
        }

        if (!se || !Level().Objects.net_Find(move->item_id))
            return true;
        if (se->ID_Parent != no_entity_id && se->ID_Parent != move->container_id)
        {
            authorized_item_rejects.set(move->item_id);
            send_ownership_reject(se->ID_Parent, move->item_id, false);
        }
        if (move->target == ItemMoveTarget::to_container && se->ID_Parent != move->container_id)
            send_ownership_take(move->container_id, move->item_id, false);
        return true;
    }

    if (const auto* remove = std::get_if<ItemRemove>(&event))
    {
        guest_shared_items.reset(remove->item_id);
        guest_sent_take_intents.reset(remove->item_id);
        authorized_item_takes.reset(remove->item_id);
        authorized_item_rejects.reset(remove->item_id);
        if (remove->cause == ItemRemoveCause::denied)
            return true;
        if (auto* se = std::as_const(*alife).objects().object(remove->item_id, true); se && se->ID_Parent != 0)
            remove_alife_item(*alife, *se);
        return true;
    }

    if (const auto* state = std::get_if<ItemState>(&event))
    {
        if (auto* se = std::as_const(*alife).objects().object(state->item_id, true))
        {
            if (auto* se_item = smart_cast<CSE_ALifeInventoryItem*>(se))
            {
                se_item->m_fCondition = state->condition;
                if (state->field_mask & item_state_upgrades)
                {
                    se_item->m_upgrades.clear();
                    for (const auto& upg : state->upgrades)
                        se_item->m_upgrades.emplace_back(upg.c_str());
                }
            }
            if (auto* se_wpn = smart_cast<CSE_ALifeItemWeapon*>(se))
            {
                if (state->field_mask & item_state_ammo)
                {
                    se_wpn->a_elapsed = state->ammo_elapsed;
                    se_wpn->ammo_type = state->ammo_type;
                }
                if (state->field_mask & item_state_addons)
                    se_wpn->m_addon_flags.assign(state->addons_state);
            }
        }
        if (auto* cli = smart_cast<CInventoryItem*>(Level().Objects.net_Find(state->item_id)))
        {
            cli->ChangeCondition(state->condition - cli->GetCondition());
            if (auto* wpn = smart_cast<CWeapon*>(cli))
            {
                if (state->field_mask & item_state_ammo)
                {
                    wpn->SetAmmoType(state->ammo_type);
                    wpn->SetAmmoElapsed(state->ammo_elapsed);
                }
                if (state->field_mask & item_state_addons)
                {
                    wpn->SetAddonsState(state->addons_state);
                    wpn->InitAddons();
                    wpn->UpdateAddonsVisibility();
                }
            }
            if ((state->field_mask & item_state_uses) != 0)
            {
                if (auto* eatable = cli->cast_eatable_item(); eatable && eatable->GetMaxUses() > 0)
                    eatable->SetRemainingUses(std::min(state->remaining_uses, eatable->GetMaxUses()));
            }
            if (state->field_mask & item_state_upgrades)
            {
                for (const auto& upg : state->upgrades)
                {
                    shared_str upg_id(upg.c_str());
                    if (!cli->has_upgrade(upg_id))
                        cli->add_upgrade(upg_id, true);
                }
            }
        }
        return true;
    }

    return true;
}
}
