#include "stdafx.h"
#pragma hdrstop

#include "xr_input.h"
#include "IInputReceiver.h"
//#include "../include/editor/ide.hpp"

#if !defined(_EDITOR) && defined(_WIN32)
# include "xr_input_xinput.h"
#endif
#ifndef _WIN32
#include <SDL3/SDL_video.h>
#endif
CInput* pInput = NULL;
IInputReceiver dummyController;

ENGINE_API float psMouseSens = 1.f;
ENGINE_API float psMouseSensScale = 1.f;
ENGINE_API float psMouseSensVerticalK = 1.f;
ENGINE_API Flags32 psMouseInvert = {FALSE};

float stop_vibration_time = flt_max;

// demonized: configurable buffer sizes for mouse and kb
int MOUSEBUFFERSIZE = 1024;
int KEYBOARDBUFFERSIZE = 128;

#define _KEYDOWN(name,key) ( name[key] & 0x80 )

static bool g_exclusive = false;
extern u32 g_screenmode;

#if defined(XRAY_USE_SDL3)
#include "pal_input_sdl3.h"
#include "pal_window_sdl3.h"
#include "XR_IOConsole.h"
#if !XRAY_PLATFORM_WINDOWS
#include "../xrCore/pal/os.h"
#include <SDL3/SDL_clipboard.h>
#endif
#endif

static void on_error_dialog(bool before)
{
#ifdef INGAME_EDITOR
    if (Device.editor())
        return;
#endif // #ifdef INGAME_EDITOR
	if (!pInput || !g_exclusive)
		return;

	if (before)
	{
		pInput->unacquire();
		return;
	}

	pInput->acquire(true);
}

#if defined(XRAY_USE_SDL3)

#define MOUSE_1 (0xED + 100)
#define MOUSE_8 (0xED + 107)

BOOL b_altF4 = FALSE;

CInput::CInput(BOOL bExclusive, int /*deviceForInit*/)
	: m_sdl_backend(std::make_unique<xray::pal::SdlInputBackend>())
{
	g_exclusive = !!bExclusive;
	m_ui_cursor_visible = false;
	m_app_active = (Device.m_sdl_window && Device.m_sdl_window->valid())
		? Device.m_sdl_window->has_input_focus()
		: (Device.b_is_Active != FALSE);
	m_sdl_relative_mode = false;
	Log("Starting SDL3 INPUT device...");

	mouse_property.mouse_dt = 25;
	dwCurTime = 0;

	iCapture(&dummyController);
	acquire(!!bExclusive);

#if !XRAY_PLATFORM_WINDOWS
	xray::pal::clipboard_handler clip{};
	clip.copy_text = [](const char* text)
	{
		const std::string utf8 = xray::pal::cp1251_to_utf8(text);
		SDL_SetClipboardText(utf8.c_str());
	};
	clip.paste_text = [](char* buffer, std::uint32_t buffer_size) -> bool
	{
		char* text = SDL_GetClipboardText();
		if (!text)
			return false;
		const bool ok = xray::pal::utf8_to_cp1251(text, buffer, buffer_size);
		SDL_free(text);
		return ok && buffer_size > 0 && buffer[0] != '\0';
	};
	xray::pal::set_clipboard_handler(clip);
#endif

	Debug.set_on_dialog(&on_error_dialog);

#ifdef ENGINE_BUILD
	Device.seqAppActivate.Add(this);
	Device.seqAppDeactivate.Add(this, REG_PRIORITY_HIGH);
	Device.seqFrame.Add(this, REG_PRIORITY_HIGH);
#endif
}

CInput::~CInput(void)
{
#ifdef ENGINE_BUILD
	Device.seqFrame.Remove(this);
	Device.seqAppDeactivate.Remove(this);
	Device.seqAppActivate.Remove(this);
#endif
#if !XRAY_PLATFORM_WINDOWS
	xray::pal::set_clipboard_handler({});
#endif
	unacquire();
}

void CInput::feed_sdl_event(const SDL_Event& ev)
{
	if (m_sdl_backend)
		m_sdl_backend->feed_sdl_event(ev);
}

void CInput::KeyUpdate()
{
}

void CInput::MouseUpdate()
{
}

void CInput::SetAllAcquire(BOOL bAcquire)
{
	SetMouseAcquire(bAcquire);
	SetKBDAcquire(bAcquire);
}

void CInput::SetMouseAcquire(BOOL bAcquire)
{
	m_app_active = (bAcquire != FALSE);
	UpdateSdlMouseMode();

	if (!bAcquire && Device.m_sdl_window && Device.m_sdl_window->valid())
	{
		Device.m_sdl_window->set_mouse_grab(false);
		Device.m_sdl_window->set_cursor_visible(true);
	}
}

void CInput::set_ui_cursor_visible(bool visible)
{
	m_ui_cursor_visible = visible;
	UpdateSdlMouseMode();
}

void CInput::set_steam_overlay_active(bool active)
{
	if (m_steam_overlay_active == active)
		return;
	m_steam_overlay_active = active;
	if (active)
	{
		if (Device.m_sdl_window && Device.m_sdl_window->valid())
		{
			xray::pal::SdlInputBackend::set_relative_mouse_mode(Device.m_sdl_window->sdl_handle(), false);
			m_sdl_relative_mode = false;
			Device.m_sdl_window->set_mouse_grab(false);
			Device.m_sdl_window->set_cursor_visible(true);
		}
		if (m_sdl_backend)
			m_sdl_backend->on_focus_lost();
	}
	else
	{
		if (m_sdl_backend)
			m_sdl_backend->reset_deltas();
		UpdateSdlMouseMode();
	}
}

void CInput::reset_mouse_deltas()
{
	if (m_sdl_backend)
		m_sdl_backend->reset_deltas();
}

void CInput::UpdateSdlMouseMode()
{
	if (!Device.m_sdl_window || !Device.m_sdl_window->valid())
		return;

	if (m_steam_overlay_active)
	{
		if (m_sdl_relative_mode)
		{
			xray::pal::SdlInputBackend::set_relative_mouse_mode(Device.m_sdl_window->sdl_handle(), false);
			m_sdl_relative_mode = false;
		}
		Device.m_sdl_window->set_mouse_grab(false);
		Device.m_sdl_window->set_cursor_visible(true);
		return;
	}

	const bool window_active = m_app_active && !Device.m_sdl_window->is_minimized();
	const bool console_open = (Console != nullptr && Console->bVisible);
	const bool imgui_input = Device.imgui().is_input();
	const bool has_game_receiver = (!cbStack.empty() && cbStack.back() != &dummyController);
	const bool want_relative = window_active && !m_ui_cursor_visible && !imgui_input && !console_open && has_game_receiver;

	if (want_relative != m_sdl_relative_mode)
	{
		if (!want_relative)
		{
			if (window_active && Device.clientWidth > 0 && Device.clientHeight > 0)
			{
				Device.m_sdl_window->warp_mouse_pixels(
					static_cast<int>(Device.clientWidth / 2),
					static_cast<int>(Device.clientHeight / 2)
				);
			}
			xray::pal::SdlInputBackend::set_relative_mouse_mode(Device.m_sdl_window->sdl_handle(), false);
			m_sdl_relative_mode = false;
			if (m_sdl_backend)
				m_sdl_backend->reset_deltas();
			Device.m_sdl_window->set_cursor_visible(!window_active);
			Device.m_sdl_window->set_mouse_grab(window_active);
		}
		else
		{
			Device.m_sdl_window->set_cursor_visible(false);
			Device.m_sdl_window->set_mouse_grab(true);
			const bool ok = xray::pal::SdlInputBackend::set_relative_mouse_mode(Device.m_sdl_window->sdl_handle(), true);
			m_sdl_relative_mode = ok;
			if (m_sdl_backend)
			{
				m_sdl_backend->reset_deltas();
				m_sdl_backend->ignore_motion_for_frames(1);
			}
		}
	}
}

void CInput::SetKBDAcquire(BOOL /*bAcquire*/)
{
}

void CInput::resetMouseState()
{
	if (m_sdl_backend)
		m_sdl_backend->reset_mouse_state();
}

bool CInput::get_dik_name(int dik, LPSTR dest_str, int dest_sz)
{
	return m_sdl_backend ? m_sdl_backend->get_dik_name(dik, dest_str, dest_sz) : false;
}

bool CInput::dik_to_text(int dik, bool shift, bool caps, bool ctrl, bool alt, bool altgr, LPSTR dest, int dest_sz)
{
	if (!dest || dest_sz <= 1)
		return false;

	dest[0] = 0;

#if XRAY_PLATFORM_WINDOWS
	const UINT scan = static_cast<UINT>(dik);
	const HKL hkl = GetKeyboardLayout(0);
	const UINT vk = MapVirtualKeyEx(scan, MAPVK_VSC_TO_VK_EX, hkl);
	if (vk == 0)
		return false;

	BYTE ks[256] = {};
	if (shift) ks[VK_SHIFT] = 0x80;
	if (ctrl)  ks[VK_CONTROL] = 0x80;
	if (alt)   ks[VK_MENU] = 0x80;
	if (caps)  ks[VK_CAPITAL] = 0x01;
	if (altgr)
	{
		ks[VK_CONTROL] = 0x80;
		ks[VK_MENU] = 0x80;
	}

	wchar_t wbuf[8] = {};
	const int rc = ToUnicodeEx(vk, scan, ks, wbuf, (int)std::size(wbuf), 0, hkl);
	if (rc <= 0)
	{
		if (rc == -1)
		{
			BYTE ks0[256] = {};
			wchar_t dummy[8] = {};
			ToUnicodeEx(vk, scan, ks0, dummy, (int)std::size(dummy), 0, hkl);
		}
		return false;
	}
	if (wbuf[0] < 0x20)
		return false;

	BOOL usedDefault = FALSE;
	const int mb = WideCharToMultiByte(1251, WC_NO_BEST_FIT_CHARS, wbuf, rc, dest, dest_sz - 1, "?", &usedDefault);
	if (mb <= 0 || usedDefault)
		return false;

	dest[mb] = 0;
	return true;
#else
	return xray::pal::sdl_dik_to_cp1251(dik, shift, caps, ctrl, alt, altgr, dest, dest_sz);
#endif
}

BOOL CInput::iGetAsyncKeyState(int dik)
{
	if (!m_sdl_backend)
		return FALSE;

	if (dik < COUNT_KB_BUTTONS)
		return m_sdl_backend->is_key_down(dik) ? TRUE : FALSE;
	if (dik >= MOUSE_1 && dik <= MOUSE_8)
		return iGetAsyncBtnState(dik - MOUSE_1);
	return FALSE;
}

BOOL CInput::iGetAsyncBtnState(int btn)
{
	return (m_sdl_backend && m_sdl_backend->is_mouse_btn_down(btn)) ? TRUE : FALSE;
}

void CInput::iGetLastMouseDelta(Ivector2& p)
{
	int dx = 0;
	int dy = 0;
	if (m_sdl_backend)
		m_sdl_backend->get_last_mouse_delta(dx, dy);
	p.set(dx, dy);
}

void CInput::iCapture(IInputReceiver* p)
{
	VERIFY(p);
	if (!cbStack.empty())
		cbStack.back()->IR_OnDeactivate();
	cbStack.push_back(p);
	cbStack.back()->IR_OnActivate();
	if (m_sdl_backend)
		m_sdl_backend->reset_deltas();
	UpdateSdlMouseMode();
}

void CInput::iRelease(IInputReceiver* p)
{
	if (p == cbStack.back())
	{
		cbStack.back()->IR_OnDeactivate();
		cbStack.pop_back();
		IInputReceiver* ir = cbStack.back();
		ir->IR_OnActivate();
	}
	else
	{
		u32 cnt = cbStack.size();
		for (; cnt > 0; --cnt)
		{
			if (cbStack[cnt - 1] == p)
			{
				auto it = cbStack.begin();
				std::advance(it, cnt - 1);
				cbStack.erase(it);
				if (cnt - 1 < cbStack.size())
					cbStack[cnt - 1]->IR_OnReleasedBelow(p);
				break;
			}
		}
	}
	UpdateSdlMouseMode();
}

void CInput::OnAppActivate(void)
{
	m_app_active = true;
	if (CurrentIR())
		CurrentIR()->IR_OnActivate();
	if (m_sdl_backend)
		m_sdl_backend->on_focus_gained();
	SetAllAcquire(TRUE);
}

void CInput::OnAppDeactivate(void)
{
	m_app_active = false;
	if (CurrentIR())
		CurrentIR()->IR_OnDeactivate();
	SetAllAcquire(FALSE);
	if (m_sdl_backend)
		m_sdl_backend->on_focus_lost();
}

void CInput::DeactivateSoft()
{
	if (CurrentIR())
		CurrentIR()->IR_OnDeactivate();
	if (m_sdl_backend)
		m_sdl_backend->on_focus_lost();
}

void CInput::OnFrame(void)
{
	RDEVICE.Statistic->Input.Begin();
	dwCurTime = RDEVICE.TimerAsync_MMT();
	UpdateSdlMouseMode();

	if (m_sdl_backend && !cbStack.empty())
	{
		m_sdl_backend->set_mouse_stop_delay_ms(mouse_property.mouse_dt);

		xray::pal::SdlInputCallbacks cb;
		cb.on_key_press = [this](int dik) { cbStack.back()->IR_OnKeyboardPress(dik); };
		cb.on_key_release = [this](int dik) { cbStack.back()->IR_OnKeyboardRelease(dik); };
		cb.on_key_hold = [this](int dik) { cbStack.back()->IR_OnKeyboardHold(dik); };
		cb.on_mouse_press = [this](int btn) { cbStack.back()->IR_OnMousePress(btn); };
		cb.on_mouse_release = [this](int btn) { cbStack.back()->IR_OnMouseRelease(btn); };
		cb.on_mouse_hold = [this](int btn) { cbStack.back()->IR_OnMouseHold(btn); };
		cb.on_mouse_move = [this](int dx, int dy) { cbStack.back()->IR_OnMouseMove(dx, dy); };
		cb.on_mouse_wheel = [this](int dz) { cbStack.back()->IR_OnMouseWheel(dz); };
		cb.on_mouse_stop = [this](int axis) { cbStack.back()->IR_OnMouseStop(axis, 0); };
		cb.on_alt_f4 = []()
		{
			b_altF4 = TRUE;
			Engine.Event.Defer("KERNEL:disconnect");
			Engine.Event.Defer("KERNEL:quit");
		};
		cb.on_alt_tab = [](bool)
		{
#ifndef _EDITOR
#ifdef _WIN32
			if (g_screenmode == 2 && Device.m_hWnd)
				SendMessage(Device.m_hWnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
#else
			if (g_screenmode == 2 && Device.m_sdl_window && Device.m_sdl_window->valid())
				SDL_MinimizeWindow(Device.m_sdl_window->sdl_handle());
#endif
#endif
		};

#ifndef _EDITOR
		const bool allow_dispatch = (Device.dwPrecacheFrame == 0) && !m_steam_overlay_active;
#else
		const bool allow_dispatch = !m_steam_overlay_active;
#endif
		m_sdl_backend->dispatch_frame(dwCurTime, allow_dispatch, cb);
	}

	RDEVICE.Statistic->Input.End();
}

IInputReceiver* CInput::CurrentIR()
{
	return cbStack.size() ? cbStack.back() : nullptr;
}

// Returns the receiver directly below p in the input stack,
// or nullptr if p is not in the stack or nothing is below it.
IInputReceiver* CInput::ReceiverBelow(IInputReceiver* p)
{
	for (u32 i = cbStack.size(); i > 1; --i)
		if (cbStack[i - 1] == p)
			return cbStack[i - 2];
	return nullptr;
}

void CInput::unacquire()
{
	SetAllAcquire(FALSE);
}

void CInput::acquire(const bool& exclusive)
{
	g_exclusive = exclusive;
	SetAllAcquire(TRUE);
}

void CInput::exclusive_mode(const bool& exclusive)
{
	g_exclusive = exclusive;
	unacquire();
	acquire(exclusive);
}

bool CInput::get_exclusive_mode()
{
	return g_exclusive;
}

void CInput::feedback(u16 s1, u16 s2, float time)
{
	stop_vibration_time = RDEVICE.fTimeGlobal + time;
}

#else // !XRAY_USE_SDL3

CInput::CInput(BOOL bExclusive, int deviceForInit)
{
	g_exclusive = !!bExclusive;

	Log("Starting INPUT device...");

	pDI = NULL;
	pMouse = NULL;
	pKeyboard = NULL;

	//=====================Mouse
	mouse_property.mouse_dt = 25;

	ZeroMemory(mouseState, sizeof(mouseState));
	ZeroMemory(KBState, sizeof(KBState));
	ZeroMemory(timeStamp, sizeof(timeStamp));
	ZeroMemory(timeSave, sizeof(timeStamp));
	ZeroMemory(offs, sizeof(offs));

	//===================== Dummy pack
	iCapture(&dummyController);

	if (!pDI)
		CHK_DX(DirectInput8Create(GetModuleHandle(NULL), DIRECTINPUT_VERSION, IID_IDirectInput8, (void**)&pDI, NULL));

	//. u32 kb_input_flags = ((bExclusive)?DISCL_EXCLUSIVE:DISCL_NONEXCLUSIVE) | DISCL_FOREGROUND;
	u32 kb_input_flags = ((bExclusive) ? DISCL_EXCLUSIVE : DISCL_NONEXCLUSIVE) | DISCL_FOREGROUND;

	//. u32 mouse_input_flags = ((bExclusive)?DISCL_EXCLUSIVE:DISCL_NONEXCLUSIVE) | DISCL_FOREGROUND | DISCL_NOWINKEY,
	u32 mouse_input_flags = ((bExclusive) ? DISCL_EXCLUSIVE : DISCL_NONEXCLUSIVE) | DISCL_FOREGROUND | DISCL_NOWINKEY;

	// KEYBOARD
	if (deviceForInit & keyboard_device_key)
		CHK_DX(CreateInputDevice(
		&pKeyboard, GUID_SysKeyboard, &c_dfDIKeyboard,
		kb_input_flags,
		KEYBOARDBUFFERSIZE));

	// MOUSE
	if (deviceForInit & mouse_device_key)
		CHK_DX(CreateInputDevice(
		&pMouse, GUID_SysMouse, &c_dfDIMouse2,
		mouse_input_flags,
		MOUSEBUFFERSIZE));

	Debug.set_on_dialog(&on_error_dialog);

#ifdef ENGINE_BUILD
	Device.seqAppActivate.Add(this);
	Device.seqAppDeactivate.Add(this, REG_PRIORITY_HIGH);
	Device.seqFrame.Add(this, REG_PRIORITY_HIGH);
#endif
}

CInput::~CInput(void)
{
#ifdef ENGINE_BUILD
	Device.seqFrame.Remove(this);
	Device.seqAppDeactivate.Remove(this);
	Device.seqAppActivate.Remove(this);
#endif
	//_______________________

	// Unacquire and release the device's interfaces
	if (pMouse)
	{
		pMouse->Unacquire();
		_RELEASE(pMouse);
	}

	if (pKeyboard)
	{
		pKeyboard->Unacquire();
		_RELEASE(pKeyboard);
	}

	_SHOW_REF("Input: ", pDI);
	_RELEASE(pDI);
}

//-----------------------------------------------------------------------------
// Name: CreateInputDevice()
// Desc: Create a DirectInput device.
//-----------------------------------------------------------------------------
HRESULT CInput::CreateInputDevice(LPDIRECTINPUTDEVICE8* device, GUID guidDevice, const DIDATAFORMAT* pdidDataFormat,
                                  u32 dwFlags, u32 buf_size)
{
	// Obtain an interface to the input device
	//. CHK_DX( pDI->CreateDeviceEx( guidDevice, IID_IDirectInputDevice8, (void**)device, NULL ) );
	CHK_DX(pDI->CreateDevice(guidDevice, /*IID_IDirectInputDevice8,*/ device, NULL));

	// Set the device data format. Note: a data format specifies which
	// controls on a device we are interested in, and how they should be
	// reported.
	CHK_DX((*device)->SetDataFormat(pdidDataFormat));

	// Set the cooperativity level to let DirectInput know how this device
	// should interact with the system and with other DirectInput applications.
#ifdef INGAME_EDITOR
    if (!Device.editor())
#endif // #ifdef INGAME_EDITOR
	{
		HRESULT _hr = (*device)->SetCooperativeLevel(RDEVICE.m_hWnd, dwFlags);
		if (FAILED(_hr) && (_hr == E_NOTIMPL)) Msg("! INPUT: Can't set coop level. Emulation???");
		else
			R_CHK(_hr);
	}

	// setup the buffer size for the keyboard data
	DIPROPDWORD dipdw;
	dipdw.diph.dwSize = sizeof(DIPROPDWORD);
	dipdw.diph.dwHeaderSize = sizeof(DIPROPHEADER);
	dipdw.diph.dwObj = 0;
	dipdw.diph.dwHow = DIPH_DEVICE;
	dipdw.dwData = buf_size;

	CHK_DX((*device)->SetProperty(DIPROP_BUFFERSIZE, &dipdw.diph));

	return S_OK;
}

//-----------------------------------------------------------------------

void CInput::SetAllAcquire(BOOL bAcquire)
{
	if (pMouse) bAcquire ? pMouse->Acquire() : pMouse->Unacquire();
	if (pKeyboard) bAcquire ? pKeyboard->Acquire() : pKeyboard->Unacquire();
}

void CInput::SetMouseAcquire(BOOL bAcquire)
{
	if (pMouse) bAcquire ? pMouse->Acquire() : pMouse->Unacquire();
}

void CInput::SetKBDAcquire(BOOL bAcquire)
{
	if (pKeyboard) bAcquire ? pKeyboard->Acquire() : pKeyboard->Unacquire();
}

//-----------------------------------------------------------------------
BOOL b_altF4 = FALSE;

void CInput::KeyUpdate()
{
	if (b_altF4) return;

	HRESULT hr;
	DWORD dwElements = KEYBOARDBUFFERSIZE;
	auto od = std::make_unique<DIDEVICEOBJECTDATA[]>(KEYBOARDBUFFERSIZE);
	DWORD key = 0;

	VERIFY(pKeyboard);

	hr = pKeyboard->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), &od[0], &dwElements, 0);
	if ((hr == DIERR_INPUTLOST) || (hr == DIERR_NOTACQUIRED))
	{
		hr = pKeyboard->Acquire();
		if (hr != S_OK)
			return;

		hr = pKeyboard->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), &od[0], &dwElements, 0);
		if (hr != S_OK)
			return;
	}

	bool b_dik_pause_was_pressed = false;
	for (u32 idx = 0; idx < dwElements; idx++)
	{
		if (od[idx].dwOfs == DIK_PAUSE)
		{
			if (od[idx].dwData & 0x80)
				b_dik_pause_was_pressed = true;

			if (b_dik_pause_was_pressed && !(od[idx].dwData & 0x80))
			{
				od[idx].uAppData = 666;
				continue; //skip one-frame pause key on-off switch
			}
		}
		KBState[od[idx].dwOfs] = od[idx].dwData & 0x80;
	}

#ifndef _EDITOR
	bool b_alt_tab = false;

	if (!b_altF4 && KBState[DIK_F4] && (KBState[DIK_RMENU] || KBState[DIK_LMENU]))
	{
		b_altF4 = TRUE;
		Engine.Event.Defer("KERNEL:disconnect");
		Engine.Event.Defer("KERNEL:quit");
	}


#endif
	if (b_altF4) return;

#ifndef _EDITOR
	if (Device.dwPrecacheFrame == 0)
#endif
	{
		for (u32 i = 0; i < dwElements; i++)
		{
			if (od[i].uAppData == 666) //ignored action
				continue;

			key = od[i].dwOfs;
			if (od[i].dwData & 0x80)
				cbStack.back()->IR_OnKeyboardPress(key);
			else
			{
				cbStack.back()->IR_OnKeyboardRelease(key);
#ifndef _EDITOR
				if (key == DIK_TAB && (iGetAsyncKeyState(DIK_RMENU) || iGetAsyncKeyState(DIK_LMENU)))
					b_alt_tab = true;
#endif
			}
		}

		for (u32 i = 0; i < COUNT_KB_BUTTONS; i++)
			if (KBState[i])
				cbStack.back()->IR_OnKeyboardHold(i);
	}

#ifndef _EDITOR
	if (b_alt_tab) {
		BOOL fullscreen = (g_screenmode == 2);
		if (fullscreen)
			SendMessage(Device.m_hWnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
	}
#endif
	/*
	#ifndef _EDITOR
	//update xinput if exist
	for( DWORD iUserIndex=0; iUserIndex<DXUT_MAX_CONTROLLERS; iUserIndex++ )
	{
	DXUTGetGamepadState( iUserIndex, &g_GamePads[iUserIndex], true, false );

	if( !g_GamePads[iUserIndex].bConnected )
	continue; // unplugged?

	bool new_b, old_b;
	new_b = !!(g_GamePads[iUserIndex].wPressedButtons & XINPUT_GAMEPAD_A);
	old_b = !!(g_GamePads[iUserIndex].wLastButtons & XINPUT_GAMEPAD_A);

	if(new_b != old_b)
	{
	if(old_b)
	cbStack.back()->IR_OnMousePress(0);
	else
	cbStack.back()->IR_OnMouseRelease(0);
	}
	int dx,dy;
	dx = iFloor(g_GamePads[iUserIndex].fThumbRX*6);
	dy = iFloor(g_GamePads[iUserIndex].fThumbRY*6);
	if(dx || dy)
	cbStack.back()->IR_OnMouseMove ( dx, dy );
	}

	if(Device.fTimeGlobal > stop_vibration_time)
	{
	stop_vibration_time = flt_max;
	set_vibration (0, 0);
	}
	//xinput
	#endif
	*/
}

void CInput::resetMouseState()
{
	for (int i = 0; i < COUNT_MOUSE_BUTTONS; i++) {
		mouseState[i] = 0;
	}
}

bool CInput::get_dik_name(int dik, LPSTR dest_str, int dest_sz)
{
	DIPROPSTRING keyname;
	keyname.diph.dwSize = sizeof(DIPROPSTRING);
	keyname.diph.dwHeaderSize = sizeof(DIPROPHEADER);
	keyname.diph.dwObj = static_cast<DWORD>(dik);
	keyname.diph.dwHow = DIPH_BYOFFSET;
	HRESULT hr = pKeyboard->GetProperty(DIPROP_KEYNAME, &keyname.diph);
	if (FAILED(hr))
		return false;

	const wchar_t* wct = keyname.wsz;
	if (0 == wcslen(wct))
		return false;

	int cnt = WideCharToMultiByte(CP_ACP, 0, keyname.wsz, -1, dest_str, dest_sz, NULL, NULL);
	if (cnt == -1)
	{
		Msg("! cant convert dik_name for dik[%d], prop=[%S]", dik, keyname.wsz);
		return false;
	}
	return (cnt != -1);
}

bool CInput::dik_to_text(int dik, bool shift, bool caps, bool ctrl, bool alt, bool altgr, LPSTR dest, int dest_sz)
{
	if (!dest || dest_sz <= 1)
		return false;

	dest[0] = 0;

	const UINT scan = static_cast<UINT>(dik);
	const HKL hkl = GetKeyboardLayout(0);

	// Convert scan code -> virtual key according to current layout
	const UINT vk = MapVirtualKeyEx(scan, MAPVK_VSC_TO_VK_EX, hkl);
	if (vk == 0)
		return false;

	BYTE ks[256] = {};
	if (shift) ks[VK_SHIFT] = 0x80;
	if (ctrl)  ks[VK_CONTROL] = 0x80;
	if (alt)   ks[VK_MENU] = 0x80;
	if (caps)  ks[VK_CAPITAL] = 0x01;

	// AltGr (usually Right Alt) on Windows behaves like Ctrl+Alt
	if (altgr)
	{
		ks[VK_CONTROL] = 0x80;
		ks[VK_MENU] = 0x80;
	}
    
	wchar_t wbuf[8] = {};
	const int rc = ToUnicodeEx(vk, scan, ks, wbuf, (int)std::size(wbuf), 0, hkl);

	if (rc <= 0)
	{
		// Dead key: clear keyboard state in ToUnicodeEx internal buffer
		if (rc == -1)
		{
			BYTE ks0[256] = {};
			wchar_t dummy[8] = {};
			ToUnicodeEx(vk, scan, ks0, dummy, (int)std::size(dummy), 0, hkl);
		}
		return false;
	}

	// Filter control chars
	if (wbuf[0] < 0x20)
		return false;

	// Convert produced Unicode to CP1251
	BOOL usedDefault = FALSE;
	const int mb = WideCharToMultiByte(1251, WC_NO_BEST_FIT_CHARS, wbuf, rc, dest, dest_sz - 1, "?", &usedDefault);
	if (mb <= 0)
		return false;

	// Null-terminate
	dest[mb] = 0;

	// If UI cannot represent it in CP1251, prevent cyrillic output
	// Return true to insert '?'
	if (usedDefault)
		return false;

	return true;
}

#define MOUSE_1 (0xED + 100)
#define MOUSE_8 (0xED + 107)

BOOL CInput::iGetAsyncKeyState(int dik)
{
	if (dik < COUNT_KB_BUTTONS)
		return !!KBState[dik];
	else if (dik >= MOUSE_1 && dik <= MOUSE_8)
	{
		int mk = dik - MOUSE_1;
		return iGetAsyncBtnState(mk);
	}
	else
		return FALSE; //unknown key ???
}

BOOL CInput::iGetAsyncBtnState(int btn)
{
	if ((btn == 0 || btn == 1) && !!GetSystemMetrics(SM_SWAPBUTTON))
		btn = btn == 0 ? 1 : 0;
	return !!mouseState[btn];
}

void CInput::MouseUpdate()
{
	HRESULT hr;
	DWORD dwElements = MOUSEBUFFERSIZE;
	auto od = std::make_unique<DIDEVICEOBJECTDATA[]>(MOUSEBUFFERSIZE);

	VERIFY(pMouse);

	hr = pMouse->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), &od[0], &dwElements, 0);
	if ((hr == DIERR_INPUTLOST) || (hr == DIERR_NOTACQUIRED))
	{
		hr = pMouse->Acquire();
		if (hr != S_OK) return;
		hr = pMouse->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), &od[0], &dwElements, 0);
		if (hr != S_OK) return;
	};

#ifndef _EDITOR
	if (Device.dwPrecacheFrame)
		return;
#endif
	BOOL mouse_prev[COUNT_MOUSE_BUTTONS];

	mouse_prev[0] = mouseState[0];
	mouse_prev[1] = mouseState[1];
	mouse_prev[2] = mouseState[2];
	mouse_prev[3] = mouseState[3];
	mouse_prev[4] = mouseState[4];
	mouse_prev[5] = mouseState[5];
	mouse_prev[6] = mouseState[6];
	mouse_prev[7] = mouseState[7];

	bool bSwitched = !!GetSystemMetrics(SM_SWAPBUTTON);

	offs[0] = offs[1] = offs[2] = 0;
	for (u32 i = 0; i < dwElements; i++)
	{
		switch (od[i].dwOfs)
		{
		case DIMOFS_X:
			offs[0] += od[i].dwData;
			timeStamp[0] = od[i].dwTimeStamp;
			break;
		case DIMOFS_Y:
			offs[1] += od[i].dwData;
			timeStamp[1] = od[i].dwTimeStamp;
			break;
		case DIMOFS_Z:
			offs[2] += od[i].dwData;
			timeStamp[2] = od[i].dwTimeStamp;
			break;
		case DIMOFS_BUTTON0:
			if (od[i].dwData & 0x80)
			{
				mouseState[0] = TRUE;
				cbStack.back()->IR_OnMousePress(bSwitched ? 1 : 0);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[0] = FALSE;
				cbStack.back()->IR_OnMouseRelease(bSwitched ? 1 : 0);
			}
			break;
		case DIMOFS_BUTTON1:
			if (od[i].dwData & 0x80)
			{
				mouseState[1] = TRUE;
				cbStack.back()->IR_OnMousePress(bSwitched ? 0 : 1);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[1] = FALSE;
				cbStack.back()->IR_OnMouseRelease(bSwitched ? 0 : 1);
			}
			break;
		case DIMOFS_BUTTON2:
			if (od[i].dwData & 0x80)
			{
				mouseState[2] = TRUE;
				cbStack.back()->IR_OnMousePress(2);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[2] = FALSE;
				cbStack.back()->IR_OnMouseRelease(2);
			}
			break;
		case DIMOFS_BUTTON3:
			if (od[i].dwData & 0x80)
			{
				mouseState[3] = TRUE;
				cbStack.back()->IR_OnMousePress(3);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[3] = FALSE;
				cbStack.back()->IR_OnMouseRelease(3);
			}
			break;
		case DIMOFS_BUTTON4:
			if (od[i].dwData & 0x80)
			{
				mouseState[4] = TRUE;
				cbStack.back()->IR_OnMousePress(4);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[4] = FALSE;
				cbStack.back()->IR_OnMouseRelease(4);
			}
			break;
		case DIMOFS_BUTTON5:
			if (od[i].dwData & 0x80)
			{
				mouseState[5] = TRUE;
				cbStack.back()->IR_OnMousePress(5);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[5] = FALSE;
				cbStack.back()->IR_OnMouseRelease(5);
			}
			break;
		case DIMOFS_BUTTON6:
			if (od[i].dwData & 0x80)
			{
				mouseState[6] = TRUE;
				cbStack.back()->IR_OnMousePress(6);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[6] = FALSE;
				cbStack.back()->IR_OnMouseRelease(6);
			}
			break;
		case DIMOFS_BUTTON7:
			if (od[i].dwData & 0x80)
			{
				mouseState[7] = TRUE;
				cbStack.back()->IR_OnMousePress(7);
			}
			if (!(od[i].dwData & 0x80))
			{
				mouseState[7] = FALSE;
				cbStack.back()->IR_OnMouseRelease(7);
			}
			break;
		}
	}

	if (mouseState[0] && mouse_prev[0])
	{
		cbStack.back()->IR_OnMouseHold(bSwitched ? 1 : 0);
	}

	if (mouseState[1] && mouse_prev[1])
	{
		cbStack.back()->IR_OnMouseHold(bSwitched ? 0 : 1);
	}

	if (mouseState[2] && mouse_prev[2])
	{
		cbStack.back()->IR_OnMouseHold(2);
	}

	if (mouseState[3] && mouse_prev[3])
	{
		cbStack.back()->IR_OnMouseHold(3);
	}

	if (mouseState[4] && mouse_prev[4])
	{
		cbStack.back()->IR_OnMouseHold(4);
	}

	if (mouseState[5] && mouse_prev[5])
	{
		cbStack.back()->IR_OnMouseHold(5);
	}

	if (mouseState[6] && mouse_prev[6])
	{
		cbStack.back()->IR_OnMouseHold(6);
	}

	if (mouseState[7] && mouse_prev[7])
	{
		cbStack.back()->IR_OnMouseHold(7);
	}

	if (dwElements)
	{
		if (offs[0] || offs[1]) cbStack.back()->IR_OnMouseMove(offs[0], offs[1]);
		if (offs[2]) cbStack.back()->IR_OnMouseWheel(offs[2]);
	}
	else
	{
		if (timeStamp[1] && ((dwCurTime - timeStamp[1]) >= mouse_property.mouse_dt)) cbStack
		                                                                             .back()->IR_OnMouseStop(
			                                                                             DIMOFS_Y, timeStamp[1] = 0);
		if (timeStamp[0] && ((dwCurTime - timeStamp[0]) >= mouse_property.mouse_dt)) cbStack
		                                                                             .back()->IR_OnMouseStop(
			                                                                             DIMOFS_X, timeStamp[0] = 0);
	}
}

//-------------------------------------------------------
void CInput::iCapture(IInputReceiver* p)
{
	VERIFY(p);
	if (pMouse) MouseUpdate();
	if (pKeyboard) KeyUpdate();

	// change focus
	if (!cbStack.empty())
		cbStack.back()->IR_OnDeactivate();
	cbStack.push_back(p);
	cbStack.back()->IR_OnActivate();

	// prepare for _new_ controller
	ZeroMemory(timeStamp, sizeof(timeStamp));
	ZeroMemory(timeSave, sizeof(timeStamp));
	ZeroMemory(offs, sizeof(offs));
}

void CInput::iRelease(IInputReceiver* p)
{
	if (p == cbStack.back())
	{
		cbStack.back()->IR_OnDeactivate();
		cbStack.pop_back();
		IInputReceiver* ir = cbStack.back();
		ir->IR_OnActivate();
	}
	else
	{
		// we are not topmost receiver, so remove the nearest one
		u32 cnt = cbStack.size();
		for (; cnt > 0; --cnt)
			if (cbStack[cnt - 1] == p)
			{
				xr_vector<IInputReceiver*>::iterator it = cbStack.begin();
				std::advance(it, cnt - 1);
				cbStack.erase(it);
				if (cnt - 1 < cbStack.size())
					cbStack[cnt - 1]->IR_OnReleasedBelow(p);
				break;
			}
	}
}

void CInput::OnAppActivate(void)
{
	if (CurrentIR())
		CurrentIR()->IR_OnActivate();

	SetAllAcquire(true);
	ZeroMemory(mouseState, sizeof(mouseState));
	ZeroMemory(KBState, sizeof(KBState));
	ZeroMemory(timeStamp, sizeof(timeStamp));
	ZeroMemory(timeSave, sizeof(timeStamp));
	ZeroMemory(offs, sizeof(offs));
}

void CInput::OnAppDeactivate(void)
{
	if (CurrentIR())
		CurrentIR()->IR_OnDeactivate();

	SetAllAcquire(false);
	ZeroMemory(mouseState, sizeof(mouseState));
	ZeroMemory(KBState, sizeof(KBState));
	ZeroMemory(timeStamp, sizeof(timeStamp));
	ZeroMemory(timeSave, sizeof(timeStamp));
	ZeroMemory(offs, sizeof(offs));
}

void CInput::DeactivateSoft()
{
	if (CurrentIR())
		CurrentIR()->IR_OnDeactivate();

	ZeroMemory(mouseState, sizeof(mouseState));
	ZeroMemory(KBState, sizeof(KBState));
	ZeroMemory(timeStamp, sizeof(timeStamp));
	ZeroMemory(timeSave, sizeof(timeStamp));
	ZeroMemory(offs, sizeof(offs));
}

void CInput::OnFrame(void)
{
	RDEVICE.Statistic->Input.Begin();
	dwCurTime = RDEVICE.TimerAsync_MMT();
	if (pKeyboard) KeyUpdate();
	if (pMouse) MouseUpdate();
	RDEVICE.Statistic->Input.End();
}

IInputReceiver* CInput::CurrentIR()
{
	if (cbStack.size())
		return cbStack.back();
	else
		return NULL;
}

// Returns the receiver directly below p in the input stack,
// or nullptr if p is not in the stack or nothing is below it.
IInputReceiver* CInput::ReceiverBelow(IInputReceiver* p)
{
	for (u32 i = cbStack.size(); i > 1; --i)
		if (cbStack[i - 1] == p)
			return cbStack[i - 2];
	return nullptr;
}

void CInput::unacquire()
{
	pKeyboard->Unacquire();
	pMouse->Unacquire();
}

void CInput::acquire(const bool& exclusive)
{
	pKeyboard->SetCooperativeLevel(
#ifdef INGAME_EDITOR
        Device.editor() ? Device.editor()->main_handle() :
#endif // #ifdef INGAME_EDITOR
		RDEVICE.m_hWnd,
		(exclusive ? DISCL_EXCLUSIVE : DISCL_NONEXCLUSIVE) | DISCL_FOREGROUND
	);
	pKeyboard->Acquire();

	pMouse->SetCooperativeLevel(
#ifdef INGAME_EDITOR
        Device.editor() ? Device.editor()->main_handle() :
#endif // #ifdef INGAME_EDITOR
		RDEVICE.m_hWnd,
		(exclusive ? DISCL_EXCLUSIVE : DISCL_NONEXCLUSIVE) | DISCL_FOREGROUND | DISCL_NOWINKEY
	);
	pMouse->Acquire();
}

void CInput::exclusive_mode(const bool& exclusive)
{
	g_exclusive = exclusive;
	unacquire();
	acquire(exclusive);
}

bool CInput::get_exclusive_mode()
{
	return g_exclusive;
}

void CInput::set_ui_cursor_visible(bool /*visible*/)
{
}

void CInput::set_steam_overlay_active(bool active)
{
	if (m_steam_overlay_active == active)
		return;
	m_steam_overlay_active = active;
	if (active)
		unacquire();
	else
		acquire(g_exclusive);
}

void CInput::reset_mouse_deltas()
{
}

void CInput::iGetLastMouseDelta(Ivector2& p)
{
	p.set(offs[0], offs[1]);
}

void CInput::feedback(u16 s1, u16 s2, float time)
{
	stop_vibration_time = RDEVICE.fTimeGlobal + time;
#ifndef _EDITOR
	//. set_vibration (s1, s2);
#endif
}
#endif // XRAY_USE_SDL3
