#include "scop_save_migrator.h"
#include "lj_bc_migrate.h"

#include <cstring>

namespace xray::save_migrator {

namespace {

uint32_t read_u32_le(const uint8_t* p) noexcept
{
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

void write_u32_le(uint8_t* p, uint32_t v) noexcept
{
    std::memcpy(p, &v, sizeof(v));
}

} // namespace

ScopHeaderInfo inspect_scop_header(const uint8_t* data, size_t size)
{
    ScopHeaderInfo info{};
    if (!data || size < 12) {
        return info;
    }
    info.magic = read_u32_le(data + 0);
    info.version = read_u32_le(data + 4);
    info.uncompressed_size = read_u32_le(data + 8);
    if (info.magic != kScopMagic) {
        return info;
    }
    if (!is_compatible_scop_version(info.version)) {
        return info;
    }
    info.valid = true;
    info.needs_migration = (info.version < kAlifeVersionGc64);
    return info;
}

bool upgrade_scop_outer_header_v6_to_v7(std::vector<uint8_t>& scop_bytes)
{
    const ScopHeaderInfo info = inspect_scop_header(scop_bytes.data(), scop_bytes.size());
    if (!info.valid) {
        return false;
    }
    if (info.version == kAlifeVersionLegacyLj20) {
        write_u32_le(scop_bytes.data() + 4, kAlifeVersionGc64);
    }
    return true;
}

ScocScanInfo scan_scoc_payload(const uint8_t* data, size_t size)
{
    ScocScanInfo info{};
    if (!data || size < 2 || data[0] != kMarshalMagic) {
        return info;
    }
    info.valid = true;
    for (size_t i = 1; i + 5 <= size; ++i) {
        if (data[i] == 0x1Bu && data[i + 1] == 'L' && data[i + 2] == 'J') {
            const uint8_t ver = data[i + 3];
            const uint8_t flags = data[i + 4];
            if (ver == 1) {
                info.total_lj_bytecode_chunks++;
                info.legacy_lj20_chunks++;
            } else if (ver == 2) {
                info.total_lj_bytecode_chunks++;
                if ((flags & 0x08u) != 0) {
                    info.native_gc64_chunks++;
                } else {
                    info.legacy_lj21_non_gc64_chunks++;
                }
            }
        }
    }
    return info;
}

} // namespace xray::save_migrator
