#include "xrPhysics/stdafx.h"
#include "xrNetServer/NET_Client.h"
#include "xrNetServer/NET_Server.h"
#include "xrSound/Sound.h"
#include "xrEngine/pure.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrPhysics/PHIsland.h"
#include "xrPhysics/console_vars.h"
#include "xr_sha.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <openssl/dsa.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>

enum Console_mark : int;
bool is_console_mark(Console_mark) { return false; }
void printLuaStack() {}
u32 build_id = 0;
LPCSTR build_date = __DATE__;
xr_string get_modded_exes_version_string() { return "0.0-h0"; }
LPCSTR get_modded_exes_name() { return "monolith-vk"; }
CConsole* Console = nullptr;
void CConsole::Execute(LPCSTR) {}
bool layer2_image_codecs();

namespace
{
#ifndef ALC_HRTF_STATUS_SOFT
#define ALC_HRTF_STATUS_SOFT 0x1993
#define ALC_HRTF_DISABLED_SOFT 0x0000
#endif

bool sound(bool efx)
{
    psSoundFlags.set(ss_EFX, efx);
    psSoundTargets = 4;
    CSound_manager_interface::_create(0);
    CSound_manager_interface::_create(1);

    bool ok = false;
    if (alcGetCurrentContext() && FS.exist("$game_sounds$", "music\\guitar_4.ogg"))
    {
        bool hrtf_ok = true;
        if (std::getenv("ALSOFT_CONF") == nullptr)
        {
            if (ALCdevice* dev = alcGetContextsDevice(alcGetCurrentContext());
                dev && alcIsExtensionPresent(dev, "ALC_SOFT_HRTF"))
            {
                ALCint hrtf_status = -1;
                alcGetIntegerv(dev, ALC_HRTF_STATUS_SOFT, 1, &hrtf_status);
                if (hrtf_status != ALC_HRTF_DISABLED_SOFT)
                {
                    std::cerr << "Unexpected default HRTF status=" << hrtf_status << '\n';
                    hrtf_ok = false;
                }
            }
        }
        ref_sound clip;
        clip.create("music\\guitar_4", st_Effect, sg_SourceType);
        Sound->pause_emitters(false);
        const Fvector position{0.f, 0.f, 0.f};
        const Fvector forward{0.f, 0.f, 1.f};
        const Fvector up{0.f, 1.f, 0.f};
        Sound->update(position, forward, up);
        clip.play(nullptr, sm_2D);
        CSound_stats stats{};
        for (int frame = 0; frame < 5; ++frame)
            Sound->update(position, forward, up);
        Sound->statistic(&stats, nullptr);
        ok = hrtf_ok && stats._rendered == 1 && stats._cache_misses > 0 && alGetError() == AL_NO_ERROR;
        if (!ok)
            std::cerr << "Audio targets=" << stats._rendered << ", decoded blocks=" << stats._cache_misses << '\n';
        clip.stop();
        clip.destroy();
        Sound->update(position, forward, up);
    }
    CSound_manager_interface::_destroy();
    return ok;
}

bool physics()
{
    CPHIsland island{};
    island.Init();
    auto* world = island.DWorld();
    dWorldSetGravity(world, 0, -9.81f, 0);
    dBodyID body = dBodyCreate(nullptr);
    dMass mass;
    dMassSetSphereTotal(&mass, 1.f, 0.1f);
    dBodySetMass(body, &mass);
    island.AddBody(body);
    const auto falls = [&](bool bullet)
    {
        ph_console::ph_use_bullet = bullet;
        dBodySetPosition(body, 0, 1, 0);
        dBodySetLinearVel(body, 0, 0, 0);
        island.Step(fixed_step);
        return dBodyGetPosition(body)[1] < 1.f && dBodyGetLinearVel(body)[1] < 0.f;
    };
    bool ok = falls(false);
#ifdef XRAY_TEST_BULLET
    ok = falls(true) && ok;
#endif
    island.RemoveBody(body);
    dBodyDestroy(body);
    return ok;
}

class EchoServer final : public IPureServer
{
public:
    using IPureServer::IPureServer;
    IClient* client_Create() override { return xr_new<IClient>(device_timer); }
    void client_Replicate() override {}
    void client_Destroy(IClient* client) override
    {
        net_players.FindAndEraseClient([client](IClient* entry) { return entry == client; });
        xr_delete(client);
    }

private:
    IClient* new_client(SClientConnectData* data) override
    {
        auto* peer = client_Create();
        peer->ID = data->clientID;
        net_players.AddNewClient(peer);
        return peer;
    }

    u32 OnMessage(NET_Packet& packet, ClientID sender) override
    {
        SendTo(sender, packet);
        return 0;
    }
};

bool network()
{
    CTimer timer;
    timer.Start();
    EchoServer server(&timer);
    IPureClient client(&timer);
    GameDescriptionData description{};
    xr_strcpy(description.map_name, "l05_bar");
    if (server.Connect("l05_bar/single/alife", description) != IPureServer::ErrNoError ||
        client.Connect("192.0.2.1") || !client.net_isFails_Connect() ||
        !client.Connect("localhost/name=smoke") || !client.net_isCompleted_Connect() ||
        !client.net_IsSyncronised() || !server.HasBandwidth(server.GetClientByID(client.GetClientID())))
        return false;

    NET_Packet packet;
    packet.w_begin(42);
    packet.w_u32(1337);
    client.Send(packet, net_flags(TRUE));
    client.StartProcessQueue();
    NET_Packet* reply = client.net_msg_Retreive();
    u16 type = 0;
    if (reply)
        reply->r_begin(type);
    const bool delivered = reply && type == 42 && reply->r_u32() == 1337;
    if (reply)
        client.net_msg_Release();
    client.EndProcessQueue();
    const bool counted = server.GetStatistic()->bytes_in == packet.B.count &&
        client.GetStatistic().dwBytesReceived == packet.B.count;
    server.Disconnect();
    const bool disconnected = client.net_isDisconnected() && server.GetClientsCount() == 0;
    const bool reconnected = server.Connect("l05_bar/single", description) == IPureServer::ErrNoError &&
        client.Connect("127.0.0.1");
    client.Disconnect();
    server.Disconnect();
    return delivered && counted && disconnected && reconnected;
}

bool crypto_contract()
{
    const u8 message[]{'a', 'b', 'c'};
    // The engine wrapper uses the legacy SHA_Init algorithm (SHA-0).
    const u8 expected[]{0x01, 0x64, 0xb8, 0xa9, 0x14, 0xcd, 0x2a, 0x5e, 0x74, 0xc4,
        0xf7, 0xff, 0x08, 0x2c, 0x4d, 0x97, 0xf1, 0xed, 0xf8, 0x80};
    ::crypto::xr_sha256 sha;
    sha.start_calculate(message, sizeof(message));
    while (!sha.continue_calculate()) {}
    if (std::memcmp(sha.pointer(), expected, sizeof(expected)) != 0)
        return false;

    std::unique_ptr<DSA, decltype(&DSA_free)> key(DSA_new(), DSA_free);
    unsigned char signature[256];
    unsigned int length = 0;
    return key && DSA_generate_parameters_ex(key.get(), 1024, nullptr, 0, nullptr, nullptr, nullptr) == 1 &&
        DSA_generate_key(key.get()) == 1 &&
        DSA_sign(0, expected, sizeof(expected), signature, &length, key.get()) == 1 &&
        DSA_verify(0, expected, sizeof(expected), signature, length, key.get()) == 1;
}
}

int main()
{
    const std::filesystem::path work = std::filesystem::path(TEST_WORK_DIR) / "layer2";
    std::filesystem::create_directories(work / "appdata/logs");
    const auto fsgame = work / "fsgame.ltx";
    std::ofstream config(fsgame);
    config << "$fs_root$ = false | false | " << ANOMALY_GAME_DIR << "/\n"
           << "$app_data_root$ = true | false | " << (work / "appdata").string() << "/\n"
           << "$arch_dir$ = false | false | $fs_root$ | db\\\n"
           << "$arch_dir_sounds$ = false | false | $arch_dir$ | sounds\\\n"
           << "$game_data$ = false | false | $fs_root$ | gamedata\\\n"
           << "$game_sounds$ = true | false | $game_data$ | sounds\\\n"
           << "$level$ = false | false | $app_data_root$ | level\\\n"
           << "$logs$ = true | false | $app_data_root$ | logs\\\n";
    config.close();
    if (!config)
        return 1;

    Core._initialize("h0_layer2_smoke", nullptr, TRUE, fsgame.c_str());
    bool ok = true;
    const auto check = [&](const char* name, bool pass)
    {
        std::cout << name << (pass ? " OK\n" : " FAILED\n");
        ok &= pass;
    };
    check("xrSound and Vorbis with EFX", sound(true));
    check("xrSound and Vorbis without EFX", sound(false));
    check("xrPhysics ODE and Bullet", physics());
    check("xrNetServer loopback", network());
    check("SHA-0 and DSA", crypto_contract());
    check("JPEG, GIF, Theora and ImGui", layer2_image_codecs());
    Core._destroy();
    return ok ? 0 : 1;
}
