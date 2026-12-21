#include "player/xrr_peer_db.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>

#define CHECK(expr)                                                                 \
    do                                                                              \
    {                                                                               \
        if (!(expr))                                                                \
        {                                                                           \
            std::cerr << "CHECK failed at line " << __LINE__ << ": " #expr << '\n'; \
            return 1;                                                               \
        }                                                                           \
    } while (false)

int main()
{
    using namespace xrr;

    // 1. ASCII + Cyrillic UTF-8 case-insensitive keys.
    CHECK(normalize_peer_key("Stalker") == normalize_peer_key("sTaLkEr"));
    CHECK(normalize_peer_key("Сталкер") == normalize_peer_key("сталкер"));
    CHECK(normalize_peer_key("Вовк") == normalize_peer_key("ВОВК"));
    CHECK(normalize_peer_key("ЄЇІҐЁ") == normalize_peer_key("єїіґё"));
    CHECK(valid_peer_nickname("Сталкер"));
    CHECK(!valid_peer_nickname(""));
    CHECK(!valid_peer_nickname(" lead"));
    CHECK(!valid_peer_nickname("trail "));
    CHECK(!valid_peer_nickname("bad\"name"));
    CHECK(!valid_peer_nickname("bad%name"));
    CHECK(!valid_peer_nickname(std::string(64, 'a')));

    // 2. PeerDb CRUD, rename, and reserved item IDs.
    PeerDb db;
    db.set_world_uid(0x1122334455667788ull);
    db.set_world_crc(0xAABBCCDDu);

    PeerRecord rec{
        .nickname = "Сталкер",
        .last_player_id = 42,
        .faction = "stalker",
        .visual = "actors\\stalker_neutral\\stalker_neutral_1",
        .level_name = "l01_escape",
        .lvid = 12345,
        .gvid = 67,
        .pos = {-246.5f, -19.2f, -135.7f},
        .yaw = 1.25f,
        .health = 0.85f,
        .progress = {.money = 12500, .rank = 750, .reputation = 200},
        .active_slot = 2,
        .items = {
            PeerSavedItem{
                .id = 15001,
                .section = "wpn_ak74",
                .condition = 0.91f,
                .slot = 2,
                .ammo_elapsed = 27,
                .ammo_type = 1,
                .addons = 3,
                .cur_scope = 2,
                .ammo_in_box = 0,
                .uses = 0,
                .upgrades = {"up_firsta_ak74", "up_secona_ak74"},
            },
            PeerSavedItem{
                .id = 15002,
                .section = "ammo_5.45x39_ap",
                .condition = 1.f,
                .slot = peer_item_slot_ruck,
                .ammo_in_box = 30,
            },
            PeerSavedItem{
                .id = 15003,
                .section = "medkit",
                .condition = 1.f,
                .slot = peer_item_slot_ruck,
                .uses = 2,
            },
        },
    };
    CHECK(db.upsert(rec));
    CHECK(db.size() == 1);
    CHECK(db.find("сталкер") != nullptr);
    CHECK(db.find("СТАЛКЕР")->progress.money == 12500);

    // Rename validation.
    CHECK(!db.rename("Сталкер", "Host", "host").has_value());
    CHECK(!db.rename("Сталкер", "bad\"name", "Host").has_value());
    CHECK(db.rename("сталкер", "Вовк", "Host").has_value());
    CHECK(db.find("Сталкер") == nullptr);
    CHECK(db.find("вовк") != nullptr);
    CHECK(db.find("Вовк")->nickname == "Вовк");

    // Duplicate rename check.
    PeerRecord second = rec;
    second.last_player_id = 43;
    second.nickname = "Петро";
    second.items = {PeerSavedItem{.id = 16000, .section = "bandage", .condition = 1.f, .slot = peer_item_slot_ruck}};
    CHECK(db.upsert(second));
    CHECK(!db.rename("Петро", "ВОВК", "Host").has_value());
    const auto reserved_excl = db.all_reserved_item_ids("вовк");
    CHECK(reserved_excl.size() == 1 && reserved_excl[0] == 16000);
    CHECK(db.all_reserved_item_ids().size() == 4);

    // 3. Binary file encode/decode roundtrip + tamper/mismatch rejection.
    const auto file_bytes = encode_peer_db(db);
    CHECK(file_bytes.has_value());
    const auto decoded = decode_peer_db(*file_bytes, 0x1122334455667788ull, 0xAABBCCDDu);
    CHECK(decoded.has_value());
    CHECK(decoded->world_uid() == db.world_uid());
    CHECK(decoded->world_crc() == db.world_crc());
    CHECK(decoded->records() == db.records());
    CHECK(decoded->find("вовк")->items[0].cur_scope == 2);
    CHECK(decoded->find("вовк")->items[0].upgrades.size() == 2);

    // Wrong world UID / CRC.
    CHECK(!decode_peer_db(*file_bytes, 0x9999ull, 0xAABBCCDDu).has_value());
    CHECK(!decode_peer_db(*file_bytes, 0x1122334455667788ull, 0x1234u).has_value());
    // Wrong version.
    auto bad_ver = *file_bytes;
    bad_ver[4] = 19;
    CHECK(!decode_peer_db(bad_ver, 0, 0).has_value());
    // Corrupted payload byte.
    auto bad_crc = *file_bytes;
    bad_crc.back() ^= 0xFF;
    CHECK(!decode_peer_db(bad_crc, 0, 0).has_value());
    // Truncated.
    CHECK(!decode_peer_db(std::span(*file_bytes).first(10), 0, 0).has_value());

    // 4. Wire codecs roundtrip.
    const PeerProgress prog{9876, -50, 420};
    const auto prog_wire = encode_peer_progress(prog);
    const auto prog_dec = decode_peer_progress(prog_wire);
    CHECK(prog_dec && *prog_dec == prog);

    const auto snap = snapshot_from_record(*db.find("вовк"));
    const auto inv_wire = encode_player_inventory(snap);
    CHECK(inv_wire.has_value());
    const auto inv_dec = decode_player_inventory(*inv_wire);
    CHECK(inv_dec && *inv_dec == snap);

    const auto req_wire = encode_request_inventory();
    CHECK(decode_request_inventory(req_wire));
    CHECK(!decode_request_inventory(prog_wire));

    const auto rst_wire = encode_peer_inventory_restore(snap);
    CHECK(rst_wire.has_value());
    const auto rst_dec = decode_peer_inventory_restore(*rst_wire);
    CHECK(rst_dec && *rst_dec == snap);

    const PlayerNameChange nc{NameChangeKind::request, "Вовк"};
    const auto nc_wire = encode_player_name_change(nc);
    CHECK(nc_wire.has_value());
    const auto nc_dec = decode_player_name_change(*nc_wire);
    CHECK(nc_dec && *nc_dec == nc);

    const PlayerNameChange rej{NameChangeKind::reject, "Nickname is already in use"};
    const auto rej_wire = encode_player_name_change(rej);
    CHECK(rej_wire.has_value());
    const auto rej_dec = decode_player_name_change(*rej_wire);
    CHECK(rej_dec && *rej_dec == rej);

    // 5. Universal player_id-first (SteamID64 / LAN ID) identity with safe nickname fallback.
    constexpr std::uint64_t steam_a = 76561198000000001ull;
    constexpr std::uint64_t steam_b = 76561198000000002ull;
    CHECK(is_steam_player_id(steam_a));
    CHECK(is_steam_player_id(steam_b));
    CHECK(!is_steam_player_id(0));
    CHECK(!is_steam_player_id(42));
    CHECK(!is_steam_player_id((std::uint64_t{1} << 48) - 1));

    PeerDb id_db;
    id_db.set_world_uid(0x1122334455667788ull);
    id_db.set_world_crc(0xAABBCCDDu);

    PeerRecord steam_rec_a = rec;
    steam_rec_a.last_player_id = steam_a;
    steam_rec_a.nickname = "SharedName";
    steam_rec_a.progress.money = 5000;
    CHECK(id_db.upsert(steam_rec_a));

    // SteamID match survives display nickname change.
    const auto* matched_renamed = id_db.find_for_peer(steam_a, "CompletelyNewSteamNick");
    CHECK(matched_renamed != nullptr && matched_renamed->progress.money == 5000);

    // Distinct Steam account with identical display nickname MUST NOT hijack steam_a's record.
    CHECK(id_db.find_for_peer(steam_b, "sharedname") == nullptr);
    PeerRecord steam_rec_b = rec;
    steam_rec_b.last_player_id = steam_b;
    steam_rec_b.nickname = "sharedname";
    steam_rec_b.progress.money = 9000;
    CHECK(id_db.upsert(steam_rec_b));
    CHECK(id_db.size() == 2);
    CHECK(id_db.find_for_peer(steam_a, "ignored")->progress.money == 5000);
    CHECK(id_db.find_for_peer(steam_b, "ignored")->progress.money == 9000);

    // Two distinct Steam accounts sharing a display name round-trip cleanly.
    const auto steam_file = encode_peer_db(id_db);
    CHECK(steam_file.has_value());
    const auto steam_dec = decode_peer_db(*steam_file, 0x1122334455667788ull, 0xAABBCCDDu);
    CHECK(steam_dec.has_value());
    CHECK(steam_dec->size() == 2);
    CHECK(steam_dec->find_by_id(steam_a)->progress.money == 5000);
    CHECK(steam_dec->find_by_id(steam_b)->progress.money == 9000);

    // LAN <-> Steam transition fallback and legacy last_player_id == 0 fallback.
    PeerRecord lan_rec = rec;
    lan_rec.last_player_id = 42;
    lan_rec.nickname = "Вовк";
    lan_rec.progress.money = 3333;
    CHECK(id_db.upsert(lan_rec));
    const auto* lan_fallback = id_db.find_for_peer(76561198000000003ull, "вовк");
    CHECK(lan_fallback != nullptr && lan_fallback->progress.money == 3333);

    PeerRecord legacy_rec = rec;
    legacy_rec.last_player_id = 0;
    legacy_rec.nickname = "СтарийГість";
    legacy_rec.progress.money = 777;
    CHECK(id_db.upsert(legacy_rec));
    const auto* legacy_fallback = id_db.find_for_peer(76561198000000004ull, "старийгість");
    CHECK(legacy_fallback != nullptr && legacy_fallback->progress.money == 777);

    // rename_by_id matches by player_id even if old_name is stale, and rejects collisions.
    CHECK(!id_db.rename_by_id(steam_a, "OldUnused", "Host", "host").has_value());
    CHECK(!id_db.rename_by_id(steam_a, "OldUnused", "ВОВК", "Host").has_value());
    CHECK(id_db.rename_by_id(steam_a, "OldUnused", "НовийНік", "Host").has_value());
    CHECK(id_db.find_by_id(steam_a)->nickname == "НовийНік");

    // decode_peer_db rejects duplicate non-zero player IDs.
    {
        auto crc32_payload = [](std::span<const std::uint8_t> bytes) -> std::uint32_t
        {
            std::uint32_t crc = 0xFFFFFFFFu;
            for (const std::uint8_t byte : bytes)
            {
                crc ^= byte;
                for (int b = 0; b < 8; ++b)
                    crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
            }
            return crc ^ 0xFFFFFFFFu;
        };
        WireWriter raw_body;
        raw_body.u32(2);
        auto write_min_rec = [&](std::string_view nick, std::uint64_t pid)
        {
            raw_body.string(nick);
            raw_body.u64(pid);
            raw_body.string("stalker");
            raw_body.string("");
            raw_body.string("l01_escape");
            raw_body.u32(0);
            raw_body.u32(0);
            raw_body.f32(0.f);
            raw_body.f32(0.f);
            raw_body.f32(0.f);
            raw_body.f32(0.f);
            raw_body.f32(1.f);
            raw_body.s32(0);
            raw_body.s32(0);
            raw_body.s32(0);
            raw_body.u8(peer_item_slot_ruck);
            raw_body.u16(0);
        };
        write_min_rec("One", steam_a);
        write_min_rec("Two", steam_a);
        const auto body = std::move(raw_body).take();
        WireWriter raw_file;
        raw_file.u32(peer_db_magic);
        raw_file.u32(peer_db_version);
        raw_file.u64(0x1122334455667788ull);
        raw_file.u32(0xAABBCCDDu);
        raw_file.u32(crc32_payload(body));
        raw_file.bytes(body);
        const auto dup_bytes = std::move(raw_file).take();
        const auto dup_res = decode_peer_db(dup_bytes, 0x1122334455667788ull, 0xAABBCCDDu);
        CHECK(!dup_res.has_value());
        CHECK(std::strcmp(dup_res.error(), "PeerDb contains duplicate player ID") == 0);
    }

    std::cout << "xrr_peer_db_contract PASS\n";
    return 0;
}
