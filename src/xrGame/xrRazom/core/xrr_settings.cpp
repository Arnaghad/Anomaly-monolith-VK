#include "../../StdAfx.h"
#include "xrr_settings.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

namespace xrr
{
namespace
{
Flags32 g_xrr_flags = {xrr_flag_online | xrr_flag_host_steam | xrr_flag_show_names | xrr_flag_show_party_hud};
int g_xrr_lan_port = 27015;
int g_xrr_max_players = 4;
void (*g_on_settings_changed)() = nullptr;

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
} // namespace

bool xrr_online_enabled() { return g_xrr_flags.test(xrr_flag_online) != FALSE; }
bool xrr_steam_enabled() { return g_xrr_flags.test(xrr_flag_steam) != FALSE; }
bool xrr_host_steam_enabled() { return g_xrr_flags.test(xrr_flag_host_steam) != FALSE; }
bool xrr_show_names_enabled() { return g_xrr_flags.test(xrr_flag_show_names) != FALSE; }
bool xrr_show_party_hud_enabled() { return g_xrr_flags.test(xrr_flag_show_party_hud) != FALSE; }
int xrr_lan_port() { return g_xrr_lan_port; }
int xrr_max_players() { return g_xrr_max_players; }

void register_settings_commands(void (*on_changed)())
{
    g_on_settings_changed = on_changed;
    static CCC_XrrMask cmd_online("xrr_online", &g_xrr_flags, xrr_flag_online);
    static CCC_XrrMask cmd_steam("xrr_steam", &g_xrr_flags, xrr_flag_steam);
    static CCC_XrrMask cmd_host_steam("xrr_host_steam", &g_xrr_flags, xrr_flag_host_steam);
    static CCC_XrrMask cmd_show_names("xrr_show_names", &g_xrr_flags, xrr_flag_show_names);
    static CCC_XrrMask cmd_show_party_hud("xrr_show_party_hud", &g_xrr_flags, xrr_flag_show_party_hud);
    static CCC_XrrInteger cmd_lan_port("xrr_lan_port", &g_xrr_lan_port, 1024, 65535);
    static CCC_XrrInteger cmd_max_players("xrr_max_players", &g_xrr_max_players, 2, 8);
    Console->AddCommand(&cmd_online);
    Console->AddCommand(&cmd_steam);
    Console->AddCommand(&cmd_host_steam);
    Console->AddCommand(&cmd_show_names);
    Console->AddCommand(&cmd_show_party_hud);
    Console->AddCommand(&cmd_lan_port);
    Console->AddCommand(&cmd_max_players);
}
} // namespace xrr
