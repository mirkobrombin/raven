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
