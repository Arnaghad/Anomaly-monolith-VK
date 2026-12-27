#include "../../StdAfx.h"
#include "xrr_settings.h"
#include "../voice/xrr_voice_engine.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

#include <cstring>
#include <string>

namespace xrr
{
namespace
{
Flags32 g_xrr_flags = {
    xrr_flag_online | xrr_flag_host_steam | xrr_flag_show_names | xrr_flag_show_party_hud |
    xrr_flag_allow_save_load | xrr_flag_allow_level_change |
    xrr_flag_voice_enable | xrr_flag_voice_denoise | xrr_flag_voice_radio | xrr_flag_voice_interference};
int g_xrr_lan_port = 27015;
int g_xrr_max_players = 4;
int g_xrr_nameplate_distance = 0;
int g_xrr_ads_overlay_alpha = 15;
int g_xrr_voice_volume = 100;
int g_xrr_voice_radio_volume = 80;
int g_xrr_voice_radio_noise = 100;
int g_xrr_voice_mic_volume = 100;
int g_xrr_voice_sensitivity = 50;
int g_xrr_voice_range = 30;
u32 g_xrr_voice_mode = static_cast<u32>(VoiceMode::ptt);
std::string g_xrr_voice_device;
void (*g_on_settings_changed)() = nullptr;
bool (*g_is_session_connected)() = nullptr;

xr_token g_voice_mode_tokens[] = {
    {"ptt", static_cast<int>(VoiceMode::ptt)},
    {"open", static_cast<int>(VoiceMode::open)},
    {nullptr, 0},
};

class CCC_XrrMask final : public CCC_Mask
{
public:
    CCC_XrrMask(LPCSTR name, Flags32* value, u32 mask) : CCC_Mask(name, value, mask) {}

    void Execute(LPCSTR args) override
    {
        CCC_Mask::Execute(args);
        if (g_on_settings_changed)
            g_on_settings_changed();
    }
};

class CCC_XrrInteger final : public CCC_Integer
{
public:
    CCC_XrrInteger(LPCSTR name, int* value, int min_val, int max_val)
        : CCC_Integer(name, value, min_val, max_val) {}

    void Execute(LPCSTR args) override
    {
        CCC_Integer::Execute(args);
        if (g_on_settings_changed)
            g_on_settings_changed();
    }
};

class CCC_XrrVoiceDevice final : public IConsole_Command
{
public:
    CCC_XrrVoiceDevice() : IConsole_Command("xrr_voice_device")
    {
        bEmptyArgsHandled = true;
        bLowerCaseArgs = false;
    }

    void Execute(LPCSTR args) override
    {
        std::string v(args ? args : "");
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
            v.erase(v.begin());
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t'))
            v.pop_back();
        if (v.size() >= sizeof(TStatus))
            v.resize(sizeof(TStatus) - 1);
        if (v == "default")
            v.clear();
        g_xrr_voice_device = std::move(v);
        if (g_on_settings_changed)
            g_on_settings_changed();
    }

    void Status(TStatus& S) override
    {
        xr_strcpy(S, g_xrr_voice_device.empty() ? "default" : g_xrr_voice_device.c_str());
    }

    void Info(TInfo& I) override
    {
        xr_strcpy(I, "microphone device name or 'default'");
    }
};

class CCC_XrrVoiceSelftest final : public IConsole_Command
{
public:
    CCC_XrrVoiceSelftest() : IConsole_Command("xrr_voice_selftest")
    {
        bEmptyArgsHandled = true;
        bLowerCaseArgs = true;
    }

    void Execute(LPCSTR args) override
    {
        const bool on = args && (std::strcmp(args, "on") == 0 || std::strcmp(args, "1") == 0);
        voice_selftest_set(on, g_is_session_connected && g_is_session_connected());
    }

    void Status(TStatus& S) override
    {
        const auto st = voice_selftest_status();
        xr_strcpy(S, std::string(st).c_str());
    }

    void Save(IWriter*) override {}

    void Info(TInfo& I) override
    {
        xr_strcpy(I, "on | off (microphone self-test loopback)");
    }
};
} // namespace

bool xrr_online_enabled() { return g_xrr_flags.test(xrr_flag_online) != FALSE; }
bool xrr_steam_enabled() { return g_xrr_flags.test(xrr_flag_steam) != FALSE; }
void set_xrr_steam_initial_flag(bool enabled) { g_xrr_flags.set(xrr_flag_steam, enabled ? TRUE : FALSE); }
bool xrr_host_steam_enabled() { return g_xrr_flags.test(xrr_flag_host_steam) != FALSE; }
bool xrr_allow_save_load() { return g_xrr_flags.test(xrr_flag_allow_save_load) != FALSE; }
bool xrr_allow_level_change() { return g_xrr_flags.test(xrr_flag_allow_level_change) != FALSE; }
bool xrr_friendly_fire_enabled() { return g_xrr_flags.test(xrr_flag_friendly_fire) != FALSE; }
bool xrr_show_names_enabled() { return g_xrr_flags.test(xrr_flag_show_names) != FALSE; }
bool xrr_show_party_hud_enabled() { return g_xrr_flags.test(xrr_flag_show_party_hud) != FALSE; }
int xrr_nameplate_distance() { return g_xrr_nameplate_distance; }
int xrr_ads_overlay_alpha() { return g_xrr_ads_overlay_alpha; }
int xrr_lan_port() { return g_xrr_lan_port; }
int xrr_max_players() { return g_xrr_max_players; }

bool xrr_voice_enabled() { return g_xrr_flags.test(xrr_flag_voice_enable) != FALSE; }
bool xrr_voice_denoise_enabled() { return g_xrr_flags.test(xrr_flag_voice_denoise) != FALSE; }
bool xrr_voice_radio_enabled() { return g_xrr_flags.test(xrr_flag_voice_radio) != FALSE; }
bool xrr_voice_interference_enabled() { return g_xrr_flags.test(xrr_flag_voice_interference) != FALSE; }
int xrr_voice_volume() { return g_xrr_voice_volume; }
int xrr_voice_radio_volume() { return g_xrr_voice_radio_volume; }
int xrr_voice_radio_noise() { return g_xrr_voice_radio_noise; }
int xrr_voice_mic_volume() { return g_xrr_voice_mic_volume; }
int xrr_voice_sensitivity() { return g_xrr_voice_sensitivity; }
int xrr_voice_range() { return g_xrr_voice_range; }
VoiceMode xrr_voice_mode() { return static_cast<VoiceMode>(g_xrr_voice_mode); }
std::string_view xrr_voice_device() { return g_xrr_voice_device; }

void register_settings_commands(void (*on_changed)(), bool (*is_session_connected)())
{
    g_on_settings_changed = on_changed;
    g_is_session_connected = is_session_connected;
    static CCC_XrrMask cmd_online("xrr_online", &g_xrr_flags, xrr_flag_online);
    static CCC_XrrMask cmd_steam("xrr_steam", &g_xrr_flags, xrr_flag_steam);
    static CCC_XrrMask cmd_host_steam("xrr_host_steam", &g_xrr_flags, xrr_flag_host_steam);
    static CCC_XrrMask cmd_save("xrr_allow_save_load", &g_xrr_flags, xrr_flag_allow_save_load);
    static CCC_XrrMask cmd_level("xrr_allow_level_change", &g_xrr_flags, xrr_flag_allow_level_change);
    static CCC_XrrMask cmd_ff("xrr_friendly_fire", &g_xrr_flags, xrr_flag_friendly_fire);
    static CCC_XrrMask cmd_show_names("xrr_show_names", &g_xrr_flags, xrr_flag_show_names);
    static CCC_XrrMask cmd_show_party_hud("xrr_show_party_hud", &g_xrr_flags, xrr_flag_show_party_hud);
    static CCC_XrrInteger cmd_nameplate_distance("xrr_nameplate_distance", &g_xrr_nameplate_distance, 0, 300);
    static CCC_XrrInteger cmd_ads_overlay_alpha("xrr_ads_overlay_alpha", &g_xrr_ads_overlay_alpha, 0, 100);
    static CCC_XrrInteger cmd_lan_port("xrr_lan_port", &g_xrr_lan_port, 1024, 65535);
    static CCC_XrrInteger cmd_max_players("xrr_max_players", &g_xrr_max_players, 2, 8);

    static CCC_XrrMask cmd_voice_enable("xrr_voice_enable", &g_xrr_flags, xrr_flag_voice_enable);
    static CCC_XrrMask cmd_voice_denoise("xrr_voice_denoise", &g_xrr_flags, xrr_flag_voice_denoise);
    static CCC_XrrMask cmd_voice_radio("xrr_voice_radio", &g_xrr_flags, xrr_flag_voice_radio);
    static CCC_XrrMask cmd_voice_interference("xrr_voice_interference", &g_xrr_flags, xrr_flag_voice_interference);
    static CCC_XrrInteger cmd_voice_volume("xrr_voice_volume", &g_xrr_voice_volume, 0, 200);
    static CCC_XrrInteger cmd_voice_radio_volume("xrr_voice_radio_volume", &g_xrr_voice_radio_volume, 0, 100);
    static CCC_XrrInteger cmd_voice_radio_noise("xrr_voice_radio_noise", &g_xrr_voice_radio_noise, 0, 100);
    static CCC_XrrInteger cmd_voice_mic_volume("xrr_voice_mic_volume", &g_xrr_voice_mic_volume, 0, 300);
    static CCC_XrrInteger cmd_voice_sensitivity("xrr_voice_sensitivity", &g_xrr_voice_sensitivity, 0, 100);
    static CCC_XrrInteger cmd_voice_range("xrr_voice_range", &g_xrr_voice_range, 5, 100);
    static CCC_Token cmd_voice_mode("xrr_voice_mode", &g_xrr_voice_mode, g_voice_mode_tokens);
    static CCC_XrrVoiceDevice cmd_voice_device;
    static CCC_XrrVoiceSelftest cmd_voice_selftest;

    Console->AddCommand(&cmd_online);
    Console->AddCommand(&cmd_steam);
    Console->AddCommand(&cmd_host_steam);
    Console->AddCommand(&cmd_save);
    Console->AddCommand(&cmd_level);
    Console->AddCommand(&cmd_ff);
    Console->AddCommand(&cmd_show_names);
    Console->AddCommand(&cmd_show_party_hud);
    Console->AddCommand(&cmd_nameplate_distance);
    Console->AddCommand(&cmd_ads_overlay_alpha);
    Console->AddCommand(&cmd_lan_port);
    Console->AddCommand(&cmd_max_players);

    Console->AddCommand(&cmd_voice_enable);
    Console->AddCommand(&cmd_voice_denoise);
    Console->AddCommand(&cmd_voice_radio);
    Console->AddCommand(&cmd_voice_interference);
    Console->AddCommand(&cmd_voice_volume);
    Console->AddCommand(&cmd_voice_radio_volume);
    Console->AddCommand(&cmd_voice_radio_noise);
    Console->AddCommand(&cmd_voice_mic_volume);
    Console->AddCommand(&cmd_voice_sensitivity);
    Console->AddCommand(&cmd_voice_range);
    Console->AddCommand(&cmd_voice_mode);
    Console->AddCommand(&cmd_voice_device);
    Console->AddCommand(&cmd_voice_selftest);
}
} // namespace xrr
