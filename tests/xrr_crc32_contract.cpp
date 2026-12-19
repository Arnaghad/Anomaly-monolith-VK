#include "xrCore.h"

#include <iostream>

int main()
{
    constexpr char data[] = "123456789";
    constexpr u32 size = sizeof(data) - 1;
    constexpr u32 expected = 0xCBF43926;
    const auto cpu_features = CPU::ID.feature;

    for (const auto flag : {0u, static_cast<unsigned>(_CPU_FEATURE_SSE4_2)})
    {
        CPU::ID.feature = (cpu_features & ~_CPU_FEATURE_SSE4_2) | flag;
        if (crc32_ieee(nullptr, 0) != 0 || crc32_ieee(data, size) != expected)
        {
            std::cerr << "Unexpected IEEE CRC-32 with CPU flags " << CPU::ID.feature << '\n';
            return 1;
        }

        for (u32 split = 0; split <= size; ++split)
        {
            const u32 first = crc32_ieee(data, split);
            if (crc32_ieee(data + split, size - split, first) != expected)
            {
                std::cerr << "Unexpected incremental IEEE CRC-32 at split " << split << '\n';
                return 2;
            }
        }
    }

    CPU::ID.feature = cpu_features;
    return 0;
}
