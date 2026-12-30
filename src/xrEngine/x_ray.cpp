//-----------------------------------------------------------------------------
// File: x_ray.cpp
//
// Programmers:
// Oles - Oles Shishkovtsov
// AlexMX - Alexander Maksimchuk
//-----------------------------------------------------------------------------
#include "stdafx.h"
#include <cstdlib>
#include <string>
#ifdef XRAY_ENABLE_XRRAZOM
#include "../xrGame/xrRazom/xrr_engine_session.h"
#ifdef _WIN32
#include "../xrGame/xrRazom/net/xrr_wine_steam_overlay.h"
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#endif
#endif
#include "IGame_Level.h"
#include "IGame_Persistent.h"

#include "dedicated_server_only.h"
#include "no_single.h"
#include "../xrNetServer/NET_AuthCheck.h"

#include "xr_input.h"
#include "XR_IOConsole.h"
#include "x_ray.h"
#include "renderer_selection.h"

extern xray::render_select::RuntimeRendererState g_renderer_runtime_state;
extern xr_token* vid_quality_token;

#ifdef XRAY_ENABLE_XRRAZOM
static bool parse_xrr_ltx_bool(std::string_view line, std::string_view key, bool& out_val)
{
	while (!line.empty() && (line.front() == ' ' || line.front() == '\t' || line.front() == '\r'))
		line.remove_prefix(1);
	while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r'))
		line.remove_suffix(1);
	if (line.empty() || line[0] == ';' || line[0] == '#')
		return false;
	if (line.size() <= key.size())
		return false;
	for (std::size_t i = 0; i < key.size(); ++i)
	{
		const unsigned char a = static_cast<unsigned char>(line[i]);
		const unsigned char b = static_cast<unsigned char>(key[i]);
		const unsigned char la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a + ('a' - 'A')) : a;
		if (la != b)
			return false;
	}
	if (line[key.size()] != ' ' && line[key.size()] != '\t')
		return false;
	std::string_view val = line.substr(key.size());
	while (!val.empty() && (val.front() == ' ' || val.front() == '\t'))
		val.remove_prefix(1);
	while (!val.empty() && (val.back() == ' ' || val.back() == '\t' || val.back() == '\r'))
		val.remove_suffix(1);
	if (val == "on" || val == "ON" || val == "1" || val == "true" || val == "TRUE")
	{
		out_val = true;
		return true;
	}
	if (val == "off" || val == "OFF" || val == "0" || val == "false" || val == "FALSE")
	{
		out_val = false;
		return true;
	}
	return false;
}

static void resolve_console_config_file(char* out_cfg_file, std::size_t out_size)
{
	const std::string cfg = xray::render_select::extract_ltx_config_name(Core.Params ? Core.Params : "");
	xr_strcpy(out_cfg_file, out_size, cfg.c_str());
}

static std::string get_current_executable_path()
{
#ifdef _WIN32
	char buf[MAX_PATH * 4]{};
	const DWORD len = GetModuleFileNameA(nullptr, buf, static_cast<DWORD>(sizeof(buf)));
	if (len > 0 && len < sizeof(buf))
		return std::string(buf, len);
	return {};
#else
	char buf[4096]{};
	const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
	if (len > 0)
		return std::string(buf, static_cast<std::size_t>(len));
	return {};
#endif
}

static bool read_user_ltx_steam_enabled()
{
	string_path cfg_name;
	resolve_console_config_file(cfg_name, sizeof(cfg_name));
	if (!strext(cfg_name))
		xr_strcat(cfg_name, ".ltx");

	string_path cfg_full_name;
	FS.update_path(cfg_full_name, "$app_data_root$", cfg_name);
	if (NULL == FS.exist(cfg_full_name))
		FS.update_path(cfg_full_name, "$fs_root$", cfg_name);
	if (NULL == FS.exist(cfg_full_name))
		xr_strcpy(cfg_full_name, cfg_name);

	bool online = true;
	bool steam = false;
	IReader* F = FS.r_open(cfg_full_name);
	if (F != NULL)
	{
		string1024 str;
		while (!F->eof())
		{
			F->r_string(str, sizeof(str));
			parse_xrr_ltx_bool(str, "xrr_online", online);
			parse_xrr_ltx_bool(str, "xrr_steam", steam);
		}
		FS.r_close(F);
	}
	return online && steam;
}
#endif

static std::string read_user_ltx_renderer_line(LPCSTR cfg_file)
{
	if (!cfg_file || !cfg_file[0])
		return {};

	string_path cfg_name;
	xr_strcpy(cfg_name, cfg_file);
	if (!strext(cfg_name))
		xr_strcat(cfg_name, ".ltx");

	string_path cfg_full_name;
	FS.update_path(cfg_full_name, "$app_data_root$", cfg_name);
	if (NULL == FS.exist(cfg_full_name))
		FS.update_path(cfg_full_name, "$fs_root$", cfg_name);
	if (NULL == FS.exist(cfg_full_name))
		xr_strcpy(cfg_full_name, cfg_name);

	std::string found;
	IReader* F = FS.r_open(cfg_full_name);
	if (F != NULL)
	{
		string1024 str;
		while (!F->eof())
		{
			F->r_string(str, sizeof(str));
			const std::string normalized = xray::render_select::normalize_user_ltx_renderer_token(str);
			if (!normalized.empty())
				found = normalized;
		}
		FS.r_close(F);
	}
	return found;
}
#include "std_classes.h"
#include "GameFont.h"
#include "LightAnimLibrary.h"
#include "../xrCDB/ISpatial.h"
#ifdef _WIN32
#include "resource.h"
#include "Text_Console.h"
#include <process.h>
#include <discord/discord.h>
#else
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <string>
#include <vector>
#include <unistd.h>
#endif
#include <locale.h>

#include <unicode/unistr.h>
#include <unicode/ucnv.h>
#include "../xrCore/profiler.h"

#include "xrSASH.h"
#include "MonitorList.h"

//#include "securom_api.h"


//---------------------------------------------------------------------
#define XRAY_MONOLITH_VERSION "X-Ray Monolith v1.5.3"
ENGINE_API CInifile* pGameIni = NULL;
BOOL g_bIntroFinished = FALSE;
#ifdef _WIN32
extern void Intro(void* fn);
extern void Intro_DSHOW(void* fn);
extern int PASCAL IntroDSHOW_wnd(HINSTANCE hInstC, HINSTANCE hInstP, LPSTR lpCmdLine, int nCmdShow);
#endif
//int max_load_stage = 0;

// computing build id
XRCORE_API LPCSTR build_date;
XRCORE_API u32 build_id;

#ifdef MASTER_GOLD
# define NO_MULTI_INSTANCES
#endif // #ifdef MASTER_GOLD


//Discord
#ifdef _WIN32
discord::Core* discord_core{};
discord::Activity discordPresence{};
static int64_t StartTime;
bool use_discord = true;
#pragma comment(lib, "discord_game_sdk.lib")
#else
bool use_discord = false;
#endif
rpc_info discord_gameinfo;
rpc_strings discord_strings;
float discord_update_rate = .5f;

//UTF-8 (ICU)
#pragma comment(lib, "icuuc.lib")
//#pragma comment(lib, "sicuuc.lib")
//#pragma comment(lib, "sicudt.lib")

//Reshade
#ifdef _WIN32
#pragma comment(lib, "reshadecompat.lib")
bool use_reshade = false;
extern bool init_reshade();
extern void unregister_reshade();
#else
bool use_reshade = false;
bool init_reshade() { return false; }
void unregister_reshade() {}
void render_reshade_effects() {}
#endif
extern void GetMonitorResolution(u32& horizontal, u32& vertical);
extern void GetMonitorPosition(int& x, int& y);

//ImGui
#pragma comment(lib, "imgui.lib")

static LPSTR month_id[12] =
{
	"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

static int days_in_month[12] =
{
	31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

static int start_day = 31; // 31
static int start_month = 1; // January
static int start_year = 1999; // 1999

// binary hash, mainly for copy-protection

#ifndef DEDICATED_SERVER

#include <ctype.h>

#define DEFAULT_MODULE_HASH "3CAABCFCFF6F3A810019C6A72180F166"
static char szEngineHash[33] = DEFAULT_MODULE_HASH;

#endif // DEDICATED_SERVER

void compute_build_id()
{
	build_date = __DATE__;

	int days;
	int months = 0;
	int years;
	string16 month;
	string256 buffer;
	xr_strcpy(buffer, __DATE__);
	sscanf(buffer, "%s %d %d", month, &days, &years);

	for (int i = 0; i < 12; i++)
	{
		if (_stricmp(month_id[i], month))
			continue;

		months = i;
		break;
	}

	build_id = (years - start_year) * 365 + days - start_day;

	for (int i = 0; i < months; ++i)
		build_id += days_in_month[i];

	for (int i = 0; i < start_month - 1; ++i)
		build_id -= days_in_month[i];
}

//---------------------------------------------------------------------
// 2446363
// umbt@ukr.net
//////////////////////////////////////////////////////////////////////////
struct _SoundProcessor : public pureFrame
{
	virtual void _BCL OnFrame()
	{
		//Msg ("------------- sound: %d [%3.2f,%3.2f,%3.2f]",u32(Device.dwFrame),VPUSH(Device.vCameraPosition));
		Device.Statistic->Sound.Begin();
		::Sound->update(Device.vCameraPosition, Device.vCameraDirection, Device.vCameraTop);
		Device.Statistic->Sound.End();
	}
} SoundProcessor;

//////////////////////////////////////////////////////////////////////////
// global variables
ENGINE_API CApplication* pApp = NULL;
#ifdef _WIN32
static HWND logoWindow = NULL;
#endif

int doLauncher();
void doBenchmark(LPCSTR name);
ENGINE_API bool g_bBenchmark = false;
string512 g_sBenchmarkName;


ENGINE_API string512 g_sLaunchOnExit_params;
ENGINE_API string512 g_sLaunchOnExit_app;
ENGINE_API string_path g_sLaunchWorkingFolder;
// -------------------------------------------
// startup point
void InitEngine()
{
	Engine.Initialize();
	while (!g_bIntroFinished) Sleep(100);
	Device.Initialize();
}

struct path_excluder_predicate
{
	explicit path_excluder_predicate(xr_auth_strings_t const* ignore) :
		m_ignore(ignore)
	{
	}

	bool xr_stdcall is_allow_include(LPCSTR path)
	{
		if (!m_ignore)
			return true;

		return allow_to_include_path(*m_ignore, path);
	}

	xr_auth_strings_t const* m_ignore;
};

extern float g_fTimeFactor;

PROTECT_API void InitSettings()
{
	string_path fname;
	FS.update_path(fname, "$game_config$", "system.ltx");
#ifdef DEBUG
    Msg("Updated path to system.ltx is %s", fname);
#endif // #ifdef DEBUG
	pSettings = xr_new<CInifile>(fname, TRUE);
	CHECK_OR_EXIT(0 != pSettings->section_count(),
	              make_string("Cannot find file %s.\nReinstalling application may fix this problem.", fname));

	xr_auth_strings_t tmp_ignore_pathes;
	xr_auth_strings_t tmp_check_pathes;
	fill_auth_check_params(tmp_ignore_pathes, tmp_check_pathes);

	path_excluder_predicate tmp_excluder(&tmp_ignore_pathes);
	CInifile::allow_include_func_t tmp_functor;
	tmp_functor.bind(&tmp_excluder, &path_excluder_predicate::is_allow_include);
	pSettingsAuth = xr_new<CInifile>(
		fname,
		TRUE,
		TRUE,
		FALSE,
		0,
		tmp_functor
	);

	FS.update_path(fname, "$game_config$", "game.ltx");
	pGameIni = xr_new<CInifile>(fname, TRUE);
	CHECK_OR_EXIT(0 != pGameIni->section_count(),
	              make_string("Cannot find file %s.\nReinstalling application may fix this problem.", fname));

	g_fTimeFactor = pSettings->r_float("alife", "time_factor");
}

#ifndef DEDICATED_SERVER
static void select_and_apply_startup_renderer()
{
	const std::string user_ltx_tok = read_user_ltx_renderer_line(Console->ConfigFile);
	const std::string exe_path = get_current_executable_path();
	const bool perfhud_hack = Core.Params && strstr(Core.Params, "-perfhud_hack") != nullptr;

	if (Engine.External.SelectStartupRenderer(
			Core.ProcessParams ? Core.ProcessParams : "",
			Core.CommandLineFileParams ? Core.CommandLineFileParams : "",
			user_ltx_tok.c_str(),
			exe_path.c_str(),
			perfhud_hack))
	{
		const char* selected = Engine.External.GetSelectedRendererToken();
		if (selected && selected[0])
		{
			string128 cmd_buf;
			xr_sprintf(cmd_buf, "renderer %s", selected);
			Console->Execute(cmd_buf);
		}
	}
}
#endif

PROTECT_API void InitConsole()
{
	////SECUROM_MARKER_SECURITY_ON(5)

#if defined(DEDICATED_SERVER) && defined(_WIN32)
    {
        Console = xr_new<CTextConsole>();
    }
#else
	// else
	{
		Console = xr_new<CConsole>();
	}
#endif
	Console->Initialize();

	resolve_console_config_file(Console->ConfigFile, sizeof(Console->ConfigFile));

	////SECUROM_MARKER_SECURITY_OFF(5)
}

PROTECT_API void InitInput()
{
	BOOL bCaptureInput = FALSE; // !strstr(Core.Params, "-i");

	pInput = xr_new<CInput>(bCaptureInput);
}

void destroyInput()
{
	xr_delete(pInput);
}

PROTECT_API void InitSound1()
{
	CSound_manager_interface::_create(0);
}

PROTECT_API void InitSound2()
{
	CSound_manager_interface::_create(1);
}

void destroySound()
{
	CSound_manager_interface::_destroy();
}

void destroySettings()
{
	auto s = const_cast<CInifile**>(&pSettings);
	xr_delete(*s);
	auto sa = const_cast<CInifile**>(&pSettingsAuth);
	xr_delete(*sa);
	xr_delete(pGameIni);
}

void destroyConsole()
{
	Console->Execute("cfg_save");
	Console->Destroy();
	xr_delete(Console);
}

void destroyEngine()
{
	Device.Destroy();
	Engine.Destroy();
}

void execUserScript()
{
	Console->Execute("default_controls");
	Console->ExecuteScript(Console->ConfigFile);
    if (Console->GetBool("dump_cvar_enable"))
	    Console->Execute("dump_cvar");
}

void slowdownthread(void*)
{
	PROF_EVENT();

	// Sleep (30*1000);
	for (;;)
	{
		if (Device.Statistic->fFPS < 30) Sleep(1);
		if (Device.mt_bMustExit) return;
		if (0 == pSettings) return;
		if (0 == Console) return;
		if (0 == pInput) return;
		if (0 == pApp) return;
	}
}

LPCSTR xr_ToUTF8(LPCSTR input, int max_length)
{
	UErrorCode errorCode = U_ZERO_ERROR;
	UConverter *conv_from = ucnv_open("cp1251", &errorCode);
	R_ASSERT3(conv_from, "[Discord RPC] Error creating UConverter!\n", std::to_string(errorCode).c_str());

	std::vector<UChar> converted(strlen(input) * 2);
	int32_t conv_len = ucnv_toUChars(conv_from, &converted[0], converted.size(), input, strlen(input), &errorCode);
	if (errorCode != U_ZERO_ERROR)
	{
		Msg("[Discord RPC] Failed to convert string! (%s)", std::to_string(errorCode).c_str());
		return input;
	}

	converted.resize(conv_len);
	ucnv_close(conv_from);

	// needs to be static so the data buffer is still valid after this function returns
	static std::string g;
	g.clear();

	g.resize(converted.size() * 4);

	UConverter *conv_u8 = ucnv_open("UTF-8", &errorCode);
	int32_t u8_len = ucnv_fromUChars(conv_u8, &g[0], g.size(), &converted[0], converted.size(), &errorCode);
	if (errorCode != U_ZERO_ERROR)
	{
		Msg("[Discord RPC] Failed to convert string! (%s)", std::to_string(errorCode).c_str());
		return input;
	}

	g.resize(_min(u8_len, max_length));
	ucnv_close(conv_u8);

	return g.data();
}

//Discord Rich Presence - Rezy ------------------------------------------------
#ifdef _WIN32
void DiscordLog(discord::LogLevel level, std::string message)
{
	Msg("[Discord RPC]: %s", message.c_str());
}

void updateDiscordPresence()
{
	PROF_EVENT();

	if (!use_discord)
		return;

	static char details_buffer[128];
	static char state_buffer[128];

	// Main Menu
	if (discord_gameinfo.mainmenu)
	{
		snprintf(state_buffer, 128, discord_strings.mainmenu);
		discordPresence.GetAssets().SetLargeImage("gamelogo");
		discordPresence.GetAssets().SetLargeText("");
		discordPresence.GetAssets().SetSmallImage("");
		discordPresence.GetAssets().SetSmallText("");
			
		// Pause Menu
		if (discord_gameinfo.ingame)
			snprintf(state_buffer, 128, discord_strings.paused);
		else
			discordPresence.SetDetails("");
	}	

	// Loading
	else if (discord_gameinfo.loadscreen)
	{
		snprintf(state_buffer, 128, discord_strings.loading);
		discordPresence.SetDetails("");
		discordPresence.GetAssets().SetLargeImage("gamelogo");
		discordPresence.GetAssets().SetLargeText("");
		discordPresence.GetAssets().SetSmallImage("");
		discordPresence.GetAssets().SetSmallText("");
		discord_gameinfo.ex_update = true;
	}

	// In Game
	else if (discord_gameinfo.ingame)
	{
		// Time + Level Name
		char levelname_time[128];
		if (discord_gameinfo.level_name && discord_gameinfo.currenttime)
		{
			snprintf(levelname_time, 128, "%s | %s", discord_gameinfo.level_name, discord_gameinfo.currenttime);
			discordPresence.GetAssets().SetLargeText(levelname_time);
		}
		else if (discord_gameinfo.level_name)
		{
			snprintf(levelname_time, 128, discord_gameinfo.level_name);
			discordPresence.GetAssets().SetLargeText(levelname_time);
		}
		else
			discord_gameinfo.ex_update = true;

		//Faction, Rank, Rep
		if (discord_gameinfo.faction && discord_gameinfo.faction_name)
		{
			discordPresence.GetAssets().SetSmallImage(discord_gameinfo.faction);
			char rank_faction_rep[128];
			if (discord_gameinfo.rank_name && discord_gameinfo.reputation)
				snprintf(rank_faction_rep, 128, "%s | %s", discord_gameinfo.rank_name, discord_gameinfo.reputation);
			else
				snprintf(rank_faction_rep, 128, discord_gameinfo.faction_name);
			discordPresence.GetAssets().SetSmallText(rank_faction_rep);
		}

		// GameMode + Active Task
		if (discord_gameinfo.gamemode)
		{
			if (discord_gameinfo.task_name && 0 != xr_strcmp(discord_gameinfo.task_name, ""))
				snprintf(details_buffer, 128, "%s | %s", discord_gameinfo.gamemode, discord_gameinfo.task_name);
			else
				snprintf(details_buffer, 128, discord_gameinfo.gamemode);
			discordPresence.SetDetails(details_buffer);
		}

		// God Mode
		if (discord_gameinfo.godmode)
			snprintf(state_buffer, 128, discord_strings.godmode);

		// Health
		else if (discord_gameinfo.health)
		{
			// Iron Man
			if (discord_gameinfo.ironman && discord_gameinfo.lives_left)
			{
				if (discord_gameinfo.lives_left == 0 || discord_gameinfo.lives_left > 1)
					snprintf(state_buffer, 128, "%s: %i | %i %s", discord_strings.health, discord_gameinfo.health,
					        discord_gameinfo.lives_left, discord_strings.livesleft);
				else
					snprintf(state_buffer, 128, "%s: %i | %i %s", discord_strings.health, discord_gameinfo.health,
					        discord_gameinfo.lives_left, discord_strings.livesleftsingle);
			}

			// Azazel
			else if (discord_gameinfo.possessed_lives)
			{
				if (discord_gameinfo.possessed_lives == 0 || discord_gameinfo.possessed_lives > 1)
					snprintf(state_buffer, 128, "%s: %i | %i %s", discord_strings.health, discord_gameinfo.health,
					        discord_gameinfo.possessed_lives, discord_strings.livespossessed);
				else
					snprintf(state_buffer, 128, "%s: %i | %i %s", discord_strings.health, discord_gameinfo.health,
					        discord_gameinfo.possessed_lives, discord_strings.livespossessedsingle);
			}

			// No Iron Man or Azazel
			else
				snprintf(state_buffer, 128, "%s: %i", discord_strings.health, discord_gameinfo.health);

			discordPresence.SetState(state_buffer);
		}
		else
		{
			// Iron Man
			if (discord_gameinfo.ironman && discord_gameinfo.lives_left)
			{
				int real_lives = discord_gameinfo.lives_left - 1;
				if (real_lives == 0 || real_lives > 1)
					snprintf(state_buffer, 128, "%s | %i %s", discord_strings.dead, real_lives, discord_strings.livesleft);
				else
					snprintf(state_buffer, 128, "%s | %i %s", discord_strings.dead, real_lives,
						discord_strings.livesleftsingle);
			}


			// Azazel
			else if (discord_gameinfo.possessed_lives)
			{
				if (discord_gameinfo.possessed_lives == 0 || discord_gameinfo.possessed_lives > 1)
					snprintf(state_buffer, 128, "%s | %i %s", discord_strings.dead, discord_gameinfo.possessed_lives,
						discord_strings.livespossessed);
				else
					snprintf(state_buffer, 128, "%s | %i %s", discord_strings.dead, discord_gameinfo.possessed_lives,
						discord_strings.livespossessedsingle);
			}

			// No Iron Man or Azazel
			else
				snprintf(state_buffer, 128, "%s", discord_strings.dead);

			discordPresence.SetState(state_buffer);
		}

		// Level Icon
		if (discord_gameinfo.level && discord_gameinfo.level_icon_index)
		{
			char icon_buffer[32];
			snprintf(icon_buffer, 32, "%s_%i", discord_gameinfo.level, discord_gameinfo.level_icon_index);
			discordPresence.GetAssets().SetLargeImage(icon_buffer);
		}
	}

	discordPresence.SetState(state_buffer);
	discord_core->ActivityManager().UpdateActivity(discordPresence, [](discord::Result result) {});
}

void Init_Discord()
{
	auto result = discord::Core::Create(477910171964801060, DiscordCreateFlags_NoRequireDiscord, &discord_core);
	
	if (result != discord::Result::Ok)
	{
		Msg("[Discord RPC] Failed to create Discord RPC");
		use_discord = false;
		return;
	}

	discord_core->SetLogHook(discord::LogLevel::Error, DiscordLog);
	Msg("[Discord RPC] Created successfully!");

	//Set up basic RPC
	StartTime = time(0);
	discordPresence.SetType(discord::ActivityType::Playing);
	discordPresence.GetTimestamps().SetStart(StartTime);
	discordPresence.GetAssets().SetLargeImage("gamelogo");
	discord_core->ActivityManager().UpdateActivity(discordPresence, [](discord::Result result) {});
}

void clearDiscordPresence()
{
	if (discord_core)
		discord_core->ActivityManager().ClearActivity([](discord::Result result) {});
}
#else
void clearDiscordPresence() {}
#endif // _WIN32

static int g_startup_exit_code = 0;

void Startup()
{
#ifndef DEDICATED_SERVER
	fill_vid_monitor_list();
#endif

	InitSound1();
	g_renderer_runtime_state.executing_user_script = true;
	execUserScript();
	g_renderer_runtime_state.executing_user_script = false;
#ifdef XRAY_ENABLE_XRRAZOM
	xrr::sync_steam_startup();
#endif
	InitSound2();

#ifndef DEDICATED_SERVER
	{
		LPCSTR p = strstr(Core.Params, "-vid_monitor ");
		if (p)
		{
			p += xr_strlen("-vid_monitor ");
			while (*p == ' ') ++p;
			if (*p != '\0')
			{
				bool quoted = (*p == '"');
				if (quoted) ++p;
				const char* end = quoted ? strchr(p, '"') : strchr(p, ' ');
				if (!end) end = p + xr_strlen(p);

				string256 name_buf;
				u32 len = (u32)(end - p);
				if (len > 0 && len < sizeof(name_buf))
				{
					strncpy_s(name_buf, sizeof(name_buf), p, len);
					name_buf[len] = '\0';
					xr_string sanitized = SanitizeMonitorName(name_buf);
					if (!sanitized.empty())
					{
						vid_monitor_name = sanitized;
						Msg("* vid_monitor: CLI override -> '%s'", vid_monitor_name.c_str());
					}
					else
					{
						Msg("! vid_monitor: CLI flag ignored (malformed value)");
					}
				}
				else
				{
					Msg("! vid_monitor: CLI flag ignored (malformed value)");
				}
			}
			else
			{
				Msg("! vid_monitor: CLI flag ignored (no value)");
			}
		}
	}

	ResetStartupMonitor();
#endif

	// ...command line for auto start
	{
		LPCSTR pStartup = strstr(Core.Params, "-start ");
		if (pStartup) Console->Execute(pStartup + 1);
	}
	{
		LPCSTR pStartup = strstr(Core.Params, "-load ");
		if (pStartup) Console->Execute(pStartup + 1);
	}

	// Initialize APP
	Device.Create();
	if (const char* create_err = Device.GetLastCreateError())
	{
		std::string msg = std::string("Renderer initialization failed: ") + create_err;
		if (Engine.External.IsVulkanR5Active())
			msg += "\n\nPlease restart the game with -r4 (DirectX 11).";
		Msg("! %s", msg.c_str());
		FlushLog();
#ifdef _WIN32
		if (logoWindow)
		{
			DestroyWindow(logoWindow);
			logoWindow = NULL;
		}
		if (!std::getenv("XRAY_NO_DIALOGS"))
		{
			MessageBoxA(NULL, msg.c_str(), "S.T.A.L.K.E.R.: Anomaly", MB_OK | MB_ICONERROR);
		}
#endif
		g_startup_exit_code = 1;
		destroyInput();
		if (!g_bBenchmark && !g_SASH.IsRunning())
			destroySettings();
		if (!g_bBenchmark && !g_SASH.IsRunning())
			destroyConsole();
		else
			Console->Destroy();
		destroySound();
#ifndef DEDICATED_SERVER
		free_vid_monitor_list();
#endif
		destroyEngine();
		return;
	}

	LALib.OnCreate();
	pApp = xr_new<CApplication>();
	g_pGamePersistent = (IGame_Persistent*)NEW_INSTANCE(CLSID_GAME_PERSISTANT);
	g_SpatialSpace = xr_new<ISpatial_DB>();
	g_SpatialSpacePhysic = xr_new<ISpatial_DB>();

#ifdef _WIN32
	// Destroy LOGO
	DestroyWindow(logoWindow);
	logoWindow = NULL;

	//Discord Rich Presence - Rezy
	Init_Discord();
#endif

	//Reshade
	use_reshade = init_reshade();
	if (use_reshade)
		Msg("[ReShade]: Loaded compatibility addon");
	else
		Msg("[ReShade]: ReShade not installed or version too old - didn't load compatibility addon");

	// Main cycle
	Msg("* [x-ray]: Starting Main Loop");
	Memory.mem_usage();

	Device.Run();
#ifdef XRAY_ENABLE_XRRAZOM
	xrr::shutdown_lan();
#endif

#ifdef _WIN32
	// Discord
	clearDiscordPresence();
#endif

	//Reshade
	if (use_reshade)
		unregister_reshade();

	// Destroy APP
	xr_delete(g_SpatialSpacePhysic);
	xr_delete(g_SpatialSpace);
	DEL_INSTANCE(g_pGamePersistent);

	xr_delete(pApp);
	pApp = NULL;

	Engine.Event.Dump();

	// Destroying
	//. destroySound();
	destroyInput();

	if (!g_bBenchmark && !g_SASH.IsRunning())
		destroySettings();

	LALib.OnDestroy();

	if (!g_bBenchmark && !g_SASH.IsRunning())
		destroyConsole();
	else
		Console->Destroy();

	destroySound();

#ifndef DEDICATED_SERVER
	free_vid_monitor_list();
#endif

	destroyEngine();
}

#ifdef _WIN32
static INT_PTR CALLBACK logDlgProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
	case WM_DESTROY:
		break;
	case WM_CLOSE:
		DestroyWindow(hw);
		break;
	case WM_COMMAND:
		if (LOWORD(wp) == IDCANCEL)
			DestroyWindow(hw);
		break;
	default:
		return FALSE;
	}
	return TRUE;
}

// Always request high performance GPU
extern "C"
{
	// https://docs.nvidia.com/gameworks/content/technologies/desktop/optimus.htm
	__declspec(dllexport) DWORD NvOptimusEnablement = 0x00000001; // NVIDIA Optimus

	// https://gpuopen.com/amdpowerxpressrequesthighperformance/
	__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 0x00000001; // PowerXpress or Hybrid Graphics
}

/*
void test_rtc ()
{
CStatTimer tMc,tM,tC,tD;
u32 bytes=0;
tMc.FrameStart ();
tM.FrameStart ();
tC.FrameStart ();
tD.FrameStart ();
::Random.seed (0x12071980);
for (u32 test=0; test<10000; test++)
{
u32 in_size = ::Random.randI(1024,256*1024);
u32 out_size_max = rtc_csize (in_size);
u8* p_in = xr_alloc<u8> (in_size);
u8* p_in_tst = xr_alloc<u8> (in_size);
u8* p_out = xr_alloc<u8> (out_size_max);
for (u32 git=0; git<in_size; git++) p_in[git] = (u8)::Random.randI (8); // garbage
bytes += in_size;

tMc.Begin ();
memcpy (p_in_tst,p_in,in_size);
tMc.End ();

tM.Begin ();
CopyMemory(p_in_tst,p_in,in_size);
tM.End ();

tC.Begin ();
u32 out_size = rtc_compress (p_out,out_size_max,p_in,in_size);
tC.End ();

tD.Begin ();
u32 in_size_tst = rtc_decompress(p_in_tst,in_size,p_out,out_size);
tD.End ();

// sanity check
R_ASSERT (in_size == in_size_tst);
for (u32 tit=0; tit<in_size; tit++) R_ASSERT(p_in[tit] == p_in_tst[tit]); // garbage

xr_free (p_out);
xr_free (p_in_tst);
xr_free (p_in);
}
tMc.FrameEnd (); float rMc = 1000.f*(float(bytes)/tMc.result)/(1024.f*1024.f);
tM.FrameEnd (); float rM = 1000.f*(float(bytes)/tM.result)/(1024.f*1024.f);
tC.FrameEnd (); float rC = 1000.f*(float(bytes)/tC.result)/(1024.f*1024.f);
tD.FrameEnd (); float rD = 1000.f*(float(bytes)/tD.result)/(1024.f*1024.f);
Msg ("* memcpy: %5.2f M/s (%3.1f%%)",rMc,100.f*rMc/rMc);
Msg ("* mm-memcpy: %5.2f M/s (%3.1f%%)",rM,100.f*rM/rMc);
Msg ("* compression: %5.2f M/s (%3.1f%%)",rC,100.f*rC/rMc);
Msg ("* decompression: %5.2f M/s (%3.1f%%)",rD,100.f*rD/rMc);
}
*/
extern void testbed(void);

// video
/*
static HINSTANCE g_hInstance ;
static HINSTANCE g_hPrevInstance ;
static int g_nCmdShow ;
void __cdecl intro_dshow_x (void*)
{
IntroDSHOW_wnd (g_hInstance,g_hPrevInstance,"GameData\\Stalker_Intro.avi",g_nCmdShow);
g_bIntroFinished = TRUE ;
}
*/
#define dwStickyKeysStructSize sizeof( STICKYKEYS )
#define dwFilterKeysStructSize sizeof( FILTERKEYS )
#define dwToggleKeysStructSize sizeof( TOGGLEKEYS )

struct damn_keys_filter
{
	BOOL bScreenSaverState;

	// Sticky & Filter & Toggle keys

	STICKYKEYS StickyKeysStruct;
	FILTERKEYS FilterKeysStruct;
	TOGGLEKEYS ToggleKeysStruct;

	DWORD dwStickyKeysFlags;
	DWORD dwFilterKeysFlags;
	DWORD dwToggleKeysFlags;

	damn_keys_filter()
	{
		// Screen saver stuff

		bScreenSaverState = FALSE;

		// Saveing current state
		SystemParametersInfo(SPI_GETSCREENSAVEACTIVE, 0, (PVOID)&bScreenSaverState, 0);

		if (bScreenSaverState)
			// Disable screensaver
			SystemParametersInfo(SPI_SETSCREENSAVEACTIVE, FALSE, NULL, 0);

		dwStickyKeysFlags = 0;
		dwFilterKeysFlags = 0;
		dwToggleKeysFlags = 0;


		ZeroMemory(&StickyKeysStruct, dwStickyKeysStructSize);
		ZeroMemory(&FilterKeysStruct, dwFilterKeysStructSize);
		ZeroMemory(&ToggleKeysStruct, dwToggleKeysStructSize);

		StickyKeysStruct.cbSize = dwStickyKeysStructSize;
		FilterKeysStruct.cbSize = dwFilterKeysStructSize;
		ToggleKeysStruct.cbSize = dwToggleKeysStructSize;

		// Saving current state
		SystemParametersInfo(SPI_GETSTICKYKEYS, dwStickyKeysStructSize, (PVOID)&StickyKeysStruct, 0);
		SystemParametersInfo(SPI_GETFILTERKEYS, dwFilterKeysStructSize, (PVOID)&FilterKeysStruct, 0);
		SystemParametersInfo(SPI_GETTOGGLEKEYS, dwToggleKeysStructSize, (PVOID)&ToggleKeysStruct, 0);

		if (StickyKeysStruct.dwFlags & SKF_AVAILABLE)
		{
			// Disable StickyKeys feature
			dwStickyKeysFlags = StickyKeysStruct.dwFlags;
			StickyKeysStruct.dwFlags = 0;
			SystemParametersInfo(SPI_SETSTICKYKEYS, dwStickyKeysStructSize, (PVOID)&StickyKeysStruct, 0);
		}

		if (FilterKeysStruct.dwFlags & FKF_AVAILABLE)
		{
			// Disable FilterKeys feature
			dwFilterKeysFlags = FilterKeysStruct.dwFlags;
			FilterKeysStruct.dwFlags = 0;
			SystemParametersInfo(SPI_SETFILTERKEYS, dwFilterKeysStructSize, (PVOID)&FilterKeysStruct, 0);
		}

		if (ToggleKeysStruct.dwFlags & TKF_AVAILABLE)
		{
			// Disable FilterKeys feature
			dwToggleKeysFlags = ToggleKeysStruct.dwFlags;
			ToggleKeysStruct.dwFlags = 0;
			SystemParametersInfo(SPI_SETTOGGLEKEYS, dwToggleKeysStructSize, (PVOID)&ToggleKeysStruct, 0);
		}
	}

	~damn_keys_filter()
	{
		if (bScreenSaverState)
			// Restoring screen saver
			SystemParametersInfo(SPI_SETSCREENSAVEACTIVE, TRUE, NULL, 0);

		if (dwStickyKeysFlags)
		{
			// Restore StickyKeys feature
			StickyKeysStruct.dwFlags = dwStickyKeysFlags;
			SystemParametersInfo(SPI_SETSTICKYKEYS, dwStickyKeysStructSize, (PVOID)&StickyKeysStruct, 0);
		}

		if (dwFilterKeysFlags)
		{
			// Restore FilterKeys feature
			FilterKeysStruct.dwFlags = dwFilterKeysFlags;
			SystemParametersInfo(SPI_SETFILTERKEYS, dwFilterKeysStructSize, (PVOID)&FilterKeysStruct, 0);
		}

		if (dwToggleKeysFlags)
		{
			// Restore FilterKeys feature
			ToggleKeysStruct.dwFlags = dwToggleKeysFlags;
			SystemParametersInfo(SPI_SETTOGGLEKEYS, dwToggleKeysStructSize, (PVOID)&ToggleKeysStruct, 0);
		}
	}
};

#undef dwStickyKeysStructSize
#undef dwFilterKeysStructSize
#undef dwToggleKeysStructSize
#endif // _WIN32

#include "xr_ioc_cmd.h"

//typedef void DUMMY_STUFF (const void*,const u32&,void*);
//XRCORE_API DUMMY_STUFF *g_temporary_stuff;

//#define TRIVIAL_ENCRYPTOR_DECODER
//#include "trivial_encryptor.h"

//#define RUSSIAN_BUILD

#if 0
void foo()
{
    typedef std::map<int, int> TEST_MAP;
    TEST_MAP temp;
    temp.insert(std::make_pair(0, 0));
    TEST_MAP::const_iterator I = temp.upper_bound(2);
    if (I == temp.end())
        OutputDebugString("end() returned\r\n");
    else
        OutputDebugString("last element returned\r\n");

    typedef void* pvoid;

    LPCSTR path = "network\\stalker_net2";
    FILE* f = fopen(path, "rb");
    int file_handle = _fileno(f);
    u32 buffer_size = _filelength(file_handle);
    pvoid buffer = xr_malloc(buffer_size);
    size_t result = fread(buffer, buffer_size, 1, f);
    R_ASSERT3(!buffer_size || (result && (buffer_size >= result)), "Cannot read from file", path);
    fclose(f);

    u32 compressed_buffer_size = rtc_csize(buffer_size);
    pvoid compressed_buffer = xr_malloc(compressed_buffer_size);
    u32 compressed_size = rtc_compress(compressed_buffer, compressed_buffer_size, buffer, buffer_size);

    LPCSTR compressed_path = "network\\stalker_net2.rtc";
    FILE* f1 = fopen(compressed_path, "wb");
    fwrite(compressed_buffer, compressed_size, 1, f1);
    fclose(f1);
}
#endif // 0

ENGINE_API bool g_dedicated_server = false;

#ifndef DEDICATED_SERVER

#endif // DEDICATED_SERVER

int APIENTRY WinMain_impl(HINSTANCE hInstance,
                          HINSTANCE hPrevInstance,
                          char* lpCmdLine,
                          int nCmdShow)
{
#ifdef DEDICATED_SERVER
    Debug._initialize(true);
#else // DEDICATED_SERVER
	Debug._initialize(false);
#endif // DEDICATED_SERVER

#ifdef _WIN32
	if (!IsDebuggerPresent())
	{
		HMODULE const kernel32 = LoadLibrary("kernel32.dll");
		R_ASSERT(kernel32);

		typedef BOOL (__stdcall*HeapSetInformation_type)(HANDLE, HEAP_INFORMATION_CLASS, PVOID, SIZE_T);
		HeapSetInformation_type const heap_set_information =
			(HeapSetInformation_type)GetProcAddress(kernel32, "HeapSetInformation");
		if (heap_set_information)
		{
			ULONG HeapFragValue = 2;
#ifdef DEBUG
            BOOL const result =
#endif // #ifdef DEBUG
			heap_set_information(
				GetProcessHeap(),
				HeapCompatibilityInformation,
				&HeapFragValue,
				sizeof(HeapFragValue)
			);
#ifdef DEBUG
			VERIFY2(result, "can't set process heap low fragmentation");
#endif
		}
	}
#endif

	// foo();
#ifndef DEDICATED_SERVER

	// Check for another instance
#if defined(NO_MULTI_INSTANCES) && defined(_WIN32)
#define STALKER_PRESENCE_MUTEX "Local\\STALKER-COP"
	char exePath[MAX_PATH] = {};
	DWORD bytes = GetModuleFileNameA(NULL, exePath, MAX_PATH);
	exePath[MAX_PATH - 1] = '\0';
	if (bytes == 0)
		return 2;

	// Strip filename and focus on installation directory
	char* cut = strrchr(exePath, '\\');
	if (cut)
		*cut = '\0';

	// Normalize
	xr_strlwr(exePath);

	// Create hash
	u32 pathHash = path_crc32(exePath, xr_strlen(exePath));

	// Create unique mutex name  
	string256 mutexName = {};
	xr_sprintf(mutexName, sizeof(mutexName), STALKER_PRESENCE_MUTEX"_%08x", pathHash);

	HANDLE hCheckPresenceMutex = CreateMutex(NULL, TRUE, mutexName);
	if (!hCheckPresenceMutex)
		return 2;

	if (GetLastError() == ERROR_ALREADY_EXISTS)
	{
		CloseHandle(hCheckPresenceMutex);
		return 1;
	}
#endif
#else // DEDICATED_SERVER
    g_dedicated_server = true;
#endif // DEDICATED_SERVER

#ifdef _WIN32
	// Title window
    logoWindow = CreateDialog(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_STARTUP), 0, logDlgProc);
   
	HWND logoPicture = GetDlgItem(logoWindow, IDC_STATIC_LOGO);
	RECT logoRect;
	GetWindowRect(logoPicture, &logoRect);
	int splashW = logoRect.right - logoRect.left;
	int splashH = logoRect.bottom - logoRect.top;

	u32 screenW, screenH;
	int monX, monY;
	GetMonitorResolution(screenW, screenH);
	GetMonitorPosition(monX, monY);
	int x = monX + (screenW - splashW) / 2;
	int y = monY + (screenH - splashH) / 2;

    // verdatim: set the size of the splash window to be zero when the flag "-nosplashwindow" is given
    if (strstr(xr_strdup(GetCommandLine()), "-nosplashwindow")) {
        splashW = int(0);
        splashH = int(0);
    }


	SetWindowPos(
		logoWindow,
#ifndef DEBUG
        HWND_TOP,
#else
        HWND_NOTOPMOST,
#endif // NDEBUG
		x,
		y,
		splashW,
		splashH,
		SWP_SHOWWINDOW
	);
	
	UpdateWindow(logoWindow);
#endif

	// AVI
	g_bIntroFinished = TRUE;

	g_sLaunchOnExit_app[0] = NULL;
	g_sLaunchOnExit_params[0] = NULL;

	LPCSTR fsgame_ltx_name = "-fsltx ";
	string_path fsgame = "";
	//MessageBox(0, lpCmdLine, "my cmd string", MB_OK);
	if (strstr(lpCmdLine, fsgame_ltx_name))
	{
		int sz = xr_strlen(fsgame_ltx_name);
		sscanf(strstr(lpCmdLine, fsgame_ltx_name) + sz, "%[^ ] ", fsgame);
		//MessageBox(0, fsgame, "using fsltx", MB_OK);
	}

	// g_temporary_stuff = &trivial_encryptor::decode;

	compute_build_id();
	Core._initialize("xray", NULL, TRUE, fsgame[0] ? fsgame : NULL);

	InitSettings();
	Msg(XRAY_MONOLITH_VERSION);

	{
		FS_FileSet fset;
		FS.file_list(fset, "$game_data$", FS_ListFiles, "*");

		// list all files in gamedata folder
		u32 count = 0;
		for (FS_FileSet::iterator it = fset.begin(); it != fset.end(); it++)
		{
			// skip virtual files from .db? archives, only interested in loose files
			if ((*it).attrib != 0) continue;
			Msg("gamedata: '%s'", (*it).name.c_str());

			const u32 cutoff = 100;
			if (++count >= cutoff)
			{
				u32 total = fset.size();
				if (total > cutoff)
				{
					Msg("gamedata: ... %d more ...", total - cutoff);
				}
				break;
			}
		}
	}

	// Adjust player & computer name for Asian
	if (pSettings->line_exist("string_table", "no_native_input"))
	{
		xr_strcpy(Core.UserName, sizeof(Core.UserName), "Player");
		xr_strcpy(Core.CompName, sizeof(Core.CompName), "Computer");
	}

#ifndef DEDICATED_SERVER
	{
#ifdef _WIN32
		damn_keys_filter filter;
		(void)filter;
#endif
#endif // DEDICATED_SERVER

#ifdef XRAY_ENABLE_XRRAZOM
		if (read_user_ltx_steam_enabled())
			xrr::preinit_steam_for_overlay();
#endif
		FPU::m24r();
		InitEngine();

		InitInput();

		InitConsole();

		Engine.External.CreateRendererList();

		LPCSTR benchName = "-batch_benchmark ";
		if (strstr(lpCmdLine, benchName))
		{
			int sz = xr_strlen(benchName);
			string64 b_name;
			sscanf(strstr(Core.Params, benchName) + sz, "%[^ ] ", b_name);
			doBenchmark(b_name);
			return 0;
		}

		extern bool ignore_verify;
		ignore_verify = !strstr(Core.Params, "-dbgdev");

		Msg("command line %s", Core.Params);
		LPCSTR sashName = "-openautomate ";
		if (strstr(lpCmdLine, sashName))
		{
			int sz = xr_strlen(sashName);
			string512 sash_arg;
			sscanf(strstr(Core.Params, sashName) + sz, "%[^ ] ", sash_arg);
			//doBenchmark (sash_arg);
			g_SASH.Init(sash_arg);
			g_SASH.MainLoop();
			return 0;
		}

		if (strstr(lpCmdLine, "-launcher"))
		{
			int l_res = doLauncher();
			if (l_res != 0)
				return 0;
		};

#ifndef DEDICATED_SERVER
		select_and_apply_startup_renderer();
#else
        Console->Execute("renderer renderer_r1");
#endif
		//. InitInput ( );
		Engine.External.Initialize();
		g_renderer_runtime_state.startup_locked = true;
		Console->Execute("stat_memory");

		Startup();
		Core._destroy();

#ifndef DEDICATED_SERVER
#if defined(NO_MULTI_INSTANCES) && defined(_WIN32)
		// Delete application presence mutex before spawning any relaunched instance
		if (hCheckPresenceMutex)
		{
			CloseHandle(hCheckPresenceMutex);
			hCheckPresenceMutex = NULL;
		}
#endif
#endif // DEDICATED_SERVER
#ifdef _WIN32
		// check for need to execute something external
		if (/*xr_strlen(g_sLaunchOnExit_params) && */xr_strlen(g_sLaunchOnExit_app))
		{
#ifdef XRAY_ENABLE_XRRAZOM
			xrr::wine_overlay::set_env_win_and_unix("XRAY_STEAM_OVERLAY_BOOTSTRAPPED", nullptr);
#else
			SetEnvironmentVariableA("XRAY_STEAM_OVERLAY_BOOTSTRAPPED", nullptr);
#endif
			//CreateProcess need to return results to next two structures
			STARTUPINFO si;
			PROCESS_INFORMATION pi;
			ZeroMemory(&si, sizeof(si));
			si.cb = sizeof(si);
			ZeroMemory(&pi, sizeof(pi));
			//We use CreateProcess to setup working folder
			char const* temp_wf = (xr_strlen(g_sLaunchWorkingFolder) > 0) ? g_sLaunchWorkingFolder : NULL;
			if (CreateProcess(g_sLaunchOnExit_app, g_sLaunchOnExit_params, NULL, NULL, FALSE, 0, NULL,
			                  temp_wf, &si, &pi))
			{
				CloseHandle(pi.hThread);
				CloseHandle(pi.hProcess);
			}
		}
#endif
#ifndef DEDICATED_SERVER
	}
	// here damn_keys_filter class instanse will be destroyed
#endif // DEDICATED_SERVER

	return g_startup_exit_code;
}

#ifdef _WIN32
int stack_overflow_exception_filter(int exception_code)
{
	if (exception_code == EXCEPTION_STACK_OVERFLOW)
	{
		// Do not call _resetstkoflw here, because
		// at this point, the stack is not yet unwound.
		// Instead, signal that the handler (the __except block)
		// is to be executed.
		return EXCEPTION_EXECUTE_HANDLER;
	}
	else
		return EXCEPTION_CONTINUE_SEARCH;
}
#endif

#ifdef _WIN32
//extern BOOL DllMainOpenAL32(HANDLE module, DWORD reason, LPVOID reserved);
extern BOOL DllMainXrCore(HANDLE hinstDLL, DWORD ul_reason_for_call, LPVOID lpvReserved);
#endif
extern BOOL DllMainXrPhysics(HANDLE hModule, DWORD ul_reason_for_call, LPVOID lpReserved);

//extern BOOL DllMainXrGame(HANDLE hModule, u32 ul_reason_for_call, LPVOID lpReserved);
//
//extern BOOL DllMainXrRenderR1(HANDLE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved);
//extern BOOL DllMainXrRenderR2(HANDLE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved);
//extern BOOL DllMainXrRenderR3(HANDLE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved);
//extern BOOL DllMainXrRenderR4(HANDLE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved);

#ifdef _WIN32
ENGINE_API void xr_request_relaunch_self()
{
	GetModuleFileNameA(nullptr, g_sLaunchOnExit_app, sizeof(g_sLaunchOnExit_app));
	GetCurrentDirectoryA(sizeof(g_sLaunchWorkingFolder), g_sLaunchWorkingFolder);
	if (LPCSTR cmd = GetCommandLineA())
		strncpy_s(g_sLaunchOnExit_params, sizeof(g_sLaunchOnExit_params), cmd, _TRUNCATE);
	Engine.Event.Defer("KERNEL:disconnect");
	Engine.Event.Defer("KERNEL:quit");
}

#ifdef XRAY_ENABLE_XRRAZOM
static bool xrr_maybe_relaunch_wine_for_steam_overlay(const char* lpCmdLine, int& out_exit_code)
{
	if (!xrr::wine_overlay::is_running_under_wine())
		return false;
	if (!xrr::wine_overlay::get_env_prefer_unix("XRAY_STEAM_OVERLAY_BOOTSTRAPPED").empty() ||
	    !xrr::wine_overlay::get_env_prefer_unix("XRAY_NO_STEAM_OVERLAY_REEXEC").empty())
		return false;

	const std::string_view cmd(lpCmdLine ? lpCmdLine : "");
	if (cmd.find("-parity-probe") != std::string_view::npos ||
	    cmd.find("-batch_benchmark") != std::string_view::npos ||
	    cmd.find("-openautomate") != std::string_view::npos ||
	    cmd.find("-dedicated") != std::string_view::npos)
		return false;

	if (xrr::wine_overlay::get_unix_env("DISPLAY").empty() &&
	    xrr::wine_overlay::get_unix_env("WAYLAND_DISPLAY").empty())
		return false;

	std::string ltx_name = "user.ltx";
	if (auto pos = cmd.find("-ltx "); pos != std::string_view::npos)
	{
		pos += 5;
		while (pos < cmd.size() && (cmd[pos] == ' ' || cmd[pos] == '\t'))
			++pos;
		const bool quoted = (pos < cmd.size() && cmd[pos] == '"');
		if (quoted)
			++pos;
		const auto end = quoted ? cmd.find('"', pos) : cmd.find_first_of(" \t", pos);
		if (pos < cmd.size())
		{
			std::string parsed = std::string(cmd.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos));
			if (!parsed.empty())
			{
				if (parsed.find('.') == std::string::npos)
					parsed += ".ltx";
				ltx_name = std::move(parsed);
			}
		}
	}

	std::vector<std::filesystem::path> ltx_candidates;
	const std::wstring ltx_w = xrr::wine_overlay::utf8_to_wide_local(ltx_name);
	if (!ltx_w.empty())
	{
		ltx_candidates.push_back(std::filesystem::path(L"appdata") / ltx_w);
		ltx_candidates.push_back(std::filesystem::path(ltx_w));
		wchar_t exe_buf[MAX_PATH * 4]{};
		const DWORD exe_len = GetModuleFileNameW(nullptr, exe_buf, static_cast<DWORD>(std::size(exe_buf)));
		if (exe_len > 0 && exe_len < std::size(exe_buf))
		{
			const std::filesystem::path exe_dir = std::filesystem::path(std::wstring(exe_buf, exe_len)).parent_path();
			ltx_candidates.push_back(exe_dir.parent_path() / L"appdata" / ltx_w);
		}
	}

	bool online = true;
	bool steam = false;
	std::error_code ec;
	for (const auto& ltx_path : ltx_candidates)
	{
		if (!std::filesystem::is_regular_file(ltx_path, ec))
			continue;
		std::ifstream in(ltx_path);
		if (!in)
			continue;
		std::string line;
		while (std::getline(in, line))
		{
			parse_xrr_ltx_bool(line, "xrr_online", online);
			parse_xrr_ltx_bool(line, "xrr_steam", steam);
		}
		break;
	}

	const bool want_xrrazom_steam = online && steam;
	const bool has_steam_env =
		!xrr::overlay_detail::is_empty_or_zero(xrr::wine_overlay::get_env_prefer_unix("SteamAppId")) ||
		!xrr::overlay_detail::is_empty_or_zero(xrr::wine_overlay::get_env_prefer_unix("SteamGameId")) ||
		!xrr::overlay_detail::is_empty_or_zero(xrr::wine_overlay::get_env_prefer_unix("SteamOverlayGameId"));
	if (!want_xrrazom_steam && !has_steam_env)
		return false;

	if (xrr::wine_overlay::has_linux_overlay_preloaded())
	{
		xrr::wine_overlay::prepare_env_for_steam_overlay(
			41700u, want_xrrazom_steam, /*inject_ld_preload_for_child=*/false);
		return false;
	}

	if (!xrr::wine_overlay::prepare_env_for_steam_overlay(
			41700u, want_xrrazom_steam, /*inject_ld_preload_for_child=*/true))
		return false;

	xrr::wine_overlay::set_env_win_and_unix("XRAY_STEAM_OVERLAY_BOOTSTRAPPED", "1");

	wchar_t self_path[MAX_PATH * 4]{};
	const DWORD self_len = GetModuleFileNameW(nullptr, self_path, static_cast<DWORD>(std::size(self_path)));
	if (self_len == 0 || self_len >= std::size(self_path))
		return false;

	const wchar_t* raw_cmd = GetCommandLineW();
	std::vector<wchar_t> cmd_buf;
	if (raw_cmd && *raw_cmd)
	{
		const std::size_t len = wcslen(raw_cmd);
		cmd_buf.assign(raw_cmd, raw_cmd + len + 1);
	}
	else
	{
		cmd_buf.assign(self_path, self_path + self_len + 1);
	}

	STARTUPINFOW si{};
	si.cb = sizeof(si);
	PROCESS_INFORMATION pi{};
	if (!CreateProcessW(self_path, cmd_buf.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi))
		return false;

	WaitForSingleObject(pi.hProcess, INFINITE);
	DWORD child_code = 0;
	GetExitCodeProcess(pi.hProcess, &child_code);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	out_exit_code = static_cast<int>(child_code);
	return true;
}
#endif

int APIENTRY WinMain(HINSTANCE hInstance,
                     HINSTANCE hPrevInstance,
                     char* lpCmdLine,
                     int nCmdShow)
{
#ifdef XRAY_ENABLE_XRRAZOM
	{
		int relaunch_rc = 0;
		if (xrr_maybe_relaunch_wine_for_steam_overlay(lpCmdLine, relaunch_rc))
			return relaunch_rc;
	}
#endif
	// LuaJIT 2.1 GC64 uses full 47-bit user-space addressing; no low-2GB pre-reservation needed.

	// Enable per-monitor DPI awareness so GetMonitorInfo returns real pixel sizes.
	// Without this, monitors with different DPI scaling report wrong resolutions
	// (e.g. a 1920x1080 secondary monitor reports 2400x1290 when primary is at 125%).
	// Uses dynamic loading since _WIN32_WINNT is too old for these APIs.
	// Try Win10 1703+ API first, fall back to Win 8.1+ API, silently skip on Win 7 or older.
	{
		bool dpi_set = false;
		HMODULE user32 = GetModuleHandleA("user32.dll");
		if (user32)
		{
			typedef BOOL(WINAPI* pfnSetProcessDpiAwarenessContext)(HANDLE);
			auto fn = (pfnSetProcessDpiAwarenessContext)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
			if (fn)
				dpi_set = fn(/*DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2*/ (HANDLE)-4) != FALSE;
		}
		if (!dpi_set)
		{
			HMODULE shcore = LoadLibraryA("Shcore.dll");
			if (shcore)
			{
				typedef HRESULT(WINAPI* pfnSetProcessDpiAwareness)(int);
				auto fn = (pfnSetProcessDpiAwareness)GetProcAddress(shcore, "SetProcessDpiAwareness");
				if (fn)
					fn(/*PROCESS_PER_MONITOR_DPI_AWARE*/ 2);
				FreeLibrary(shcore);
			}
		}
	}
  
	//DllMainOpenAL32(NULL, DLL_PROCESS_ATTACH, NULL);
	DllMainXrCore(NULL, DLL_PROCESS_ATTACH, NULL);
	DllMainXrPhysics(NULL, DLL_PROCESS_ATTACH, NULL);

	DllMainXrCore(NULL, DLL_THREAD_ATTACH, NULL);

#ifdef _MSC_VER
	__try
	{
		WinMain_impl(hInstance, hPrevInstance, lpCmdLine, nCmdShow);
	}
	__except (stack_overflow_exception_filter(GetExceptionCode()))
	{
		_resetstkoflw();
		FATAL("stack overflow");
	}
#else
	WinMain_impl(hInstance, hPrevInstance, lpCmdLine, nCmdShow);
#endif

	DllMainXrPhysics(NULL, DLL_PROCESS_DETACH, NULL);
	DllMainXrCore(NULL, DLL_PROCESS_DETACH, NULL);
	//DllMainOpenAL32(NULL, DLL_PROCESS_DETACH, NULL);

	return (0);
}
#else
static std::atomic<bool> g_posix_quit_requested{false};

static void posix_signal_handler(int) noexcept
{
	g_posix_quit_requested.store(true, std::memory_order_release);
}

static std::atomic<bool> g_posix_relaunch_requested{false};

bool xr_poll_posix_quit_signal()
{
	return g_posix_quit_requested.exchange(false, std::memory_order_acq_rel);
}

ENGINE_API void xr_request_relaunch_self()
{
	g_posix_relaunch_requested.store(true, std::memory_order_release);
	Engine.Event.Defer("KERNEL:disconnect");
	Engine.Event.Defer("KERNEL:quit");
}

#ifdef XRAY_ENABLE_XRRAZOM
static std::string xrr_extract_json_lib_path(const std::filesystem::path& json_path)
{
	std::ifstream in(json_path);
	if (!in)
		return {};
	std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	const std::string key = "\"library_path\"";
	auto pos = content.find(key);
	if (pos == std::string::npos)
		return {};
	pos = content.find(':', pos + key.size());
	if (pos == std::string::npos)
		return {};
	pos = content.find('"', pos + 1);
	if (pos == std::string::npos)
		return {};
	const auto end = content.find('"', pos + 1);
	if (end == std::string::npos || end <= pos + 1)
		return {};
	return content.substr(pos + 1, end - pos - 1);
}

static std::string xrr_find_linux_overlay_so()
{
	const char* home_env = std::getenv("HOME");
	if (!home_env || !*home_env)
		return {};
	const std::filesystem::path home(home_env);
	std::error_code ec;
	const std::filesystem::path manifest = home / ".local/share/vulkan/implicit_layer.d/steamoverlay_x86_64.json";
	if (std::filesystem::is_regular_file(manifest, ec))
	{
		const std::string lib = xrr_extract_json_lib_path(manifest);
		if (!lib.empty())
		{
			const std::filesystem::path sibling = std::filesystem::path(lib).parent_path() / "gameoverlayrenderer.so";
			if (std::filesystem::is_regular_file(sibling, ec))
				return sibling.string();
		}
	}
	const std::filesystem::path candidates[]{
		home / ".local/share/Steam/steamrt64/gameoverlayrenderer.so",
		home / ".local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
		home / ".steam/steam/steamrt64/gameoverlayrenderer.so",
		home / ".steam/steam/ubuntu12_64/gameoverlayrenderer.so",
		home / ".steam/debian-installation/steamrt64/gameoverlayrenderer.so",
		home / ".steam/debian-installation/ubuntu12_64/gameoverlayrenderer.so",
		home / ".var/app/com.valvesoftware.Steam/.local/share/Steam/steamrt64/gameoverlayrenderer.so",
		home / ".var/app/com.valvesoftware.Steam/.local/share/Steam/ubuntu12_64/gameoverlayrenderer.so",
	};
	for (const auto& candidate : candidates)
	{
		if (std::filesystem::is_regular_file(candidate, ec))
			return candidate.string();
	}
	return {};
}

static void xrr_maybe_reexec_for_steam_overlay(int argc, char** argv)
{
	if (std::getenv("XRAY_STEAM_OVERLAY_BOOTSTRAPPED") || std::getenv("XRAY_NO_STEAM_OVERLAY_REEXEC"))
		return;
	if (const char* drv = std::getenv("SDL_VIDEODRIVER"); drv && std::strcmp(drv, "dummy") == 0)
		return;
	const char* display = std::getenv("DISPLAY");
	if (!display || !*display)
		return;
	std::string ltx_name = "user.ltx";
	for (int i = 1; i < argc; ++i)
	{
		if (argv[i] && std::strcmp(argv[i], "-parity-probe") == 0)
			return;
		if (argv[i] && std::strcmp(argv[i], "-ltx") == 0 && i + 1 < argc && argv[i + 1] && argv[i + 1][0])
			ltx_name = argv[i + 1];
	}
	const char* cur_preload = std::getenv("LD_PRELOAD");
	if (cur_preload && std::strstr(cur_preload, "gameoverlayrenderer.so") != nullptr)
		return;
	std::error_code ec;
	std::filesystem::path ltx_path = std::filesystem::path("appdata") / ltx_name;
	if (!std::filesystem::is_regular_file(ltx_path, ec))
		ltx_path = ltx_name;
	if (!std::filesystem::is_regular_file(ltx_path, ec))
		return;
	std::ifstream in(ltx_path);
	if (!in)
		return;
	bool online = true;
	bool steam = false;
	std::string line;
	while (std::getline(in, line))
	{
		parse_xrr_ltx_bool(line, "xrr_online", online);
		parse_xrr_ltx_bool(line, "xrr_steam", steam);
	}
	if (!online || !steam)
		return;
	const std::string overlay_so = xrr_find_linux_overlay_so();
	if (overlay_so.empty())
		return;
	auto set_if_empty = [](const char* key, const char* value)
	{
		const char* cur = std::getenv(key);
		if (!cur || !*cur)
			::setenv(key, value, 1);
	};
	set_if_empty("SteamAppId", "41700");
	set_if_empty("SteamGameId", "41700");
	set_if_empty("SteamOverlayGameId", "41700");
	if (const char* disabled = std::getenv("DISABLE_VK_LAYER_VALVE_steam_overlay_1");
	    !disabled || std::strcmp(disabled, "1") != 0)
		::setenv("ENABLE_VK_LAYER_VALVE_steam_overlay_1", "1", 1);
	std::string preload = cur_preload ? cur_preload : "";
	preload = preload.empty() ? overlay_so : (overlay_so + ":" + preload);
	::setenv("LD_PRELOAD", preload.c_str(), 1);
	if (const char* sdl_drv = std::getenv("SDL_VIDEODRIVER"); !sdl_drv || !*sdl_drv)
		::setenv("SDL_VIDEODRIVER", "x11", 1);
	::setenv("XRAY_STEAM_OVERLAY_BOOTSTRAPPED", "1", 1);
	::execv("/proc/self/exe", argv);
}
#endif

int main(int argc, char** argv)
{
#ifdef XRAY_ENABLE_XRRAZOM
	xrr_maybe_reexec_for_steam_overlay(argc, argv);
#endif
	std::vector<std::string> saved_arg_strs;
	std::vector<char*> saved_argv;
	saved_arg_strs.reserve(static_cast<std::size_t>(argc));
	saved_argv.reserve(static_cast<std::size_t>(argc) + 1);
	for (int i = 0; i < argc; ++i)
	{
		saved_arg_strs.emplace_back(argv[i] ? argv[i] : "");
		saved_argv.push_back(saved_arg_strs.back().data());
	}
	saved_argv.push_back(nullptr);

	struct sigaction sa{};
	sa.sa_handler = posix_signal_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	sigaction(SIGINT, &sa, nullptr);
	sigaction(SIGTERM, &sa, nullptr);

	xr_set_command_line(argc, argv);

	DllMainXrPhysics(nullptr, DLL_PROCESS_ATTACH, nullptr);

	int const rc = WinMain_impl(nullptr, nullptr, GetCommandLineA(), 0);

	DllMainXrPhysics(nullptr, DLL_PROCESS_DETACH, nullptr);

	if (g_posix_relaunch_requested.load(std::memory_order_acquire))
	{
		::unsetenv("XRAY_STEAM_OVERLAY_BOOTSTRAPPED");
		::execv("/proc/self/exe", saved_argv.data());
	}

	return rc;
}
#endif

LPCSTR _GetFontTexName(LPCSTR section) { return GetFontTextureName(section); }

void _InitializeFont(CGameFont*& F, LPCSTR section, u32 flags)
{
	u32 authored_height = 0;
	LPCSTR font_tex_name = GetFontTextureName(section, &authored_height);
	R_ASSERT(font_tex_name);

	LPCSTR sh_name = pSettings->r_string(section, "shader");
	if (!F)
	{
		F = xr_new<CGameFont>(sh_name, font_tex_name, flags);
	}
	else
		F->Initialize(sh_name, font_tex_name);
	F->ApplyResolutionScale(authored_height);

	if (pSettings->line_exist(section, "size"))
	{
		float sz = pSettings->r_float(section, "size");
		if (flags & CGameFont::fsDeviceIndependent) F->SetHeightI(sz);
		else F->SetHeight(sz);
	}
	if (pSettings->line_exist(section, "interval"))
		F->SetInterval(pSettings->r_fvector2(section, "interval"));
}

CApplication::CApplication()
{
	ll_dwReference = 0;

	max_load_stage = 0;

	// events
	eQuit = Engine.Event.Handler_Attach("KERNEL:quit", this);
	eStart = Engine.Event.Handler_Attach("KERNEL:start", this);
	eStartLoad = Engine.Event.Handler_Attach("KERNEL:load", this);
	eDisconnect = Engine.Event.Handler_Attach("KERNEL:disconnect", this);
	eConsole = Engine.Event.Handler_Attach("KERNEL:console", this);
	eStartMPDemo = Engine.Event.Handler_Attach("KERNEL:start_mp_demo", this);

	// levels
	Level_Current = u32(-1);
	Level_Scan();

	// Font
	pFontSystem = NULL;

	// Register us
	Device.seqFrame.Add(this, REG_PRIORITY_HIGH + 1000);

	if (psDeviceFlags.test(mtSound)) Device.seqFrameMT.Add(&SoundProcessor);
	else Device.seqFrame.Add(&SoundProcessor);

	Console->Show();

	// App Title
	// app_title[ 0 ] = '\0';
	ls_header[0] = '\0';
	ls_tip_number[0] = '\0';
	ls_tip[0] = '\0';
}

CApplication::~CApplication()
{
	Console->Hide();

	// font
	xr_delete(pFontSystem);

	Device.seqFrameMT.Remove(&SoundProcessor);
	Device.seqFrame.Remove(&SoundProcessor);
	Device.seqFrame.Remove(this);


	// events
	Engine.Event.Handler_Detach(eConsole, this);
	Engine.Event.Handler_Detach(eDisconnect, this);
	Engine.Event.Handler_Detach(eStartLoad, this);
	Engine.Event.Handler_Detach(eStart, this);
	Engine.Event.Handler_Detach(eQuit, this);
	Engine.Event.Handler_Detach(eStartMPDemo, this);
}

extern CRenderDevice Device;

void CApplication::OnEvent(EVENT E, u64 P1, u64 P2)
{
	if (E == eQuit)
	{
		g_SASH.EndBenchmark();

		Device.RequestQuit();
#ifdef _WIN32
		PostQuitMessage(0);
#endif

		for (u32 i = 0; i < Levels.size(); i++)
		{
			xr_free(Levels[i].folder);
			xr_free(Levels[i].name);
		}
	}
	else if (E == eStart)
	{
		LPSTR op_server = LPSTR(P1);
		LPSTR op_client = LPSTR(P2);
		Level_Current = u32(-1);
		R_ASSERT(0 == g_pGameLevel);
		R_ASSERT(0 != g_pGamePersistent);

#ifdef NO_SINGLE
        Console->Execute("main_menu on");
        if ((op_server == NULL) ||
                (!xr_strlen(op_server)) ||
                (
                    (strstr(op_server, "/dm") || strstr(op_server, "/deathmatch") ||
                     strstr(op_server, "/tdm") || strstr(op_server, "/teamdeathmatch") ||
                     strstr(op_server, "/ah") || strstr(op_server, "/artefacthunt") ||
                     strstr(op_server, "/cta") || strstr(op_server, "/capturetheartefact")
                    ) &&
                    !strstr(op_server, "/alife")
                )
           )
#endif // #ifdef NO_SINGLE
		{
			Console->Execute("main_menu off");
			Console->Hide();
			//! this line is commented by Dima
			//! because I don't see any reason to reset device here
			//! Device.Reset (false);
			//-----------------------------------------------------------
			g_pGamePersistent->PreStart(op_server);
			//-----------------------------------------------------------
			g_pGameLevel = (IGame_Level*)NEW_INSTANCE(CLSID_GAME_LEVEL);
			pApp->LoadBegin();
			pApp->ReleaseTransitionLoadScreen();
			g_pGamePersistent->Start(op_server);
			g_pGameLevel->net_Start(op_server, op_client);
			pApp->LoadEnd();
		}
		xr_free(op_server);
		xr_free(op_client);
	}
	else if (E == eDisconnect)
	{
		ls_header[0] = '\0';
		ls_tip_number[0] = '\0';
		ls_tip[0] = '\0';

		if (g_pGameLevel)
		{
#ifdef XRAY_ENABLE_XRRAZOM
			const bool hold_transition_load = xrr::is_transition_load_screen_active();
#else
			const bool hold_transition_load = false;
#endif
			Console->Hide();
			g_pGameLevel->net_Stop();
			DEL_INSTANCE(g_pGameLevel);
			if (hold_transition_load)
			{
				if (!m_xrr_transition_load_held)
				{
					m_xrr_transition_load_held = true;
					LoadBegin();
				}
				max_load_stage = 17;
				load_stage = 0;
				LoadTitleInt("Loading...", "", "");
				LoadDraw();
			}
			else
			{
				Console->Show();

				if ((FALSE == Engine.Event.Peek("KERNEL:quit")) && (FALSE == Engine.Event.Peek("KERNEL:start")))
				{
					Console->Execute("main_menu off");
					Console->Execute("main_menu on");
				}
			}
		}
		R_ASSERT(0 != g_pGamePersistent);
		g_pGamePersistent->Disconnect();
	}
	else if (E == eConsole)
	{
		LPSTR command = (LPSTR)P1;
		Console->ExecuteCommand(command, false);
		xr_free(command);
	}
	else if (E == eStartMPDemo)
	{
		LPSTR demo_file = LPSTR(P1);

		R_ASSERT(0 == g_pGameLevel);
		R_ASSERT(0 != g_pGamePersistent);

		Console->Execute("main_menu off");
		Console->Hide();
		Device.Reset(false);

		g_pGameLevel = (IGame_Level*)NEW_INSTANCE(CLSID_GAME_LEVEL);
		shared_str server_options = g_pGameLevel->OpenDemoFile(demo_file);

		//-----------------------------------------------------------
		g_pGamePersistent->PreStart(server_options.c_str());
		//-----------------------------------------------------------

		pApp->LoadBegin();
		g_pGamePersistent->Start(""); //server_options.c_str()); - no prefetch !
		g_pGameLevel->net_StartPlayDemo();
		pApp->LoadEnd();

		xr_free(demo_file);
	}
}

static CTimer phase_timer;
extern ENGINE_API BOOL g_appLoaded = FALSE;
ENGINE_API int psLoadingScreenEarly = 0;
//AVO: used by SPAWN_ANTIFREEZE (by alpet)
extern ENGINE_API BOOL g_bootComplete = FALSE;
//-AVO

void CApplication::LoadBegin()
{
	ll_dwReference++;
	if (1 == ll_dwReference)
	{
		g_appLoaded = FALSE;

		//AVO:
		g_bootComplete = FALSE;
		//-AVO

#ifndef DEDICATED_SERVER
		_InitializeFont(pFontSystem, "ui_font_letterica18_russian", 0);

		m_pRender->LoadBegin();
		if (psLoadingScreenEarly)
			m_pRender->setLevelLogo(m_loading_logo);
#endif
		phase_timer.Start();
		load_stage = 0;
	}
}

void CApplication::LoadEnd()
{
	ll_dwReference--;
	if (0 == ll_dwReference)
	{
		Msg("* phase time: %d ms", phase_timer.GetElapsed_ms());
		Msg("* phase cmem: %lld K", Memory.mem_usage() / 1024);
		Console->Execute("stat_memory");
		g_appLoaded = TRUE;
		m_loading_logo_level[0] = 0;
		m_loading_logo[0] = 0;
		// DUMP_PHASE;
	}
}

void CApplication::destroy_loading_shaders()
{
	m_pRender->destroy_loading_shaders();

	//AVO:
	g_bootComplete = TRUE;
	//-AVO

	//hLevelLogo.destroy ();
	//sh_progress.destroy ();
	//. ::Sound->mute (false);
}

//u32 calc_progress_color(u32, u32, int, int);

PROTECT_API void CApplication::LoadDraw()
{
	PROF_EVENT();

	if (g_appLoaded) return;
	Device.dwFrame += 1;


	if (!Device.Begin()) return;

	if (g_dedicated_server)
		Console->OnRender();
	else
		load_draw_internal();

	Device.End();
}

#define IsSpace(ch)       ((ch) == ' ' || (ch) == '\t' || (ch) == '\r' || (ch) == '\n' || (ch) == ',' || (ch) == '.' || (ch) == ':' || (ch) == '!')

static void parse_word(LPCSTR str, CGameFont* font, float& length, LPCSTR& next_word)
{
	length = 0.0f;
	while (*str && !IsSpace(*str))
	{
		length += font->SizeOf_(*str);
		++str;
	}
	next_word = (*str) ? str + 1 : str;
}

static void draw_multiline_text(CGameFont* F, float fTargetWidth, LPCSTR pszText)
{
	if (!pszText || xr_strlen(pszText) == 0)
		return;

	bool const multibyte = F->IsMultibyte();
	// CGameFont queues at most 1023 bytes per line.
	const auto out_line = [F, multibyte](LPCSTR text, size_t length)
	{
		do
		{
			size_t count = _min(length, sizeof(string1024) - 1);
			if (multibyte && count < length)
			{
				while (count > 1 && (static_cast<u8>(text[count]) & 0xc0) == 0x80)
					--count;
			}
			F->OutNext("%.*s", static_cast<int>(count), text);
			text += count;
			length -= count;
		} while (length);
	};

	if (multibyte)
	{
		u16 markers[MAX_MB_CHARS];
		LPCSTR begin = pszText;
		for (LPCSTR end = pszText; ; ++end)
		{
			const bool escaped_newline = end[0] == '\\' && end[1] == 'n';
			if (*end && *end != '\n' && *end != '\r' && !escaped_newline)
				continue;

			// Reuse the multibyte wrapping and kinsoku rules used by CUILines.
			const xr_string paragraph(begin, end - begin);
			const u16 count = F->SplitByWidth(markers, MAX_MB_CHARS, fTargetWidth, paragraph.c_str());
			size_t from = 0;
			for (u16 i = 0; i < count; ++i)
			{
				out_line(paragraph.c_str() + from, markers[i] - from);
				from = markers[i];
			}
			out_line(paragraph.c_str() + from, paragraph.size() - from);

			if (!*end)
				break;
			if (escaped_newline || (*end == '\r' && end[1] == '\n'))
				++end;
			begin = end + 1;
		}
		return;
	}

	LPCSTR line_begin = pszText;
	LPCSTR word = pszText;
	float line_width = 0.0f;
	while (*word)
	{
		float word_width;
		LPCSTR next_word;
		parse_word(word, F, word_width, next_word);
		if (word != line_begin && line_width + word_width > fTargetWidth)
		{
			out_line(line_begin, word - line_begin);
			line_begin = word;
			line_width = 0.0f;
		}
		line_width += word_width;
		word = next_word;
	}
	out_line(line_begin, word - line_begin);
}

#undef IsSpace

void CApplication::draw_loading_text(float x, float y, float width)
{
	if (!pFontSystem)
		return;
	pFontSystem->Clear();
	pFontSystem->SetColor(color_rgba(103, 103, 103, 255));
	pFontSystem->SetAligment(CGameFont::alCenter);
	pFontSystem->OutSet(x, y);
	pFontSystem->OutNext("%s", ls_header);
	pFontSystem->OutNext("");
	pFontSystem->OutNext("%s", ls_tip_number);
	draw_multiline_text(pFontSystem, width, ls_tip);
	pFontSystem->OnRender();
}

void CApplication::LoadTitleInt(LPCSTR str1, LPCSTR str2, LPCSTR str3)
{
	xr_strcpy(ls_header, str1);
	xr_strcpy(ls_tip_number, str2);
	xr_strcpy(ls_tip, str3);
	// LoadDraw ();
}

void CApplication::LoadStage()
{
	load_stage++;
	VERIFY(ll_dwReference);
	Msg("* phase time: %d ms", phase_timer.GetElapsed_ms());
	phase_timer.Start();
	Msg("* phase cmem: %lld K", Memory.mem_usage() / 1024);

	if (g_pGamePersistent->GameType() == 1 && !xr_strcmp(g_pGamePersistent->m_game_params.m_alife, "alife"))
		max_load_stage = 17;
	else
		max_load_stage = 14;
	LoadDraw();
}

void CApplication::LoadSwitch()
{
}

// Sequential
void CApplication::OnFrame()
{
	PROF_EVENT();

	Engine.Event.OnFrame();
	g_SpatialSpace->update();
	g_SpatialSpacePhysic->update();
	if (m_xrr_transition_load_held && !g_pGameLevel && ll_dwReference > 0)
		LoadDraw();
	if (g_pGameLevel)
		g_pGameLevel->SoundEvent_Dispatch();
}

void CApplication::Level_Append(LPCSTR folder)
{
	PROF_EVENT();

	string_path N1, N2, N3, N4;
	strconcat(sizeof(N1), N1, folder, "level");
	strconcat(sizeof(N2), N2, folder, "level.ltx");
	strconcat(sizeof(N3), N3, folder, "level.geom");
	strconcat(sizeof(N4), N4, folder, "level.cform");
	if (
		FS.exist("$game_levels$", N1) &&
		FS.exist("$game_levels$", N2) &&
		FS.exist("$game_levels$", N3) &&
		FS.exist("$game_levels$", N4)
	)
	{
		sLevelInfo LI;
		LI.folder = xr_strdup(folder);
		LI.name = 0;
		Levels.push_back(LI);
	}
}

void CApplication::Level_Scan()
{
	PROF_EVENT();

	//SECUROM_MARKER_PERFORMANCE_ON(8)

	for (u32 i = 0; i < Levels.size(); i++)
	{
		xr_free(Levels[i].folder);
		xr_free(Levels[i].name);
	}
	Levels.clear();


	xr_vector<char*>* folder = FS.file_list_open("$game_levels$", FS_ListFolders | FS_RootOnly);
	//. R_ASSERT (folder&&folder->size());

	for (u32 i = 0; i < folder->size(); ++i)
		Level_Append((*folder)[i]);

	FS.file_list_close(folder);

	//SECUROM_MARKER_PERFORMANCE_OFF(8)
}

void gen_logo_name(string_path& dest, LPCSTR level_name, int num)
{
	PROF_EVENT();

	strconcat(sizeof(dest), dest, "intro\\intro_", level_name);

	u32 len = xr_strlen(dest);
	if (dest[len - 1] == '\\')
		dest[len - 1] = 0;

	string16 buff;
	xr_strcat(dest, sizeof(dest), "_");
	xr_strcat(dest, sizeof(dest), itoa(num + 1, buff, 10));
}

void CApplication::LoadScreenSetLevelLogo(LPCSTR level_name)
{
	if (!psLoadingScreenEarly)
	{
		m_loading_logo_level[0] = 0;
		m_loading_logo[0] = 0;
		return;
	}

	if (!level_name || !level_name[0])
		return;

	string_path folder;
	xr_strcpy(folder, level_name);
	if (folder[xr_strlen(folder) - 1] != '\\')
		xr_strcat(folder, "\\");
	if (!stricmp(m_loading_logo_level, folder))
		return;

	xr_strcpy(m_loading_logo_level, folder);
	m_loading_logo[0] = 0;
	int count = 0;
	string_path candidate, file;
	while (true)
	{
		gen_logo_name(candidate, folder, count);
		if (!FS.exist(file, "$game_textures$", candidate, ".dds"))
			break;
		++count;
	}
	if (count)
	{
		// Preview a cosmetic choice; Level_Set retains the original gameplay RNG draw.
		CRandom preview_random = ::Random;
		gen_logo_name(m_loading_logo, folder, preview_random.randI(count));
	}
	if (ll_dwReference && !g_dedicated_server)
		m_pRender->setLevelLogo(m_loading_logo);
}

void CApplication::SetTransitionLevelLogo(LPCSTR level_name)
{
	if (!level_name || !level_name[0])
		return;

	string_path folder;
	xr_strcpy(folder, level_name);
	if (folder[xr_strlen(folder) - 1] != '\\')
		xr_strcat(folder, "\\");
	if (!stricmp(m_loading_logo_level, folder) && m_loading_logo[0])
	{
		if (ll_dwReference && !g_dedicated_server)
			m_pRender->setLevelLogo(m_loading_logo);
		return;
	}

	xr_strcpy(m_loading_logo_level, folder);
	m_loading_logo[0] = 0;
	int count = 0;
	string_path candidate, file;
	while (true)
	{
		gen_logo_name(candidate, folder, count);
		if (!FS.exist(file, "$game_textures$", candidate, ".dds"))
			break;
		++count;
	}
	if (count)
	{
		CRandom preview_random = ::Random;
		gen_logo_name(m_loading_logo, folder, preview_random.randI(count));
	}
	if (ll_dwReference && !g_dedicated_server)
		m_pRender->setLevelLogo(m_loading_logo);
}

void CApplication::ReleaseTransitionLoadScreen()
{
	if (!m_xrr_transition_load_held)
		return;
	m_xrr_transition_load_held = false;
	if (ll_dwReference > 0)
		LoadEnd();
}

void CApplication::Level_Set(u32 L)
{
	PROF_EVENT();

	//SECUROM_MARKER_PERFORMANCE_ON(9)

	if (L >= Levels.size()) return;
	FS.get_path("$level$")->_set(Levels[L].folder);

	static string_path path;

	if (Level_Current != L)
	{
		path[0] = 0;

		Level_Current = L;

		int count = 0;
		while (true)
		{
			string_path temp2;
			gen_logo_name(path, Levels[L].folder, count);
			if (FS.exist(temp2, "$game_textures$", path, ".dds") || FS.exist(temp2, "$level$", path, ".dds"))
				count++;
			else
				break;
		}

		if (count)
		{
			int num = ::Random.randI(count);
			gen_logo_name(path, Levels[L].folder, num);
		}
		else if (psLoadingScreenEarly)
			path[0] = 0;
	}

	// Keep the early image through level activation; the legacy selection above
	// preserves RNG ordering and supports level-local artwork once $level$ changes.
	if (psLoadingScreenEarly)
	{
		LPCSTR logo = path;
		if (!stricmp(m_loading_logo_level, Levels[L].folder) && m_loading_logo[0])
			logo = m_loading_logo;
		m_pRender->setLevelLogo(logo);
	}
	else if (path[0])
		m_pRender->setLevelLogo(path);

	//SECUROM_MARKER_PERFORMANCE_OFF(9)
}

int CApplication::Level_ID(LPCSTR name, LPCSTR ver, bool bSet)
{
	PROF_EVENT();

	int result = -1;

	////SECUROM_MARKER_SECURITY_ON(7)

	CLocatorAPI::archives_it it = FS.m_archives.begin();
	CLocatorAPI::archives_it it_e = FS.m_archives.end();
	bool arch_res = false;

	for (; it != it_e; ++it)
	{
		CLocatorAPI::archive& A = *it;
		if (A.hSrcFile == NULL)
		{
			LPCSTR ln = A.header->r_string("header", "level_name");
			LPCSTR lv = A.header->r_string("header", "level_ver");
			if (0 == stricmp(ln, name) && 0 == stricmp(lv, ver))
			{
				FS.LoadArchive(A);
				arch_res = true;
			}
		}
	}

	if (arch_res)
		Level_Scan();

	string256 buffer;
	strconcat(sizeof(buffer), buffer, name, "\\");
	for (u32 I = 0; I < Levels.size(); ++I)
	{
		if (0 == stricmp(buffer, Levels[I].folder))
		{
			result = int(I);
			break;
		}
	}

	if (bSet && result != -1)
		Level_Set(result);

	if (arch_res)
		g_pGamePersistent->OnAssetsChanged();

	////SECUROM_MARKER_SECURITY_OFF(7)

	return result;
}

CInifile* CApplication::GetArchiveHeader(LPCSTR name, LPCSTR ver)
{
	PROF_EVENT();

	CLocatorAPI::archives_it it = FS.m_archives.begin();
	CLocatorAPI::archives_it it_e = FS.m_archives.end();

	for (; it != it_e; ++it)
	{
		CLocatorAPI::archive& A = *it;

		LPCSTR ln = A.header->r_string("header", "level_name");
		LPCSTR lv = A.header->r_string("header", "level_ver");
		if (0 == stricmp(ln, name) && 0 == stricmp(lv, ver))
		{
			return A.header;
		}
	}
	return NULL;
}

void CApplication::LoadAllArchives()
{
	PROF_EVENT();

	if (FS.load_all_unloaded_archives())
	{
		Level_Scan();
		g_pGamePersistent->OnAssetsChanged();
	}
}

//launcher stuff----------------------------
extern "C" {
typedef int __cdecl LauncherFunc(int);
}

#ifdef _WIN32
HMODULE hLauncher = NULL;
LauncherFunc* pLauncher = NULL;

void InitLauncher()
{
	if (hLauncher)
		return;
	hLauncher = LoadLibrary("xrLauncher.dll");
	if (0 == hLauncher)
		R_CHK(GetLastError());
	R_ASSERT2(hLauncher, "xrLauncher DLL raised exception during loading or there is no xrLauncher.dll at all");

	pLauncher = (LauncherFunc*)GetProcAddress(hLauncher, "RunXRLauncher");
	R_ASSERT2(pLauncher, "Cannot obtain RunXRLauncher function from xrLauncher.dll");
};

void FreeLauncher()
{
	if (hLauncher)
	{
		FreeLibrary(hLauncher);
		hLauncher = NULL;
		pLauncher = NULL;
	};
}
#endif

int doLauncher()
{
	/*
	execUserScript();
	InitLauncher();
	int res = pLauncher(0);
	FreeLauncher();
	if(res == 1) // do benchmark
	g_bBenchmark = true;

	if(g_bBenchmark){ //perform benchmark cycle
	doBenchmark();

	// InitLauncher ();
	// pLauncher (2); //show results
	// FreeLauncher ();

	Core._destroy ();
	return (1);

	};
	if(res==8){//Quit
	Core._destroy ();
	return (1);
	}
	*/
	return 0;
}

void doBenchmark(LPCSTR name)
{
	g_bBenchmark = true;
	string_path in_file;
	FS.update_path(in_file, "$app_data_root$", name);
	CInifile ini(in_file);
	int test_count = ini.line_count("benchmark");
	LPCSTR test_name, t;
	shared_str test_command;
	for (int i = 0; i < test_count; ++i)
	{
		ini.r_line("benchmark", i, &test_name, &t);
		xr_strcpy(g_sBenchmarkName, test_name);

		test_command = ini.r_string_wb("benchmark", test_name);
		u32 cmdSize = test_command.size() + 1;
		Core.Params = (char*)xr_realloc(Core.Params, cmdSize);
		xr_strcpy(Core.Params, cmdSize, test_command.c_str());
		xr_strlwr(Core.Params);

		InitInput();
		if (i)
		{
			//ZeroMemory(&HW,sizeof(CHW));
			// TODO: KILL HW here!
			// pApp->m_pRender->KillHW();
			InitEngine();
		}


		resolve_console_config_file(Console->ConfigFile, sizeof(Console->ConfigFile));
#ifndef DEDICATED_SERVER
		if (i == 0)
			select_and_apply_startup_renderer();
#endif

		Engine.External.Initialize();
		g_renderer_runtime_state.startup_locked = true;

		Startup();
	}
}
#pragma optimize("g", off)
void CApplication::load_draw_internal()
{
	m_pRender->load_draw_internal(*this);
	/*
	if(!sh_progress){
	CHK_DX (HW.pDevice->Clear(0,0,D3DCLEAR_TARGET,D3DCOLOR_ARGB(0,0,0,0),1,0));
	return;
	}
	// Draw logo
	u32 Offset;
	u32 C = 0xffffffff;
	u32 _w = Device.dwWidth;
	u32 _h = Device.dwHeight;
	FVF::TL* pv = NULL;

	//progress
	float bw = 1024.0f;
	float bh = 768.0f;
	Fvector2 k; k.set(float(_w)/bw, float(_h)/bh);

	RCache.set_Shader (sh_progress);
	CTexture* T = RCache.get_ActiveTexture(0);
	Fvector2 tsz;
	tsz.set ((float)T->get_Width(),(float)T->get_Height());
	Frect back_text_coords;
	Frect back_coords;
	Fvector2 back_size;

	//progress background
	static float offs = -0.5f;

	back_size.set (1024,768);
	back_text_coords.lt.set (0,0);back_text_coords.rb.add(back_text_coords.lt,back_size);
	back_coords.lt.set (offs, offs); back_coords.rb.add(back_coords.lt,back_size);

	back_coords.lt.mul (k);back_coords.rb.mul(k);

	back_text_coords.lt.x/=tsz.x; back_text_coords.lt.y/=tsz.y; back_text_coords.rb.x/=tsz.x; back_text_coords.rb.y/=tsz.y;
	pv = (FVF::TL*) RCache.Vertex.Lock(4,ll_hGeom.stride(),Offset);
	pv->set (back_coords.lt.x, back_coords.rb.y, C,back_text_coords.lt.x, back_text_coords.rb.y); pv++;
	pv->set (back_coords.lt.x, back_coords.lt.y, C,back_text_coords.lt.x, back_text_coords.lt.y); pv++;
	pv->set (back_coords.rb.x, back_coords.rb.y, C,back_text_coords.rb.x, back_text_coords.rb.y); pv++;
	pv->set (back_coords.rb.x, back_coords.lt.y, C,back_text_coords.rb.x, back_text_coords.lt.y); pv++;
	RCache.Vertex.Unlock (4,ll_hGeom.stride());

	RCache.set_Geometry (ll_hGeom);
	RCache.Render (D3DPT_TRIANGLELIST,Offset,0,4,0,2);

	//progress bar
	back_size.set (268,37);
	back_text_coords.lt.set (0,768);back_text_coords.rb.add(back_text_coords.lt,back_size);
	back_coords.lt.set (379 ,726);back_coords.rb.add(back_coords.lt,back_size);

	back_coords.lt.mul (k);back_coords.rb.mul(k);

	back_text_coords.lt.x/=tsz.x; back_text_coords.lt.y/=tsz.y; back_text_coords.rb.x/=tsz.x; back_text_coords.rb.y/=tsz.y;



	u32 v_cnt = 40;
	pv = (FVF::TL*)RCache.Vertex.Lock (2*(v_cnt+1),ll_hGeom2.stride(),Offset);
	FVF::TL* _pv = pv;
	float pos_delta = back_coords.width()/v_cnt;
	float tc_delta = back_text_coords.width()/v_cnt;
	u32 clr = C;

	for(u32 idx=0; idx<v_cnt+1; ++idx){
	clr = calc_progress_color(idx,v_cnt,load_stage,max_load_stage);
	pv->set (back_coords.lt.x+pos_delta*idx+offs, back_coords.rb.y+offs, 0+EPS_S, 1, clr, back_text_coords.lt.x+tc_delta*idx, back_text_coords.rb.y); pv++;
	pv->set (back_coords.lt.x+pos_delta*idx+offs, back_coords.lt.y+offs, 0+EPS_S, 1, clr, back_text_coords.lt.x+tc_delta*idx, back_text_coords.lt.y); pv++;
	}
	VERIFY (u32(pv-_pv)==2*(v_cnt+1));
	RCache.Vertex.Unlock (2*(v_cnt+1),ll_hGeom2.stride());

	RCache.set_Geometry (ll_hGeom2);
	RCache.Render (D3DPT_TRIANGLESTRIP, Offset, 2*v_cnt);


	// Draw title
	VERIFY (pFontSystem);
	pFontSystem->Clear ();
	pFontSystem->SetColor (color_rgba(157,140,120,255));
	pFontSystem->SetAligment (CGameFont::alCenter);
	pFontSystem->OutI (0.f,0.815f,app_title);
	pFontSystem->OnRender ();


	//draw level-specific screenshot
	if(hLevelLogo){
	Frect r;
	r.lt.set (257,369);
	r.lt.x += offs;
	r.lt.y += offs;
	r.rb.add (r.lt,Fvector2().set(512,256));
	r.lt.mul (k);
	r.rb.mul (k);
	pv = (FVF::TL*) RCache.Vertex.Lock(4,ll_hGeom.stride(),Offset);
	pv->set (r.lt.x, r.rb.y, C, 0, 1); pv++;
	pv->set (r.lt.x, r.lt.y, C, 0, 0); pv++;
	pv->set (r.rb.x, r.rb.y, C, 1, 1); pv++;
	pv->set (r.rb.x, r.lt.y, C, 1, 0); pv++;
	RCache.Vertex.Unlock (4,ll_hGeom.stride());

	RCache.set_Shader (hLevelLogo);
	RCache.set_Geometry (ll_hGeom);
	RCache.Render (D3DPT_TRIANGLELIST,Offset,0,4,0,2);
	}
	*/
}

/*
u32 calc_progress_color(u32 idx, u32 total, int stage, int max_stage)
{
if(idx>(total/2))
idx = total-idx;


float kk = (float(stage+1)/float(max_stage))*(total/2.0f);
float f = 1/(exp((float(idx)-kk)*0.5f)+1.0f);

return color_argb_f (f,1.0f,1.0f,1.0f);
}
*/
