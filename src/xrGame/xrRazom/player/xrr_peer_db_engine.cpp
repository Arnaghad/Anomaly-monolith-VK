#include "../../StdAfx.h"
#include "xrr_peer_db_engine.h"

#include "../../Actor.h"
#include "../../ActorCondition.h"
#include "../../Inventory.h"
#include "../../InventoryOwner.h"
#include "../../Level.h"
#include "../../Weapon.h"
#include "../../WeaponAmmo.h"
#include "../../WeaponPistol.h"
#include "../../PDA.h"
#include "../../ai_object_location.h"
#include "../../ai_space.h"
#include "../../alife_object_registry.h"
#include "../../alife_simulator.h"
#include "../../eatable_item.h"
#include "../../game_graph.h"
#include "../../inventory_item.h"
#include "../../level_graph.h"
#include "../../xrServer.h"
#include "../net/xrr_content.h"
#include "../sync/xrr_item_sync.h"
#include "../sync/xrr_server_ids.h"
#include "xrServerEntities/character_info.h"
#include "xrServerEntities/script_engine.h"
#include "xrServerEntities/xrMessages.h"
#include "xrServerEntities/xrServer_Objects_ALife_Items.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <random>
#include <unordered_set>
#include <vector>

extern "C"
{
#include "lua.h"
}

namespace xrr
{
namespace
{
std::unordered_set<u16> sleeping_reserved_ids;

struct PendingRestoreItem
{
    u16 id = no_entity_id;
    PeerSavedItem data;
    bool applied = false;
};

struct InventoryRestoreState
{
    bool active = false;
    bool complete = true;
    u8 active_slot = peer_item_slot_ruck;
    std::uint32_t elapsed_ms = 0;
    std::vector<PendingRestoreItem> pending;
};

InventoryRestoreState inv_restore;

bool is_bolt_section(const char* section)
{
    return section && xr_strcmp(section, "bolt") == 0;
}

bool iequals_ascii(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

lua_State* push_world_mdata_fn(const char* name, int& saved_top, const char* module = "xrr_world_mdata")
{
    lua_State* L = ai().script_engine().lua();
    if (!L)
        return nullptr;
    saved_top = lua_gettop(L);
    lua_getglobal(L, module);
    if (!lua_istable(L, -1))
    {
        lua_settop(L, saved_top);
        return nullptr;
    }
    lua_getfield(L, -1, name);
    lua_remove(L, -2);
    if (!lua_isfunction(L, -1))
    {
        lua_settop(L, saved_top);
        return nullptr;
    }
    return L;
}

void destroy_server_and_client_entity(u16 id)
{
    if (!g_pGameLevel)
        return;
    if (Level().Objects.net_Find(id))
    {
        NET_Packet reject;
        reject.w_begin(M_EVENT);
        reject.w_u32(Level().timeServer());
        reject.w_u16(GE_OWNERSHIP_REJECT);
        reject.w_u16(0);
        reject.w_u16(id);
        reject.w_u8(1);
        Level().Send(reject, net_flags(TRUE, TRUE));

        NET_Packet destroy;
        destroy.w_begin(M_EVENT);
        destroy.w_u32(Level().timeServer());
        destroy.w_u16(GE_DESTROY);
        destroy.w_u16(id);
        Level().Send(destroy, net_flags(TRUE, TRUE));
        return;
    }
    if (auto* alife = const_cast<CALifeSimulator*>(ai().get_alife()))
    {
        if (auto* se = std::as_const(*alife).objects().object(id, true))
            alife->release(se, true);
    }
}

bool is_valid_restore_slot(std::uint8_t slot)
{
    return slot != NO_ACTIVE_SLOT && slot <= LAST_SLOT &&
        slot != peer_item_slot_belt && slot != peer_item_slot_ruck;
}

void place_item_in_slot_clean(CInventory& inv, u16 slot, CInventoryItem& item)
{
    if (PIItem prev = inv.ItemFromSlot(slot); prev && prev != &item)
        inv.Ruck(prev);
    if (inv.ItemFromSlot(slot) != &item)
        inv.Slot(slot, &item, true, true);
}

void apply_client_item_state(CInventoryItem& item, const PeerSavedItem& data)
{
    const float cond = std::isfinite(data.condition) ? std::clamp(data.condition, 0.f, 1.f) : 1.f;
    item.SetCondition(cond);

    for (const auto& upg : data.upgrades)
    {
        if (!upg.empty() && !item.has_upgrade(upg.c_str()) && pSettings && pSettings->section_exist(upg.c_str()))
            item.add_upgrade(upg.c_str(), true);
    }

    if (auto* wpn = smart_cast<CWeapon*>(&item))
    {
        if (!wpn->m_scopes.empty() && data.cur_scope < wpn->m_scopes.size())
        {
            wpn->m_cur_scope = data.cur_scope;
            wpn->sync_cur_scope_to_server();
        }
        wpn->SetAddonsState(data.addons);
        wpn->InitAddons();
        wpn->UpdateAddonsVisibility();
        wpn->SetAmmoType(data.ammo_type);
        wpn->SetAmmoElapsed(static_cast<int>(data.ammo_elapsed));
    }
    else if (auto* ammo = smart_cast<CWeaponAmmo*>(&item))
    {
        if (data.ammo_in_box > 0)
            ammo->m_boxCurr = data.ammo_in_box;
    }
    else if (auto* eat = smart_cast<CEatableItem*>(&item))
    {
        if (data.uses > 0)
            eat->SetRemainingUses(data.uses);
    }
}

void prefill_server_item_state(CSE_ALifeDynamicObject& se, const PeerSavedItem& data)
{
    if (auto* se_item = smart_cast<CSE_ALifeInventoryItem*>(&se))
    {
        se_item->m_fCondition = std::isfinite(data.condition) ? std::clamp(data.condition, 0.f, 1.f) : 1.f;
        se_item->m_upgrades.clear();
        for (const auto& upg : data.upgrades)
            se_item->m_upgrades.push_back(upg.c_str());
    }
    if (auto* se_wpn = smart_cast<CSE_ALifeItemWeapon*>(&se))
    {
        se_wpn->a_elapsed = data.ammo_elapsed;
        se_wpn->ammo_type = data.ammo_type;
        se_wpn->m_addon_flags.assign(data.addons);
    }
    else if (auto* se_ammo = smart_cast<CSE_ALifeItemAmmo*>(&se))
    {
        if (data.ammo_in_box > 0)
            se_ammo->a_elapsed = data.ammo_in_box;
    }
}
}

std::string peer_db_path_for_save(std::string_view scop_path)
{
    if (scop_path.size() >= 5 && iequals_ascii(scop_path.substr(scop_path.size() - 5), ".scop"))
        return std::string(scop_path.substr(0, scop_path.size() - 5)) + ".xrr_peers";
    return std::string(scop_path) + ".xrr_peers";
}

bool save_peer_db_file(const PeerDb& db, std::string_view scop_path)
{
    const auto encoded = encode_peer_db(db);
    if (!encoded)
    {
        Msg("![xrRazom] Cannot encode PeerDb: %s", encoded.error());
        return false;
    }
    const std::string target_str = peer_db_path_for_save(scop_path);
    const std::string tmp_str = target_str + ".tmp";

    IWriter* writer = FS.w_open(tmp_str.c_str());
    if (!writer)
    {
        Msg("![xrRazom] Cannot open temp PeerDb file '%s' for writing", tmp_str.c_str());
        return false;
    }
    writer->w(encoded->data(), static_cast<u32>(encoded->size()));
    FS.w_close(writer);

    FS.file_rename(tmp_str.c_str(), target_str.c_str(), true);
    if (!FS.exist(target_str.c_str()))
    {
        if (FS.exist(tmp_str.c_str()))
            FS.file_delete(tmp_str.c_str());
        Msg("![xrRazom] Failed renaming PeerDb file to '%s'", target_str.c_str());
        return false;
    }
    Msg("[xrRazom] Saved PeerDb v%u (%zu peers, %zu bytes) to '%s'",
        peer_db_version, db.size(), encoded->size(), target_str.c_str());
    return true;
}

std::optional<PeerDb> load_peer_db_file(
    std::string_view scop_path, std::uint64_t expected_world_uid, std::uint32_t expected_world_crc)
{
    const std::string target_str = peer_db_path_for_save(scop_path);
    if (!FS.exist(target_str.c_str()))
        return std::nullopt;

    IReader* reader = FS.r_open(target_str.c_str());
    if (!reader)
    {
        Msg("![xrRazom] Cannot open PeerDb file '%s'", target_str.c_str());
        return std::nullopt;
    }
    const int file_size = reader->length();
    if (file_size <= 0 || static_cast<std::size_t>(file_size) > max_peer_db_file_size)
    {
        FS.r_close(reader);
        Msg("![xrRazom] Ignored invalid PeerDb file '%s' (size=%d)", target_str.c_str(), file_size);
        return std::nullopt;
    }
    WireBytes bytes(static_cast<std::size_t>(file_size));
    const auto* src = static_cast<const std::uint8_t*>(reader->pointer());
    std::copy_n(src, bytes.size(), bytes.data());
    FS.r_close(reader);

    auto decoded = decode_peer_db(bytes, expected_world_uid, expected_world_crc);
    if (!decoded)
    {
        Msg("![xrRazom] Rejected PeerDb '%s': %s", target_str.c_str(), decoded.error());
        return std::nullopt;
    }
    Msg("[xrRazom] Loaded PeerDb v%u (%zu peers) from '%s'",
        peer_db_version, decoded->size(), target_str.c_str());
    return std::move(*decoded);
}

std::uint64_t get_mdata_world_uid()
{
    int top = 0;
    lua_State* L = push_world_mdata_fn("get_world_uid", top);
    if (!L)
        return 0;
    std::uint64_t uid = 0;
    if (lua_pcall(L, 0, 1, 0) != 0)
    {
        Msg("![xrRazom] xrr_world_mdata.get_world_uid error: %s", lua_tostring(L, -1));
    }
    else if (lua_isstring(L, -1))
    {
        std::size_t len = 0;
        if (const char* s = lua_tolstring(L, -1, &len); s && len > 0)
        {
            const auto [ptr, ec] = std::from_chars(s, s + len, uid, 16);
            if (ec != std::errc{} || ptr != s + len)
                uid = 0;
        }
    }
    lua_settop(L, top);
    return uid;
}

void set_mdata_world_uid(std::uint64_t uid)
{
    if (!uid)
        return;
    int top = 0;
    lua_State* L = push_world_mdata_fn("set_world_uid", top);
    if (!L)
        return;
    char buf[32]{};
    const auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), uid, 16);
    if (ec == std::errc{})
    {
        lua_pushlstring(L, buf, static_cast<std::size_t>(end - buf));
        if (lua_pcall(L, 1, 0, 0) != 0)
            Msg("![xrRazom] xrr_world_mdata.set_world_uid error: %s", lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

std::uint64_t generate_world_uid()
{
    std::random_device rd;
    std::uint64_t uid = (static_cast<std::uint64_t>(rd()) << 32) | static_cast<std::uint64_t>(rd());
    if (!uid)
        uid = 1;
    return uid;
}

std::uint32_t current_content_world_crc()
{
    if (!pSettings || !pGameIni)
        return 0;
    const auto hello = make_content_hello(*pSettings, *pGameIni, 1, "Host");
    return hello ? hello->world_crc : 0;
}

std::string current_level_name_str()
{
    return (g_pGameLevel && Level().name().c_str()) ? Level().name().c_str() : "";
}

std::size_t reserve_sleeping_peer_ids(
    xrServer& server, const PeerDb& db, std::string_view exclude_nickname)
{
    ServerIdAllocator allocator(server);
    std::size_t reserved = 0;
    for (const std::uint16_t sentinel : wire_sentinel_ids)
    {
        if (allocator.is_free(sentinel) && allocator.reserve(sentinel))
            ++reserved;
    }
    for (const std::uint16_t id : db.all_reserved_item_ids(exclude_nickname))
    {
        if (sleeping_reserved_ids.contains(id))
            continue;
        if (allocator.is_free(id) && allocator.reserve(id))
        {
            sleeping_reserved_ids.insert(id);
            ++reserved;
        }
    }
    if (reserved > 0)
        Msg("[xrRazom] Reserved %zu sleeping peer/sentinel IDs", reserved);
    return reserved;
}

void release_sleeping_peer_ids_for(xrServer& server, std::span<const std::uint16_t> ids)
{
    for (const std::uint16_t id : ids)
    {
        if (sleeping_reserved_ids.erase(id) > 0)
            server.FreeID(id, 0);
    }
}

void clear_sleeping_peer_id_tracking()
{
    sleeping_reserved_ids.clear();
}

void reserve_sleeping_peer_ids_active_server(const PeerDb& db)
{
    if (g_pGameLevel && Level().Server)
        reserve_sleeping_peer_ids(*Level().Server, db);
}

void sync_peer_record_avatar_vertices(PeerRecord& record, std::uint16_t avatar_id)
{
    if (!g_pGameLevel || avatar_id == no_entity_id)
        return;
    if (auto* obj = smart_cast<CGameObject*>(Level().Objects.net_Find(avatar_id)); obj && !obj->getDestroy())
    {
        record.lvid = obj->ai_location().level_vertex_id();
        record.gvid = static_cast<std::uint32_t>(obj->ai_location().game_vertex_id());
    }
}

namespace
{
static_assert(ALife::eHitTypeMax == PeerWound{}.damage.size());
static_assert(eBoostMaxCount == PeerPersonalState::booster_count);
static_assert(sizeof(ACTOR_DEFS::g_quick_use_slots[0]) == 32);

bool capture_personal(CActor& actor, PeerPersonalState& state)
{
    for (std::size_t i = 0; i < state.quick_slots.size(); ++i)
        state.quick_slots[i] = ACTOR_DEFS::g_quick_use_slots[i];
    auto& cond = actor.conditions();
    state.satiety = std::clamp(cond.GetSatiety(), 0.f, 1.f);
    state.radiation = std::clamp(cond.GetRadiation(), 0.f, 1.f);
    state.psy_health = std::clamp(cond.GetPsyHealth(), 0.f, 1.f);
    state.power = std::clamp(cond.GetPower(), 0.f, 1.f);
    state.max_power = std::clamp(cond.GetMaxPower(), 0.1f, 1.f);
    for (auto* wound : cond.wounds())
    {
        if (!wound || wound->GetDestroy())
            continue;
        auto& saved = state.wounds.emplace_back();
        saved.bone = wound->GetBoneNum();
        for (unsigned i = 0; i < saved.damage.size(); ++i)
            saved.damage[i] = wound->TypeSize(static_cast<ALife::EHitType>(i));
    }
    for (const auto& [type, boost] : cond.GetCurBoosterInfluences())
        if (boost.fBoostTime > 0.f && boost.fBoostValue > 0.f)
            state.boosters.push_back({static_cast<std::uint8_t>(type), boost.fBoostTime, boost.fBoostValue});

    int top = 0;
    lua_State* L = push_world_mdata_fn("capture", top, "xrr_peer_state");
    if (!L)
        return false;
    const bool ok = lua_pcall(L, 0, 1, 0) == 0 && lua_type(L, -1) == LUA_TSTRING;
    if (ok)
    {
        std::size_t size = 0;
        const char* data = lua_tolstring(L, -1, &size);
        state.script_state.assign(data, size);
    }
    else
        Msg("![xrRazom] Failed to capture personal script state");
    lua_settop(L, top);
    return ok;
}

bool restore_personal(CActor& actor, const PeerPersonalState& state)
{
    if (!state.script_state.empty())
    {
        int top = 0;
        lua_State* L = push_world_mdata_fn("restore", top, "xrr_peer_state");
        if (!L)
            return false;
        lua_pushlstring(L, state.script_state.data(), state.script_state.size());
        const bool ok = lua_pcall(L, 1, 1, 0) == 0 && lua_toboolean(L, -1);
        lua_settop(L, top);
        if (!ok)
            return false;
    }
    for (std::size_t i = 0; i < state.quick_slots.size(); ++i)
    {
        const auto& slot = state.quick_slots[i];
        xr_strcpy(ACTOR_DEFS::g_quick_use_slots[i],
            !slot.empty() && pSettings->section_exist(slot.c_str()) ? slot.c_str() : "");
    }
    auto& cond = actor.conditions();
    cond.SetSatiety(state.satiety);
    cond.SetRadiation(state.radiation);
    cond.SetPsyHealth(state.psy_health);
    cond.SetMaxPower(state.max_power);
    cond.SetPower(state.power);
    cond.ClearWounds();
    for (const auto& saved : state.wounds)
    {
        // AddWound randomises new hits. Restore the original component sizes exactly.
        auto* wound = xr_new<CWound>(saved.bone);
        for (unsigned i = 0; i < saved.damage.size(); ++i)
            wound->AddHit(saved.damage[i], static_cast<ALife::EHitType>(i));
        cond.m_WoundVector.push_back(wound);
    }
    CEntityCondition::BOOSTER_MAP boosters;
    for (const auto& saved : state.boosters)
    {
        const auto type = static_cast<EBoostParams>(saved.type);
        auto& boost = boosters[type];
        boost.m_type = type;
        boost.fBoostTime = saved.time;
        boost.fBoostValue = saved.value;
    }
    cond.RestorePeerBoosters(boosters);
    return true;
}
}

std::optional<PeerProgress> capture_local_peer_progress()
{
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy())
        return std::nullopt;
    CActor* actor = Actor();
    PeerProgress prog;
    prog.money = static_cast<std::int32_t>(actor->get_money());
    prog.rank = actor->CharacterInfo().Rank().value();
    prog.reputation = actor->CharacterInfo().Reputation().value();
    if (!capture_personal(*actor, prog.personal.emplace()))
        return std::nullopt;
    return prog;
}

bool apply_local_peer_progress(const PeerProgress& progress)
{
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy())
        return false;
    CActor* actor = Actor();
    if (progress.personal && !restore_personal(*actor, *progress.personal))
        return false;
    actor->set_money(static_cast<u32>(std::max<std::int32_t>(0, progress.money)), false);
    actor->SetRank(progress.rank);
    actor->SetReputation(progress.reputation);
    Msg("[xrRazom] Restored peer progress: money=%d rank=%d rep=%d",
        progress.money, progress.rank, progress.reputation);
    return true;
}

std::optional<PeerInventorySnapshot> capture_local_peer_inventory()
{
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy())
        return std::nullopt;
    CActor* actor = Actor();
    PeerInventorySnapshot snap;
    if (const char* comm = *actor->CharacterInfo().Community().id(); comm && comm[0])
        snap.faction = comm;
    if (const char* vis = actor->cNameVisual().c_str(); vis && vis[0])
        snap.visual = vis;

    CInventory& inv = actor->inventory();
    const u16 active = inv.GetActiveSlot();
    snap.active_slot = (active != NO_ACTIVE_SLOT && active <= LAST_SLOT)
        ? static_cast<std::uint8_t>(active) : peer_item_slot_ruck;

    for (CInventoryItem* item : inv.m_all)
    {
        if (!item || item->object().getDestroy())
            continue;
        const char* sect = item->object().cNameSect().c_str();
        if (!sect || !sect[0] || is_bolt_section(sect))
            continue;
        if (snap.items.size() >= max_peer_saved_items)
            break;

        PeerSavedItem saved;
        saved.id = static_cast<std::uint16_t>(item->object().ID());
        saved.section = sect;
        const float cond = item->GetCondition();
        saved.condition = std::isfinite(cond) ? std::clamp(cond, 0.f, 1.f) : 1.f;
        if (inv.InBelt(item))
            saved.slot = peer_item_slot_belt;
        else if (inv.InSlot(item) && item->CurrSlot() != NO_ACTIVE_SLOT && item->CurrSlot() <= LAST_SLOT)
            saved.slot = static_cast<std::uint8_t>(item->CurrSlot());
        else
            saved.slot = peer_item_slot_ruck;

        if (auto* wpn = smart_cast<CWeapon*>(item))
        {
            saved.ammo_elapsed = static_cast<std::uint16_t>(std::max(0, wpn->GetAmmoElapsed()));
            saved.ammo_type = wpn->GetAmmoType();
            saved.addons = wpn->GetAddonsState();
            saved.cur_scope = wpn->m_cur_scope;
        }
        else if (auto* ammo = smart_cast<CWeaponAmmo*>(item))
        {
            saved.ammo_in_box = ammo->m_boxCurr;
        }
        else if (auto* eat = smart_cast<CEatableItem*>(item))
        {
            saved.uses = eat->GetRemainingUses();
        }

        for (const shared_str& upg : item->xrr_upgrades())
        {
            if (upg.size() > 0 && saved.upgrades.size() < max_peer_item_upgrades)
                saved.upgrades.emplace_back(upg.c_str());
        }
        snap.items.push_back(std::move(saved));
    }
    return snap;
}

bool begin_local_peer_inventory_restore(const PeerInventorySnapshot& snapshot, PeerIdLeasePool& leases)
{
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy() || !ai().get_alife() || !Level().Server)
        return false;
    CActor* actor = Actor();
    auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
    xrServer* server = Level().Server;
    ServerIdAllocator allocator(*server);

    if (!snapshot.faction.empty())
    {
        CHARACTER_COMMUNITY comm;
        comm.set(snapshot.faction.c_str());
        if (comm.index() != NO_COMMUNITY_INDEX)
        {
            actor->SetCommunity(comm.index());
            if (auto* se_actor = smart_cast<CSE_ALifeCreatureActor*>(std::as_const(*alife).objects().object(0, true)))
                se_actor->m_community_index = comm.index();
        }
    }
    if (!snapshot.visual.empty() && xr_strcmp(actor->cNameVisual().c_str(), snapshot.visual.c_str()) != 0)
        actor->ChangeVisual(snapshot.visual.c_str());

    // Keep starter items whose ID + section already match a target item; remove everything else (except bolt).
    std::unordered_set<u16> keep_ids;
    for (const auto& target : snapshot.items)
    {
        if (auto* existing = smart_cast<CInventoryItem*>(Level().Objects.net_Find(target.id));
            existing && xr_strcmp(existing->object().cNameSect().c_str(), target.section.c_str()) == 0)
            keep_ids.insert(target.id);
    }
    std::vector<u16> remove_ids;
    CInventory& starter_inv = actor->inventory();
    for (CInventoryItem* item : starter_inv.m_all)
    {
        if (!item || item->object().getDestroy())
            continue;
        if (is_bolt_section(item->object().cNameSect().c_str()))
            continue;
        if (!keep_ids.contains(static_cast<u16>(item->object().ID())))
        {
            if (starter_inv.InSlot(item) || starter_inv.InBelt(item))
                starter_inv.Ruck(item);
            remove_ids.push_back(static_cast<u16>(item->object().ID()));
        }
    }
    for (const u16 rid : remove_ids)
        destroy_server_and_client_entity(rid);

    inv_restore = {};
    inv_restore.active = true;
    inv_restore.complete = false;
    inv_restore.active_slot = snapshot.active_slot;
    inv_restore.elapsed_ms = 0;

    auto* se_actor = std::as_const(*alife).objects().object(0, true);
    const Fvector spawn_pos = se_actor ? se_actor->o_Position : actor->Position();
    const u32 spawn_lvid = se_actor ? se_actor->m_tNodeID : actor->ai_location().level_vertex_id();
    const GameGraph::_GRAPH_ID spawn_gvid = se_actor ? se_actor->m_tGraphID : actor->ai_location().game_vertex_id();

    for (const auto& item : snapshot.items)
    {
        if (!pSettings || !pSettings->section_exist(item.section.c_str()))
            continue;
        if (keep_ids.contains(item.id))
        {
            inv_restore.pending.push_back({item.id, item, false});
            continue;
        }

        u16 spawn_id = no_entity_id;
        if (is_leasable_id(item.id) && leases.holds(item.id) && leases.withdraw(allocator, item.id) &&
            allocator.reserve(item.id))
        {
            spawn_id = item.id;
        }
        else if (is_leasable_id(item.id) && allocator.is_free(item.id) &&
            !std::as_const(*alife).objects().object(item.id, true) && allocator.reserve(item.id))
        {
            spawn_id = item.id;
        }
        else
        {
            const auto drawn = leases.draw(Device.dwFrame);
            if (drawn.id)
                spawn_id = *drawn.id;
        }
        if (spawn_id == no_entity_id)
        {
            Msg("![xrRazom] Skipped restoring peer item '%s' (no free ID)", item.section.c_str());
            continue;
        }

        auto* entity = F_entity_Create(item.section.c_str());
        auto* se = smart_cast<CSE_ALifeDynamicObject*>(entity);
        if (!se || !smart_cast<CSE_ALifeInventoryItem*>(se))
        {
            if (entity)
                F_entity_Destroy(entity);
            server->FreeID(spawn_id, 0);
            continue;
        }

        se->ID = spawn_id;
        se->ID_Parent = 0;
        se->o_Position = spawn_pos;
        se->m_tNodeID = spawn_lvid;
        se->m_tGraphID = spawn_gvid;
        se->m_story_id = INVALID_STORY_ID;
        se->m_flags.set(CSE_ALifeObject::flCanSave, TRUE);
        se->s_flags.set(M_SPAWN_OBJECT_LOCAL, TRUE);
        prefill_server_item_state(*se, item);

        alife->register_object(se, true);
        if (!se->m_bOnline)
            alife->switch_online(se);
        inv_restore.pending.push_back({spawn_id, item, false});
    }

    Msg("[xrRazom] Started peer inventory restore: %zu items (removed %zu starter items)",
        inv_restore.pending.size(), remove_ids.size());
    return inv_restore.pending.size() == snapshot.items.size();
}

bool tick_local_peer_inventory_restore(std::uint32_t dt_ms)
{
    if (!inv_restore.active || inv_restore.complete)
        return true;
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy())
        return false;

    CActor* actor = Actor();
    bool all_done = true;
    for (auto& entry : inv_restore.pending)
    {
        if (entry.applied)
            continue;
        auto* item = smart_cast<CInventoryItem*>(Level().Objects.net_Find(entry.id));
        if (!item || item->object().getDestroy() || item->object().H_Parent() != actor)
        {
            all_done = false;
            continue;
        }
        apply_client_item_state(*item, entry.data);
        entry.applied = true;
    }

    inv_restore.elapsed_ms += dt_ms;
    if (!all_done)
        return false;

    CInventory& inv = actor->inventory();
    auto resolve_entry_item = [&](const PendingRestoreItem& entry) -> CInventoryItem*
    {
        if (!entry.applied)
            return nullptr;
        auto* item = smart_cast<CInventoryItem*>(Level().Objects.net_Find(entry.id));
        if (!item || item->object().getDestroy() || item->object().H_Parent() != actor)
            return nullptr;
        return item;
    };

    // Pass 1: move items meant for ruck out of any slot/belt auto-assigned by Take().
    for (const auto& entry : inv_restore.pending)
    {
        if (entry.data.slot != peer_item_slot_ruck)
            continue;
        if (CInventoryItem* item = resolve_entry_item(entry);
            item && (inv.InSlot(item) || inv.InBelt(item)))
            inv.Ruck(item);
    }

    // Pass 2: equip outfit first so helmet/backpack slot rules see GetOutfit() and visual updates.
    for (const auto& entry : inv_restore.pending)
    {
        if (entry.data.slot != OUTFIT_SLOT)
            continue;
        if (CInventoryItem* item = resolve_entry_item(entry))
            place_item_in_slot_clean(inv, OUTFIT_SLOT, *item);
    }

    // Pass 3: equip all remaining slotted items.
    for (const auto& entry : inv_restore.pending)
    {
        if (!is_valid_restore_slot(entry.data.slot) || entry.data.slot == OUTFIT_SLOT)
            continue;
        if (CInventoryItem* item = resolve_entry_item(entry))
            place_item_in_slot_clean(inv, static_cast<u16>(entry.data.slot), *item);
    }

    // Pass 4: place belt items.
    for (const auto& entry : inv_restore.pending)
    {
        if (entry.data.slot != peer_item_slot_belt)
            continue;
        if (CInventoryItem* item = resolve_entry_item(entry); item && !inv.InBelt(item))
            inv.Belt(item, true);
    }

    // Pass 5: restore active slot.
    if (is_valid_restore_slot(inv_restore.active_slot))
    {
        const u16 slot = static_cast<u16>(inv_restore.active_slot);
        if (inv.ItemFromSlot(slot))
            inv.Activate(slot);
    }
    else if (inv_restore.active_slot == peer_item_slot_ruck && inv.GetActiveSlot() != NO_ACTIVE_SLOT)
    {
        inv.Activate(NO_ACTIVE_SLOT);
    }
    inv.Update();

    std::size_t applied_count = 0;
    for (const auto& entry : inv_restore.pending)
        if (entry.applied)
            ++applied_count;
    Msg("[xrRazom] Peer inventory restore finished: %zu/%zu items applied (%u ms)",
        applied_count, inv_restore.pending.size(), inv_restore.elapsed_ms);
    inv_restore.complete = true;
    inv_restore.active = false;
    return true;
}

void reset_local_peer_inventory_restore()
{
    inv_restore = {};
}

const char* peer_inventory_restore_status()
{
    if (!inv_restore.active)
        return inv_restore.complete ? "done" : "idle";
    return "restoring";
}

std::optional<LoadLevelTarget> make_returning_peer_spawn_target(const PeerRecord& record)
{
    if (!g_pGameLevel || !ai().get_game_graph() || !ai().get_level_graph())
        return std::nullopt;
    if (record.level_name.empty() || record.level_name != Level().name().c_str())
        return std::nullopt;
    const auto& gg = ai().game_graph();
    const auto& lg = ai().level_graph();
    if (record.gvid >= gg.header().vertex_count())
        return std::nullopt;
    if (gg.vertex(static_cast<GameGraph::_GRAPH_ID>(record.gvid))->level_id() != lg.level_id())
        return std::nullopt;
    if (!lg.valid_vertex_id(record.lvid))
        return std::nullopt;
    if (!std::isfinite(record.pos.x) || !std::isfinite(record.pos.y) || !std::isfinite(record.pos.z) ||
        !std::isfinite(record.yaw))
        return std::nullopt;

    return LoadLevelTarget{
        .level_name = record.level_name,
        .lvid = record.lvid,
        .gvid = record.gvid,
        .x = record.pos.x,
        .y = record.pos.y,
        .z = record.pos.z,
        .yaw = record.yaw,
        .kind = load_level_transition,
    };
}

namespace
{
constexpr bool keep_pda_on_respawn = true;
constexpr bool keep_quest_items_on_respawn = true;
constexpr bool grant_fallback_pm_if_no_pistol = true;
constexpr const char* fallback_pistol_section = "wpn_pm";

bool is_pda_section(const char* section)
{
    if (!pSettings || !section || !section[0] || !pSettings->section_exist(section))
        return false;
    if (pSettings->line_exist(section, "slot") && pSettings->r_s32(section, "slot") == PDA_SLOT - 1)
        return true;
    if (pSettings->line_exist(section, "class"))
    {
        const char* cls = pSettings->r_string(section, "class");
        if (cls && xr_strcmp(cls, "S_PDA") == 0)
            return true;
    }
    return false;
}

bool is_quest_section(const char* section)
{
    return pSettings && section && section[0] && pSettings->section_exist(section) &&
        pSettings->line_exist(section, "quest_item") && pSettings->r_bool(section, "quest_item");
}
} // namespace

bool is_pistol_section(const char* section)
{
    if (!pSettings || !section || !section[0] || !pSettings->section_exist(section))
        return false;
    if (pSettings->line_exist(section, "kind"))
        return xr_strcmp(pSettings->r_string(section, "kind"), "w_pistol") == 0;
    const int slot = READ_IF_EXISTS(pSettings, r_s32, section, "slot", -1);
    const int anim_slot = READ_IF_EXISTS(pSettings, r_s32, section, "animation_slot", -1);
    return slot == 1 && anim_slot == 1;
}

bool equip_local_pistol_if_holstered()
{
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy() || !Actor()->g_Alive())
        return false;
    CInventory& inv = Actor()->inventory();
    if (inv.GetActiveSlot() != NO_ACTIVE_SLOT)
        return false;

    auto is_pistol_item = [](const CInventoryItem* item) -> bool
    {
        if (!item || item->object().getDestroy())
            return false;
        if (smart_cast<const CWeaponPistol*>(item) != nullptr)
            return true;
        return is_pistol_section(item->object().cNameSect().c_str());
    };

    CInventoryItem* found = nullptr;
    if (PIItem slot2 = inv.ItemFromSlot(INV_SLOT_2); is_pistol_item(slot2))
        found = slot2;
    else if (PIItem slot3 = inv.ItemFromSlot(INV_SLOT_3); is_pistol_item(slot3))
        found = slot3;
    else
    {
        for (CInventoryItem* item : inv.m_all)
        {
            if (is_pistol_item(item))
            {
                found = item;
                break;
            }
        }
    }
    if (!found)
        return false;
    if (inv.ItemFromSlot(INV_SLOT_2) != found)
        inv.Slot(INV_SLOT_2, found, true, true);
    inv.Activate(INV_SLOT_2);
    inv.Update();
    return true;
}

void strip_local_inventory_to_pistol(PeerIdLeasePool* guest_leases)
{
    if (!g_pGameLevel || !Actor() || Actor()->getDestroy())
        return;

    CActor* actor = Actor();
    CInventory& inv = actor->inventory();

    auto is_pistol_item = [](const CInventoryItem* item) -> bool
    {
        if (!item || item->object().getDestroy())
            return false;
        if (smart_cast<const CWeaponPistol*>(item) != nullptr)
            return true;
        return is_pistol_section(item->object().cNameSect().c_str());
    };

    CInventoryItem* keep_pistol = nullptr;
    if (PIItem slot2 = inv.ItemFromSlot(INV_SLOT_2); is_pistol_item(slot2))
        keep_pistol = slot2;
    else if (PIItem slot3 = inv.ItemFromSlot(INV_SLOT_3); is_pistol_item(slot3))
        keep_pistol = slot3;
    else
    {
        for (CInventoryItem* item : inv.m_all)
        {
            if (is_pistol_item(item))
            {
                keep_pistol = item;
                break;
            }
        }
    }

    std::vector<CInventoryItem*> to_remove;
    to_remove.reserve(inv.m_all.size());
    for (CInventoryItem* item : inv.m_all)
    {
        if (!item || item->object().getDestroy())
            continue;
        if (item == keep_pistol)
            continue;
        const char* sect = item->object().cNameSect().c_str();
        if (is_bolt_section(sect) || item->CurrSlot() == BOLT_SLOT)
            continue;
        if (keep_pda_on_respawn && (smart_cast<CPda*>(item) != nullptr || item->CurrSlot() == PDA_SLOT))
            continue;
        if (keep_quest_items_on_respawn && (item->IsQuestItem() || is_quest_section(sect)))
            continue;
        to_remove.push_back(item);
    }

    for (CInventoryItem* item : to_remove)
    {
        if (inv.InSlot(item) || inv.InBelt(item))
            inv.Ruck(item);
        const u16 id = static_cast<u16>(item->object().ID());
        if (guest_leases != nullptr)
            suppress_guest_drop_for_destroy(id);
        destroy_server_and_client_entity(id);
    }

    for (std::size_t i = 0; i < 4; ++i)
        xr_strcpy(ACTOR_DEFS::g_quick_use_slots[i], "");

    if (keep_pistol)
    {
        if (inv.ItemFromSlot(INV_SLOT_2) != keep_pistol)
            inv.Slot(INV_SLOT_2, keep_pistol, true, true);
        inv.Activate(INV_SLOT_2);
    }
    else if (grant_fallback_pm_if_no_pistol && pSettings && pSettings->section_exist(fallback_pistol_section) &&
             ai().get_alife())
    {
        auto* alife = const_cast<CALifeSimulator*>(ai().get_alife());
        auto* se_actor = std::as_const(*alife).objects().object(0, true);
        const Fvector spawn_pos = se_actor ? se_actor->o_Position : actor->Position();
        const u32 spawn_lvid = se_actor ? se_actor->m_tNodeID : actor->ai_location().level_vertex_id();
        const GameGraph::_GRAPH_ID spawn_gvid = se_actor ? se_actor->m_tGraphID : actor->ai_location().game_vertex_id();

        if (!se_actor || !se_actor->m_bOnline)
        {
            alife->spawn_item(fallback_pistol_section, spawn_pos, spawn_lvid, spawn_gvid, 0, true);
        }
        else if (CSE_Abstract* item = alife->spawn_item(
                     fallback_pistol_section, spawn_pos, spawn_lvid, spawn_gvid, 0, false))
        {
            NET_Packet packet;
            packet.w_begin(M_SPAWN);
            packet.w_stringZ(fallback_pistol_section);
            item->Spawn_Write(packet, FALSE);
            alife->server().FreeID(item->ID, 0);
            F_entity_Destroy(item);

            ClientID clientID;
            clientID.set(0xffff);
            u16 dummy = 0;
            packet.r_begin(dummy);
            alife->server().Process_spawn(packet, clientID);
        }
    }

    inv.Update();
}

void strip_peer_record_to_pistol(PeerRecord& record)
{
    std::optional<std::size_t> keep_pistol_idx;
    for (std::size_t i = 0; i < record.items.size(); ++i)
    {
        if (is_pistol_section(record.items[i].section.c_str()))
        {
            if (record.items[i].slot == INV_SLOT_2)
            {
                keep_pistol_idx = i;
                break;
            }
            if (!keep_pistol_idx)
                keep_pistol_idx = i;
        }
    }

    std::vector<PeerSavedItem> kept;
    kept.reserve(4);
    for (std::size_t i = 0; i < record.items.size(); ++i)
    {
        const auto& item = record.items[i];
        const char* sect = item.section.c_str();
        const bool keep =
            (keep_pistol_idx && i == *keep_pistol_idx) ||
            (keep_pda_on_respawn && is_pda_section(sect)) ||
            (keep_quest_items_on_respawn && is_quest_section(sect));
        if (!keep)
            continue;
        PeerSavedItem copy = item;
        if (keep_pistol_idx && i == *keep_pistol_idx)
            copy.slot = INV_SLOT_2;
        kept.push_back(std::move(copy));
    }

    record.items = std::move(kept);
    record.active_slot = keep_pistol_idx ? static_cast<std::uint8_t>(INV_SLOT_2) : peer_item_slot_ruck;
    record.visual.clear();
    record.health = 1.f;
    if (record.progress.personal)
    {
        auto& p = *record.progress.personal;
        p.quick_slots = {};
        p.wounds.clear();
        p.boosters.clear();
        p.radiation = 0.f;
        p.psy_health = 1.f;
        p.power = 1.f;
        p.max_power = 1.f;
        p.satiety = std::max(p.satiety, 0.7f);
    }
}
}
