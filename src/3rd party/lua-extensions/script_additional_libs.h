#pragma once

#include "../../build_config_defines.h"

#include "lua.hpp"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#ifndef _WINDOWS_
typedef std::uint32_t DWORD;
typedef unsigned char BYTE;
#endif

#if !defined(_WIN32)
inline char* _itoa(int value, char* str, int radix)
{
    if (!str || radix < 2 || radix > 36)
        return nullptr;
    if (radix == 10 && value < 0)
    {
        std::snprintf(str, 34, "%d", value);
        return str;
    }
    unsigned int u = static_cast<unsigned int>(value);
    char buf[40]{};
    int i = 0;
    do
    {
        unsigned int d = u % static_cast<unsigned int>(radix);
        buf[i++] = static_cast<char>(d < 10 ? ('0' + d) : ('a' + (d - 10)));
        u /= static_cast<unsigned int>(radix);
    } while (u != 0);
    int out = 0;
    while (i > 0)
        str[out++] = buf[--i];
    str[out] = '\0';
    return str;
}
#endif

void open_additional_libs(lua_State*);