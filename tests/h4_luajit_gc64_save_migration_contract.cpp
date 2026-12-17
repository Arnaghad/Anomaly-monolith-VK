#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <luajit.h>
}

#include "lj_bc_migrate.h"
#include "lmarshal.h"
#include "scop_save_migrator.h"

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": "      \
                      << (msg) << "\n";                                        \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

std::vector<uint8_t> read_binary_file(const std::filesystem::path& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return {};
    const auto sz = f.tellg();
    if (sz <= 0) return {};
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

// Custom allocator verifying LuaJIT 2.1 GC64 accepts pointers well above 4GB
// (ordinary malloc on 64-bit Linux already returns addresses > 0x0000500000000000).
struct AllocStats {
    uint64_t allocations = 0;
    uint64_t above_4gb = 0;
    uint64_t current_bytes = 0;
    uint64_t peak_bytes = 0;
};

void* tracking_alloc(void* ud, void* ptr, size_t osize, size_t nsize)
{
    auto* st = static_cast<AllocStats*>(ud);
    if (nsize == 0) {
        if (ptr) {
            st->current_bytes = (st->current_bytes >= osize) ? (st->current_bytes - osize) : 0;
            std::free(ptr);
        }
        return nullptr;
    }
    void* out = std::realloc(ptr, nsize);
    if (out) {
        ++st->allocations;
        if (reinterpret_cast<uintptr_t>(out) > 0xFFFFFFFFull) {
            ++st->above_4gb;
        }
        if (ptr) {
            st->current_bytes = (st->current_bytes >= osize) ? (st->current_bytes - osize) : 0;
        }
        st->current_bytes += nsize;
        if (st->current_bytes > st->peak_bytes) {
            st->peak_bytes = st->current_bytes;
        }
    }
    return out;
}

void test_gc64_runtime_and_allocator()
{
    AllocStats stats{};
    lua_State* L = lua_newstate(tracking_alloc, &stats);
    CHECK(L != nullptr, "lua_newstate with arbitrary 64-bit allocator must succeed under GC64");
    if (!L) return;

    luaL_openlibs(L);
    luaopen_marshal(L);
    lua_setglobal(L, "marshal");

    // Verify LuaJIT 2.1 version and jit.util.gcstat().gc64
    const char* script = R"lua(
        assert(jit and jit.version_num >= 20100, "Expected LuaJIT 2.1+, got: " .. tostring(jit and jit.version))
        local jutil = require("jit.util")
        assert(type(jutil.gcstat) == "function", "jit.util.gcstat must be available for Anomaly scripts")
        local gs = jutil.gcstat()
        assert(gs.gc64 == true, "LuaJIT must be compiled with GC64 enabled")
        assert(type(gs.cycles) == "number", "gcstat.cycles must be numeric")
        assert(type(gs.total) == "number" and gs.total > 0, "gcstat.total must be positive")

        -- Verify Lua 5.0/5.1 compat aliases required by Anomaly scripts (xr_wounded.script, etc.)
        assert(type(math.mod) == "function", "math.mod alias must be present")
        assert(math.mod(10, 3) == 1, "math.mod(10, 3) must equal 1")
        assert(math.mod == math.fmod, "math.mod must alias math.fmod")
        assert(type(string.gfind) == "function", "string.gfind alias must be present")
        assert(string.gfind == string.gmatch, "string.gfind must alias string.gmatch")
        local matches = {}
        for w in string.gfind("stalker anomaly zone", "%a+") do
            matches[#matches + 1] = w
        end
        assert(#matches == 3 and matches[2] == "anomaly", "string.gfind iteration mismatch")
        assert(type(table.getn) == "function" and table.getn(matches) == 3, "table.getn must work")
        assert(type(table.foreach) == "function" and type(table.foreachi) == "function", "table.foreach/foreachi must be present")
        assert(type(table.maxn) == "function" and table.maxn(matches) == 3, "table.maxn must work")

        -- Exercise incremental GC pacing + table pressure
        local t = {}
        for i = 1, 20000 do
            t[i] = { id = i, name = "stalker_" .. i, pos = { i * 0.5, 1.0, -i * 0.25 } }
        end
        collectgarbage("step", 50)
        local mem_before = collectgarbage("count")
        t = nil
        collectgarbage("collect")
        local gs2 = jutil.gcstat()
        assert(gs2.cycles >= gs.cycles, "GC cycles should advance")
        assert(collectgarbage("count") < mem_before, "GC should reclaim temporary tables")
        return jit.version, gs2.cycles
    )lua";

    int rc = luaL_dostring(L, script);
    if (rc != 0) {
        std::cerr << "[FAIL] GC64 runtime script error: " << lua_tostring(L, -1) << "\n";
        ++g_failures;
    } else {
        const char* ver = lua_tostring(L, -2);
        const double cycles = lua_tonumber(L, -1);
        std::cout << "[INFO] LuaJIT runtime: " << (ver ? ver : "<null>")
                  << ", gc_cycles=" << cycles
                  << ", allocs=" << stats.allocations
                  << ", above_4gb=" << stats.above_4gb
                  << ", peak_kb=" << (stats.peak_bytes / 1024) << "\n";
        CHECK(stats.allocations > 0, "Tracking allocator should have recorded allocations");
        if (sizeof(void*) == 8) {
            CHECK(stats.above_4gb > 0, "GC64 Lua state should operate on >4GB 64-bit heap pointers");
        }
    }

    lua_close(L);
}

void test_lmarshal_gc64_roundtrip()
{
    lua_State* L = luaL_newstate();
    CHECK(L != nullptr, "luaL_newstate failed");
    if (!L) return;

    luaL_openlibs(L);
    luaopen_marshal(L);
    lua_setglobal(L, "marshal");

    const char* script = R"lua(
        local secret = 42
        local label = "zone_artifact"
        local obj = {
            a = 123,
            b = 3.14159,
            c = true,
            d = "hello",
            fn = function(x) return x + secret .. ":" .. label end,
        }
        obj.self = obj

        local blob = marshal.encode(obj)
        assert(type(blob) == "string" and #blob > 16, "marshal.encode failed")

        local dec = marshal.decode(blob)
        assert(dec.a == 123 and dec.c == true and dec.d == "hello", "primitive roundtrip mismatch")
        assert(math.abs(dec.b - 3.14159) < 1e-9, "number roundtrip mismatch")
        assert(dec.self == dec, "cyclic table reference mismatch")
        assert(dec.fn(8) == "50:zone_artifact", "closure upvalue roundtrip mismatch: " .. tostring(dec.fn(8)))
        return blob
    )lua";

    int rc = luaL_dostring(L, script);
    if (rc != 0) {
        std::cerr << "[FAIL] lmarshal GC64 roundtrip error: " << lua_tostring(L, -1) << "\n";
        ++g_failures;
    } else {
        size_t blob_len = 0;
        const char* blob = lua_tolstring(L, -1, &blob_len);
        const auto scan = xray::save_migrator::scan_scoc_payload(
            reinterpret_cast<const uint8_t*>(blob), blob_len);
        CHECK(scan.valid, "GC64 marshal blob must have valid MAR_MAGIC header");
        CHECK(scan.legacy_lj20_chunks == 0, "GC64 marshal blob must contain 0 legacy LJ2.0 chunks");
        CHECK(scan.legacy_lj21_non_gc64_chunks == 0, "GC64 marshal blob must contain 0 non-GC64 LJ2.1 chunks");
        CHECK(scan.native_gc64_chunks >= 1, "GC64 marshal blob must contain native GC64 closure bytecode");
    }

    lua_close(L);
}

void test_scop_header_upgrade()
{
    // Magic, ALife v6, uncompressed size, and a stand-in for the compressed payload.
    std::vector<uint8_t> header = {0xff, 0xff, 0xff, 0xff, 6, 0, 0, 0, 4, 0, 0, 0, 1, 2, 3, 4};
    using namespace xray::save_migrator;
    const auto original = inspect_scop_header(header.data(), header.size());
    CHECK(original.valid && original.needs_migration, "v6 header must require migration");
    auto expected = header;
    expected[4] = kAlifeVersionGc64;
    CHECK(upgrade_scop_outer_header_v6_to_v7(header), "v6 header upgrade failed");
    CHECK(header == expected, "The upgrade must only change the version field");
    CHECK(upgrade_scop_outer_header_v6_to_v7(header) && header == expected,
          "A repeated upgrade must keep the header and payload byte-identical");
}

void test_real_anomaly_scop_and_scoc_migration()
{
    const char* legacy_dir = std::getenv("XRAY_LEGACY_SAVE_FIXTURE_DIR");
    const bool require_legacy = legacy_dir && *legacy_dir;
    const std::filesystem::path save_dir = require_legacy ? std::filesystem::path(legacy_dir)
        : std::filesystem::path(XRAY_ANOMALY_DATA_ROOT) / "appdata" / "savedgames";
    const auto scop_path = save_dir / "player - autosave.scop";
    const auto scoc_path = save_dir / "player - autosave.scoc";

    if (!std::filesystem::exists(scop_path) || !std::filesystem::exists(scoc_path)) {
        CHECK(!require_legacy, "XRAY_LEGACY_SAVE_FIXTURE_DIR must contain both autosave files");
        std::cout << "[INFO] Real Anomaly save fixtures not found at " << save_dir
                  << '\n';
        return;
    }

    // 1. Test .scop header inspection + v6 -> v7 upgrade
    auto scop_bytes = read_binary_file(scop_path);
    CHECK(scop_bytes.size() > 1024, "Real .scop file should be non-empty");
    const auto orig_hdr = xray::save_migrator::inspect_scop_header(scop_bytes.data(), scop_bytes.size());
    CHECK(orig_hdr.valid, "Real .scop header must be valid");
    CHECK(orig_hdr.magic == xray::save_migrator::kScopMagic, "Real .scop magic mismatch");
    const bool legacy = orig_hdr.version == xray::save_migrator::kAlifeVersionLegacyLj20;
    const bool compatible = xray::save_migrator::is_compatible_scop_version(orig_hdr.version);
    CHECK(compatible, "Real .scop must be v6 or v7");
    CHECK(!require_legacy || legacy, "An explicit legacy fixture must have a v6 header");
    if (!orig_hdr.valid || !compatible || scop_bytes.size() <= 12)
        return;
    CHECK(orig_hdr.needs_migration == legacy, "Only a v6 header should need migration");
    if (!legacy)
        std::cout << "[INFO] Using a v7 autosave to verify GC64 reload. "
                     "Set XRAY_LEGACY_SAVE_FIXTURE_DIR to verify real v6 migration.\n";

    std::vector<uint8_t> upgraded_scop = scop_bytes;
    CHECK(xray::save_migrator::upgrade_scop_outer_header_v6_to_v7(upgraded_scop),
          "upgrade_scop_outer_header_v6_to_v7 must succeed");
    const auto new_hdr = xray::save_migrator::inspect_scop_header(upgraded_scop.data(), upgraded_scop.size());
    CHECK(new_hdr.valid && new_hdr.version == xray::save_migrator::kAlifeVersionGc64,
          "Upgraded .scop header must be version 0x0007");
    CHECK(!new_hdr.needs_migration, "Upgraded v7 .scop must not need migration");
    CHECK(new_hdr.uncompressed_size == orig_hdr.uncompressed_size,
          "Upgraded .scop must preserve uncompressed size");
    if (!legacy)
        CHECK(upgraded_scop == scop_bytes, "The v7 save must be byte-identical after an upgrade call");
    CHECK(std::memcmp(upgraded_scop.data() + 12, scop_bytes.data() + 12, scop_bytes.size() - 12) == 0,
          "Upgraded .scop must preserve compressed payload bytes");

    // 2. Scan real .scoc payload for legacy LuaJIT 2.0 closures
    const auto scoc_bytes = read_binary_file(scoc_path);
    CHECK(scoc_bytes.size() > 1024, "Real .scoc file should be non-empty");
    const auto scoc_scan = xray::save_migrator::scan_scoc_payload(scoc_bytes.data(), scoc_bytes.size());
    std::cout << "[INFO] Real .scoc scan: size=" << scoc_bytes.size()
              << " total_lj=" << scoc_scan.total_lj_bytecode_chunks
              << " legacy_lj20=" << scoc_scan.legacy_lj20_chunks
              << " legacy_lj21_non_gc64=" << scoc_scan.legacy_lj21_non_gc64_chunks
              << " native_gc64=" << scoc_scan.native_gc64_chunks << "\n";
    CHECK(scoc_scan.valid, "Real .scoc must start with MAR_MAGIC (0x8E)");
    if (legacy)
        CHECK(scoc_scan.legacy_lj20_chunks > 0, "A v6 .scoc fixture must contain legacy LJ 2.0 closures");
    else
        CHECK(scoc_scan.legacy_lj20_chunks == 0 && scoc_scan.legacy_lj21_non_gc64_chunks == 0 &&
                  scoc_scan.native_gc64_chunks > 0,
              "A v7 .scoc fixture must contain GC64 closures and no legacy bytecode");

    // 3. Decode real .scoc inside LuaJIT 2.1 GC64 with Anomaly CTime mock
    lua_State* L = luaL_newstate();
    CHECK(L != nullptr, "luaL_newstate failed");
    if (!L) return;

    luaL_openlibs(L);
    luaopen_marshal(L);
    lua_setglobal(L, "marshal");

    // Define minimal Anomaly game.CTime mock matching _g.script's CTime persistence
    const char* mock_env = R"lua(
        local CTime_mt = {}
        CTime_mt.__index = CTime_mt
        function CTime_mt:set(Y, M, D, h, m, s, ms)
            self._Y, self._M, self._D = Y, M, D
            self._h, self._m, self._s, self._ms = h, m, s, ms
        end
        function CTime_mt:get()
            return self._Y, self._M, self._D, self._h, self._m, self._s, self._ms
        end
        function CTime_mt:__persist()
            local Y, M, D, h, m, s, ms = self:get()
            return function()
                local t = game.CTime()
                t:set(Y, M, D, h, m, s, ms)
                return t
            end
        end

        game = {
            CTime = function()
                return setmetatable({ _is_ctime = true }, CTime_mt)
            end
        }
    )lua";
    CHECK(luaL_dostring(L, mock_env) == 0, "Failed to setup Anomaly CTime mock");

    lmarshal_reset_migrated_closure_count();
    lua_pushlstring(L, reinterpret_cast<const char*>(scoc_bytes.data()), scoc_bytes.size());
    lua_setglobal(L, "RAW_SCOC");

    const char* decode_and_verify = R"lua(
        local state = marshal.decode(RAW_SCOC)
        assert(type(state) == "table", "Decoded .scoc root must be a table")

        -- Walk decoded state and verify reconstructed CTime objects
        local visited = {}
        local ctime_count = 0
        local valid_ctimes = 0
        local table_count = 0

        local function walk(v)
            if type(v) ~= "table" or visited[v] then return end
            visited[v] = true
            table_count = table_count + 1
            if v._is_ctime then
                ctime_count = ctime_count + 1
                local Y, M, D, h, m, s, ms = v:get()
                if type(Y) == "number" and Y >= 2000 and Y <= 2100
                   and type(M) == "number" and M >= 1 and M <= 12
                   and type(D) == "number" and D >= 1 and D <= 31 then
                    valid_ctimes = valid_ctimes + 1
                end
                return
            end
            for k, val in pairs(v) do
                walk(k)
                walk(val)
            end
        end
        walk(state)

        assert(table_count > 100, "Expected rich Anomaly savegame state, got tables=" .. table_count)
        assert(ctime_count > 0, "Expected reconstructed CTime objects from migrated __persist closures")
        assert(valid_ctimes == ctime_count,
               string.format("Invalid CTime values: valid=%d total=%d", valid_ctimes, ctime_count))

        -- Re-encode under LuaJIT 2.1 GC64 and decode again
        local reencoded = marshal.encode(state)
        assert(type(reencoded) == "string" and #reencoded > 1024, "GC64 re-encode failed")
        local roundtrip = marshal.decode(reencoded)
        assert(type(roundtrip) == "table", "GC64 roundtrip decode failed")

        return table_count, ctime_count, reencoded
    )lua";

    int rc = luaL_dostring(L, decode_and_verify);
    if (rc != 0) {
        std::cerr << "[FAIL] Real .scoc decode/verify error: " << lua_tostring(L, -1) << "\n";
        ++g_failures;
    } else {
        const auto migrated = lmarshal_get_migrated_closure_count();
        const int table_count = static_cast<int>(lua_tointeger(L, -3));
        const int ctime_count = static_cast<int>(lua_tointeger(L, -2));
        size_t reencoded_len = 0;
        const char* reencoded = lua_tolstring(L, -1, &reencoded_len);

        const auto re_scan = xray::save_migrator::scan_scoc_payload(
            reinterpret_cast<const uint8_t*>(reencoded), reencoded_len);

        std::cout << "[INFO] Real .scoc round trip: tables=" << table_count
                  << " ctimes=" << ctime_count
                  << " migrated_closures=" << migrated
                  << " reencoded_size=" << reencoded_len
                  << " reencoded_gc64_chunks=" << re_scan.native_gc64_chunks
                  << " reencoded_legacy_chunks=" << re_scan.legacy_lj20_chunks << "\n";

        CHECK(migrated == scoc_scan.legacy_lj20_chunks,
              "Every legacy LJ2.0 closure in real .scoc must be transparently migrated");
        CHECK(ctime_count >= 1, "Migrated closures must reconstruct CTime objects");
        CHECK(re_scan.valid, "Re-encoded GC64 .scoc must be valid");
        CHECK(re_scan.legacy_lj20_chunks == 0, "Re-encoded GC64 .scoc must have 0 legacy LJ2.0 chunks");
        CHECK(re_scan.native_gc64_chunks >= 1, "Re-encoded GC64 .scoc must emit native GC64 chunks");
    }

    lua_close(L);
}

} // namespace

int main()
{
    test_gc64_runtime_and_allocator();
    test_lmarshal_gc64_roundtrip();
    test_scop_header_upgrade();
    test_real_anomaly_scop_and_scoc_migration();

    if (g_failures == 0) {
        std::cout << "[PASS] h4_luajit_gc64_save_migration_contract\n";
        return 0;
    }
    std::cerr << "[FAIL] h4_luajit_gc64_save_migration_contract (" << g_failures << " failures)\n";
    return 1;
}
