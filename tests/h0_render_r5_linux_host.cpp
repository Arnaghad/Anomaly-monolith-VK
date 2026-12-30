#include "xrEngine/stdafx.h"
#include "xrEngine/CustomHUD.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/x_ray.h"
#include "xrEngine/xr_ioc_cmd.h"

#include <cstdlib>

namespace
{
[[noreturn]] void needs_engine()
{
    std::abort();
}
}

// Host state normally owned by the engine or game.
CConsole* Console = nullptr;
CCustomHUD* g_hud = nullptr;
IGame_Level* g_pGameLevel = nullptr;
IGame_Persistent* g_pGamePersistent = nullptr;
CRenderDevice Device;
CLoadScreenRenderer load_screen_renderer;
xrSASH g_SASH;
BOOL g_bRendering = FALSE;
BOOL g_bootComplete = FALSE;
bool g_dedicated_server = false;
rpc_info discord_gameinfo{};
xr_list<LOADING_EVENT> g_loading_events;
shared_str current_player_hud_sect;
float IK_ALWAYS_CALC_DIST = 20.f;
float IK_CALC_SSA = 0.006f;
int ps_r__Supersample = 1;

double g_r5_mt_par_ms = 0, g_r5_mt_fmt_ms = 0, g_r5_mt_gc_ms = 0;
double g_r5_prev_mt_par_ms = 0, g_r5_prev_mt_fmt_ms = 0, g_r5_prev_mt_gc_ms = 0;
u32 g_r5_mt_par_count = 0;
char g_r5_hot_ucl[256]{}, g_r5_hot_shd[256]{}, g_r5_hot_stk[200]{}, g_r5_hot_lua[300]{};

CConsole::CConsole() = default;
CConsole::~CConsole() = default;
void CConsole::Initialize() { needs_engine(); }
void CConsole::Destroy() { needs_engine(); }
void CConsole::OnFrame() { needs_engine(); }
void CConsole::OnRender() { needs_engine(); }
void CConsole::OnScreenResolutionChanged() { needs_engine(); }
void CConsole::Execute(LPCSTR) { needs_engine(); }
LPCSTR CConsole::ScriptCaller() const { return ""; }
void CConsole::AddCommand(IConsole_Command* command) { Commands[command->Name()] = command; }
void CConsole::RemoveCommand(IConsole_Command* command) { Commands.erase(command->Name()); }
IConsole_Command* CConsole::GetCommand(LPCSTR name) const
{
    const auto it = Commands.find(name);
    return it != Commands.end() ? it->second : nullptr;
}
void IConsole_Command::add_to_LRU(const shared_str&) { needs_engine(); }
void IConsole_Command::add_LRU_to_tips(vecTips&) { needs_engine(); }

xrSASH::xrSASH() = default;
xrSASH::~xrSASH() = default;
void xrSASH::OnConsoleInvalidSyntax(bool, const char*, ...) { needs_engine(); }

void CRenderDevice::CSecondVPParams::SetSVPActive(bool active) { isActive = active; }
bool CRenderDevice::CSecondVPParams::IsSVPFrame() { return false; }
bool CRenderDevice::Paused() { return false; }
void CRenderDevice::Pause(BOOL, BOOL, BOOL, LPCSTR) { needs_engine(); }
CLoadScreenRenderer::CLoadScreenRenderer() : b_registered(false), b_need_user_input(false) {}
void CLoadScreenRenderer::OnRender() { needs_engine(); }
void CStats::OnDeviceCreate() { needs_engine(); }
void CApplication::draw_loading_text(float, float, float) { needs_engine(); }

bool is_console_mark(Console_mark) { return false; }
void printLuaStack() {}
u32 build_id = 0;
LPCSTR build_date = __DATE__;
xr_string get_modded_exes_version_string() { return "0.0-h0"; }
LPCSTR get_modded_exes_name() { return "monolith-vk"; }

bool force_hands_bone_parts = false;

void CRenderDevice::AddSeqFrame(pureFrame*, bool) { needs_engine(); }
void CRenderDevice::RemoveSeqFrame(pureFrame*) { needs_engine(); }

namespace xr_imgui
{
ide::ide() = default;
ide::~ide() = default;
void ide::OnFrame() { needs_engine(); }
void ide::OnRender() { needs_engine(); }
void ide::OnAppActivate() { needs_engine(); }
void ide::OnAppDeactivate() { needs_engine(); }
void ide::OnAppStart() { needs_engine(); }
void ide::OnAppEnd() { needs_engine(); }
void ide::OnScreenResolutionChanged() { needs_engine(); }
void ide::IR_Capture() { needs_engine(); }
void ide::IR_Release() { needs_engine(); }
void ide::IR_OnMousePress(int) { needs_engine(); }
void ide::IR_OnMouseRelease(int) { needs_engine(); }
void ide::IR_OnMouseWheel(int) { needs_engine(); }
void ide::IR_OnMouseMove(int, int) { needs_engine(); }
void ide::IR_OnKeyboardPress(int) { needs_engine(); }
void ide::IR_OnKeyboardRelease(int) { needs_engine(); }
}

void IInputReceiver::IR_OnActivate() { needs_engine(); }
void IInputReceiver::IR_OnDeactivate() { needs_engine(); }
void IInputReceiver::IR_Capture() { needs_engine(); }
void IInputReceiver::IR_Release() { needs_engine(); }
