#ifndef __XR_INPUT__
#define __XR_INPUT__

#include <memory>
#include "xr_input_keys.h"

#if !defined(XRAY_USE_SDL3)
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#endif

union SDL_Event;

namespace xray::pal
{
class SdlInputBackend;
}

class ENGINE_API IInputReceiver;

//\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\\
//описание класса
const int mouse_device_key = 1;
const int keyboard_device_key = 2;
const int all_device_key = mouse_device_key | keyboard_device_key;
const int default_key = mouse_device_key | keyboard_device_key;

class ENGINE_API CInput
#ifndef M_BORLAND
	:
	public pureFrame,
	public pureAppActivate,
	public pureAppDeactivate
#endif
{
public:
	enum
	{
		COUNT_MOUSE_BUTTONS = 8,
		COUNT_MOUSE_AXIS = 3,
		COUNT_KB_BUTTONS = 256
	};

#if defined(XRAY_USE_SDL3)
	struct sxr_mouse
	{
		u32 mouse_dt;
	};

	struct sxr_key
	{
	};
#else
	struct sxr_mouse
	{
		DIDEVCAPS capabilities;
		DIDEVICEINSTANCE deviceInfo;
		DIDEVICEOBJECTINSTANCE objectInfo;
		u32 mouse_dt;
	};

	struct sxr_key
	{
		DIDEVCAPS capabilities;
		DIDEVICEINSTANCE deviceInfo;
		DIDEVICEOBJECTINSTANCE objectInfo;
	};
#endif

private:
	BENCH_SEC_SCRAMBLEMEMBER1
#if defined(XRAY_USE_SDL3)
	std::unique_ptr<xray::pal::SdlInputBackend> m_sdl_backend;
	bool m_ui_cursor_visible = false;
	bool m_app_active = false;
	bool m_sdl_relative_mode = false;
	void UpdateSdlMouseMode();
#else
	LPDIRECTINPUT8 pDI; // The DInput object
	LPDIRECTINPUTDEVICE8 pMouse; // The DIDevice7 interface
	LPDIRECTINPUTDEVICE8 pKeyboard; // The DIDevice7 interface
	//----------------------
	u32 timeStamp[COUNT_MOUSE_AXIS];
	u32 timeSave[COUNT_MOUSE_AXIS];
	int offs[COUNT_MOUSE_AXIS];
	BOOL mouseState[COUNT_MOUSE_BUTTONS];

	//----------------------
	BOOL KBState[COUNT_KB_BUTTONS];

	HRESULT CreateInputDevice(LPDIRECTINPUTDEVICE8* device, GUID guidDevice,
	                          const DIDATAFORMAT* pdidDataFormat, u32 dwFlags,
	                          u32 buf_size);
#endif

	// xr_stack<IInputReceiver*> cbStack;
	xr_vector<IInputReceiver*> cbStack;
	bool m_steam_overlay_active = false;

	void MouseUpdate();
	void KeyUpdate();

public:
	void resetMouseState();
	sxr_mouse mouse_property;
	sxr_key key_property;
	u32 dwCurTime;

	void SetAllAcquire(BOOL bAcquire = TRUE);
	void SetMouseAcquire(BOOL bAcquire);
	void SetKBDAcquire(BOOL bAcquire);

	void iCapture(IInputReceiver* pc);
	void iRelease(IInputReceiver* pc);
	BOOL iGetAsyncKeyState(int dik);
	BOOL iGetAsyncBtnState(int btn);
	void iGetLastMouseDelta(Ivector2& p);

	CInput(BOOL bExclusive = true, int deviceForInit = default_key);
	~CInput();

#if defined(XRAY_USE_SDL3)
	void feed_sdl_event(const SDL_Event& ev);
#endif

	virtual void _BCL OnFrame(void);
	virtual void OnAppActivate(void);
	virtual void OnAppDeactivate(void);
	void DeactivateSoft();

	IInputReceiver* CurrentIR();
	IInputReceiver* ReceiverBelow(IInputReceiver* p);

public:
	void exclusive_mode(const bool& exclusive);
	bool get_exclusive_mode();
	void set_ui_cursor_visible(bool visible);
	void set_steam_overlay_active(bool active);
	bool is_steam_overlay_active() const noexcept { return m_steam_overlay_active; }
	void reset_mouse_deltas();
	void unacquire();
	void acquire(const bool& exclusive);
	bool get_dik_name(int dik, LPSTR dest, int dest_sz);
	bool dik_to_text(int dik, bool shift, bool caps, bool ctrl, bool alt, bool altgr, LPSTR dest, int dest_sz);

	void feedback(u16 s1, u16 s2, float time);
};

extern ENGINE_API CInput* pInput;

#endif //__XR_INPUT__
