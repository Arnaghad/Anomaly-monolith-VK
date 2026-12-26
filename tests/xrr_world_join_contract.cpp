#include "core/xrr_id_space.h"
#include "sync/xrr_world_join.h"
#include "sync/xrr_world_mdata.h"

#include <cmath>
#include <iostream>
#include <limits>

namespace
{
using namespace xrr;

bool load_level_contract()
{
    const LoadLevelTarget valid{
        .level_name = "l01_escape",
        .lvid = 123456,
        .gvid = 42,
        .x = -12.5f,
        .y = 3.25f,
        .z = 99.75f,
        .yaw = 1.5f,
        .kind = load_level_transition,
    };
    const auto wire = encode_load_level(valid);
    if (!wire)
        return false;
    const auto decoded = decode_load_level(*wire);
    if (!decoded || decoded->level_name != valid.level_name || decoded->lvid != valid.lvid ||
        decoded->gvid != valid.gvid || decoded->x != valid.x || decoded->y != valid.y ||
        decoded->z != valid.z || decoded->yaw != valid.yaw || decoded->kind != valid.kind)
        return false;

    for (std::size_t len = 0; len < wire->size(); ++len)
    {
        if (decode_load_level(std::span{*wire}.first(len)))
            return false;
    }
    auto trailing = *wire;
    trailing.push_back(0);
    if (decode_load_level(trailing))
        return false;

    auto bad = valid;
    bad.level_name.clear();
    if (encode_load_level(bad))
        return false;
    bad = valid;
    bad.x = std::numeric_limits<float>::quiet_NaN();
    if (encode_load_level(bad))
        return false;
    bad = valid;
    bad.yaw = std::numeric_limits<float>::infinity();
    if (encode_load_level(bad))
        return false;
    bad = valid;
    bad.kind = 2;
    return !encode_load_level(bad);
}

bool world_create_contract()
{
    const WorldCreateBundle valid{
        .lease_ids = {10, 20, 30, 5000},
        .host_game_time_ms = 0x0102030405ULL,
        .host_time_factor = 6.f,
        .faction = "csky",
        .join_health = 0.85f,
        .world_modes = 1,
        .m_data = {0x01, 0x00, 0x42, 0xfe, 0x00, 0x7f},
        .mdata_at = 0x0102030405ULL,
        .restore_expected = true,
    };
    const auto wire = encode_world_create(valid);
    if (!wire)
        return false;
    const auto decoded = decode_world_create(*wire);
    if (!decoded || decoded->lease_ids != valid.lease_ids ||
        decoded->host_game_time_ms != valid.host_game_time_ms ||
        decoded->host_time_factor != valid.host_time_factor ||
        decoded->faction != valid.faction || decoded->join_health != valid.join_health ||
        decoded->world_modes != valid.world_modes || !decoded->restore_expected ||
        decoded->m_data != valid.m_data || decoded->mdata_at != valid.mdata_at)
        return false;

    WorldCreateBundle empty_mdata = valid;
    auto invalid_restore = *wire;
    invalid_restore.back() = 2;
    if (decode_world_create(invalid_restore))
        return false;
    empty_mdata.m_data.clear();
    empty_mdata.mdata_at = 0;
    const auto empty_wire = encode_world_create(empty_mdata);
    if (!empty_wire)
        return false;
    const auto empty_decoded = decode_world_create(*empty_wire);
    if (!empty_decoded || !empty_decoded->m_data.empty() || empty_decoded->mdata_at != 0)
        return false;

    for (std::size_t len = 0; len < wire->size(); ++len)
    {
        if (decode_world_create(std::span{*wire}.first(len)))
            return false;
    }
    auto trailing = *wire;
    trailing.push_back(0);
    if (decode_world_create(trailing))
        return false;

    auto bad = valid;
    bad.host_time_factor = 0.f;
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.join_health = -0.1f;
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.faction.clear();
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.lease_ids = {10, wire_sentinel_self};
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.lease_ids = {10, 10};
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.m_data.assign(max_world_create_mdata_size + 1, 0xaa);
    if (encode_world_create(bad))
        return false;
    bad = valid;
    bad.lease_ids.resize(id_lease_max_grant + 1);
    for (std::size_t i = 0; i < bad.lease_ids.size(); ++i)
        bad.lease_ids[i] = static_cast<std::uint16_t>(i + 1);
    return !encode_world_create(bad);
}

bool world_mdata_contract()
{
    const WorldMDataEntry binary_entry{"dyn_anomalies", {0x01, 0x00, 0x55, 0xff}};
    const auto wire = encode_world_mdata(binary_entry);
    if (!wire)
        return false;
    const auto decoded = decode_world_mdata(*wire);
    if (!decoded || *decoded != binary_entry)
        return false;

    for (std::size_t len = 0; len < wire->size(); ++len)
    {
        if (decode_world_mdata(std::span{*wire}.first(len)))
            return false;
    }
    auto trailing = *wire;
    trailing.push_back(0);
    if (decode_world_mdata(trailing))
        return false;

    const WorldMDataEntry erase_entry{"player_created_stashes", {}};
    const auto erase_wire = encode_world_mdata(erase_entry);
    if (!erase_wire)
        return false;
    const auto erase_decoded = decode_world_mdata(*erase_wire);
    if (!erase_decoded || *erase_decoded != erase_entry)
        return false;

    if (encode_world_mdata({"", {1}}) || encode_world_mdata({"bad key", {1}}) ||
        encode_world_mdata({std::string(max_world_mdata_key_size + 1, 'a'), {1}}) ||
        encode_world_mdata({"ok", WireBytes(max_world_mdata_blob_size + 1, 0x01)}))
        return false;

    WorldMDataRotator rotator;
    rotator.set_manifest({"alpha", "beta", "gamma"});
    rotator.seed_cache("alpha", {1, 2});
    rotator.seed_cache("beta", {3, 4});

    // Touched key takes immediate priority over the rotation period.
    rotator.touch("gamma");
    if (rotator.next_due_key(100) != std::optional<std::string>{"gamma"})
        return false;
    if (!rotator.commit_if_changed("gamma", {9}))
        return false;
    if (rotator.commit_if_changed("gamma", {9}))
        return false;

    // Initial rotation tick fires immediately, then obeys 5 s cadence.
    if (rotator.next_due_key(1000) != std::optional<std::string>{"alpha"})
        return false;
    if (rotator.commit_if_changed("alpha", {1, 2}))
        return false; // Seeded cache suppresses unchanged initial resend.
    if (rotator.next_due_key(1000 + world_mdata_rotation_period_ms - 1))
        return false;
    if (rotator.next_due_key(1000 + world_mdata_rotation_period_ms) != std::optional<std::string>{"beta"})
        return false;
    const auto changed = rotator.commit_if_changed("beta", {3, 5});
    if (!changed || changed->key != "beta" || changed->blob != WireBytes{3, 5})
        return false;
    return true;
}

bool stage6b_wire_contract()
{
    // SESSION_RESET
    for (const auto kind : {SessionResetKind::level_transition, SessionResetKind::save_load, SessionResetKind::full_rejoin})
    {
        const auto wire = encode_session_reset(kind);
        if (!wire)
            return false;
        const auto decoded = decode_session_reset(*wire);
        if (!decoded || *decoded != kind)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_session_reset(std::span{*wire}.first(len)))
                return false;
        auto trailing = *wire;
        trailing.push_back(0);
        if (decode_session_reset(trailing))
            return false;
    }
    if (encode_session_reset(static_cast<SessionResetKind>(3)))
        return false;

    // PEER_LEVEL_REQUEST
    const PeerLevelRequest lvl{123, 456789, 10.5f, -2.25f, 33.0f, 1.75f};
    const auto lvl_wire = encode_peer_level_request(lvl);
    if (!lvl_wire)
        return false;
    const auto lvl_dec = decode_peer_level_request(*lvl_wire);
    if (!lvl_dec || *lvl_dec != lvl)
        return false;
    for (std::size_t len = 0; len < lvl_wire->size(); ++len)
        if (decode_peer_level_request(std::span{*lvl_wire}.first(len)))
            return false;
    auto lvl_trailing = *lvl_wire;
    lvl_trailing.push_back(0);
    if (decode_peer_level_request(lvl_trailing))
        return false;
    auto bad_lvl = lvl;
    bad_lvl.yaw = std::numeric_limits<float>::quiet_NaN();
    if (encode_peer_level_request(bad_lvl))
        return false;

    // PEER_QUICKSAVE_REQUEST
    for (const std::string& name : {std::string{}, std::string{"xrr_stage6b_save"}})
    {
        const PeerSaveRequest req{name};
        const auto wire = encode_peer_quicksave_request(req);
        if (!wire)
            return false;
        const auto dec = decode_peer_quicksave_request(*wire);
        if (!dec || *dec != req)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_peer_quicksave_request(std::span{*wire}.first(len)))
                return false;
        auto trailing = *wire;
        trailing.push_back(0);
        if (decode_peer_quicksave_request(trailing))
            return false;
    }
    if (encode_peer_quicksave_request({"../bad"}) ||
        encode_peer_quicksave_request({"dir/save"}) ||
        encode_peer_quicksave_request({"dir\\save"}) ||
        encode_peer_quicksave_request({std::string(max_save_name_size + 1, 's')}))
        return false;

    // PEER_LOAD_LAST_SAVE_REQUEST
    for (const std::string& name : {std::string{}, std::string{"xrr_stage6b_save"}})
    {
        const PeerLoadRequest req{name};
        const auto wire = encode_peer_load_last_save_request(req);
        if (!wire)
            return false;
        const auto dec = decode_peer_load_last_save_request(*wire);
        if (!dec || *dec != req)
            return false;
        for (std::size_t len = 0; len < wire->size(); ++len)
            if (decode_peer_load_last_save_request(std::span{*wire}.first(len)))
                return false;
    }
    if (encode_peer_load_last_save_request({"../bad"}))
        return false;

    // HOST_GAME_SAVED (must be non-empty)
    const HostGameSaved saved{"xrr_stage6b_save"};
    const auto saved_wire = encode_host_game_saved(saved);
    if (!saved_wire)
        return false;
    const auto saved_dec = decode_host_game_saved(*saved_wire);
    if (!saved_dec || *saved_dec != saved)
        return false;
    for (std::size_t len = 0; len < saved_wire->size(); ++len)
        if (decode_host_game_saved(std::span{*saved_wire}.first(len)))
            return false;
    if (encode_host_game_saved({""}) || encode_host_game_saved({"a/b"}))
        return false;

    return true;
}
}

int main()
{
    if (!load_level_contract() || !world_create_contract() || !world_mdata_contract() || !stage6b_wire_contract())
    {
        std::cerr << "xrRazom world join contract failed\n";
        return 1;
    }
    return 0;
}
