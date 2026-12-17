#ifndef XRAY_SCOP_SAVE_MIGRATOR_H
#define XRAY_SCOP_SAVE_MIGRATOR_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xray::save_migrator {

constexpr uint32_t kScopMagic = 0xFFFFFFFFu;
constexpr uint32_t kAlifeVersionLegacyLj20 = 0x0006u;
constexpr uint32_t kAlifeVersionGc64 = 0x0007u;
constexpr uint32_t kAlifeVersionMinCompat = kAlifeVersionLegacyLj20;
constexpr uint8_t  kMarshalMagic = 0x8Eu;

struct ScopHeaderInfo {
    bool valid = false;
    bool needs_migration = false;
    uint32_t magic = 0;
    uint32_t version = 0;
    uint32_t uncompressed_size = 0;
};

struct ScocScanInfo {
    bool valid = false;
    uint32_t total_lj_bytecode_chunks = 0;
    uint32_t legacy_lj20_chunks = 0;
    uint32_t legacy_lj21_non_gc64_chunks = 0;
    uint32_t native_gc64_chunks = 0;
};

// Inspects the 12-byte outer .scop container header.
ScopHeaderInfo inspect_scop_header(const uint8_t* data, size_t size);

// Returns true if a .scop header version is loadable (legacy v6 or GC64 v7).
inline bool is_compatible_scop_version(uint32_t version) noexcept
{
    return version >= kAlifeVersionMinCompat && version <= kAlifeVersionGc64;
}

// Rewrites the outer 12-byte .scop header version from legacy v6 to GC64 v7
// (preserving the compressed payload bytes). For in-engine saves, the engine
// writes v7 in both outer header and inner ALIFE_CHUNK_DATA on next save.
bool upgrade_scop_outer_header_v6_to_v7(std::vector<uint8_t>& scop_bytes);

// Scans a .scoc lmarshal payload for embedded LuaJIT bytecode chunks
// (\x1bLJ<ver><flags>) and classifies legacy vs GC64 closures.
ScocScanInfo scan_scoc_payload(const uint8_t* data, size_t size);

} // namespace xray::save_migrator

#endif // XRAY_SCOP_SAVE_MIGRATOR_H
