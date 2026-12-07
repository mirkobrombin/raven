/* A game built with the DirectX SDK imports XInput 1.3 by number, as Skyrim Special Edition does: XInputGetState is 2, XInputSetState 3
   and XInputGetCapabilities 4 (xinput1_3_ordinals.def). No controller is connected, so each player slot answers
   ERROR_DEVICE_NOT_CONNECTED. The exit code names the first check that failed. */
#include <windows.h>

DWORD WINAPI XInputGetState(DWORD index, void *state);
DWORD WINAPI XInputSetState(DWORD index, void *vibration);
DWORD WINAPI XInputGetCapabilities(DWORD index, DWORD flags, void *capabilities);

int raven_entry(void)
{
	unsigned char buffer[32] = {0};
	if (XInputGetState(0, buffer) != ERROR_DEVICE_NOT_CONNECTED)
		return 1;
	if (XInputSetState(1, buffer) != ERROR_DEVICE_NOT_CONNECTED)
		return 2;
	if (XInputGetCapabilities(2, 0, buffer) != ERROR_DEVICE_NOT_CONNECTED)
		return 3;
	return 0;
}
