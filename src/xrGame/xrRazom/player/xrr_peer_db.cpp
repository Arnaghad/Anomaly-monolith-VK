#include "xrr_peer_db.h"
#include "../net/xrr_messages.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_set>

namespace xrr
{
namespace
{
constexpr std::size_t peer_db_header_size = 24;
constexpr std::size_t max_section_len = 128;
constexpr std::size_t max_upgrade_len = 128;
constexpr std::size_t max_visual_len = 256;
constexpr std::size_t max_level_len = 128;
constexpr std::size_t max_faction_len = 64;

constexpr std::array<std::uint32_t, 256> make_crc32_table()
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        std::uint32_t c = i;
        for (int b = 0; b < 8; ++b)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        table[i] = c;
    }
    return table;
}

constexpr auto crc32_table = make_crc32_table();

std::uint32_t peer_db_crc32(std::span<const std::uint8_t> bytes)
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const std::uint8_t byte : bytes)
        crc = crc32_table[(crc ^ byte) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

bool valid_text_len(std::string_view text, std::size_t max_len, bool allow_empty)
{
    return (allow_empty || !text.empty()) && text.size() <= max_len && text.find('\0') == std::string_view::npos;
}

void write_saved_item(WireWriter& writer, const PeerSavedItem& item)
{
    writer.u16(item.id);
    writer.string(item.section);
    writer.f32(std::isfinite(item.condition) ? std::clamp(item.condition, 0.f, 1.f) : 1.f);
    writer.u8(item.slot);
    writer.u16(item.ammo_elapsed);
    writer.u8(item.ammo_type);
    writer.u8(item.addons);
    writer.u8(item.cur_scope);
    writer.u16(item.ammo_in_box);
    writer.u8(item.uses);
    writer.u16(static_cast<std::uint16_t>(item.upgrades.size()));
    for (const auto& upg : item.upgrades)
        writer.string(upg);
}

bool read_saved_item(WireReader& reader, PeerSavedItem& item)
{
    item.id = reader.u16();
    item.section = reader.string();
    item.condition = reader.f32();
    item.slot = reader.u8();
    item.ammo_elapsed = reader.u16();
    item.ammo_type = reader.u8();
    item.addons = reader.u8();
    item.cur_scope = reader.u8();
    item.ammo_in_box = reader.u16();
    item.uses = reader.u8();
    const auto upg_count = reader.u16();
    if (!reader.good() || !valid_text_len(item.section, max_section_len, false) ||
        !std::isfinite(item.condition) || item.condition < 0.f || item.condition > 1.f ||
        upg_count > max_peer_item_upgrades)
        return false;
    item.upgrades.clear();
    item.upgrades.reserve(upg_count);
    for (std::uint16_t i = 0; i < upg_count; ++i)
    {
        const auto upg = reader.string();
        if (!reader.good() || !valid_text_len(upg, max_upgrade_len, false))
            return false;
        item.upgrades.emplace_back(upg);
    }
    return true;
}

bool valid_inventory_snapshot(const PeerInventorySnapshot& snap)
{
    if (!valid_text_len(snap.faction, max_faction_len, true) ||
        !valid_text_len(snap.visual, max_visual_len, true) ||
        snap.items.size() > max_peer_saved_items)
        return false;
    for (const auto& item : snap.items)
    {
        if (!valid_text_len(item.section, max_section_len, false) ||
            !std::isfinite(item.condition) || item.condition < 0.f || item.condition > 1.f ||
            item.upgrades.size() > max_peer_item_upgrades)
            return false;
        for (const auto& upg : item.upgrades)
            if (!valid_text_len(upg, max_upgrade_len, false))
                return false;
    }
    return true;
}

void write_inventory_body(WireWriter& writer, const PeerInventorySnapshot& snap)
{
    writer.string(snap.faction);
    writer.string(snap.visual);
    writer.u8(snap.active_slot);
    writer.u16(static_cast<std::uint16_t>(snap.items.size()));
    for (const auto& item : snap.items)
        write_saved_item(writer, item);
}

bool read_inventory_body(WireReader& reader, PeerInventorySnapshot& snap)
{
    snap.faction = reader.string();
    snap.visual = reader.string();
    snap.active_slot = reader.u8();
    const auto item_count = reader.u16();
    if (!reader.good() || !valid_text_len(snap.faction, max_faction_len, true) ||
        !valid_text_len(snap.visual, max_visual_len, true) ||
        item_count > max_peer_saved_items)
        return false;
    snap.items.clear();
    snap.items.reserve(item_count);
    for (std::uint16_t i = 0; i < item_count; ++i)
    {
        PeerSavedItem item;
        if (!read_saved_item(reader, item))
            return false;
        snap.items.push_back(std::move(item));
    }
    return true;
}

bool valid_personal(const PeerPersonalState& state)
{
    const auto unit = [](float v) { return v >= 0.f && v <= 1.f; };
    if (!unit(state.satiety) || !unit(state.radiation) || !unit(state.psy_health) ||
        !unit(state.power) || !unit(state.max_power) || state.max_power < 0.1f ||
        !valid_text_len(state.script_state, PeerPersonalState::max_script_size, true) ||
        state.wounds.size() > 65 || state.boosters.size() > state.booster_count)
        return false;
    for (const auto& slot : state.quick_slots)
        if (!valid_text_len(slot, 31, true) || slot.find_first_of("\r\n") != std::string::npos)
            return false;
    std::array<bool, 65> bones{};
    for (const auto& wound : state.wounds)
    {
        const auto bone = wound.bone == 0xffff ? 64 : wound.bone;
        if ((wound.bone >= 64 && wound.bone != 0xffff) || std::exchange(bones[bone], true))
            return false;
        for (const float v : wound.damage)
            if (!(v >= 0.f && v <= 10.f))
                return false;
    }
    std::array<bool, PeerPersonalState::booster_count> types{};
    for (const auto& b : state.boosters)
        if (b.type >= types.size() || std::exchange(types[b.type], true) ||
            !(b.time > 0.f && b.time <= 604800.f && b.value > 0.f && b.value <= 10000.f))
            return false;
    return true;
}

void write_personal(WireWriter& out, const std::optional<PeerPersonalState>& personal)
{
    out.u8(personal.has_value());
    if (!personal)
        return;
    const auto& s = *personal;
    for (const auto& slot : s.quick_slots)
        out.string(slot);
    out.f32(s.satiety);
    out.f32(s.radiation);
    out.f32(s.psy_health);
    out.f32(s.power);
    out.f32(s.max_power);
    out.u8(static_cast<std::uint8_t>(s.wounds.size()));
    for (const auto& wound : s.wounds)
    {
        out.u16(wound.bone);
        for (float v : wound.damage)
            out.f32(v);
    }
    out.u8(static_cast<std::uint8_t>(s.boosters.size()));
    for (const auto& b : s.boosters)
    {
        out.u8(b.type);
        out.f32(b.time);
        out.f32(b.value);
    }
    out.string(s.script_state);
}

bool read_personal(WireReader& in, std::optional<PeerPersonalState>& personal)
{
    const auto present = in.u8();
    if (!in.good() || present > 1)
        return false;
    if (!present)
        return true;
    auto& s = personal.emplace();
    for (auto& slot : s.quick_slots)
        slot = in.string();
    s.satiety = in.f32();
    s.radiation = in.f32();
    s.psy_health = in.f32();
    s.power = in.f32();
    s.max_power = in.f32();
    const auto wound_count = in.u8();
    if (!in.good() || wound_count > 65)
        return false;
    s.wounds.resize(wound_count);
    for (auto& wound : s.wounds)
    {
        wound.bone = in.u16();
        for (auto& v : wound.damage)
            v = in.f32();
    }
    const auto booster_count = in.u8();
    if (!in.good() || booster_count > s.booster_count)
        return false;
    s.boosters.resize(booster_count);
    for (auto& b : s.boosters)
    {
        b.type = in.u8();
        b.time = in.f32();
        b.value = in.f32();
    }
    s.script_state = in.string();
    return in.good() && valid_personal(s);
}

bool valid_claimed_rewards(const std::vector<std::string>& keys)
{
    if (keys.size() > max_peer_claimed_rewards)
        return false;
    std::unordered_set<std::string_view> seen;
    seen.reserve(keys.size());
    for (const auto& key : keys)
    {
        if (!valid_text_len(key, max_peer_reward_key_len, false) || !seen.insert(key).second)
            return false;
    }
    return true;
}

void write_claimed_rewards(WireWriter& out, const std::vector<std::string>& keys, bool always_write_count)
{
    if (!always_write_count && keys.empty())
        return;
    out.u16(static_cast<std::uint16_t>(keys.size()));
    for (const auto& key : keys)
        out.string(key);
}

bool read_claimed_rewards(WireReader& in, std::vector<std::string>& keys, bool allow_empty_count)
{
    const auto count = in.u16();
    if (!in.good() || count > max_peer_claimed_rewards || (!allow_empty_count && count == 0))
        return false;
    keys.clear();
    keys.reserve(count);
    std::unordered_set<std::string> seen;
    seen.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        const auto key = in.string();
        if (!in.good() || !valid_text_len(key, max_peer_reward_key_len, false))
            return false;
        std::string key_str(key);
        if (!seen.insert(key_str).second)
            return false;
        keys.push_back(std::move(key_str));
    }
    return true;
}

bool valid_record(const PeerRecord& rec)
{
    if ((rec.progress.personal && !valid_personal(*rec.progress.personal)) ||
        !valid_claimed_rewards(rec.progress.claimed_rewards) ||
        !valid_peer_nickname(rec.nickname) ||
        !valid_text_len(rec.faction, max_faction_len, true) ||
        !valid_text_len(rec.visual, max_visual_len, true) ||
        !valid_text_len(rec.level_name, max_level_len, true) ||
        !std::isfinite(rec.pos.x) || !std::isfinite(rec.pos.y) || !std::isfinite(rec.pos.z) ||
        !std::isfinite(rec.yaw) || !std::isfinite(rec.health) || rec.health < 0.f ||
        rec.items.size() > max_peer_saved_items)
        return false;
    for (const auto& item : rec.items)
    {
        if (!valid_text_len(item.section, max_section_len, false) ||
            !std::isfinite(item.condition) || item.condition < 0.f || item.condition > 1.f ||
            item.upgrades.size() > max_peer_item_upgrades)
            return false;
        for (const auto& upg : item.upgrades)
            if (!valid_text_len(upg, max_upgrade_len, false))
                return false;
    }
    return true;
}
}

std::string normalize_peer_key(std::string_view name)
{
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size();)
    {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c >= 'A' && c <= 'Z')
        {
            out.push_back(static_cast<char>(c + ('a' - 'A')));
            ++i;
            continue;
        }
        if (i + 1 < name.size())
        {
            const auto n = static_cast<unsigned char>(name[i + 1]);
            // UTF-8 Cyrillic uppercase block: А-П (D0 90..9F) -> а-п (D0 B0..BF)
            if (c == 0xD0 && n >= 0x90 && n <= 0x9F)
            {
                out.push_back(static_cast<char>(0xD0));
                out.push_back(static_cast<char>(n + 0x20));
                i += 2;
                continue;
            }
            // UTF-8 Cyrillic uppercase block: Р-Я (D0 A0..AF) -> р-я (D1 80..8F)
            if (c == 0xD0 && n >= 0xA0 && n <= 0xAF)
            {
                out.push_back(static_cast<char>(0xD1));
                out.push_back(static_cast<char>(n - 0x20));
                i += 2;
                continue;
            }
            // Ё (D0 81) -> ё (D1 91), Є (D0 84) -> є (D1 94), І (D0 86) -> і (D1 96), Ї (D0 87) -> ї (D1 97)
            if (c == 0xD0 && (n == 0x81 || n == 0x84 || n == 0x86 || n == 0x87))
            {
                out.push_back(static_cast<char>(0xD1));
                out.push_back(static_cast<char>(n + 0x10));
                i += 2;
                continue;
            }
            // Ґ (D2 90) -> ґ (D2 91)
            if (c == 0xD2 && n == 0x90)
            {
                out.push_back(static_cast<char>(0xD2));
                out.push_back(static_cast<char>(0x91));
                i += 2;
                continue;
            }
        }
        out.push_back(static_cast<char>(c));
        ++i;
    }
    return out;
}

bool valid_peer_nickname(std::string_view name)
{
    if (name.empty() || name.size() > 63)
        return false;
    if (name.front() == ' ' || name.back() == ' ')
        return false;
    for (const unsigned char c : name)
    {
        if (c < 0x20 || c == '%' || c == '"')
            return false;
    }
    return true;
}

PeerInventorySnapshot snapshot_from_record(const PeerRecord& record)
{
    return PeerInventorySnapshot{
        .faction = record.faction,
        .visual = record.visual,
        .active_slot = record.active_slot,
        .items = record.items,
    };
}

void PeerDb::clear()
{
    world_uid_ = 0;
    world_crc_ = 0;
    records_.clear();
}

const PeerRecord* PeerDb::find(std::string_view nickname) const
{
    const auto key = normalize_peer_key(nickname);
    for (const auto& rec : records_)
    {
        if (normalize_peer_key(rec.nickname) == key)
            return &rec;
    }
    return nullptr;
}

PeerRecord* PeerDb::find(std::string_view nickname)
{
    const auto key = normalize_peer_key(nickname);
    for (auto& rec : records_)
    {
        if (normalize_peer_key(rec.nickname) == key)
            return &rec;
    }
    return nullptr;
}

const PeerRecord* PeerDb::find_by_id(std::uint64_t player_id) const
{
    if (player_id == 0)
        return nullptr;
    for (const auto& rec : records_)
    {
        if (rec.last_player_id == player_id)
            return &rec;
    }
    return nullptr;
}

PeerRecord* PeerDb::find_by_id(std::uint64_t player_id)
{
    if (player_id == 0)
        return nullptr;
    for (auto& rec : records_)
    {
        if (rec.last_player_id == player_id)
            return &rec;
    }
    return nullptr;
}

const PeerRecord* PeerDb::find_for_peer(std::uint64_t player_id, std::string_view nickname) const
{
    if (const auto* by_id = find_by_id(player_id))
        return by_id;
    if (nickname.empty())
        return nullptr;
    const auto key = normalize_peer_key(nickname);
    for (const auto& rec : records_)
    {
        if (normalize_peer_key(rec.nickname) != key)
            continue;
        if (is_steam_player_id(player_id) && is_steam_player_id(rec.last_player_id) &&
            rec.last_player_id != player_id)
            continue;
        return &rec;
    }
    return nullptr;
}

PeerRecord* PeerDb::find_for_peer(std::uint64_t player_id, std::string_view nickname)
{
    if (auto* by_id = find_by_id(player_id))
        return by_id;
    if (nickname.empty())
        return nullptr;
    const auto key = normalize_peer_key(nickname);
    for (auto& rec : records_)
    {
        if (normalize_peer_key(rec.nickname) != key)
            continue;
        if (is_steam_player_id(player_id) && is_steam_player_id(rec.last_player_id) &&
            rec.last_player_id != player_id)
            continue;
        return &rec;
    }
    return nullptr;
}

bool PeerDb::upsert(PeerRecord record)
{
    if (!valid_record(record))
        return false;
    if (auto* existing = find_for_peer(record.last_player_id, record.nickname))
    {
        *existing = std::move(record);
        return true;
    }
    if (records_.size() >= max_peer_db_records)
        return false;
    records_.push_back(std::move(record));
    return true;
}

std::expected<void, const char*> PeerDb::rename(
    std::string_view old_name, std::string_view new_name, std::string_view host_name)
{
    return rename_by_id(0, old_name, new_name, host_name);
}

std::expected<void, const char*> PeerDb::rename_by_id(
    std::uint64_t player_id, std::string_view old_name, std::string_view new_name, std::string_view host_name)
{
    if (!valid_peer_nickname(new_name))
        return std::unexpected("Invalid nickname");
    const auto new_key = normalize_peer_key(new_name);
    if (!host_name.empty() && new_key == normalize_peer_key(host_name))
        return std::unexpected("Nickname matches the host");
    PeerRecord* target = find_for_peer(player_id, old_name);
    if (!target)
        return std::unexpected("Peer record not found");
    for (const auto& other : records_)
    {
        if (&other != target && normalize_peer_key(other.nickname) == new_key)
            return std::unexpected("Nickname is already in use");
    }
    target->nickname = std::string(new_name);
    if (player_id != 0)
        target->last_player_id = player_id;
    return {};
}

std::vector<std::uint16_t> PeerDb::all_reserved_item_ids(std::string_view exclude_nickname) const
{
    const auto exclude_key = exclude_nickname.empty() ? std::string{} : normalize_peer_key(exclude_nickname);
    std::vector<std::uint16_t> ids;
    std::unordered_set<std::uint16_t> seen;
    for (const auto& rec : records_)
    {
        if (!exclude_key.empty() && normalize_peer_key(rec.nickname) == exclude_key)
            continue;
        for (const auto& item : rec.items)
        {
            if (item.id != 0 && item.id < 0xFFFC && seen.insert(item.id).second)
                ids.push_back(item.id);
        }
    }
    return ids;
}

WireBytes encode_peer_progress(const PeerProgress& progress)
{
    if ((progress.personal && !valid_personal(*progress.personal)) ||
        !valid_claimed_rewards(progress.claimed_rewards))
        return {};
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_PROGRESS));
    writer.s32(progress.money);
    writer.s32(progress.rank);
    writer.s32(progress.reputation);
    write_personal(writer, progress.personal);
    write_claimed_rewards(writer, progress.claimed_rewards, false);
    if (!writer.good())
        return {};
    return std::move(writer).take();
}

std::expected<PeerProgress, const char*> decode_peer_progress(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_PROGRESS))
        return std::unexpected("Expected PEER_PROGRESS packet");
    PeerProgress progress;
    progress.money = reader.s32();
    progress.rank = reader.s32();
    progress.reputation = reader.s32();
    if (!read_personal(reader, progress.personal))
        return std::unexpected("Invalid PEER_PROGRESS packet");
    if (reader.remaining() > 0 && !read_claimed_rewards(reader, progress.claimed_rewards, false))
        return std::unexpected("Invalid PEER_PROGRESS claimed rewards");
    if (!reader.finished())
        return std::unexpected("Invalid PEER_PROGRESS packet");
    return progress;
}

std::expected<WireBytes, const char*> encode_player_inventory(const PeerInventorySnapshot& snapshot)
{
    if (!valid_inventory_snapshot(snapshot))
        return std::unexpected("Invalid PLAYER_INVENTORY snapshot");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_INVENTORY));
    write_inventory_body(writer, snapshot);
    if (!writer.good())
        return std::unexpected("PLAYER_INVENTORY exceeds wire limit");
    return std::move(writer).take();
}

std::expected<PeerInventorySnapshot, const char*> decode_player_inventory(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_INVENTORY))
        return std::unexpected("Expected PLAYER_INVENTORY packet");
    PeerInventorySnapshot snap;
    if (!read_inventory_body(reader, snap) || !reader.finished())
        return std::unexpected("Invalid PLAYER_INVENTORY packet");
    return snap;
}

WireBytes encode_request_inventory()
{
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::REQUEST_INVENTORY));
    return std::move(writer).take();
}

bool decode_request_inventory(std::span<const std::uint8_t> packet)
{
    return packet.size() == 1 && packet[0] == static_cast<std::uint8_t>(MessageType::REQUEST_INVENTORY);
}

std::expected<WireBytes, const char*> encode_peer_inventory_restore(const PeerInventorySnapshot& snapshot)
{
    if (!valid_inventory_snapshot(snapshot))
        return std::unexpected("Invalid peer inventory restore snapshot");
    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PEER_VAR));
    writer.string(peer_var_inventory_restore_key);
    write_inventory_body(writer, snapshot);
    if (!writer.good())
        return std::unexpected("Peer inventory restore exceeds wire limit");
    return std::move(writer).take();
}

std::expected<PeerInventorySnapshot, const char*> decode_peer_inventory_restore(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PEER_VAR))
        return std::unexpected("Expected PEER_VAR packet");
    if (reader.string() != peer_var_inventory_restore_key)
        return std::unexpected("Unexpected PEER_VAR key");
    PeerInventorySnapshot snap;
    if (!read_inventory_body(reader, snap) || !reader.finished())
        return std::unexpected("Invalid peer inventory restore payload");
    return snap;
}

std::expected<WireBytes, const char*> encode_player_name_change(const PlayerNameChange& change)
{
    if (static_cast<std::uint8_t>(change.kind) > static_cast<std::uint8_t>(NameChangeKind::reject))
        return std::unexpected("Invalid PLAYER_NAME_CHANGE kind");
    if (change.kind == NameChangeKind::reject)
    {
        if (!valid_text_len(change.name, 128, false))
            return std::unexpected("Invalid PLAYER_NAME_CHANGE reject reason");
    }
    else if (!valid_peer_nickname(change.name))
        return std::unexpected("Invalid PLAYER_NAME_CHANGE nickname");

    WireWriter writer;
    writer.u8(static_cast<std::uint8_t>(MessageType::PLAYER_NAME_CHANGE));
    writer.u8(static_cast<std::uint8_t>(change.kind));
    writer.string(change.name);
    if (!writer.good())
        return std::unexpected("PLAYER_NAME_CHANGE exceeds wire limit");
    return std::move(writer).take();
}

std::expected<PlayerNameChange, const char*> decode_player_name_change(std::span<const std::uint8_t> packet)
{
    WireReader reader(packet);
    if (reader.u8() != static_cast<std::uint8_t>(MessageType::PLAYER_NAME_CHANGE))
        return std::unexpected("Expected PLAYER_NAME_CHANGE packet");
    const auto raw_kind = reader.u8();
    const auto name = reader.string();
    if (!reader.finished() || raw_kind > static_cast<std::uint8_t>(NameChangeKind::reject))
        return std::unexpected("Invalid PLAYER_NAME_CHANGE packet");
    const auto kind = static_cast<NameChangeKind>(raw_kind);
    if (kind == NameChangeKind::reject)
    {
        if (!valid_text_len(name, 128, false))
            return std::unexpected("Invalid PLAYER_NAME_CHANGE reject reason");
    }
    else if (!valid_peer_nickname(name))
        return std::unexpected("Invalid PLAYER_NAME_CHANGE nickname");
    return PlayerNameChange{kind, std::string(name)};
}

std::expected<WireBytes, const char*> encode_peer_db(const PeerDb& db)
{
    WireWriter payload(max_peer_db_file_size - peer_db_header_size);
    const auto& records = db.records();
    if (records.size() > max_peer_db_records)
        return std::unexpected("PeerDb exceeds record limit");
    payload.u32(static_cast<std::uint32_t>(records.size()));
    for (const auto& rec : records)
    {
        if (!valid_record(rec))
            return std::unexpected("PeerDb contains invalid record");
        payload.string(rec.nickname);
        payload.u64(rec.last_player_id);
        payload.string(rec.faction);
        payload.string(rec.visual);
        payload.string(rec.level_name);
        payload.u32(rec.lvid);
        payload.u32(rec.gvid);
        payload.f32(rec.pos.x);
        payload.f32(rec.pos.y);
        payload.f32(rec.pos.z);
        payload.f32(rec.yaw);
        payload.f32(rec.health);
        payload.s32(rec.progress.money);
        payload.s32(rec.progress.rank);
        payload.s32(rec.progress.reputation);
        write_personal(payload, rec.progress.personal);
        write_claimed_rewards(payload, rec.progress.claimed_rewards, true);
        payload.u8(rec.active_slot);
        payload.u16(static_cast<std::uint16_t>(rec.items.size()));
        for (const auto& item : rec.items)
            write_saved_item(payload, item);
        if (!payload.good())
            return std::unexpected("PeerDb exceeds file size limit");
    }
    const auto body = std::move(payload).take();
    const std::uint32_t crc = peer_db_crc32(body);

    WireWriter file(peer_db_header_size + body.size());
    file.u32(peer_db_magic);
    file.u32(peer_db_version);
    file.u64(db.world_uid());
    file.u32(db.world_crc());
    file.u32(crc);
    file.bytes(body);
    if (!file.good())
        return std::unexpected("PeerDb header write failed");
    return std::move(file).take();
}

std::expected<PeerDb, const char*> decode_peer_db(
    std::span<const std::uint8_t> bytes, std::uint64_t expected_world_uid, std::uint32_t expected_world_crc)
{
    if (bytes.size() < peer_db_header_size || bytes.size() > max_peer_db_file_size)
        return std::unexpected("PeerDb file size is invalid");

    WireReader header(bytes.first(peer_db_header_size));
    const std::uint32_t magic = header.u32();
    const std::uint32_t version = header.u32();
    const std::uint64_t world_uid = header.u64();
    const std::uint32_t world_crc = header.u32();
    const std::uint32_t expected_crc = header.u32();
    if (!header.finished() || magic != peer_db_magic)
        return std::unexpected("PeerDb magic mismatch");
    if (version != 20 && version != 21 && version != peer_db_version)
        return std::unexpected("PeerDb version mismatch");

    const auto payload = bytes.subspan(peer_db_header_size);
    if (peer_db_crc32(payload) != expected_crc)
        return std::unexpected("PeerDb checksum mismatch");
    if (expected_world_uid != 0 && world_uid != expected_world_uid)
        return std::unexpected("PeerDb belongs to a different world UID");
    if (expected_world_crc != 0 && world_crc != expected_world_crc)
        return std::unexpected("PeerDb world CRC mismatch");

    WireReader reader(payload);
    const std::uint32_t count = reader.u32();
    if (!reader.good() || count > max_peer_db_records)
        return std::unexpected("PeerDb record count is invalid");

    PeerDb db;
    db.set_world_uid(world_uid);
    db.set_world_crc(world_crc);
    std::unordered_set<std::uint64_t> seen_ids;
    std::unordered_set<std::string> seen_non_steam_keys;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        PeerRecord rec;
        rec.nickname = reader.string();
        rec.last_player_id = reader.u64();
        rec.faction = reader.string();
        rec.visual = reader.string();
        rec.level_name = reader.string();
        rec.lvid = reader.u32();
        rec.gvid = reader.u32();
        rec.pos.x = reader.f32();
        rec.pos.y = reader.f32();
        rec.pos.z = reader.f32();
        rec.yaw = reader.f32();
        rec.health = reader.f32();
        rec.progress.money = reader.s32();
        rec.progress.rank = reader.s32();
        rec.progress.reputation = reader.s32();
        if (version >= 21 && !read_personal(reader, rec.progress.personal))
            return std::unexpected("Invalid PeerDb personal state");
        if (version >= 22 && !read_claimed_rewards(reader, rec.progress.claimed_rewards, true))
            return std::unexpected("Invalid PeerDb claimed rewards");
        rec.active_slot = reader.u8();
        const std::uint16_t item_count = reader.u16();
        if (!reader.good() || item_count > max_peer_saved_items)
            return std::unexpected("PeerDb record is corrupted");
        rec.items.reserve(item_count);
        for (std::uint16_t j = 0; j < item_count; ++j)
        {
            PeerSavedItem item;
            if (!read_saved_item(reader, item))
                return std::unexpected("PeerDb item record is corrupted");
            rec.items.push_back(std::move(item));
        }
        if (!valid_record(rec))
            return std::unexpected("PeerDb record failed validation");
        if (rec.last_player_id != 0 && !seen_ids.insert(rec.last_player_id).second)
            return std::unexpected("PeerDb contains duplicate player ID");
        if (!is_steam_player_id(rec.last_player_id) &&
            !seen_non_steam_keys.insert(normalize_peer_key(rec.nickname)).second)
            return std::unexpected("PeerDb contains duplicate peer key");
        db.upsert(std::move(rec));
    }
    if (!reader.finished())
        return std::unexpected("PeerDb has trailing bytes");
    return db;
}
}
