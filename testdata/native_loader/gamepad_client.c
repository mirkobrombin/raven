/* A recorded controller (gamepad_recording.txt) as XInput and the joystick calls of winmm read it: A, Start, the guide button and the hat's
   up are down, the left stick is right and up, and the right trigger is pulled. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <xinput.h>

int raven_entry(void)
{
	XINPUT_STATE state;
	XINPUT_CAPABILITIES caps;
	XINPUT_KEYSTROKE stroke;
	XINPUT_BATTERY_INFORMATION battery;
	if (XInputGetState(0, &state) || XInputGetState(1, &state) != ERROR_DEVICE_NOT_CONNECTED)
		return 1;
	XInputGetState(0, &state);
	const XINPUT_GAMEPAD *pad = &state.Gamepad;
	if (pad->wButtons != (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_DPAD_UP))
		return 2;
	if (pad->sThumbLX != 32767 || pad->sThumbLY != 32767 || pad->sThumbRX || pad->bLeftTrigger || pad->bRightTrigger != 255)
		return 3;
	DWORD (WINAPI *extended)(DWORD, XINPUT_STATE *) = (void *)GetProcAddress(GetModuleHandleW(L"xinput1_4.dll"), (LPCSTR)100);
	if (!extended || extended(0, &state) || !(state.Gamepad.wButtons & 0x0400))
		return 4;
	if (XInputGetCapabilities(0, XINPUT_FLAG_GAMEPAD, &caps) || caps.Type != XINPUT_DEVTYPE_GAMEPAD || caps.Gamepad.bLeftTrigger != 255)
		return 5;
	if (XInputGetBatteryInformation(0, BATTERY_DEVTYPE_GAMEPAD, &battery) || battery.BatteryType != BATTERY_TYPE_WIRED)
		return 6;
	int strokes = 0;
	DWORD result;
	while (!(result = XInputGetKeystroke(XUSER_INDEX_ANY, 0, &stroke)) && strokes < 10) {
		if (stroke.Flags != XINPUT_KEYSTROKE_KEYDOWN || stroke.UserIndex)
			return 7;
		++strokes;
	}
	if (strokes != 3 || result != ERROR_EMPTY)
		return 8;

	JOYCAPSW wide;
	JOYCAPSA narrow;
	JOYINFO position;
	static JOYINFOEX info = {sizeof info, JOY_RETURNALL};
	if (joyGetNumDevs() != 16)
		return 9;
	if (joyGetDevCapsW(0, &wide, sizeof wide) || wide.wMid != 0x045e || wide.wPid != 0x028e || wide.wNumButtons != 10 || wide.wNumAxes != 5)
		return 10;
	if (wide.wCaps != (JOYCAPS_HASZ | JOYCAPS_HASU | JOYCAPS_HASV | JOYCAPS_HASPOV | JOYCAPS_POV4DIR) || wide.wXmax != 0xffff)
		return 11;
	if (joyGetDevCapsA(0, &narrow, sizeof narrow) || narrow.wNumButtons != 10 || narrow.wMaxButtons != 32 || narrow.szRegKey[0] != 'w')
		return 12;
	if (joyGetPos(0, &position) || position.wXpos != 65535 || position.wYpos || position.wButtons != 0x81)
		return 13;
	if (joyGetPosEx(0, &info) || info.dwZpos != 128 || info.dwUpos != 32768 || info.dwPOV != JOY_POVFORWARD || info.dwButtonNumber != 2)
		return 14;
	if (joyGetPos(1, &position) != JOYERR_UNPLUGGED || joyGetPos(16, &position) != JOYERR_PARMS)
		return 15;
	UINT threshold = 1;
	if (joySetThreshold(0, 500) || joyGetThreshold(0, &threshold) || threshold != 500)
		return 16;
	const HWND window = CreateWindowW(L"STATIC", L"", 0, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
	if (joySetCapture(window, 1, 10, FALSE) != JOYERR_UNPLUGGED || joySetCapture(window, 0, 10, FALSE))
		return 17;
	if (joySetCapture(window, 0, 10, FALSE) != JOYERR_NOCANDO || joyReleaseCapture(0) || joySetCapture(window, 0, 10, TRUE))
		return 18;
	joyReleaseCapture(0);
	return 0;
}
