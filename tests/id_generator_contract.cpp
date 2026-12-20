#include "xrCore/xrCore.h"
#include "id_generator.h"

#include <iostream>
#include <vector>

namespace
{
using IdGenerator = CID_Generator<u32, u8, u16, u8, u16, 0, u16(-2), 256, u16(-1)>;

bool initial_state()
{
    IdGenerator generator;
    return generator.uBlockSize() == 256 &&
        generator.uBlockCount() == 256 &&
        generator.free_count() == 65535 &&
        generator.uUsedCount() == 0 &&
        generator.uUsedBlockTop() == 0 &&
        generator.bIsFree(0) &&
        generator.bIsFree(65534) &&
        !generator.bIsFree(65535) &&
        generator.can_reserve(65535) &&
        !generator.can_reserve(65536);
}

bool specific_reservation_and_tail_block()
{
    IdGenerator generator;
    if (generator.tfGetID(0) != 0 || generator.tfGetID(65534) != 65534)
        return false;
    if (generator.bIsFree(0) || generator.bIsFree(65534) || generator.uUsedCount() != 2 ||
        generator.uBlockUsedCount(255) != 1 || generator.uUsedBlockTop() != 256)
        return false;

    // Reserve the remaining 254 IDs in tail block 255 (65280..65533).
    for (u16 id = 65280; id < 65534; ++id)
    {
        if (!generator.bIsFree(id) || generator.tfGetID(id) != id)
            return false;
    }
    return generator.uBlockUsedCount(255) == 255 &&
        generator.uUsedCount() == 256 &&
        generator.free_count() == 65535 - 256;
}

bool exhaustion_and_free()
{
    IdGenerator generator;
    std::vector<u16> allocated;
    allocated.reserve(65535);
    while (generator.free_count() > 5)
        allocated.push_back(generator.tfGetID());
    if (generator.free_count() != 5 || !generator.can_reserve(5) || generator.can_reserve(6))
        return false;

    for (int i = 0; i < 5; ++i)
        allocated.push_back(generator.tfGetID());
    if (generator.free_count() != 0 || generator.uUsedCount() != 65535 || generator.can_reserve(1))
        return false;

    const u16 returned = allocated.back();
    generator.vfFreeID(returned, 1);
    if (!generator.bIsFree(returned) || generator.free_count() != 1 || !generator.can_reserve(1) ||
        generator.can_reserve(2))
        return false;
    return generator.tfGetID(returned) == returned && generator.free_count() == 0;
}
}

int main()
{
    if (!initial_state() || !specific_reservation_and_tail_block() || !exhaustion_and_free())
    {
        std::cerr << "ID generator contract failed\n";
        return 1;
    }
    return 0;
}
