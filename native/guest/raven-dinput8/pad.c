/* SPDX-License-Identifier: MIT
 *
 * The game controllers of the host as DirectInput devices: a controller is read whole, and what changed since the last time becomes the
 * numbered records the buffers are made of, in a ring each device keeps for itself.
 */
#include "dinput_private.h"

#define DEFAULT_LOW 0
#define DEFAULT_HIGH 0xffff
#define WHOLE 10000

/* The product of a controller names its maker and model as DirectInput does, "PIDVID" at its end; the instance adds its place. */
static const GUID product_guid = {0, 0, 0, {0, 0, 'P', 'I', 'D', 'V', 'I', 'D'}};
static const GUID instance_guid = {0x8e1c7a40, 0x5d0b, 0x4f7e, {0x9a, 0x35, 0x2b, 0x61, 0x0c, 0xd4, 0x77, 0x00}};

BOOL pad_place(const GUID *guid, DWORD *place)
{
	RavenGamepad pad;
	for (DWORD index = 0; index < RAVEN_GAMEPADS; ++index) {
		GUID instance = instance_guid, product = product_guid;
		instance.Data4[7] = (BYTE)index;
		if (!RavenGamepadRead(index, &pad))
			continue;
		product.Data1 = MAKELONG(pad.vendor, pad.product);
		if (same_guid(guid, &instance) || same_guid(guid, &product)) {
			*place = index;
			return TRUE;
		}
	}
	return FALSE;
}

BOOL pad_instance(DWORD place, DIDEVICEINSTANCEW *instance)
{
	RavenGamepad pad;
	if (!RavenGamepadRead(place, &pad))
		return FALSE;
	const BOOL standard = (pad.flags & RAVEN_GAMEPAD_STANDARD) != 0;
	memset(instance, 0, sizeof *instance);
	instance->dwSize = sizeof *instance;
	instance->guidInstance = instance_guid;
	instance->guidInstance.Data4[7] = (BYTE)place;
	instance->guidProduct = product_guid;
	instance->guidProduct.Data1 = MAKELONG(pad.vendor, pad.product);
	instance->dwDevType = DIDEVTYPE_HID | (standard ? DI8DEVTYPE_GAMEPAD | (DI8DEVTYPEGAMEPAD_STANDARD << 8) :
		DI8DEVTYPE_JOYSTICK | (DI8DEVTYPEJOYSTICK_STANDARD << 8));
	lstrcpynW(instance->tszInstanceName, (const WCHAR *)pad.name, MAX_PATH);
	lstrcpynW(instance->tszProductName, (const WCHAR *)pad.name, MAX_PATH);
	instance->wUsagePage = 1;
	instance->wUsage = standard ? 5 : 4;
	return TRUE;
}

/* The axes, hats and buttons the controller has, at their places in DIJOYSTATE2. */
BOOL pad_open(device *made)
{
	static const GUID *const axes[RAVEN_AXES] = {&GUID_XAxis, &GUID_YAxis, &GUID_ZAxis, &GUID_RxAxis, &GUID_RyAxis, &GUID_RzAxis, &GUID_Slider, &GUID_Slider};
	static const WORD usages[RAVEN_AXES] = {0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x36};
	pad_ring *ring = made->pad = ALLOC(sizeof *ring);
	if (!ring || !RavenGamepadRead(made->place, &ring->last))
		return FALSE;
	const RavenGamepad *pad = &ring->last;
	DWORD instance = 0;
	for (DWORD axis = 0; axis < RAVEN_AXES; ++axis) {
		ring->low[axis] = DEFAULT_LOW;
		ring->high[axis] = DEFAULT_HIGH;
		ring->saturation[axis] = WHOLE;
		if (pad->axis_mask >> axis & 1)
			add_object(made, axes[axis], DIDFT_ABSAXIS | DIDFT_MAKEINSTANCE(instance++), DIDOI_ASPECTPOSITION, axis * 4, axis, 1, usages[axis]);
	}
	for (DWORD hat = 0; hat < pad->hat_count; ++hat)
		add_object(made, &GUID_POV, DIDFT_POV | DIDFT_MAKEINSTANCE(hat), 0, 32 + hat * 4, hat, 1, 0x39);
	for (DWORD button = 0; button < pad->button_count; ++button)
		add_object(made, &GUID_Button, DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(button), 0, 48 + button, button, 9, (WORD)(button + 1));
	made->absolute = TRUE;
	return TRUE;
}
