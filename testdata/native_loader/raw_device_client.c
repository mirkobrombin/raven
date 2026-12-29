#define WIN32_LEAN_AND_MEAN
#include <windows.h>

int raven_entry(void)
{
	UINT count = 99;
	if (GetRawInputDeviceList(NULL, &count, sizeof(RAWINPUTDEVICELIST)) || count != 2)
		return 1;
	RAWINPUTDEVICELIST devices[3] = {{(HANDLE)0x55, 0x55}, {(HANDLE)0x66, 0x66}, {(HANDLE)0x77, 0x77}};
	count = 1;
	SetLastError(0);
	if (GetRawInputDeviceList(devices, &count, sizeof(devices[0])) != (UINT)-1 || GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
		count != 2 || devices[0].hDevice != (HANDLE)0x55 || devices[0].dwType != 0x55)
		return 2;
	count = 3;
	if (GetRawInputDeviceList(devices, &count, sizeof(devices[0])) != 2 || count != 3 || !devices[0].hDevice ||
		devices[0].dwType != RIM_TYPEMOUSE || !devices[1].hDevice || devices[1].hDevice == devices[0].hDevice ||
		devices[1].dwType != RIM_TYPEKEYBOARD || devices[2].hDevice != (HANDLE)0x77 || devices[2].dwType != 0x77)
		return 3;
	UINT size = 0;
	if (GetRawInputDeviceInfoW(devices[0].hDevice, RIDI_DEVICEINFO, NULL, &size) || size != sizeof(RID_DEVICE_INFO))
		return 4;
	RID_DEVICE_INFO info = {0};
	info.cbSize = sizeof(info);
	info.dwType = 0x55;
	size = sizeof(info) - 1;
	if (GetRawInputDeviceInfoW(devices[0].hDevice, RIDI_DEVICEINFO, &info, &size) != (UINT)-1 ||
		GetLastError() != ERROR_INSUFFICIENT_BUFFER || size != sizeof(info) || info.dwType != 0x55)
		return 5;
	if (GetRawInputDeviceInfoW(devices[0].hDevice, RIDI_DEVICEINFO, &info, &size) != sizeof(info) ||
		info.dwType != devices[0].dwType || info.mouse.dwNumberOfButtons != 3 || !info.mouse.fHasHorizontalWheel)
		return 6;
	UINT ansi_size = 0, wide_size = 0;
	if (GetRawInputDeviceInfoA(devices[0].hDevice, RIDI_DEVICENAME, NULL, &ansi_size) ||
		GetRawInputDeviceInfoW(devices[0].hDevice, RIDI_DEVICENAME, NULL, &wide_size) ||
		ansi_size < 2 || ansi_size != wide_size || ansi_size > 128)
		return 7;
	_Alignas(4) char ansi[128];
	_Alignas(4) WCHAR wide[128];
	for (UINT index = 0; index < 128; ++index) { ansi[index] = 0x5a; wide[index] = 0x5555; }
	size = ansi_size - 1;
	if (GetRawInputDeviceInfoA(devices[0].hDevice, RIDI_DEVICENAME, ansi, &size) != (UINT)-1 ||
		GetLastError() != ERROR_INSUFFICIENT_BUFFER || size != ansi_size || ansi[0] != 0x5a)
		return 8;
	if (GetRawInputDeviceInfoA(devices[0].hDevice, RIDI_DEVICENAME, ansi, &ansi_size) == (UINT)-1 ||
		GetRawInputDeviceInfoW(devices[0].hDevice, RIDI_DEVICENAME, wide, &wide_size) == (UINT)-1 ||
		ansi[ansi_size - 1] || wide[wide_size - 1] || ansi[ansi_size] != 0x5a || wide[wide_size] != 0x5555)
		return 9;
	for (UINT index = 0; index < ansi_size; ++index)
		if ((BYTE)ansi[index] != wide[index]) return 10;
	size = sizeof(info);
	info.cbSize = 0;
	if (GetRawInputDeviceInfoW(devices[0].hDevice, RIDI_DEVICEINFO, &info, &size) != (UINT)-1 || GetLastError() != ERROR_INVALID_PARAMETER)
		return 11;
	if (GetRawInputDeviceInfoW((HANDLE)0x123456, RIDI_DEVICEINFO, NULL, &size) != (UINT)-1 || GetLastError() != ERROR_INVALID_HANDLE)
		return 12;
	if (GetRawInputDeviceInfoW(devices[0].hDevice, 0, NULL, &size) != (UINT)-1 || GetLastError() != ERROR_INVALID_PARAMETER)
		return 13;
	/* The keyboard describes itself as an enhanced keyboard under a name of its own. */
	RID_DEVICE_INFO board = {sizeof(board)};
	size = sizeof(board);
	if (GetRawInputDeviceInfoW(devices[1].hDevice, RIDI_DEVICEINFO, &board, &size) != sizeof(board) || board.dwType != RIM_TYPEKEYBOARD ||
		board.keyboard.dwNumberOfFunctionKeys != 12 || board.keyboard.dwNumberOfKeysTotal != 101)
		return 15;
	WCHAR board_name[128];
	size = 128;
	if (GetRawInputDeviceInfoW(devices[1].hDevice, RIDI_DEVICENAME, board_name, &size) == (UINT)-1 || !lstrcmpW(board_name, wide))
		return 16;
	if (GetRawInputDeviceList(NULL, NULL, sizeof(devices[0])) != (UINT)-1 || GetLastError() != ERROR_INVALID_PARAMETER ||
		GetRawInputDeviceList(NULL, &count, sizeof(devices[0]) - 1) != (UINT)-1 || GetLastError() != ERROR_INVALID_PARAMETER)
		return 14;
	RAWINPUTDEVICE registrations[] = {{1, 2, RIDEV_DEVNOTIFY, NULL}, {1, 6, 0, NULL}}, registered[2];
	if (GetRegisteredRawInputDevices(registered, NULL, sizeof(registered[0])) != (UINT)-1 || GetLastError() != ERROR_INVALID_PARAMETER ||
		GetRegisteredRawInputDevices(registered, &count, sizeof(registered[0]) - 1) != (UINT)-1 || GetLastError() != ERROR_INVALID_PARAMETER)
		return 17;
	count = 2;
	if (GetRegisteredRawInputDevices(registered, &count, sizeof(registered[0])) != 0)
		return 18;
	count = 0;
	if (!RegisterRawInputDevices(registrations, 2, sizeof(registrations[0])) ||
		GetRegisteredRawInputDevices(NULL, &count, sizeof(registered[0])) != 0 || count != 2)
		return 19;
	count = 1;
	if (GetRegisteredRawInputDevices(registered, &count, sizeof(registered[0])) != (UINT)-1 ||
		GetLastError() != ERROR_INSUFFICIENT_BUFFER || count != 2)
		return 20;
	if (GetRegisteredRawInputDevices(registered, &count, sizeof(registered[0])) != 2 ||
		registered[0].usUsagePage != 1 || registered[0].usUsage != 2 || registered[0].dwFlags != RIDEV_DEVNOTIFY ||
		registered[0].hwndTarget || registered[1].usUsage != 6 || registered[1].dwFlags)
		return 21;
	registrations[0].dwFlags = RIDEV_REMOVE;
	if (!RegisterRawInputDevices(registrations, 1, sizeof(registrations[0])) ||
		GetRegisteredRawInputDevices(registered, &count, sizeof(registered[0])) != 1 || registered[0].usUsage != 6)
		return 22;
	return 0;
}
