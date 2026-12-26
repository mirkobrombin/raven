#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>

/* A game's DirectInput: it finds the system mouse and keyboard, sets their formats and buffers, and reads what the runner types and moves
   once the caption says it is ready: A pressed and released, the up arrow held, the mouse moved by (5, -3) then (7, 9), the left button
   held, the wheel turned one notch. The exit code names the first check that failed. */

/* Without a C library: IsEqualGUID would call memcmp. */
static BOOL same_guid(const GUID *left, const GUID *right)
{
	const BYTE *first = (const BYTE *)left, *second = (const BYTE *)right;
	for (int index = 0; index < (int)sizeof(GUID); ++index)
		if (first[index] != second[index])
			return FALSE;
	return TRUE;
}

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	return DefWindowProcW(window, message, wparam, lparam);
}

struct count {
	int mice, keyboards, others;
	BOOL keyboard_named;
};

static BOOL CALLBACK count_device(const DIDEVICEINSTANCEW *instance, void *context)
{
	struct count *count = context;
	if (same_guid(&instance->guidInstance, &GUID_SysMouse) && GET_DIDEVICE_TYPE(instance->dwDevType) == DI8DEVTYPE_MOUSE)
		++count->mice;
	else if (same_guid(&instance->guidInstance, &GUID_SysKeyboard) && GET_DIDEVICE_TYPE(instance->dwDevType) == DI8DEVTYPE_KEYBOARD)
		++count->keyboards;
	else
		++count->others;
	return DIENUM_CONTINUE;
}

static BOOL CALLBACK count_device_ansi(const DIDEVICEINSTANCEA *instance, void *context)
{
	struct count *count = context;
	if (same_guid(&instance->guidInstance, &GUID_SysKeyboard) && !lstrcmpA(instance->tszProductName, "Keyboard"))
		count->keyboard_named = TRUE;
	return DIENUM_CONTINUE;
}

static BOOL CALLBACK count_object(const DIDEVICEOBJECTINSTANCEW *instance, void *context)
{
	++*(int *)context;
	return DIENUM_CONTINUE;
}

static HRESULT set_dword(IDirectInputDevice8W *device, const GUID *property, DWORD value)
{
	DIPROPDWORD word = {{sizeof word, sizeof word.diph, 0, DIPH_DEVICE}, value};
	return IDirectInputDevice8_SetProperty(device, property, &word.diph);
}

static void pump(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

int raven_entry(void)
{
	HINSTANCE self = GetModuleHandleW(NULL);
	IDirectInput8W *input;
	if (DirectInput8Create(self, 0x0700, &IID_IDirectInput8W, (void **)&input, NULL) != DIERR_BETADIRECTINPUTVERSION ||
		DirectInput8Create(NULL, DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&input, NULL) != DIERR_INVALIDPARAM)
		return 2;
	if (FAILED(DirectInput8Create(self, DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&input, NULL)))
		return 3;
	/* The mouse and the keyboard, and no game controller. */
	struct count all = {0}, controllers = {0}, keyboards = {0};
	if (FAILED(IDirectInput8_EnumDevices(input, DI8DEVCLASS_ALL, count_device, &all, DIEDFL_ATTACHEDONLY)) || all.mice != 1 ||
		all.keyboards != 1 || all.others)
		return 4;
	if (FAILED(IDirectInput8_EnumDevices(input, DI8DEVCLASS_GAMECTRL, count_device, &controllers, 0)) || controllers.mice ||
		controllers.keyboards || controllers.others)
		return 5;
	if (FAILED(IDirectInput8_EnumDevices(input, DI8DEVCLASS_KEYBOARD, count_device, &keyboards, 0)) || keyboards.mice || keyboards.keyboards != 1)
		return 6;
	if (IDirectInput8_GetDeviceStatus(input, &GUID_SysMouse) != DI_OK || IDirectInput8_GetDeviceStatus(input, &GUID_Joystick) != DIERR_DEVICENOTREG)
		return 7;

	IDirectInputDevice8W *keyboard, *mouse;
	if (FAILED(IDirectInput8_CreateDevice(input, &GUID_SysKeyboard, &keyboard, NULL)) ||
		FAILED(IDirectInput8_CreateDevice(input, &GUID_SysMouse, &mouse, NULL)))
		return 8;
	if (IDirectInputDevice8_Acquire(keyboard) != DIERR_INVALIDPARAM)
		return 9;
	if (FAILED(IDirectInputDevice8_SetDataFormat(keyboard, &c_dfDIKeyboard)) || FAILED(IDirectInputDevice8_SetDataFormat(mouse, &c_dfDIMouse2)))
		return 10;
	if (FAILED(set_dword(keyboard, DIPROP_BUFFERSIZE, 16)) || FAILED(set_dword(mouse, DIPROP_BUFFERSIZE, 16)))
		return 11;

	WNDCLASSW definition = {0};
	definition.hInstance = self;
	definition.lpfnWndProc = procedure;
	definition.lpszClassName = L"RavenDirectInput";
	if (!RegisterClassW(&definition))
		return 12;
	HWND window = CreateWindowExW(0, definition.lpszClassName, L"dinput", WS_POPUP | WS_VISIBLE, 0, 0, 32, 32, NULL, NULL, self, NULL);
	if (!window)
		return 13;
	pump();
	if (IDirectInputDevice8_SetCooperativeLevel(keyboard, window, DISCL_EXCLUSIVE | DISCL_BACKGROUND) != DIERR_UNSUPPORTED ||
		IDirectInputDevice8_SetCooperativeLevel(keyboard, window, DISCL_NONEXCLUSIVE) != DIERR_INVALIDPARAM ||
		FAILED(IDirectInputDevice8_SetCooperativeLevel(keyboard, window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND)) ||
		FAILED(IDirectInputDevice8_SetCooperativeLevel(mouse, window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND)))
		return 14;

	/* What the devices are made of. */
	DIDEVCAPS capabilities = {sizeof capabilities};
	if (FAILED(IDirectInputDevice8_GetCapabilities(mouse, &capabilities)) || capabilities.dwAxes != 3 || capabilities.dwButtons < 3 ||
		GET_DIDEVICE_TYPE(capabilities.dwDevType) != DI8DEVTYPE_MOUSE || !(capabilities.dwFlags & DIDC_ATTACHED))
		return 15;
	int keys = 0, axes = 0;
	if (FAILED(IDirectInputDevice8_EnumObjects(keyboard, count_object, &keys, DIDFT_BUTTON)) || keys < 101 ||
		FAILED(IDirectInputDevice8_EnumObjects(mouse, count_object, &axes, DIDFT_AXIS)) || axes != 3)
		return 16;
	DIDEVICEOBJECTINSTANCEW object = {sizeof object};
	if (FAILED(IDirectInputDevice8_GetObjectInfo(keyboard, &object, DIK_A, DIPH_BYOFFSET)) || DIDFT_GETINSTANCE(object.dwType) != DIK_A ||
		!same_guid(&object.guidType, &GUID_Key) || !object.tszName[0] || object.dwOfs != DIK_A)
		return 17;
	DIPROPDWORD scan = {{sizeof scan, sizeof scan.diph, DIK_UP, DIPH_BYOFFSET}};
	DIPROPRANGE range = {{sizeof range, sizeof range.diph, DIMOFS_X, DIPH_BYOFFSET}};
	if (FAILED(IDirectInputDevice8_GetProperty(keyboard, DIPROP_SCANCODE, &scan.diph)) || scan.dwData != DIK_UP ||
		FAILED(IDirectInputDevice8_GetProperty(mouse, DIPROP_RANGE, &range.diph)) || range.lMin != DIPROPRANGE_NOMIN)
		return 18;

	if (IDirectInputDevice8_Acquire(keyboard) != DI_OK || IDirectInputDevice8_Acquire(mouse) != DI_OK ||
		IDirectInputDevice8_Acquire(mouse) != DI_NOEFFECT)
		return 19;
	if (set_dword(mouse, DIPROP_BUFFERSIZE, 8) != DIERR_ACQUIRED)
		return 20;
	DWORD count = 4;
	DIDEVICEOBJECTDATA items[16];
	if (IDirectInputDevice8_GetDeviceData(keyboard, sizeof items[0], items, &count, 0) != DI_OK || count)
		return 21;
	if (!SetWindowTextW(window, L"dinput: ready"))
		return 22;

	/* The changes come in order, each device its own, all numbered on one sequence. */
	DIDEVICEOBJECTDATA typed[16], moved[16];
	DWORD typed_count = 0, moved_count = 0;
	for (int round = 0; round < 500 && (typed_count < 3 || moved_count < 6); ++round) {
		pump();
		count = 16 - typed_count;
		if (FAILED(IDirectInputDevice8_GetDeviceData(keyboard, sizeof typed[0], typed + typed_count, &count, 0)))
			return 23;
		typed_count += count;
		count = 16 - moved_count;
		if (FAILED(IDirectInputDevice8_GetDeviceData(mouse, sizeof moved[0], moved + moved_count, &count, 0)))
			return 24;
		moved_count += count;
		Sleep(10);
	}
	if (typed_count != 3 || moved_count != 6)
		return 25;
	if (typed[0].dwOfs != DIK_A || typed[0].dwData != 0x80 || typed[1].dwOfs != DIK_A || typed[1].dwData || typed[2].dwOfs != DIK_UP ||
		typed[2].dwData != 0x80 || typed[1].dwSequence <= typed[0].dwSequence || typed[2].dwSequence <= typed[1].dwSequence)
		return 26;
	LONG x = 0, y = 0, z = 0;
	BOOL pressed = FALSE;
	for (DWORD index = 0; index < moved_count; ++index) {
		/* Both directions of one move share a number. */
		if (index && moved[index].dwSequence < moved[index - 1].dwSequence)
			return 27;
		if (moved[index].dwOfs == DIMOFS_X)
			x += (LONG)moved[index].dwData;
		else if (moved[index].dwOfs == DIMOFS_Y)
			y += (LONG)moved[index].dwData;
		else if (moved[index].dwOfs == DIMOFS_Z)
			z += (LONG)moved[index].dwData;
		else if (moved[index].dwOfs == DIMOFS_BUTTON0 && moved[index].dwData == 0x80)
			pressed = TRUE;
		else
			return 28;
	}
	if (x != 12 || y != 6 || z != 120 || !pressed || moved[0].dwSequence <= typed[2].dwSequence)
		return 29;
	count = 16;
	if (IDirectInputDevice8_GetDeviceData(mouse, sizeof moved[0], moved, &count, DIGDD_PEEK) != DI_OK || count)
		return 30;

	/* The state: what is held now, and the mouse's movement since it was acquired, then since the last look. */
	BYTE state[256];
	if (IDirectInputDevice8_GetDeviceState(keyboard, sizeof state - 1, state) != DIERR_INVALIDPARAM ||
		FAILED(IDirectInputDevice8_GetDeviceState(keyboard, sizeof state, state)) || state[DIK_UP] != 0x80 || state[DIK_A])
		return 31;
	DIMOUSESTATE2 pointer;
	if (FAILED(IDirectInputDevice8_GetDeviceState(mouse, sizeof pointer, &pointer)) || pointer.lX != 12 || pointer.lY != 6 ||
		pointer.lZ != 120 || pointer.rgbButtons[0] != 0x80 || pointer.rgbButtons[1])
		return 32;
	if (FAILED(IDirectInputDevice8_GetDeviceState(mouse, sizeof pointer, &pointer)) || pointer.lX || pointer.lY || pointer.lZ ||
		pointer.rgbButtons[0] != 0x80)
		return 33;

	if (IDirectInputDevice8_Unacquire(mouse) != DI_OK || IDirectInputDevice8_GetDeviceState(mouse, sizeof pointer, &pointer) != DIERR_NOTACQUIRED)
		return 34;
	/* The ANSI form names the devices in the program's code page. */
	IDirectInput8A *ansi;
	struct count named = {0};
	if (FAILED(IDirectInput8_QueryInterface(input, &IID_IDirectInput8A, (void **)&ansi)) ||
		FAILED(IDirectInput8_EnumDevices(ansi, DI8DEVCLASS_ALL, count_device_ansi, &named, 0)) || !named.keyboard_named)
		return 35;
	IDirectInput8_Release(ansi);
	IDirectInputDevice8_Release(keyboard);
	IDirectInputDevice8_Release(mouse);
	if (IDirectInput8_Release(input))
		return 36;
	DestroyWindow(window);
	return 0;
}
