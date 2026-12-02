#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>

// XInputUap.dll, the XInput of the apps of the Windows Runtime, imported as such an app imports it: with no controller connected, each
// player slot answers ERROR_DEVICE_NOT_CONNECTED and any other slot is a bad argument. The exit code names the first check that failed.

int raven_entry(void)
{
	XINPUT_STATE state;
	XINPUT_VIBRATION vibration = {0};
	if (XInputGetState(0, &state) != ERROR_DEVICE_NOT_CONNECTED || XInputGetState(3, &state) != ERROR_DEVICE_NOT_CONNECTED)
		return 1;
	if (XInputGetState(4, &state) != ERROR_BAD_ARGUMENTS)
		return 2;
	if (XInputSetState(0, &vibration) != ERROR_DEVICE_NOT_CONNECTED)
		return 3;
	return GetModuleHandleW(L"xinputuap.dll") ? 0 : 4;
}
