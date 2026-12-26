#include "../../StdAfx.h"
#include "../../Actor.h"
#include "../../ActorEffector.h"
#include "../../CustomMonster.h"
#include "../../GameObject.h"
#include "../../Hit.h"
#include "../../Inventory.h"
#include "../../InventoryOwner.h"
#include "../../Level.h"
#include "../../PhysicsShellHolder.h"
#include "../../Weapon.h"
#include "../../WeaponMagazined.h"
#include "../../ai/monsters/ai_monster_effector.h"
#include "../../ai/stalker/ai_stalker.h"
#include "../../ai_object_location.h"
#include "../../ai_space.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../../character_community.h"
#include "../../game_graph.h"
#include "../../game_level_cross_table.h"
#include "../../inventory_item.h"
#include "../../level_graph.h"
#include "../../relation_registry.h"
#include "../../stalker_animation_manager.h"
#include "../../xrServer.h"
#include "../../../xrPhysics/PhysicsShell.h"
#include "../bridge/xrr_bridge_creatures.h"
#include "../core/xrr_id_space.h"
#include "../player/xrr_peer_avatar.h"
#include "../sync/xrr_creation_rows_engine.h"
#include "../sync/xrr_mirror_map.h"
#include "../sync/xrr_world_rows_codec.h"
#include "xrr_creature_mirrors.h"
#include "Include/xrRender/Kinematics.h"
#include "Include/xrRender/KinematicsAnimated.h"
#include "xrEngine/SkeletonMotionDefs.h"
#include "xrServerEntities/clsid_game.h"
#include "xrServerEntities/xrMessages.h"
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
// The main simulation and parallel ALife use this queue on opposite sides of the frame barrier.
bool host_tracking = false;
std::bitset<no_entity_id> published;
std::bitset<no_entity_id> queued;
std::bitset<no_entity_id> went_offline;
std::bitset<no_entity_id> released;
std::bitset<no_entity_id> died;
std::bitset<no_entity_id> sent_death;
std::deque<u16> pending;
std::unordered_set<u16> published_ids;
std::unordered_map<u16, CreatureEdge> pending_host_deaths;
std::unordered_map<u16, CreatureEdge> pending_mirror_deaths;
std::unordered_map<u16, CreatureWeaponChange> host_last_weapons;
std::unordered_map<u16, CreatureWeaponChange> mirror_weapons;
std::unordered_map<u16, std::string> spawned_proxy_weapons;
std::unordered_map<u16, CSE_ALifeMonsterAbstract*> mirrors;
std::vector<CreatureHit> pending_peer_hits;
constexpr std::size_t max_buffered_peer_hits = 256;
constexpr std::size_t edges_per_frame = 4;
constexpr std::uint32_t creature_keepalive_ms = 500;
constexpr s16 creature_seq_reorder_window = 64;
static_assert(creature_anim_parts == MAX_PARTS);

struct HostSentState
{
    CreatureStateSample sample;
    std::uint32_t sent_ms = 0;
};

struct MirrorRuntimeState
{
    std::uint16_t last_seq = 0;
    bool seq_known = false;
    Fvector cur_pos{};
    Fvector target_pos{};
    float cur_yaw = 0.f;
    float target_yaw = 0.f;
    float cur_pitch = 0.f;
    float target_pitch = 0.f;
    bool pose_initialized = false;
    std::array<std::uint32_t, creature_anim_parts> applied_motions{
        invalid_creature_motion, invalid_creature_motion, invalid_creature_motion,
        invalid_creature_motion, invalid_creature_motion,
    };
    std::array<float, creature_anim_parts> applied_speeds{1.f, 1.f, 1.f, 1.f, 1.f};
};

std::unordered_map<u16, HostSentState> host_last_sent;
std::unordered_map<u16, MirrorRuntimeState> mirror_states;
struct ActiveNpcSound
{
    ref_sound sound;
    u16 entity_id = no_entity_id;
};
std::vector<ActiveNpcSound> active_npc_sounds;
constexpr std::size_t max_active_npc_sounds = 32;
struct ActiveMirrorTele
{
    u16 caster_id = no_entity_id;
    Fvector target_pos{};
    Fvector target_vel{};
};
std::unordered_map<u16, ActiveMirrorTele> active_mirror_tele;

void restore_mirror_tele_object(u16 object_id)
{
    if (!g_pGameLevel)
        return;
    if (auto* holder = smart_cast<CPhysicsShellHolder*>(Level().Objects.net_Find(object_id));
        holder && !holder->getDestroy() && holder->PPhysicsShell() && holder->PPhysicsShell()->isActive())
    {
        holder->PPhysicsShell()->set_ApplyByGravity(true);
    }
}

void set_entity_community_direct(CGameObject* obj, std::string_view community)
{
    if (!obj || obj->getDestroy() || community.empty())
        return;
    auto* inv_owner = smart_cast<CInventoryOwner*>(obj);
    auto* ea = smart_cast<CEntityAlive*>(obj);
    if (!inv_owner || !ea)
        return;
    std::string comm_str(community);
    const CHARACTER_COMMUNITY_INDEX idx =
        CHARACTER_COMMUNITY::IdToIndex(shared_str(comm_str.c_str()), NO_COMMUNITY_INDEX, true);
    if (idx == NO_COMMUNITY_INDEX)
        return;
    inv_owner->SetCommunity(idx);
}

float wrap_angle_signed(float angle)
{
    return std::atan2(std::sin(angle), std::cos(angle));
}

float lerp_angle(float cur, float target, float alpha)
{
    return wrap_angle_signed(cur + wrap_angle_signed(target - cur) * alpha);
}

bool valid_skeleton_motion(IKinematicsAnimated& skeleton, u16 part, MotionID motion)
{
    if (!motion.valid() || part >= MAX_PARTS || !skeleton.partitions().part(part) ||
        motion.slot >= skeleton.LL_MotionsSlotCount())
        return false;
    const auto* defs = const_cast<shared_motions&>(skeleton.LL_MotionsSlot(motion.slot)).motion_defs();
    return defs && motion.idx < defs->size();
}

void sample_creature_animations(CCustomMonster& monster, CreatureStateSample& out)
{
    auto* skeleton = smart_cast<IKinematicsAnimated*>(monster.Visual());
    if (!skeleton)
        return;
    for (u16 p = 0; p < MAX_PARTS; ++p)
    {
        if (!skeleton->partitions().part(p))
            continue;
        const u32 count = skeleton->LL_PartBlendsCount(p);
        CBlend* chosen = nullptr;
        for (u32 i = count; i > 0; --i)
        {
            CBlend* blend = skeleton->LL_PartBlend(p, i - 1);
            if (!blend || !blend->motionID.valid())
                continue;
            if (blend->playing)
            {
                chosen = blend;
                break;
            }
            if (!chosen)
                chosen = blend;
        }
        if (!chosen)
            continue;
        out.anim_mask |= static_cast<std::uint8_t>(1u << p);
        out.part_motions[p] = chosen->motionID.val;
        const float speed = std::isfinite(chosen->speed) ? chosen->speed : 1.f;
        out.part_speeds[p] = std::clamp(speed, 0.f, 16.f);
    }
}

bool creature_sample_changed(const CreatureStateSample& a, const CreatureStateSample& b)
{
    const float dx = a.pos.x - b.pos.x;
    const float dy = a.pos.y - b.pos.y;
    const float dz = a.pos.z - b.pos.z;
    if (dx * dx + dy * dy + dz * dz > 0.0004f)
        return true;
    if (std::abs(wrap_angle_signed(a.body_yaw - b.body_yaw)) > 0.02f ||
        std::abs(wrap_angle_signed(a.body_pitch - b.body_pitch)) > 0.02f ||
        std::abs(a.health - b.health) > 0.01f ||
        a.anim_mask != b.anim_mask)
        return true;
    for (std::size_t p = 0; p < creature_anim_parts; ++p)
    {
        if ((a.anim_mask & (1u << p)) == 0)
            continue;
        if (a.part_motions[p] != b.part_motions[p] || std::abs(a.part_speeds[p] - b.part_speeds[p]) > 0.05f)
            return true;
    }
    return false;
}

bool supported_creature(const CSE_ALifeMonsterAbstract& creature)
{
    if (smart_cast<const CSE_ALifePsyDogPhantom*>(&creature))
        return false;
    return smart_cast<const CSE_ALifeHumanStalker*>(&creature) != nullptr ||
        smart_cast<const CSE_ALifeMonsterBase*>(&creature) != nullptr;
}

CSE_ALifeMonsterAbstract* replicated_creature(CSE_ALifeDynamicObject* object)
{
    if (!object || !is_leasable_id(object->ID) || object->ID_Parent != no_entity_id ||
        object->ID_Phantom != no_entity_id || object->RespawnTime ||
        object->s_flags.test(M_SPAWN_OBJECT_ASPLAYER | M_SPAWN_OBJECT_PHANTOM))
        return nullptr;
    auto* creature = smart_cast<CSE_ALifeMonsterAbstract*>(object);
    return creature && supported_creature(*creature) ? creature : nullptr;
}

void queue(u16 id)
{
    if (!queued[id])
    {
        queued.set(id);
        pending.push_back(id);
    }
}

std::expected<WireBytes, const char*> capture_creature(CSE_ALifeMonsterAbstract& creature)
{
    WireWriter row(max_fixture_row_size);
    const auto old_position = creature.o_Position;
    const auto old_lvid = creature.m_tNodeID;
    const auto old_gvid = creature.m_tGraphID;
    const float old_health = creature.get_health();
    auto client_data = std::move(creature.client_data);
    creature.client_data.clear();
    if (const auto* client = smart_cast<const CGameObject*>(Level().Objects.net_Find(creature.ID));
        client && !client->getDestroy())
    {
        creature.o_Position = client->Position();
        creature.m_tNodeID = client->ai_location().level_vertex_id();
        creature.m_tGraphID = client->ai_location().game_vertex_id();
        if (const auto* monster = smart_cast<const CCustomMonster*>(client); monster && !monster->g_Alive())
            creature.set_health(0.f);
    }
    const auto& graph = ai().game_graph();
    const auto& level = ai().level_graph();
    if ((!graph.valid_vertex_id(creature.m_tGraphID) || graph.vertex(creature.m_tGraphID)->level_id() != level.level_id()) &&
        level.valid_vertex_id(creature.m_tNodeID))
        creature.m_tGraphID = ai().cross_table().vertex(creature.m_tNodeID).game_vertex_id();
    const bool current_level = graph.valid_vertex_id(creature.m_tGraphID) &&
        graph.vertex(creature.m_tGraphID)->level_id() == level.level_id();
    write_world_save_row(row, creature);
    creature.o_Position = old_position;
    creature.m_tNodeID = old_lvid;
    creature.m_tGraphID = old_gvid;
    creature.set_health(old_health);
    creature.client_data = std::move(client_data);
    if (!current_level)
    {
        Msg("![xrRazom] Skipped online creature id=%u: position is on another level", u32(creature.ID));
        return WireBytes{};
    }
    if (!row.good())
        return std::unexpected("xrRazom creature save row exceeds the size limit");
    return std::move(row).take();
}

bool build_hit_from_wire(const CreatureHit& wire, CObject* who, u16 fallback_who_id, CGameObject& target, SHit& out)
{
    if (wire.hit_type >= static_cast<std::uint16_t>(ALife::eHitTypeMax) ||
        !std::isfinite(wire.power) || wire.power <= 0.f)
        return false;

    Fvector dir;
    dir.set(wire.dir.x, wire.dir.y, wire.dir.z);
    if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) || dir.square_magnitude() <= 1e-8f)
        dir.set(0.f, 0.f, 1.f);
    else
        dir.normalize();

    Fvector pos_in_bone;
    if (std::isfinite(wire.pos_in_bone.x) && std::isfinite(wire.pos_in_bone.y) && std::isfinite(wire.pos_in_bone.z))
        pos_in_bone.set(wire.pos_in_bone.x, wire.pos_in_bone.y, wire.pos_in_bone.z);
    else
        pos_in_bone.set(0.f, 0.f, 0.f);

    u16 bone = wire.bone_id;
    if (auto* kin = smart_cast<IKinematics*>(target.Visual()); kin && bone != BI_NONE && bone >= kin->LL_BoneCount())
        bone = BI_NONE;

    const float power = std::clamp(wire.power, 0.f, max_creature_hit_power);
    const float impulse = std::isfinite(wire.impulse) ? std::clamp(wire.impulse, 0.f, max_creature_hit_impulse) : 0.f;
    const float ap = std::isfinite(wire.armor_piercing) ? std::clamp(wire.armor_piercing, 0.f, max_creature_hit_ap) : 0.f;
    out = SHit(power, dir, who, bone, pos_in_bone, impulse,
               static_cast<ALife::EHitType>(wire.hit_type), ap, wire.aim_bullet);
    out.whoID = who ? who->ID() : fallback_who_id;
    out.weaponID = out.whoID;
    out.GenHeader(GE_HIT, target.ID());
    return true;
}

bool is_blood_wallmark_hit(std::uint16_t hit_type)
{
    switch (static_cast<ALife::EHitType>(hit_type))
    {
    case ALife::eHitTypeWound:
    case ALife::eHitTypeFireWound:
    case ALife::eHitTypeStrike:
    case ALife::eHitTypeExplosion:
    case ALife::eHitTypeWound_2:
        return true;
    default:
        return false;
    }
}

void remove_mirror(u16 id)
{
    const auto found = mirrors.find(id);
    if (found == mirrors.end())
        return;
    mirror_states.erase(id);
    pending_mirror_deaths.erase(id);
    mirror_weapons.erase(id);
    spawned_proxy_weapons.erase(id);

    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife || !g_pGameLevel || std::as_const(*alife).objects().object(id, true) != found->second)
    {
        mirrors.erase(found);
        return;
    }

    auto* creature = found->second;
    if (!creature->m_bOnline)
        alife->release(creature, true);
    else
    {
        NET_Packet packet;
        packet.w_begin(M_EVENT);
        packet.w_u32(Level().timeServer());
        packet.w_u16(GE_DESTROY);
        packet.w_u16(id);
        Level().Send(packet, net_flags(TRUE, TRUE));
    }
    Msg("[xrRazom] Removed passive creature id=%u", u32(id));
}

bool try_apply_mirror_death(const CreatureEdge& death)
{
    auto* monster = smart_cast<CCustomMonster*>(Level().Objects.net_Find(death.id));
    if (!monster || monster->getDestroy())
        return false;
    if (monster->g_Alive())
    {
        Fvector target;
        target.set(death.pos.x, death.pos.y, death.pos.z);
        if (monster->Position().distance_to_sqr(target) > 4.f)
        {
            monster->XFORM().translate_over(target);
            monster->spatial_move();
        }
        monster->Die(monster);
        Msg("[xrRazom] Confirmed passive creature death id=%u killer=%u", u32(death.id), u32(death.killer_id));
    }
    return true;
}
void release_proxy_weapon_child(u16 child_id)
{
    if (!g_pGameLevel)
        return;
    if (Level().Objects.net_Find(child_id))
    {
        NET_Packet packet;
        packet.w_begin(M_EVENT);
        packet.w_u32(Level().timeServer());
        packet.w_u16(GE_DESTROY);
        packet.w_u16(child_id);
        Level().Send(packet, net_flags(TRUE, TRUE));
        return;
    }
    if (auto* alife = const_cast<CALifeSimulator*>(ai().get_alife()))
    {
        if (auto* se = std::as_const(*alife).objects().object(child_id, true))
            alife->release(se, true);
    }
}

bool reconcile_mirror_stalker_weapon(u16 id, const CreatureWeaponChange& want)
{
    if (!g_pGameLevel)
        return false;
    auto* stalker = smart_cast<CAI_Stalker*>(Level().Objects.net_Find(id));
    if (!stalker || stalker->getDestroy() || !stalker->g_Alive())
        return false;

    CInventory& inv = stalker->inventory();
    inv.SetSlotsUseful(true);
    if (want.weapon.empty())
    {
        if (inv.GetActiveSlot() != NO_ACTIVE_SLOT || inv.GetNextActiveSlot() != NO_ACTIVE_SLOT)
            inv.Activate(NO_ACTIVE_SLOT);
        inv.Update();
        return true;
    }
    if (!pSettings || !pSettings->section_exist(want.weapon.c_str()))
        return true;

    CInventoryItem* found = nullptr;
    for (CInventoryItem* item : inv.m_all)
    {
        if (item && xr_strcmp(item->object().cNameSect().c_str(), want.weapon.c_str()) == 0)
        {
            found = item;
            break;
        }
    }

    if (!found)
    {
        const auto spawned_it = spawned_proxy_weapons.find(id);
        if (spawned_it == spawned_proxy_weapons.end() || spawned_it->second != want.weapon)
        {
            const CALifeSimulator* calife = ai().get_alife();
            if (calife && Level().Server)
            {
                CSE_Abstract* se_stalker = Level().Server->ID_to_entity(id);
                if (!se_stalker)
                    se_stalker = calife->objects().object(id, true);
                if (se_stalker)
                {
                    bool have_child = false;
                    xr_vector<u16> stale_children;
                    for (const u16 child_id : se_stalker->children)
                    {
                        CSE_Abstract* child_se = Level().Server->ID_to_entity(child_id);
                        if (!child_se)
                            child_se = calife->objects().object(child_id, true);
                        if (!child_se)
                            continue;
                        if (xr_strcmp(child_se->s_name.c_str(), want.weapon.c_str()) == 0)
                            have_child = true;
                        else if (auto* ao = smart_cast<CSE_ALifeObject*>(child_se);
                                 ao && !ao->m_flags.test(CSE_ALifeObject::flCanSave))
                            stale_children.push_back(child_id);
                    }
                    for (const u16 stale_id : stale_children)
                        release_proxy_weapon_child(stale_id);

                    if (!have_child)
                    {
                        auto* alife = const_cast<CALifeSimulator*>(calife);
                        CSE_Abstract* tmpl = alife->spawn_item(
                            want.weapon.c_str(), stalker->Position(),
                            stalker->ai_location().level_vertex_id(),
                            stalker->ai_location().game_vertex_id(),
                            id, false);
                        if (tmpl)
                        {
                            if (auto* ao = smart_cast<CSE_ALifeObject*>(tmpl))
                                ao->m_flags.set(CSE_ALifeObject::flCanSave, FALSE);

                            NET_Packet packet;
                            packet.w_begin(M_SPAWN);
                            packet.w_stringZ(want.weapon.c_str());
                            tmpl->Spawn_Write(packet, FALSE);
                            Level().Server->FreeID(tmpl->ID, 0);
                            F_entity_Destroy(tmpl);

                            ClientID clientID;
                            clientID.set(0xffff);
                            u16 dummy = 0;
                            packet.r_begin(dummy);
                            if (CSE_Abstract* spawned = Level().Server->Process_spawn(packet, clientID))
                            {
                                Msg("[xrRazom] Spawned passive stalker proxy weapon '%s' id=%u for stalker=%u",
                                    want.weapon.c_str(), u32(spawned->ID), u32(id));
                            }
                        }
                    }
                    spawned_proxy_weapons[id] = want.weapon;
                }
            }
        }
        return false;
    }

    const u16 slot = (want.slot != 0 && want.slot != NO_ACTIVE_SLOT)
        ? static_cast<u16>(want.slot) : found->BaseSlot();
    if (PIItem occupant = inv.ItemFromSlot(slot); occupant && occupant != found)
        inv.Ruck(occupant);
    if (inv.ItemFromSlot(slot) != found)
        inv.Slot(slot, found, true, true);
    if (inv.GetActiveSlot() != slot && inv.GetNextActiveSlot() != slot)
        inv.Activate(slot);
    inv.Update();

    if (CWeapon* wpn = smart_cast<CWeapon*>(found); wpn && wpn->GetAddonsState() != want.addons)
    {
        wpn->SetAddonsState(want.addons);
        wpn->InitAddons();
        wpn->UpdateAddonsVisibility();
    }
    return inv.GetActiveSlot() == slot;
}
}

bool is_creature_mirror(std::uint16_t id)
{
    return mirrors.contains(id);
}

void on_creature_online(CSE_ALifeDynamicObject& object)
{
    if (host_tracking && replicated_creature(&object))
        queue(object.ID);
}

void on_creature_offline(CSE_ALifeDynamicObject& object)
{
    if (host_tracking && is_leasable_id(object.ID) && published[object.ID])
    {
        went_offline.set(object.ID);
        queue(object.ID);
    }
}

void on_creature_died(CSE_Abstract& object, std::uint16_t killer_id)
{
    if (!host_tracking || !is_leasable_id(object.ID) || !published[object.ID] || sent_death[object.ID])
        return;
    Fvector pos = object.o_Position;
    if (const auto* client = smart_cast<const CGameObject*>(Level().Objects.net_Find(object.ID));
        client && !client->getDestroy())
        pos = client->Position();
    died.set(object.ID);
    pending_host_deaths[object.ID] = CreatureEdge{CreatureEdgeKind::died, object.ID, {}, killer_id, {pos.x, pos.y, pos.z}};
    host_last_sent.erase(object.ID);
    host_last_weapons.erase(object.ID);
    queue(object.ID);
}

void on_creature_released(CSE_Abstract& object)
{
    if (host_tracking && is_leasable_id(object.ID) && published[object.ID])
    {
        released.set(object.ID);
        queue(object.ID);
    }
}

void on_peer_creature_hit(std::uint16_t target_id, const SHit& hit)
{
    if (!g_pGameLevel || !is_creature_mirror(target_id) || !is_leasable_id(target_id) ||
        pending_peer_hits.size() >= max_buffered_peer_hits)
        return;

    CActor* actor = Actor();
    if (!actor)
        return;
    const u16 actor_id = actor->ID();
    bool from_local = (hit.whoID == actor_id) || (hit.who == actor);
    if (!from_local && hit.weaponID != no_entity_id)
    {
        if (const CObject* wpn = Level().Objects.net_Find(hit.weaponID))
            from_local = (wpn->H_Parent() && wpn->H_Parent()->ID() == actor_id);
    }
    if (!from_local)
        return;

    if (static_cast<std::uint32_t>(hit.hit_type) >= static_cast<std::uint32_t>(ALife::eHitTypeMax) ||
        !std::isfinite(hit.power) || hit.power <= 0.f)
        return;

    Fvector dir = hit.dir;
    if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) || dir.square_magnitude() <= 1e-8f)
        dir.set(0.f, 0.f, 1.f);
    else
        dir.normalize();

    const bool pos_ok = std::isfinite(hit.p_in_bone_space.x) &&
        std::isfinite(hit.p_in_bone_space.y) && std::isfinite(hit.p_in_bone_space.z);
    CreatureHit wire;
    wire.entity_id = target_id;
    wire.bone_id = hit.boneID;
    wire.hit_type = static_cast<std::uint16_t>(hit.hit_type);
    wire.power = std::clamp(hit.power, 0.f, max_creature_hit_power);
    wire.impulse = std::isfinite(hit.impulse) ? std::clamp(hit.impulse, 0.f, max_creature_hit_impulse) : 0.f;
    wire.dir = {dir.x, dir.y, dir.z};
    wire.pos_in_bone = pos_ok
        ? CreatureVec3{hit.p_in_bone_space.x, hit.p_in_bone_space.y, hit.p_in_bone_space.z}
        : CreatureVec3{};
    wire.armor_piercing = std::isfinite(hit.armor_piercing)
        ? std::clamp(hit.armor_piercing, 0.f, max_creature_hit_ap) : 0.f;
    wire.aim_bullet = hit.aim_bullet;
    pending_peer_hits.push_back(wire);
}

void forget_creature_mirror(CSE_ALifeDynamicObject& object)
{
    if (const auto found = mirrors.find(object.ID); found != mirrors.end() && found->second == &object)
    {
        mirror_states.erase(object.ID);
        pending_mirror_deaths.erase(object.ID);
        mirror_weapons.erase(object.ID);
        spawned_proxy_weapons.erase(object.ID);
        mirrors.erase(found);
    }
}

void seed_host_creatures()
{
    host_tracking = true;
    if (const auto* alife = ai().get_alife())
        for (const auto& [id, object] : alife->objects().objects())
            if (object->m_bOnline && replicated_creature(object))
                queue(id);
    Msg("[xrRazom] Queued %zu online creatures for the joining guest", pending.size());
}

void start_host_creature_tracking()
{
    if (host_tracking)
        return;
    host_tracking = true;
    if (const auto* alife = ai().get_alife())
    {
        for (const auto& [id, object] : alife->objects().objects())
        {
            auto* creature = replicated_creature(object);
            if (!creature || !creature->m_bOnline)
                continue;
            published.set(id);
            published_ids.insert(id);
            if (!creature->g_Alive() || creature->get_killer_id() != no_entity_id)
                sent_death.set(id);
        }
    }
    Msg("[xrRazom] Started host creature tracking (%zu online creatures)", published_ids.size());
}

std::vector<std::uint16_t> snapshot_host_online_creature_ids()
{
    std::vector<std::uint16_t> ids;
    if (const auto* alife = ai().get_alife())
    {
        for (const auto& [id, object] : alife->objects().objects())
            if (object->m_bOnline && replicated_creature(object))
                ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

std::expected<std::optional<CreatureEdge>, const char*> capture_host_creature_seed_edge(std::uint16_t id)
{
    const auto* alife = ai().get_alife();
    if (!alife)
        return std::unexpected("ALife is unavailable for xrRazom creature synchronization");
    if (!is_leasable_id(id))
        return std::optional<CreatureEdge>{};
    auto* creature = replicated_creature(alife->objects().object(id, true));
    if (!creature || !creature->m_bOnline)
        return std::optional<CreatureEdge>{};
    auto row = capture_creature(*creature);
    if (!row)
        return std::unexpected(row.error());
    if (row->empty())
        return std::optional<CreatureEdge>{};
    return std::optional<CreatureEdge>{CreatureEdge{CreatureEdgeKind::online, id, std::move(*row)}};
}

bool host_creature_edges_pending()
{
    return !pending.empty();
}

std::expected<std::vector<CreatureEdge>, const char*> take_host_creature_edges()
{
    std::vector<CreatureEdge> edges;
    if (pending.empty())
        return edges;
    const auto* alife = ai().get_alife();
    if (!alife)
        return std::unexpected("ALife is unavailable for xrRazom creature synchronization");

    for (std::size_t i = 0; i < edges_per_frame && !pending.empty(); ++i)
    {
        const u16 id = pending.front();
        pending.pop_front();
        queued.reset(id);

        auto* creature = replicated_creature(alife->objects().object(id, true));
        const bool online = creature && creature->m_bOnline;
        if (published[id] && died[id])
        {
            if (const auto it = pending_host_deaths.find(id); it != pending_host_deaths.end())
            {
                edges.push_back(it->second);
                pending_host_deaths.erase(it);
                sent_death.set(id);
            }
            died.reset(id);
        }
        if (published[id] && (released[id] || went_offline[id] || !online))
        {
            edges.push_back({released[id] || !creature ? CreatureEdgeKind::release : CreatureEdgeKind::offline, id, {}});
            published.reset(id);
            published_ids.erase(id);
            sent_death.reset(id);
            died.reset(id);
            pending_host_deaths.erase(id);
            host_last_sent.erase(id);
            host_last_weapons.erase(id);
        }
        went_offline.reset(id);
        released.reset(id);

        if (online && !published[id])
        {
            auto row = capture_creature(*creature);
            if (!row)
                return std::unexpected(row.error());
            if (row->empty())
                continue;
            edges.push_back({CreatureEdgeKind::online, id, std::move(*row)});
            published.set(id);
            published_ids.insert(id);
            if (!creature->g_Alive() || creature->get_killer_id() != no_entity_id)
                sent_death.set(id);
        }
    }
    return edges;
}

std::expected<bool, const char*> apply_peer_creature_edge(const CreatureEdge& edge, PeerIdLeasePool& leases)
{
    if (edge.kind == CreatureEdgeKind::died)
    {
        const auto found = mirrors.find(edge.id);
        if (found == mirrors.end())
            return true;
        if (auto* se = found->second)
        {
            se->set_health(0.f);
            se->set_killer_id(edge.killer_id);
            se->o_Position.set(edge.pos.x, edge.pos.y, edge.pos.z);
        }
        mirror_states.erase(edge.id);
        mirror_weapons.erase(edge.id);
        spawned_proxy_weapons.erase(edge.id);
        if (!try_apply_mirror_death(edge))
            pending_mirror_deaths[edge.id] = edge;
        return true;
    }
    if (edge.kind != CreatureEdgeKind::online)
    {
        remove_mirror(edge.id);
        return true;
    }
    if (is_creature_mirror(edge.id))
        return true;

    const auto row = verify_root_save_row(edge.row, edge.id);
    if (!row)
        return std::unexpected(row.error());
    NET_Packet packet;
    packet.construct(row->spawn.data(), static_cast<unsigned>(row->spawn.size()));
    u16 type;
    packet.r_begin(type);
    string64 section;
    packet.r_stringZ(section);
    if (!pSettings->section_exist(section))
        return std::unexpected("Unknown xrRazom creature section");

    auto* entity = F_entity_Create(section);
    auto* creature = smart_cast<CSE_ALifeMonsterAbstract*>(entity);
    if (!creature || !supported_creature(*creature))
    {
        if (entity)
            F_entity_Destroy(entity);
        return std::unexpected("Unsupported xrRazom creature section");
    }
    creature->Spawn_Read(packet);
    packet.construct(row->update.data(), static_cast<unsigned>(row->update.size()));
    packet.r_begin(type);
    creature->UPDATE_Read(packet);
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    const auto& graph = ai().game_graph();
    if (!alife || !replicated_creature(creature) || !graph.valid_vertex_id(creature->m_tGraphID) ||
        graph.vertex(creature->m_tGraphID)->level_id() != ai().level_graph().level_id())
    {
        F_entity_Destroy(entity);
        return std::unexpected("Invalid xrRazom creature or wrong level");
    }

    const auto claim = claim_mirror_id(*alife, leases, edge.id);
    if (claim != MirrorClaim::claimed)
    {
        F_entity_Destroy(entity);
        if (claim == MirrorClaim::pending_destroy)
            return false;
        const auto* owner = std::as_const(*alife).objects().object(edge.id, true);
        const auto* server_owner = alife->server().ID_to_entity(edge.id);
        Msg("![xrRazom] Skipped passive creature id=%u: ID is already in use (alife=%s parent=%u server=%s leasable=%d)",
            u32(edge.id), owner ? owner->name_replace() : "-", owner ? u32(owner->ID_Parent) : 0xffffu,
            server_owner ? server_owner->name_replace() : "-", int(is_leasable_id(edge.id)));
        return true;
    }

    creature->client_data.clear();
    creature->m_story_id = INVALID_STORY_ID;
    creature->m_group_id = no_entity_id;
    creature->m_smart_terrain_id = no_entity_id;
    creature->m_bDirectControl = true;
    creature->m_bALifeControl = true;
    creature->m_flags.set(CSE_ALifeObject::flCanSave, FALSE);
    creature->CSE_ALifeObject::can_switch_offline(false);
    creature->s_flags.set(creature_mirror_spawn_flag, TRUE);
    mirrors.emplace(edge.id, creature);
    alife->register_object(creature, true);
    alife->switch_online(creature);
    Msg("[xrRazom] Spawned passive creature id=%u section=%s alive=%d", u32(edge.id), section, int(creature->g_Alive()));
    return true;
}

std::vector<CreatureStateBulk> sample_host_creature_states(std::uint16_t& next_seq, std::uint32_t now_ms)
{
    std::vector<CreatureStateBulk> bulks;
    if (!g_pGameLevel || published_ids.empty())
        return bulks;

    std::vector<CreatureStateSample> dirty;
    dirty.reserve(published_ids.size());
    for (const u16 id : published_ids)
    {
        auto* monster = smart_cast<CCustomMonster*>(Level().Objects.net_Find(id));
        if (!monster || monster->getDestroy() || !monster->g_Alive())
            continue;

        const auto& pos = monster->Position();
        float h = 0.f, p = 0.f, b = 0.f;
        monster->XFORM().getHPB(h, p, b);

        CreatureStateSample sample;
        sample.id = id;
        sample.pos = {pos.x, pos.y, pos.z};
        sample.body_yaw = std::isfinite(h) ? h : 0.f;
        sample.body_pitch = std::isfinite(p) ? p : 0.f;
        const float hp = monster->GetfHealth();
        sample.health = std::isfinite(hp) ? std::clamp(hp, 0.f, 1.f) : 0.f;
        sample_creature_animations(*monster, sample);

        const auto prev = host_last_sent.find(id);
        const bool keepalive = prev == host_last_sent.end() || (now_ms - prev->second.sent_ms) >= creature_keepalive_ms;
        if (!keepalive && !creature_sample_changed(prev->second.sample, sample))
            continue;

        host_last_sent[id] = {sample, now_ms};
        dirty.push_back(sample);
    }

    for (std::size_t offset = 0; offset < dirty.size(); offset += max_creatures_per_bulk)
    {
        const std::size_t count = std::min(max_creatures_per_bulk, dirty.size() - offset);
        CreatureStateBulk bulk;
        bulk.seq = ++next_seq;
        bulk.samples.assign(dirty.begin() + static_cast<std::ptrdiff_t>(offset),
                            dirty.begin() + static_cast<std::ptrdiff_t>(offset + count));
        bulks.push_back(std::move(bulk));
    }
    return bulks;
}

void apply_peer_creature_state_bulk(const CreatureStateBulk& bulk)
{
    if (!g_pGameLevel)
        return;

    for (const auto& sample : bulk.samples)
    {
        const auto found_mirror = mirrors.find(sample.id);
        if (found_mirror == mirrors.end() || !found_mirror->second || !found_mirror->second->g_Alive() ||
            pending_mirror_deaths.contains(sample.id))
            continue;
        auto* monster = smart_cast<CCustomMonster*>(Level().Objects.net_Find(sample.id));
        if (!monster || monster->getDestroy())
            continue;

        auto& st = mirror_states[sample.id];
        const s16 ahead = static_cast<s16>(static_cast<u16>(bulk.seq - st.last_seq));
        if (st.seq_known && ahead <= 0 && ahead >= -creature_seq_reorder_window)
            continue;
        st.last_seq = bulk.seq;
        st.seq_known = true;

        st.target_pos.set(sample.pos.x, sample.pos.y, sample.pos.z);
        st.target_yaw = sample.body_yaw;
        st.target_pitch = sample.body_pitch;

        if (!st.pose_initialized || st.cur_pos.distance_to_sqr(st.target_pos) > 36.f)
        {
            st.cur_pos = st.target_pos;
            st.cur_yaw = st.target_yaw;
            st.cur_pitch = st.target_pitch;
            st.pose_initialized = true;
            monster->XFORM().setHPB(st.cur_yaw, st.cur_pitch, 0.f);
            monster->XFORM().translate_over(st.cur_pos);
            monster->spatial_move();
            if (const auto found = mirrors.find(sample.id); found != mirrors.end() && found->second)
                found->second->o_Position = st.cur_pos;
        }

        monster->SetfHealth(sample.health);

        if (auto* skeleton = smart_cast<IKinematicsAnimated*>(monster->Visual()))
        {
            for (u16 p = 0; p < MAX_PARTS; ++p)
            {
                if ((sample.anim_mask & (1u << p)) == 0)
                    continue;
                MotionID motion;
                motion.val = sample.part_motions[p];
                if (!valid_skeleton_motion(*skeleton, p, motion))
                    continue;
                const u32 count = skeleton->LL_PartBlendsCount(p);
                if (st.applied_motions[p] != motion.val || count == 0)
                {
                    if (CBlend* blend = skeleton->LL_PlayCycle(p, motion, TRUE, nullptr, nullptr))
                        blend->speed = sample.part_speeds[p];
                    st.applied_motions[p] = motion.val;
                    st.applied_speeds[p] = sample.part_speeds[p];
                }
                else if (std::abs(st.applied_speeds[p] - sample.part_speeds[p]) > 0.05f)
                {
                    if (CBlend* blend = skeleton->LL_PartBlend(p, count - 1))
                        blend->speed = sample.part_speeds[p];
                    st.applied_speeds[p] = sample.part_speeds[p];
                }
            }
        }
    }
}

std::vector<CreatureWeaponChange> sample_host_creature_weapons()
{
    std::vector<CreatureWeaponChange> changes;
    if (!g_pGameLevel || published_ids.empty())
        return changes;

    for (const u16 id : published_ids)
    {
        auto* stalker = smart_cast<CAI_Stalker*>(Level().Objects.net_Find(id));
        if (!stalker || stalker->getDestroy() || !stalker->g_Alive())
            continue;

        CreatureWeaponChange current{.id = id};
        if (auto* weapon = smart_cast<CWeapon*>(stalker->inventory().ActiveItem()); weapon && !weapon->getDestroy())
        {
            const u16 active_slot = stalker->inventory().GetActiveSlot();
            current.weapon = weapon->cNameSect().c_str();
            current.slot = (active_slot != NO_ACTIVE_SLOT && active_slot <= 255)
                ? static_cast<std::uint8_t>(active_slot) : 0;
            current.addons = weapon->GetAddonsState();
            current.strapped = stalker->weapon_strapped();
        }

        const auto prev = host_last_weapons.find(id);
        if (prev == host_last_weapons.end())
        {
            if (current.weapon.empty())
                continue;
            host_last_weapons.emplace(id, current);
            changes.push_back(std::move(current));
        }
        else if (prev->second != current)
        {
            prev->second = current;
            changes.push_back(std::move(current));
        }
    }
    return changes;
}

void apply_peer_creature_weapon_change(const CreatureWeaponChange& change)
{
    if (!mirrors.contains(change.id))
        return;
    mirror_weapons[change.id] = change;
    reconcile_mirror_stalker_weapon(change.id, change);
}

std::vector<CreatureHit> take_pending_peer_npc_hits()
{
    return std::exchange(pending_peer_hits, {});
}

std::optional<CreatureHitEcho> apply_host_peer_npc_hit(const CreatureHit& hit, std::uint16_t avatar_id)
{
    if (!g_pGameLevel)
        return std::nullopt;
    auto* target = smart_cast<CCustomMonster*>(Level().Objects.net_Find(hit.entity_id));
    if (!target || target->getDestroy() || !target->g_Alive())
        return std::nullopt;
    CObject* who = (avatar_id != no_entity_id) ? Level().Objects.net_Find(avatar_id) : nullptr;
    if (!who)
        who = target;
    SHit HDS;
    if (!build_hit_from_wire(hit, who, avatar_id, *target, HDS))
        return std::nullopt;
    target->Hit(&HDS);
    const float raw_hp = target->g_Alive() ? target->GetfHealth() : 0.f;
    const float hp_after = std::isfinite(raw_hp) ? std::clamp(raw_hp, 0.f, 1.f) : 0.f;
    return CreatureHitEcho{hit, hp_after};
}

void apply_peer_npc_hit_echo(const CreatureHitEcho& echo)
{
    if (!g_pGameLevel || !mirrors.contains(echo.hit.entity_id))
        return;
    auto* monster = smart_cast<CCustomMonster*>(Level().Objects.net_Find(echo.hit.entity_id));
    if (!monster || monster->getDestroy())
        return;
    if (monster->g_Alive() && !pending_mirror_deaths.contains(echo.hit.entity_id))
        monster->SetfHealth(std::clamp(echo.health_after, 0.01f, 1.f));
    if (!monster->use_simplified_visual() && is_blood_wallmark_hit(echo.hit.hit_type))
    {
        u16 bone = echo.hit.bone_id;
        auto* kin = smart_cast<IKinematics*>(monster->Visual());
        if (!kin || (bone != BI_NONE && bone >= kin->LL_BoneCount()))
            bone = BI_NONE;
        if (bone != BI_NONE)
        {
            Fvector dir;
            dir.set(echo.hit.dir.x, echo.hit.dir.y, echo.hit.dir.z);
            if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) || dir.square_magnitude() <= 1e-8f)
                dir.set(0.f, 0.f, 1.f);
            else
                dir.normalize();
            Fvector pos;
            pos.set(echo.hit.pos_in_bone.x, echo.hit.pos_in_bone.y, echo.hit.pos_in_bone.z);
            if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
                pos.set(0.f, 0.f, 0.f);
            monster->BloodyWallmarks(echo.hit.power, dir, static_cast<s16>(bone), pos);
        }
    }
}

void apply_peer_actor_hit(const CreatureHit& hit, std::uint16_t host_avatar_id)
{
    if (!g_pGameLevel)
        return;
    CActor* actor = Actor();
    if (!actor || actor->getDestroy() || !actor->g_Alive())
        return;
    CObject* who = nullptr;
    if (hit.entity_id == actor->ID())
        who = (host_avatar_id != no_entity_id) ? Level().Objects.net_Find(host_avatar_id) : nullptr;
    else if (hit.entity_id != no_entity_id)
        who = Level().Objects.net_Find(hit.entity_id);
    if (!who)
        who = actor;
    const u16 fallback_who = (hit.entity_id != actor->ID()) ? hit.entity_id : no_entity_id;
    SHit HDS;
    if (!build_hit_from_wire(hit, who, fallback_who, *actor, HDS))
        return;
    actor->Hit(&HDS);
}

void apply_peer_npc_script_anim(const NpcScriptAnim& anim)
{
    if (!g_pGameLevel || !mirrors.contains(anim.npc_id))
        return;
    auto* stalker = smart_cast<CAI_Stalker*>(Level().Objects.net_Find(anim.npc_id));
    if (!stalker || stalker->getDestroy() || !stalker->g_Alive())
        return;
    if (anim.flags == npc_script_anim_clear_all)
    {
        stalker->animation().clear_script_animations();
        return;
    }
    if (anim.anim_name.empty())
        return;
    stalker->animation().add_script_animation(
        anim.anim_name.c_str(), (anim.flags & 1u) != 0, (anim.flags & 2u) != 0);
}

void apply_peer_npc_shots(const NpcShots& shots)
{
    if (!g_pGameLevel || !mirrors.contains(shots.npc_id))
        return;
    auto* stalker = smart_cast<CAI_Stalker*>(Level().Objects.net_Find(shots.npc_id));
    if (!stalker || stalker->getDestroy() || !stalker->g_Alive())
        return;
    if (auto* wpn = smart_cast<CWeaponMagazined*>(stalker->inventory().ActiveItem()); wpn && !wpn->getDestroy())
        wpn->xrr_play_remote_shot();
}

void apply_peer_npc_grenade_throw(const NpcGrenadeThrow& grenade)
{
    if (!g_pGameLevel || grenade.section.empty() || !pSettings->section_exist(grenade.section.c_str()))
        return;
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    if (!alife || !Level().Server)
        return;
    CObject* thrower = Level().Objects.net_Find(grenade.thrower_id);
    if (!thrower || thrower->getDestroy())
        return;
    auto* g_thrower = smart_cast<CGameObject*>(thrower);
    if (!g_thrower)
        return;
    Fvector pos;
    pos.set(grenade.origin.x, grenade.origin.y, grenade.origin.z);
    if (CSE_Abstract* tmpl = alife->spawn_item(
            grenade.section.c_str(), pos,
            g_thrower->ai_location().level_vertex_id(),
            g_thrower->ai_location().game_vertex_id(),
            0xffff, false))
    {
        if (auto* ao = smart_cast<CSE_ALifeObject*>(tmpl))
            ao->m_flags.set(CSE_ALifeObject::flCanSave, FALSE);
        tmpl->s_flags.set(creature_mirror_spawn_flag, TRUE);
        NET_Packet packet;
        packet.w_begin(M_SPAWN);
        packet.w_stringZ(grenade.section.c_str());
        tmpl->Spawn_Write(packet, FALSE);
        Level().Server->FreeID(tmpl->ID, 0);
        F_entity_Destroy(tmpl);
        ClientID cid;
        cid.set(0xffff);
        u16 dummy = 0;
        packet.r_begin(dummy);
        if (CSE_Abstract* spawned = Level().Server->Process_spawn(packet, cid))
        {
            if (auto* holder = smart_cast<CPhysicsShellHolder*>(Level().Objects.net_Find(spawned->ID));
                holder && holder->PPhysicsShell() && holder->PPhysicsShell()->isActive())
            {
                Fvector vel;
                vel.set(grenade.vel.x, grenade.vel.y, grenade.vel.z);
                holder->PPhysicsShell()->set_LinearVel(vel);
            }
        }
    }
}

void apply_peer_npc_state_edge(const NpcStateEdge& edge)
{
    if (!g_pGameLevel || !mirrors.contains(edge.npc_id))
        return;
    auto* monster = smart_cast<CCustomMonster*>(Level().Objects.net_Find(edge.npc_id));
    if (!monster || monster->getDestroy())
        return;
    switch (edge.action)
    {
    case NpcEdgeAction::invuln_on:
        monster->invulnerable(true);
        break;
    case NpcEdgeAction::invuln_off:
        monster->invulnerable(false);
        break;
    case NpcEdgeAction::reload:
        if (auto* stalker = smart_cast<CAI_Stalker*>(monster))
            if (auto* wpn = smart_cast<CWeapon*>(stalker->inventory().ActiveItem()); wpn && !wpn->getDestroy())
                wpn->SwitchState(CWeapon::eReload);
        break;
    case NpcEdgeAction::idle:
        if (auto* stalker = smart_cast<CAI_Stalker*>(monster))
            if (auto* wpn = smart_cast<CWeapon*>(stalker->inventory().ActiveItem());
                wpn && !wpn->getDestroy() && wpn->GetState() == CWeapon::eReload)
                wpn->SwitchState(CWeapon::eIdle);
        break;
    }
}

void apply_peer_monster_ability(const MonsterAbilityEffect& effect)
{
    if (!g_pGameLevel)
        return;
    CActor* actor = Actor();
    if (!actor || actor->getDestroy() || !actor->g_Alive())
        return;
    const float k = std::clamp(effect.intensity, 0.f, 3.f);
    const float life_sec = std::clamp(
        effect.duration_ms > 0 ? (static_cast<float>(effect.duration_ms) / 1000.f) : 1.5f, 0.25f, 10.f);
    SPPInfo ppi;
    ppi.duality.h = 0.f;
    ppi.duality.v = 0.f;
    ppi.gray = 0.f;
    ppi.blur = 0.f;
    ppi.noise.intensity = 0.f;
    ppi.noise.grain = 0.5f;
    ppi.noise.fps = 25.f;
    ppi.color_base.set(0.5f, 0.5f, 0.5f);
    ppi.color_gray.set(0.3f, 0.3f, 0.3f);
    ppi.color_add.set(0.f, 0.f, 0.f);
    switch (effect.kind)
    {
    case MonsterAbilityKind::controller_psy:
        ppi.duality.h = 0.04f * k;
        ppi.duality.v = 0.04f * k;
        ppi.blur = 0.35f * k;
        ppi.noise.intensity = 0.55f * k;
        ppi.color_add.set(0.15f * k, 0.05f * k, 0.20f * k);
        actor->Cameras().AddCamEffector(xr_new<CMonsterEffectorHit>(life_sec * 0.6f, 0.08f * k, 4.f, 0.8f * k));
        actor->Cameras().AddPPEffector(xr_new<CMonsterEffector>(ppi, life_sec, 0.15f, 0.35f));
        break;
    case MonsterAbilityKind::bloodsucker_vampire:
        ppi.gray = 0.3f * k;
        ppi.blur = 0.4f * k;
        ppi.color_add.set(0.25f * k, 0.02f, 0.02f);
        actor->Cameras().AddCamEffector(xr_new<CMonsterEffectorHit>(life_sec * 0.5f, 0.10f * k, 3.f, 0.9f * k));
        actor->Cameras().AddPPEffector(xr_new<CMonsterEffector>(ppi, life_sec, 0.10f, 0.40f));
        break;
    case MonsterAbilityKind::burer_gravi:
    case MonsterAbilityKind::burer_tele:
    case MonsterAbilityKind::polter_throw:
        ppi.blur = 0.25f * k;
        ppi.duality.h = 0.02f * k;
        actor->Cameras().AddCamEffector(xr_new<CMonsterEffectorHit>(0.45f, 0.12f * k, 3.f, 1.0f * k));
        actor->Cameras().AddPPEffector(xr_new<CMonsterEffector>(ppi, std::min(life_sec, 2.f), 0.10f, 0.40f));
        break;
    case MonsterAbilityKind::pseudodog_psy:
        ppi.duality.h = 0.03f * k;
        ppi.noise.intensity = 0.35f * k;
        ppi.color_add.set(0.10f * k, 0.10f * k, 0.05f * k);
        actor->Cameras().AddCamEffector(xr_new<CMonsterEffectorHit>(0.5f, 0.06f * k, 5.f, 0.7f * k));
        actor->Cameras().AddPPEffector(xr_new<CMonsterEffector>(ppi, life_sec, 0.15f, 0.35f));
        break;
    }
}

void apply_peer_npc_sound(const NpcSound& sound)
{
    if (!g_pGameLevel || sound.sound_path.empty())
        return;
    if (active_npc_sounds.size() >= max_active_npc_sounds)
    {
        if (active_npc_sounds.front().sound._feedback())
            active_npc_sounds.front().sound.stop();
        active_npc_sounds.erase(active_npc_sounds.begin());
    }
    ActiveNpcSound entry;
    entry.entity_id = sound.entity_id;
    entry.sound.create(sound.sound_path.c_str(), st_Effect, sg_SourceType);
    if (!entry.sound._handle())
        return;
    CObject* owner = Level().Objects.net_Find(sound.entity_id);
    Fvector pos;
    pos.set(sound.pos.x, sound.pos.y, sound.pos.z);
    entry.sound.play_at_pos(owner, pos);
    entry.sound.set_volume(std::clamp(sound.volume, 0.f, 4.f));
    active_npc_sounds.push_back(std::move(entry));
}

void apply_peer_npc_flags(const NpcFlags& flags)
{
    if (!g_pGameLevel)
        return;
    auto* inv_owner = smart_cast<CInventoryOwner*>(Level().Objects.net_Find(flags.npc_id));
    if (!inv_owner)
        return;
    if (flags.talkable)
        inv_owner->EnableTalk();
    else
        inv_owner->DisableTalk();
    if (flags.tradeable)
        inv_owner->EnableTrade();
    else
        inv_owner->DisableTrade();
}

void apply_peer_npc_info_portion(const NpcInfoPortion& portion)
{
    if (!g_pGameLevel || portion.info_id.empty())
        return;
    auto* inv_owner = smart_cast<CInventoryOwner*>(Level().Objects.net_Find(portion.npc_id));
    if (!inv_owner)
        return;
    shared_str id(portion.info_id.c_str());
    if (portion.enabled)
        inv_owner->OnReceiveInfo(id);
    else
        inv_owner->OnDisableInfo(id);
}

void apply_peer_community_relations(const CommunityRelations& rels)
{
    for (const auto& e : rels.entries)
    {
        const CHARACTER_COMMUNITY_INDEX from_idx =
            CHARACTER_COMMUNITY::IdToIndex(shared_str(e.from.c_str()), NO_COMMUNITY_INDEX, true);
        const CHARACTER_COMMUNITY_INDEX to_idx =
            CHARACTER_COMMUNITY::IdToIndex(shared_str(e.to.c_str()), NO_COMMUNITY_INDEX, true);
        if (from_idx != NO_COMMUNITY_INDEX && to_idx != NO_COMMUNITY_INDEX)
            RELATION_REGISTRY().SetCommunityRelation(from_idx, to_idx, e.value);
    }
}

void apply_peer_npc_community_change(const NpcCommunityChange& change)
{
    if (!g_pGameLevel)
        return;
    set_entity_community_direct(
        smart_cast<CGameObject*>(Level().Objects.net_Find(change.npc_id)), change.community);
}

void apply_peer_avatar_community(std::uint16_t avatar_id, std::string_view community)
{
    if (!g_pGameLevel || avatar_id == no_entity_id || community.empty())
        return;
    auto* avatar = smart_cast<CXrrPeerAvatar*>(Level().Objects.net_Find(avatar_id));
    if (!avatar || avatar->getDestroy())
        return;
    set_entity_community_direct(avatar, community);
}

void apply_peer_tele_event(const TeleEvent& ev)
{
    if (!g_pGameLevel)
        return;
    auto* holder = smart_cast<CPhysicsShellHolder*>(Level().Objects.net_Find(ev.object_id));
    if (ev.released)
    {
        if (const auto it = active_mirror_tele.find(ev.object_id);
            it != active_mirror_tele.end() && it->second.caster_id == ev.caster_id)
            active_mirror_tele.erase(it);
        if (holder && !holder->getDestroy() && holder->PPhysicsShell() && holder->PPhysicsShell()->isActive())
        {
            holder->PPhysicsShell()->set_ApplyByGravity(true);
            Fvector vel;
            vel.set(ev.vel.x, ev.vel.y, ev.vel.z);
            holder->PPhysicsShell()->set_LinearVel(vel);
        }
        return;
    }
    ActiveMirrorTele state;
    state.caster_id = ev.caster_id;
    state.target_pos.set(ev.pos.x, ev.pos.y, ev.pos.z);
    state.target_vel.set(ev.vel.x, ev.vel.y, ev.vel.z);
    active_mirror_tele[ev.object_id] = state;
    if (holder && !holder->getDestroy() && holder->PPhysicsShell() && holder->PPhysicsShell()->isActive())
    {
        holder->PPhysicsShell()->set_ApplyByGravity(false);
        holder->PPhysicsShell()->set_LinearVel(state.target_vel);
    }
}

void tick_peer_npc_behavior()
{
    if (!g_pGameLevel)
        return;
    for (auto it = active_npc_sounds.begin(); it != active_npc_sounds.end();)
    {
        if (!it->sound._feedback())
        {
            it = active_npc_sounds.erase(it);
            continue;
        }
        if (auto* owner = Level().Objects.net_Find(it->entity_id); owner && !owner->getDestroy())
            it->sound.set_position(owner->Position());
        ++it;
    }
    for (auto it = active_mirror_tele.begin(); it != active_mirror_tele.end();)
    {
        auto* holder = smart_cast<CPhysicsShellHolder*>(Level().Objects.net_Find(it->first));
        if (!holder || holder->getDestroy() || !mirrors.contains(it->second.caster_id))
        {
            restore_mirror_tele_object(it->first);
            it = active_mirror_tele.erase(it);
            continue;
        }
        if (holder->PPhysicsShell() && holder->PPhysicsShell()->isActive())
            holder->PPhysicsShell()->set_ApplyByGravity(false);
        ++it;
    }
}

void tick_creature_mirror_interpolation(std::uint32_t dt_ms)
{
    if (!g_pGameLevel)
        return;

    for (auto it = pending_mirror_deaths.begin(); it != pending_mirror_deaths.end();)
    {
        if (!mirrors.contains(it->first) || try_apply_mirror_death(it->second))
            it = pending_mirror_deaths.erase(it);
        else
            ++it;
    }

    for (auto it = mirror_weapons.begin(); it != mirror_weapons.end();)
    {
        const auto found = mirrors.find(it->first);
        if (found == mirrors.end() || !found->second || !found->second->g_Alive())
        {
            spawned_proxy_weapons.erase(it->first);
            it = mirror_weapons.erase(it);
            continue;
        }
        reconcile_mirror_stalker_weapon(it->first, it->second);
        ++it;
    }

    if (mirror_states.empty())
        return;

    const float dt_sec = static_cast<float>(std::min<std::uint32_t>(dt_ms, 100u)) / 1000.f;
    const float alpha = dt_sec > 0.f ? (1.f - std::exp(-16.f * dt_sec)) : 0.f;
    for (auto& [id, st] : mirror_states)
    {
        if (!st.pose_initialized)
            continue;
        auto* monster = smart_cast<CCustomMonster*>(Level().Objects.net_Find(id));
        if (!monster || monster->getDestroy())
            continue;

        st.cur_pos.lerp(st.cur_pos, st.target_pos, alpha);
        st.cur_yaw = lerp_angle(st.cur_yaw, st.target_yaw, alpha);
        st.cur_pitch = lerp_angle(st.cur_pitch, st.target_pitch, alpha);
        monster->XFORM().setHPB(st.cur_yaw, st.cur_pitch, 0.f);
        monster->XFORM().translate_over(st.cur_pos);
        monster->spatial_move();
        if (const auto found = mirrors.find(id); found != mirrors.end() && found->second)
            found->second->o_Position = st.cur_pos;
    }
}

void reset_creature_sync()
{
    host_tracking = false;
    published.reset();
    published_ids.clear();
    host_last_sent.clear();
    host_last_weapons.clear();
    queued.reset();
    went_offline.reset();
    released.reset();
    died.reset();
    sent_death.reset();
    pending.clear();
    pending_host_deaths.clear();

    std::vector<u16> ids;
    ids.reserve(mirrors.size());
    for (const auto& entry : mirrors)
        ids.push_back(entry.first);
    for (const auto id : ids)
        remove_mirror(id);
    mirrors.clear();
    pending_mirror_deaths.clear();
    mirror_weapons.clear();
    spawned_proxy_weapons.clear();
    mirror_states.clear();
    pending_peer_hits.clear();
    for (auto& s : active_npc_sounds)
        if (s.sound._feedback())
            s.sound.stop();
    active_npc_sounds.clear();
    for (const auto& [obj_id, _] : active_mirror_tele)
        restore_mirror_tele_object(obj_id);
    active_mirror_tele.clear();
}
}
