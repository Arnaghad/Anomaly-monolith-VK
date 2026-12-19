#include "xrCore.h"
#include "net_utils.h"

#include <array>
#include <cstring>
#include <limits>
#include <string_view>

void printLuaStack() {}

int main(int argc, char** argv)
{
    const std::array<u8, NET_PacketSizeLimit + 1> data{};
    NET_Packet packet;
    packet.write_start();

    if (argc == 2)
    {
        const std::string_view mode = argv[1];
        if (mode == "append")
        {
            packet.w(data.data(), NET_PacketSizeLimit);
            packet.w(data.data(), 1);
        }
        else if (mode == "large-count")
        {
            packet.w_u8(0);
            packet.w(data.data(), std::numeric_limits<u32>::max());
        }
        else if (mode == "seek")
        {
            packet.w_u8(0);
            packet.w_seek(1, data.data(), 1);
        }
        else if (mode == "construct")
        {
            packet.construct(data.data(), NET_PacketSizeLimit + 1);
        }
        return 0;
    }

    packet.w(data.data(), NET_PacketSizeLimit - 1);
    if (packet.w_tell() != NET_PacketSizeLimit - 1)
        return 1;
    packet.w_u8(42);
    if (packet.w_tell() != NET_PacketSizeLimit || packet.B.data[NET_PacketSizeLimit - 1] != 42)
        return 2;

    const u8 replacement = 7;
    packet.w_seek(NET_PacketSizeLimit - 1, &replacement, 1);
    if (packet.w_tell() != NET_PacketSizeLimit || packet.B.data[NET_PacketSizeLimit - 1] != replacement)
        return 3;

    packet.construct(data.data(), NET_PacketSizeLimit);
    if (packet.w_tell() != NET_PacketSizeLimit || std::memcmp(data.data(), packet.B.data, NET_PacketSizeLimit) != 0)
        return 4;
    return 0;
}
