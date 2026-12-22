/* The recorded controller of gamepad_recording.txt as DirectInput has it: enumerated as a gamepad, with its five axes, its hat and its
   buttons, the range and dead zone a program sets, and its state in DIJOYSTATE. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#define DIRECTINPUT_VERSION 0x0800
#define COBJMACROS
#include <windows.h>
#include <dinput.h>

static GUID found;
static int devices, axes, hats, buttons;

static BOOL CALLBACK each_device(const DIDEVICEINSTANCEW *instance, void *context)
{
	++devices;
	found = instance->guidInstance;
	if (LOBYTE(instance->dwDevType) != DI8DEVTYPE_GAMEPAD || instance->guidProduct.Data1 != 0x028e045e || instance->tszProductName[0] != L'R')
		devices += 100;
	return DIENUM_CONTINUE;
}

static BOOL CALLBACK each_object(const DIDEVICEOBJECTINSTANCEW *object, void *context)
{
	axes += (object->dwType & DIDFT_AXIS) != 0;
	hats += (object->dwType & DIDFT_POV) != 0;
	buttons += (object->dwType & DIDFT_BUTTON) != 0;
	return DIENUM_CONTINUE;
}

static IDirectInput8W *input;
static IDirectInputDevice8W *pad;
static DIJOYSTATE state;
static DIOBJECTDATAFORMAT objects[8 + 4 + 32];

/* The format of DIJOYSTATE, as dinput8.lib has it: every object optional. */
static HRESULT set_format(void)
{
	static const GUID *const kinds[8] = {&GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis, &GUID_Slider, &GUID_Slider};
	for (DWORD index = 0; index < 44; ++index) {
		DIOBJECTDATAFORMAT *object = &objects[index];
		object->pguid = index < 8 ? kinds[index] : index < 12 ? &GUID_POV : NULL;
		object->dwOfs = index < 12 ? index * 4 : 48 + index - 12;
		object->dwType = DIDFT_OPTIONAL | DIDFT_ANYINSTANCE | (index < 8 ? DIDFT_AXIS : index < 12 ? DIDFT_POV : DIDFT_BUTTON);
	}
	const DIDATAFORMAT format = {sizeof format, sizeof *objects, DIDF_ABSAXIS, sizeof state, 44, objects};
	return IDirectInputDevice8_SetDataFormat(pad, &format);
}

int raven_entry(void)
{
	if (DirectInput8Create(GetModuleHandleW(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&input, NULL))
		return 1;
	if (IDirectInput8_EnumDevices(input, DI8DEVCLASS_GAMECTRL, each_device, NULL, DIEDFL_ATTACHEDONLY) || devices != 1)
		return 2;
	if (IDirectInput8_CreateDevice(input, &found, &pad, NULL))
		return 3;
	DIDEVCAPS caps = {sizeof caps};
	if (IDirectInputDevice8_GetCapabilities(pad, &caps) || caps.dwAxes != 5 || caps.dwPOVs != 1 || caps.dwButtons < 10)
		return 4;
	if (IDirectInputDevice8_EnumObjects(pad, each_object, NULL, DIDFT_ALL) || axes != 5 || hats != 1 || buttons != (int)caps.dwButtons)
		return 5;
	if (set_format() || IDirectInputDevice8_SetCooperativeLevel(pad, NULL, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND))
		return 6;
	DIPROPRANGE range = {{sizeof range, sizeof range.diph, 0, DIPH_DEVICE}, -1000, 1000};
	if (IDirectInputDevice8_SetProperty(pad, DIPROP_RANGE, &range.diph))
		return 7;
	DIPROPRANGE read = {{sizeof read, sizeof read.diph, DIJOFS_Y, DIPH_BYOFFSET}, 0, 0};
	if (IDirectInputDevice8_GetProperty(pad, DIPROP_RANGE, &read.diph) || read.lMin != -1000 || read.lMax != 1000)
		return 8;
	DIPROPDWORD number = {{sizeof number, sizeof number.diph, 0, DIPH_DEVICE}, 1500};
	if (IDirectInputDevice8_SetProperty(pad, DIPROP_DEADZONE, &number.diph))
		return 9;
	if (IDirectInputDevice8_GetProperty(pad, DIPROP_VIDPID, &number.diph) || number.dwData != 0x028e045e)
		return 10;
	if (IDirectInputDevice8_Acquire(pad) || IDirectInputDevice8_Poll(pad))
		return 11;
	if (IDirectInputDevice8_GetDeviceState(pad, sizeof state, &state))
		return 12;
	if (state.lX != 1000 || state.lY != -1000 || state.lRx || state.lRy)
		return 13;
	if (state.rgdwPOV[0] || state.rgdwPOV[1] != 0xffffffff || state.rgdwPOV[3] != 0xffffffff)
		return 14;
	if (state.rgbButtons[0] != 0x80 || state.rgbButtons[1] || state.rgbButtons[31])
		return 15;
	IDirectInputDevice8_Unacquire(pad);
	if (IDirectInputDevice8_Release(pad) || IDirectInput8_Release(input))
		return 16;
	return 0;
}
