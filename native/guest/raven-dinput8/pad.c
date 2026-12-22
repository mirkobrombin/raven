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

/* An axis as the program wants it: at rest within the dead zone, at its end from the saturation on, spread over its range between. */
static LONG scaled(const pad_ring *ring, DWORD axis, LONG raw)
{
	const LONG half = 0x7fff, middle = 0x8000;
	const LONG away = raw > middle ? raw - middle : middle - raw;
	const LONG dead = MulDiv(half, (int)ring->dead[axis], WHOLE), full = MulDiv(half, (int)ring->saturation[axis], WHOLE);
	const LONG low = ring->low[axis], high = ring->high[axis], centre = low + (LONG)(((INT64)high - low + 1) / 2);
	if (!ring->dead[axis] && ring->saturation[axis] == WHOLE)
		return low + (LONG)(((INT64)high - low) * raw / 0xffff);
	if (away <= dead)
		return centre;
	if (away >= full)
		return raw > middle ? high : low;
	const INT64 share = (INT64)(away - dead);
	return raw > middle ? centre + (LONG)(((INT64)high - centre) * share / (full - dead)) : centre - (LONG)(((INT64)centre - low) * share / (full - dead));
}

static void record(pad_ring *ring, DWORD kind, DWORD code, LONG value)
{
	RavenInputRecord *made = &ring->records[++ring->sequence % PAD_KEPT];
	*made = (RavenInputRecord){ring->sequence, GetTickCount(), kind, code, value, 0};
}

/* Reads the controller and records what changed; FALSE when it is gone. */
BOOL pad_update(device *owner)
{
	pad_ring *ring = owner->pad;
	RavenGamepad now;
	if (!RavenGamepadRead(owner->place, &now) || now.vendor != ring->last.vendor || now.product != ring->last.product)
		return FALSE;
	if (now.sequence == ring->last.sequence)
		return TRUE;
	for (DWORD axis = 0; axis < RAVEN_AXES; ++axis)
		if (scaled(ring, axis, now.axes[axis]) != scaled(ring, axis, ring->last.axes[axis]))
			record(ring, RAVEN_INPUT_AXIS, axis, scaled(ring, axis, now.axes[axis]));
	for (DWORD hat = 0; hat < now.hat_count; ++hat)
		if (now.hats[hat] != ring->last.hats[hat])
			record(ring, PAD_HAT, hat, now.hats[hat]);
	for (DWORD button = 0; button < now.button_count; ++button)
		if ((now.buttons[button / 32] ^ ring->last.buttons[button / 32]) >> (button % 32) & 1)
			record(ring, RAVEN_INPUT_BUTTON, button, now.buttons[button / 32] >> (button % 32) & 1 ? 0x80 : 0);
	ring->last = now;
	return TRUE;
}

/* As RavenInputRead gives the changes of the mouse and the keyboard. */
DWORD pad_records(device *owner, DWORD after, RavenInputRecord *records, DWORD capacity, RavenInputState *state)
{
	const pad_ring *ring = owner->pad;
	pad_update(owner);
	memset(state, 0, sizeof *state);
	state->sequence = ring->sequence;
	state->oldest = ring->sequence >= PAD_KEPT ? ring->sequence - PAD_KEPT + 1 : 1;
	DWORD count = 0;
	for (DWORD number = after + 1 > state->oldest ? after + 1 : state->oldest; number <= ring->sequence && count < capacity; ++number)
		records[count++] = ring->records[number % PAD_KEPT];
	return count;
}

/* What an object of the controller stands at: an axis in its range, a hat's direction or -1, 0x80 for a button down. */
LONG pad_value(const device *owner, const device_object *object)
{
	const RavenGamepad *pad = &owner->pad->last;
	if (object->type & DIDFT_AXIS)
		return scaled(owner->pad, object->code, pad->axes[object->code]);
	if (object->type & DIDFT_POV)
		return pad->hats[object->code];
	return pad->buttons[object->code / 32] >> (object->code % 32) & 1 ? 0x80 : 0;
}

void pad_object_name(const device_object *object, WCHAR *name, int size)
{
	static const WCHAR *const axes[RAVEN_AXES] = {L"X Axis", L"Y Axis", L"Z Axis", L"X Rotation", L"Y Rotation", L"Z Rotation", L"Slider", L"Slider"};
	WCHAR text[16] = L"Button ";
	if (object->type & DIDFT_AXIS) {
		lstrcpynW(name, axes[object->code], size);
	} else if (object->type & DIDFT_POV) {
		lstrcpynW(name, L"Hat Switch", size);
	} else {
		WCHAR *at = text + 7;
		if (object->code >= 100)
			*at++ = (WCHAR)(L'0' + object->code / 100);
		if (object->code >= 10)
			*at++ = (WCHAR)(L'0' + object->code / 10 % 10);
		*at++ = (WCHAR)(L'0' + object->code % 10);
		*at = 0;
		lstrcpynW(name, text, size);
	}
}

/* ----- Properties ----- */

/* The properties of one axis; the header was checked for its size and names the object. */
static HRESULT axis_get(const pad_ring *ring, ULONG_PTR property, DWORD axis, DIPROPHEADER *header)
{
	switch (property) {
	case (ULONG_PTR)DIPROP_RANGE:
		((DIPROPRANGE *)header)->lMin = ring->low[axis];
		((DIPROPRANGE *)header)->lMax = ring->high[axis];
		return DI_OK;
	case (ULONG_PTR)DIPROP_LOGICALRANGE:
	case (ULONG_PTR)DIPROP_PHYSICALRANGE:
		((DIPROPRANGE *)header)->lMin = DEFAULT_LOW;
		((DIPROPRANGE *)header)->lMax = DEFAULT_HIGH;
		return DI_OK;
	case (ULONG_PTR)DIPROP_DEADZONE:
		((DIPROPDWORD *)header)->dwData = ring->dead[axis];
		return DI_OK;
	case (ULONG_PTR)DIPROP_SATURATION:
		((DIPROPDWORD *)header)->dwData = ring->saturation[axis];
		return DI_OK;
	case (ULONG_PTR)DIPROP_GRANULARITY:
		((DIPROPDWORD *)header)->dwData = 1;
		return DI_OK;
	default:
		return DIERR_UNSUPPORTED;
	}
}

HRESULT pad_get_property(const device *owner, ULONG_PTR property, int index, DIPROPHEADER *header)
{
	const pad_ring *ring = owner->pad;
	if (index >= 0)
		return owner->objects[index].type & DIDFT_AXIS ? axis_get(ring, property, owner->objects[index].code, header) : DIERR_UNSUPPORTED;
	switch (property) {
	case (ULONG_PTR)DIPROP_JOYSTICKID:
		((DIPROPDWORD *)header)->dwData = owner->place;
		return DI_OK;
	case (ULONG_PTR)DIPROP_VIDPID:
		((DIPROPDWORD *)header)->dwData = MAKELONG(ring->last.vendor, ring->last.product);
		return DI_OK;
	default:
		return DIERR_UNSUPPORTED;
	}
}

HRESULT pad_set_property(device *owner, ULONG_PTR property, int index, const DIPROPHEADER *header)
{
	pad_ring *ring = owner->pad;
	const DWORD number = ((const DIPROPDWORD *)header)->dwData;
	const DIPROPRANGE *range = (const DIPROPRANGE *)header;
	if (property == (ULONG_PTR)DIPROP_RANGE ? range->lMin > range->lMax : number > WHOLE)
		return DIERR_INVALIDPARAM;
	if (index >= 0 && !(owner->objects[index].type & DIDFT_AXIS))
		return DIERR_UNSUPPORTED;
	/* A property of the device as a whole is one of each axis. */
	for (DWORD axis = 0; axis < RAVEN_AXES; ++axis) {
		if (index >= 0 && owner->objects[index].code != axis)
			continue;
		if (property == (ULONG_PTR)DIPROP_RANGE) {
			ring->low[axis] = range->lMin;
			ring->high[axis] = range->lMax;
		} else if (property == (ULONG_PTR)DIPROP_DEADZONE) {
			ring->dead[axis] = number;
		} else {
			ring->saturation[axis] = number;
		}
	}
	return DI_OK;
}

/* The size of the structure a property of controllers comes in, 0 for a property they do not have. */
DWORD pad_property_size(ULONG_PTR property)
{
	switch (property) {
	case (ULONG_PTR)DIPROP_RANGE:
	case (ULONG_PTR)DIPROP_LOGICALRANGE:
	case (ULONG_PTR)DIPROP_PHYSICALRANGE:
		return sizeof(DIPROPRANGE);
	case (ULONG_PTR)DIPROP_DEADZONE:
	case (ULONG_PTR)DIPROP_SATURATION:
	case (ULONG_PTR)DIPROP_GRANULARITY:
	case (ULONG_PTR)DIPROP_JOYSTICKID:
	case (ULONG_PTR)DIPROP_VIDPID:
		return sizeof(DIPROPDWORD);
	default:
		return 0;
	}
}
