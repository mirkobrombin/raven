/* SPDX-License-Identifier: MIT
 *
 * The joystick calls: the controllers of the host in 16 places, read on every call. A captured one is looked at by a timer of the thread
 * that captured it, which sends the window the moves and buttons it finds.
 */
#include "winmm_private.h"
#include "../../nt/raven_gamepad.h"

#define CENTRE 0x8000
#define REST_MARGIN 0x0a00

typedef struct joystick {
	UINT threshold;
	HWND window;
	UINT_PTR timer;
	BOOL changes_only;
	JOYINFO last;
} joystick;

static joystick joysticks[RAVEN_GAMEPADS];
static CRITICAL_SECTION joystick_lock;

void joystick_init(void) { InitializeCriticalSection(&joystick_lock); }

/* DirectInput's axes in the order JOYINFOEX has them: X, Y, Z, rudder, U and V. */
static const BYTE axis_places[6] = {RAVEN_AXIS_X, RAVEN_AXIS_Y, RAVEN_AXIS_Z, RAVEN_AXIS_RZ, RAVEN_AXIS_RX, RAVEN_AXIS_RY};

static DWORD axis_of(const RavenGamepad *pad, int index)
{
	const int place = axis_places[index];
	return pad->axis_mask & (1u << place) ? (DWORD)pad->axes[place] : 0;
}

EXPORT UINT WINAPI joyGetNumDevs(void) { return RAVEN_GAMEPADS; }

EXPORT MMRESULT WINAPI joyConfigChanged(DWORD flags) { return flags ? JOYERR_PARMS : JOYERR_NOERROR; }

EXPORT MMRESULT WINAPI joyGetDevCapsW(UINT_PTR id, JOYCAPSW *caps, UINT size)
{
	if (!caps)
		return MMSYSERR_INVALPARAM;
	if (size != sizeof(JOYCAPSW) && size != sizeof(JOYCAPS2W))
		return JOYERR_PARMS;
	memset(caps, 0, size);
	lstrcpyW(caps->szRegKey, L"winmm.dll");
	/* The place -1 is asked only for the name of the registry key. */
	if ((UINT)id == (UINT)-1)
		return JOYERR_NOERROR;
	RavenGamepad pad;
	if (id >= RAVEN_GAMEPADS || !RavenGamepadRead((DWORD)id, &pad))
		return JOYERR_PARMS;
	caps->wMid = pad.vendor;
	caps->wPid = pad.product;
	lstrcpynW(caps->szPname, L"Microsoft PC-joystick driver", MAXPNAMELEN);
	caps->wXmax = caps->wYmax = 0xffff;
	caps->wPeriodMin = 10;
	caps->wPeriodMax = 1000;
	caps->wMaxAxes = 6;
	caps->wMaxButtons = 32;
	caps->wNumButtons = pad.button_count < 32 ? pad.button_count : 32;
	UINT *const highest[6] = {&caps->wXmax, &caps->wYmax, &caps->wZmax, &caps->wRmax, &caps->wUmax, &caps->wVmax};
	static const WORD has[6] = {0, 0, JOYCAPS_HASZ, JOYCAPS_HASR, JOYCAPS_HASU, JOYCAPS_HASV};
	for (int index = 0; index < 6; ++index)
		if (pad.axis_mask & (1u << axis_places[index])) {
			++caps->wNumAxes;
			caps->wCaps |= has[index];
			*highest[index] = 0xffff;
		}
	if (pad.hat_count)
		caps->wCaps |= JOYCAPS_HASPOV | JOYCAPS_POV4DIR;
	return JOYERR_NOERROR;
}

EXPORT MMRESULT WINAPI joyGetDevCapsA(UINT_PTR id, JOYCAPSA *caps, UINT size)
{
	JOYCAPSW wide;
	if (!caps)
		return MMSYSERR_INVALPARAM;
	if (size != sizeof(JOYCAPSA) && size != sizeof(JOYCAPS2A))
		return JOYERR_PARMS;
	const MMRESULT result = joyGetDevCapsW(id, &wide, sizeof wide);
	if (result)
		return result;
	memset(caps, 0, size);
	caps->wMid = wide.wMid;
	caps->wPid = wide.wPid;
	ascii_from_wide(caps->szPname, sizeof caps->szPname, wide.szPname);
	/* From wXmin to wMaxButtons the two structures are the same numbers. */
	memcpy(&caps->wXmin, &wide.wXmin, offsetof(JOYCAPSW, szRegKey) - offsetof(JOYCAPSW, wXmin));
	ascii_from_wide(caps->szRegKey, sizeof caps->szRegKey, wide.szRegKey);
	return JOYERR_NOERROR;
}

/* An axis at rest a little off its middle reads as centred, for a caller that asks for a dead zone. */
static DWORD rested(DWORD value) { return value > CENTRE - REST_MARGIN && value < CENTRE + REST_MARGIN ? CENTRE - 1 : value; }

EXPORT MMRESULT WINAPI joyGetPosEx(UINT id, JOYINFOEX *info)
{
	RavenGamepad pad;
	if (!info)
		return MMSYSERR_INVALPARAM;
	if (id >= RAVEN_GAMEPADS || info->dwSize < sizeof *info)
		return JOYERR_PARMS;
	if (!RavenGamepadRead(id, &pad))
		return JOYERR_UNPLUGGED;
	DWORD *const values[6] = {&info->dwXpos, &info->dwYpos, &info->dwZpos, &info->dwRpos, &info->dwUpos, &info->dwVpos};
	for (int index = 0; index < 6; ++index)
		if (info->dwFlags & (JOY_RETURNX << index)) {
			*values[index] = axis_of(&pad, index);
			if (info->dwFlags & JOY_USEDEADZONE)
				*values[index] = rested(*values[index]);
		}
	if (info->dwFlags & (JOY_RETURNPOV | JOY_RETURNPOVCTS))
		info->dwPOV = pad.hat_count && pad.hats[0] >= 0 ? (DWORD)pad.hats[0] : JOY_POVCENTERED;
	if (info->dwFlags & JOY_RETURNBUTTONS) {
		info->dwButtons = pad.buttons[0];
		info->dwButtonNumber = 0;
		for (DWORD down = pad.buttons[0]; down; down &= down - 1)
			++info->dwButtonNumber;
	}
	return JOYERR_NOERROR;
}

EXPORT MMRESULT WINAPI joyGetPos(UINT id, JOYINFO *info)
{
	JOYINFOEX read = {sizeof read, JOY_RETURNX | JOY_RETURNY | JOY_RETURNZ | JOY_RETURNBUTTONS};
	if (!info)
		return MMSYSERR_INVALPARAM;
	const MMRESULT result = joyGetPosEx(id, &read);
	if (result)
		return result;
	info->wXpos = read.dwXpos;
	info->wYpos = read.dwYpos;
	info->wZpos = read.dwZpos;
	info->wButtons = read.dwButtons;
	return JOYERR_NOERROR;
}

EXPORT MMRESULT WINAPI joyGetThreshold(UINT id, UINT *threshold)
{
	if (!threshold)
		return MMSYSERR_INVALPARAM;
	if (id >= RAVEN_GAMEPADS)
		return JOYERR_PARMS;
	*threshold = joysticks[id].threshold;
	return JOYERR_NOERROR;
}

EXPORT MMRESULT WINAPI joySetThreshold(UINT id, UINT threshold)
{
	if (id >= RAVEN_GAMEPADS || threshold > 0xffff)
		return JOYERR_PARMS;
	joysticks[id].threshold = threshold;
	return JOYERR_NOERROR;
}

static UINT distance(UINT from, UINT to) { return from > to ? from - to : to - from; }

/* The timer of a captured joystick. The messages exist for the first two alone, and tell of four buttons. */
static void CALLBACK joystick_look(HWND unused, UINT message, UINT_PTR timer, DWORD time)
{
	EnterCriticalSection(&joystick_lock);
	UINT id = 0;
	while (id < 2 && (!joysticks[id].window || joysticks[id].timer != timer))
		++id;
	if (id == 2) {
		LeaveCriticalSection(&joystick_lock);
		return;
	}
	joystick *const stick = &joysticks[id];
	const HWND window = stick->window;
	const JOYINFO before = stick->last;
	JOYINFO now;
	const MMRESULT result = joyGetPos(id, &now);
	const UINT threshold = stick->threshold;
	const BOOL moved = !result && (!stick->changes_only || distance(before.wXpos, now.wXpos) > threshold || distance(before.wYpos, now.wYpos) > threshold);
	const BOOL slid = !result && (!stick->changes_only || distance(before.wZpos, now.wZpos) > threshold);
	if (!result) {
		stick->last.wButtons = now.wButtons;
		if (moved)
			stick->last.wXpos = now.wXpos, stick->last.wYpos = now.wYpos;
		if (slid)
			stick->last.wZpos = now.wZpos;
	}
	LeaveCriticalSection(&joystick_lock);
	BOOL(WINAPI *is_window)(HWND) = (void *)user32_function("IsWindow");
	LRESULT(WINAPI *send)(HWND, UINT, WPARAM, LPARAM) = (void *)user32_function("SendMessageW");
	if (!is_window || !send || !is_window(window)) {
		joyReleaseCapture(id);
		return;
	}
	if (result)
		return;
	const LPARAM place = MAKELPARAM(now.wXpos, now.wYpos);
	for (UINT button = 0; button < 4; ++button)
		if ((before.wButtons ^ now.wButtons) & (1u << button))
			send(window, (now.wButtons & (1u << button) ? MM_JOY1BUTTONDOWN : MM_JOY1BUTTONUP) + id,
				(JOY_BUTTON1CHG << button) | (now.wButtons & 0xf), place);
	if (moved)
		send(window, MM_JOY1MOVE + id, now.wButtons & 0xf, place);
	if (slid)
		send(window, MM_JOY1ZMOVE + id, now.wButtons & 0xf, MAKELPARAM(now.wZpos, 0));
}

EXPORT MMRESULT WINAPI joySetCapture(HWND window, UINT id, UINT period, BOOL changed)
{
	BOOL(WINAPI *is_window)(HWND) = (void *)user32_function("IsWindow");
	UINT_PTR(WINAPI *set_timer)(HWND, UINT_PTR, UINT, TIMERPROC) = (void *)user32_function("SetTimer");
	JOYINFO now;
	if (id >= 2 || !is_window || !set_timer || !is_window(window))
		return JOYERR_PARMS;
	const MMRESULT result = joyGetPos(id, &now);
	if (result)
		return result;
	EnterCriticalSection(&joystick_lock);
	joystick *const stick = &joysticks[id];
	const BOOL free = !stick->window;
	if (free) {
		stick->timer = set_timer(NULL, 0, period < 10 ? 10 : period > 1000 ? 1000 : period, joystick_look);
		stick->window = stick->timer ? window : NULL;
		stick->changes_only = changed;
		stick->last = now;
	}
	const BOOL taken = free && stick->window;
	LeaveCriticalSection(&joystick_lock);
	return taken ? JOYERR_NOERROR : JOYERR_NOCANDO;
}

EXPORT MMRESULT WINAPI joyReleaseCapture(UINT id)
{
	BOOL(WINAPI *kill_timer)(HWND, UINT_PTR) = (void *)user32_function("KillTimer");
	if (id >= RAVEN_GAMEPADS)
		return JOYERR_PARMS;
	EnterCriticalSection(&joystick_lock);
	if (joysticks[id].window && kill_timer)
		kill_timer(NULL, joysticks[id].timer);
	joysticks[id].window = NULL;
	joysticks[id].timer = 0;
	LeaveCriticalSection(&joystick_lock);
	return JOYERR_NOERROR;
}
