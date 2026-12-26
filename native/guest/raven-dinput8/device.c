/* SPDX-License-Identifier: MIT
 *
 * The system mouse and keyboard, and a game controller (pad.c), as IDirectInputDevice8 in its wide and ANSI forms. A device maps its objects into the program's data
 * format, reads its state from the runtime's record of the input, and holds its buffer as the numbered changes after the last one it
 * gave: a full buffer loses its oldest changes. A thread sets the events of acquired devices.
 */
#include "dinput_private.h"

static device *devices;
static HANDLE notifier;

static inline device *impl_from_w(IDirectInputDevice8W *iface) { return CONTAINING_RECORD(iface, device, IDirectInputDevice8W_iface); }
static inline device *impl_from_a(IDirectInputDevice8A *iface) { return CONTAINING_RECORD(iface, device, IDirectInputDevice8A_iface); }

BOOL device_kind_of(const GUID *guid, enum device_kind *kind, DWORD *place)
{
	if (same_guid(guid, &GUID_SysMouse) || same_guid(guid, &GUID_SysMouseEm) || same_guid(guid, &GUID_SysMouseEm2))
		*kind = DEVICE_MOUSE;
	else if (same_guid(guid, &GUID_SysKeyboard) || same_guid(guid, &GUID_SysKeyboardEm) || same_guid(guid, &GUID_SysKeyboardEm2))
		*kind = DEVICE_KEYBOARD;
	else if (pad_place(guid, place))
		*kind = DEVICE_GAMEPAD;
	else
		return FALSE;
	return TRUE;
}

BOOL device_instance(enum device_kind kind, DWORD place, DIDEVICEINSTANCEW *instance)
{
	if (kind == DEVICE_GAMEPAD)
		return pad_instance(place, instance);
	memset(instance, 0, sizeof *instance);
	instance->dwSize = sizeof *instance;
	const BOOL mouse = kind == DEVICE_MOUSE;
	instance->guidInstance = instance->guidProduct = mouse ? GUID_SysMouse : GUID_SysKeyboard;
	instance->dwDevType = mouse ? TYPE_MOUSE : TYPE_KEYBOARD;
	lstrcpynW(instance->tszInstanceName, mouse ? L"Mouse" : L"Keyboard", MAX_PATH);
	lstrcpynW(instance->tszProductName, mouse ? L"Mouse" : L"Keyboard", MAX_PATH);
	return TRUE;
}

void instance_to_ansi(const DIDEVICEINSTANCEW *wide, DIDEVICEINSTANCEA *ansi)
{
	memset(ansi, 0, sizeof *ansi);
	ansi->dwSize = sizeof *ansi;
	ansi->guidInstance = wide->guidInstance;
	ansi->guidProduct = wide->guidProduct;
	ansi->dwDevType = wide->dwDevType;
	to_ansi(wide->tszInstanceName, ansi->tszInstanceName, MAX_PATH);
	to_ansi(wide->tszProductName, ansi->tszProductName, MAX_PATH);
	ansi->guidFFDriver = wide->guidFFDriver;
	ansi->wUsagePage = wide->wUsagePage;
	ansi->wUsage = wide->wUsage;
}

/* The key codes of the keys a keyboard has, as dinput.h names them. */
static const BYTE key_codes[] = {
	0x56, 0x57, 0x58, 0x64, 0x65, 0x66, 0x70, 0x73, 0x79, 0x7b, 0x7d, 0x7e, 0x8d, 0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x99, 0x9c,
	0x9d, 0xa0, 0xa1, 0xa2, 0xa4, 0xae, 0xb0, 0xb2, 0xb3, 0xb5, 0xb7, 0xb8, 0xc5, 0xc7, 0xc8, 0xc9, 0xcb, 0xcd, 0xcf, 0xd0, 0xd1, 0xd2, 0xd3,
	0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe3, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed,
};

/* Those of them that keyboards for Japanese, NEC's and those with more than twelve function keys have, and one the eighth version leaves out. */
static const BYTE rare_codes[] = {
	0x64, 0x65, 0x66, 0x70, 0x79, 0x7b, 0x7d, 0x8d, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0xb3,
#ifndef OLDER
	0x73,
#endif
};

void add_object(device *made, const GUID *guid, DWORD type, DWORD flags, DWORD native, DWORD code, WORD page, WORD usage)
{
	device_object *object = &made->objects[made->object_count++];
	object->guid = guid;
	object->type = type;
	object->flags = flags;
	object->native = native;
	object->code = code;
	object->usage_page = page;
	object->usage = usage;
	object->kept = (UINT_PTR)-1;
}

/* The mouse: X and Y, the wheel, and five buttons, laid out as DIMOUSESTATE2; the keyboard: its keys, at their codes. */
static void add_objects(device *made)
{
	if (made->kind == DEVICE_MOUSE) {
		static const GUID *const axes[3] = {&GUID_XAxis, &GUID_YAxis, &GUID_ZAxis};
		for (DWORD axis = 0; axis < 3; ++axis)
			add_object(made, axes[axis], DIDFT_RELAXIS | DIDFT_MAKEINSTANCE(axis), DIDOI_ASPECTPOSITION, axis * 4, axis, 0, 0);
		for (DWORD button = 0; button < 5; ++button)
			add_object(made, &GUID_Button, DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(3 + button), 0, 12 + button, button, 0, 0);
		return;
	}
	for (DWORD code = 1; code <= 0x53; ++code)
		add_object(made, &GUID_Key, DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(code), 0, code, code, 0, 0);
	for (DWORD index = 0; index < sizeof key_codes; ++index) {
		add_object(made, &GUID_Key, DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(key_codes[index]), 0, key_codes[index], key_codes[index], 0, 0);
		for (DWORD rare = 0; rare < sizeof rare_codes; ++rare)
			made->objects[made->object_count - 1].rare |= rare_codes[rare] == key_codes[index];
	}
}

static void object_name(const device *owner, const device_object *object, WCHAR *name, int size)
{
	if (owner->kind == DEVICE_GAMEPAD) {
		pad_object_name(object, name, size);
		return;
	}
	if (owner->kind == DEVICE_MOUSE) {
		static const WCHAR *const axes[3] = {L"X-axis", L"Y-axis", L"Wheel"};
		if (object->code < 3 && (object->type & DIDFT_AXIS)) {
			lstrcpynW(name, axes[object->code], size);
			return;
		}
		lstrcpynW(name, L"Button 0", size);
		if (size > 7)
			name[7] = (WCHAR)(L'0' + object->code);
		return;
	}
	const LONG key = (LONG)(((object->code & 0x7f) << 16) | ((object->code & 0x80) << 17));
	if (GetKeyNameTextW(key, name, size) > 0)
		return;
	/* A key the layout gives no name: "Key" and its code. */
	WCHAR text[16] = L"Key ";
	DWORD code = object->code, digits = 1;
	for (DWORD rest = code; rest >= 10; rest /= 10)
		++digits;
	for (DWORD index = digits; index; --index, code /= 10)
		text[4 + index - 1] = (WCHAR)(L'0' + code % 10);
	text[4 + digits] = 0;
	lstrcpynW(name, text, size);
}

/* The object a record of the runtime is a change of, or -1. */
static int object_of(const device *owner, const RavenInputRecord *record)
{
	DWORD wanted_type;
	if (owner->kind == DEVICE_GAMEPAD) {
		const DWORD type = record->kind == RAVEN_INPUT_AXIS ? DIDFT_AXIS : record->kind == PAD_HAT ? DIDFT_POV : DIDFT_BUTTON;
		for (DWORD index = 0; index < owner->object_count; ++index)
			if (owner->objects[index].type & type && owner->objects[index].code == record->code)
				return (int)index;
		return -1;
	}
	if (owner->kind == DEVICE_KEYBOARD) {
		if (record->kind != RAVEN_INPUT_KEY)
			return -1;
		wanted_type = DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(record->code);
	} else if (record->kind == RAVEN_INPUT_AXIS) {
		wanted_type = DIDFT_RELAXIS | DIDFT_MAKEINSTANCE(record->code);
	} else if (record->kind == RAVEN_INPUT_BUTTON) {
		wanted_type = DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(3 + record->code);
	} else {
		return -1;
	}
	for (DWORD index = 0; index < owner->object_count; ++index)
		if (owner->objects[index].type == wanted_type)
			return (int)index;
	return -1;
}

/* The object a property header or GetObjectInfo names: by its offset in the data format, its identifier or its HID usage. */
static int object_by(const device *owner, DWORD which, DWORD how)
{
	for (DWORD index = 0; index < owner->object_count; ++index) {
		const device_object *object = &owner->objects[index];
		if (object->rare)
			continue;
		switch (how) {
		case DIPH_BYOFFSET:
			if (owner->has_format && owner->offsets[index] == (LONG)which)
				return (int)index;
			break;
		case DIPH_BYID:
			if (object->type == which)
				return (int)index;
			break;
		case DIPH_BYUSAGE:
			if (object->usage && object->usage == LOWORD(which) && object->usage_page == HIWORD(which))
				return (int)index;
			break;
		}
	}
	return -1;
}

static void object_instance(const device *owner, DWORD index, DIDEVICEOBJECTINSTANCEW *instance)
{
	const device_object *object = &owner->objects[index];
	memset(instance, 0, sizeof *instance);
	instance->dwSize = sizeof *instance;
	instance->guidType = *object->guid;
	instance->dwOfs = object->native;
#ifdef OLDER
	if (owner->has_format && owner->offsets[index] >= 0)
		instance->dwOfs = (DWORD)owner->offsets[index];
#endif
	instance->dwType = object->type;
	instance->dwFlags = object->flags;
	object_name(owner, object, instance->tszName, MAX_PATH);
	instance->wUsagePage = object->usage_page;
	instance->wUsage = object->usage;
}

static void object_instance_ansi(const DIDEVICEOBJECTINSTANCEW *wide, DIDEVICEOBJECTINSTANCEA *ansi)
{
	memset(ansi, 0, sizeof *ansi);
	ansi->dwSize = sizeof *ansi;
	ansi->guidType = wide->guidType;
	ansi->dwOfs = wide->dwOfs;
	ansi->dwType = wide->dwType;
	ansi->dwFlags = wide->dwFlags;
	to_ansi(wide->tszName, ansi->tszName, MAX_PATH);
	ansi->wUsagePage = wide->wUsagePage;
	ansi->wUsage = wide->wUsage;
}

static DWORD read_records(device *owner, DWORD after, RavenInputRecord *records, DWORD capacity, RavenInputState *state)
{
	return owner->kind == DEVICE_GAMEPAD ? pad_records(owner, after, records, capacity, state) : RavenInputRead(after, records, capacity, state);
}

/* What the device has now, without records. */
static void read_state(device *owner, RavenInputState *state) { read_records(owner, 0, NULL, 0, state); }

static BOOL in_foreground(const device *owner)
{
	const HWND foreground = GetForegroundWindow();
	return foreground && foreground == GetAncestor(owner->window, GA_ROOT);
}

/* An exclusive mouse keeps the cursor hidden and inside its window while it is acquired. */
static void confine(device *owner, BOOL on)
{
	if (owner->kind != DEVICE_MOUSE || !(owner->cooperation & DISCL_EXCLUSIVE) || owner->clipped == on)
		return;
	owner->clipped = on;
	if (on) {
		RECT area;
		if (GetClientRect(owner->window, &area)) {
			MapWindowPoints(owner->window, NULL, (POINT *)&area, 2);
			ClipCursor(&area);
		}
		ShowCursor(FALSE);
	} else {
		ClipCursor(NULL);
		ShowCursor(TRUE);
	}
}

static void collect(device *owner);

static void unacquire(device *owner)
{
	if (!owner->acquired)
		return;
	owner->acquired = FALSE;
	confine(owner, FALSE);
}

/* A foreground device loses its input when its window is no longer the foreground one. */
static BOOL lost(device *owner)
{
	if (!(owner->cooperation & DISCL_FOREGROUND) || in_foreground(owner))
		return FALSE;
	unacquire(owner);
	if (owner->event)
		SetEvent(owner->event);
	return TRUE;
}

/* Sets the events of the acquired devices that have one when a change of theirs arrives; it ends with the last of them. */
static DWORD WINAPI notify_thread(void *unused)
{
	for (;;) {
		Sleep(8);
		EnterCriticalSection(&di_lock);
		BOOL watching = FALSE;
		for (device *owner = devices; owner; owner = owner->next) {
			if (!owner->acquired || !owner->event)
				continue;
			watching = TRUE;
			if (lost(owner))
				continue;
			RavenInputRecord records[64];
			RavenInputState state;
			DWORD count;
			BOOL changed = FALSE;
			while ((count = read_records(owner, owner->notified, records, 64, &state))) {
				for (DWORD index = 0; index < count; ++index)
					changed |= object_of(owner, &records[index]) >= 0;
				owner->notified = records[count - 1].sequence;
				if (count < 64)
					break;
			}
			if (changed)
				SetEvent(owner->event);
		}
		if (!watching) {
			CloseHandle(notifier);
			notifier = NULL;
			LeaveCriticalSection(&di_lock);
			return 0;
		}
		LeaveCriticalSection(&di_lock);
	}
}

static void watch(device *owner)
{
	if (owner->acquired && owner->event && !notifier)
		notifier = CreateThread(NULL, 0, notify_thread, NULL, 0, NULL);
}

static HRESULT WINAPI device_QueryInterface(IDirectInputDevice8W *iface, REFIID riid, void **out)
{
	device *owner = impl_from_w(iface);
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || IS_DEVICE_W(riid))
		*out = &owner->IDirectInputDevice8W_iface;
	else if (IS_DEVICE_A(riid))
		*out = &owner->IDirectInputDevice8A_iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&owner->ref);
	return S_OK;
}

/* A device its class made says nothing of itself before Initialize. */
#define EXPECT_BEGUN(owner) do { if (!(owner)->begun) return DIERR_NOTINITIALIZED; } while (0)

static ULONG WINAPI device_AddRef(IDirectInputDevice8W *iface) { return InterlockedIncrement(&impl_from_w(iface)->ref); }

static ULONG WINAPI device_Release(IDirectInputDevice8W *iface)
{
	device *owner = impl_from_w(iface);
	const ULONG ref = InterlockedDecrement(&owner->ref);
	if (ref)
		return ref;
	EnterCriticalSection(&di_lock);
	unacquire(owner);
	for (device **link = &devices; *link; link = &(*link)->next)
		if (*link == owner) {
			*link = owner->next;
			break;
		}
	LeaveCriticalSection(&di_lock);
	drop_library();
	if (owner->held)
		FREE(owner->held);
	if (owner->pad)
		FREE(owner->pad);
	FREE(owner);
	return 0;
}

static HRESULT WINAPI device_GetCapabilities(IDirectInputDevice8W *iface, DIDEVCAPS *capabilities)
{
	device *owner = impl_from_w(iface);
	if (!capabilities)
		return E_POINTER;
	const DWORD size = capabilities->dwSize;
	if (size != sizeof(DIDEVCAPS) && size != sizeof(DIDEVCAPS_DX3))
		return DIERR_INVALIDPARAM;
	EXPECT_BEGUN(owner);
	memset(capabilities, 0, size);
	capabilities->dwSize = size;
	/* The system's own devices are what their drivers make of all there are. */
	capabilities->dwFlags = DIDC_ATTACHED | (owner->kind == DEVICE_GAMEPAD ? 0 : DIDC_EMULATED);
	DIDEVICEINSTANCEW instance;
	if (!device_instance(owner->kind, owner->place, &instance))
		capabilities->dwFlags = 0;
	else
		capabilities->dwDevType = instance.dwDevType;
	for (DWORD index = 0; index < owner->object_count; ++index) {
		/* The key the eighth version doesn't list is still counted. */
		if (owner->objects[index].rare && owner->objects[index].code != 0x73)
			continue;
		capabilities->dwAxes += (owner->objects[index].type & DIDFT_AXIS) != 0;
		capabilities->dwButtons += (owner->objects[index].type & DIDFT_BUTTON) != 0;
		capabilities->dwPOVs += (owner->objects[index].type & DIDFT_POV) != 0;
	}
	return DI_OK;
}

static const DWORD feedback_attributes = DIDFT_FFACTUATOR | DIDFT_FFEFFECTTRIGGER | DIDFT_OUTPUT;
static const DWORD known_attributes = 0x1fffffff;

static HRESULT WINAPI device_EnumObjects(IDirectInputDevice8W *iface, LPDIENUMDEVICEOBJECTSCALLBACKW callback, void *context, DWORD flags)
{
	device *owner = impl_from_w(iface);
	if (!callback || (flags & ~known_attributes))
		return DIERR_INVALIDPARAM;
	EXPECT_BEGUN(owner);
	/* No object has force feedback or an output, none is part of a collection, and the oldest programs hear of no other marks. */
	if ((flags & feedback_attributes) || (flags & DIDFT_ANYINSTANCE) || (owner->version < 0x500 && (flags & (DIDFT_ALIAS | DIDFT_VENDORDEFINED))))
		return DI_OK;
	const DWORD types = DIDFT_GETTYPE(flags);
	for (DWORD index = 0; index < owner->object_count; ++index) {
		if (owner->objects[index].rare || (types && !(DIDFT_GETTYPE(owner->objects[index].type) & types)))
			continue;
		DIDEVICEOBJECTINSTANCEW instance;
		EnterCriticalSection(&di_lock);
		object_instance(owner, index, &instance);
		LeaveCriticalSection(&di_lock);
		if (callback(&instance, context) == DIENUM_STOP)
			break;
	}
	return DI_OK;
}

/* The object the header of a property names, or -1 for the device itself, once its sizes are right. */
static HRESULT property_object(const device *owner, const DIPROPHEADER *header, DWORD size, int *index)
{
	if (!header || header->dwHeaderSize != sizeof(DIPROPHEADER) || (size && header->dwSize != size) || header->dwHow > DIPH_BYUSAGE)
		return DIERR_INVALIDPARAM;
	*index = -1;
	if (header->dwHow == DIPH_DEVICE)
		return header->dwObj ? DIERR_INVALIDPARAM : DI_OK;
	if (header->dwHow == DIPH_BYUSAGE && owner->kind != DEVICE_GAMEPAD)
		return DIERR_UNSUPPORTED;
	*index = object_by(owner, header->dwObj, header->dwHow);
	return *index < 0 ? DIERR_OBJECTNOTFOUND : DI_OK;
}

/* The size of the structure a property comes in, or 0 for one that is not known. */
static DWORD property_size(ULONG_PTR property)
{
	switch (property) {
	case (ULONG_PTR)DIPROP_BUFFERSIZE: case (ULONG_PTR)DIPROP_AXISMODE: case (ULONG_PTR)DIPROP_GRANULARITY: case (ULONG_PTR)DIPROP_DEADZONE:
	case (ULONG_PTR)DIPROP_SATURATION: case (ULONG_PTR)DIPROP_FFGAIN: case (ULONG_PTR)DIPROP_FFLOAD: case (ULONG_PTR)DIPROP_AUTOCENTER:
	case (ULONG_PTR)DIPROP_CALIBRATIONMODE: case (ULONG_PTR)DIPROP_JOYSTICKID: case (ULONG_PTR)DIPROP_SCANCODE: case (ULONG_PTR)DIPROP_VIDPID:
		return sizeof(DIPROPDWORD);
	case (ULONG_PTR)DIPROP_RANGE: case (ULONG_PTR)DIPROP_PHYSICALRANGE: case (ULONG_PTR)DIPROP_LOGICALRANGE:
		return sizeof(DIPROPRANGE);
	case (ULONG_PTR)DIPROP_INSTANCENAME: case (ULONG_PTR)DIPROP_PRODUCTNAME: case (ULONG_PTR)DIPROP_GETPORTDISPLAYNAME:
	case (ULONG_PTR)DIPROP_KEYNAME: case (ULONG_PTR)DIPROP_USERNAME: case (ULONG_PTR)DIPROP_TYPENAME:
		return sizeof(DIPROPSTRING);
	case (ULONG_PTR)DIPROP_GUIDANDPATH:
		return sizeof(DIPROPGUIDANDPATH);
	case (ULONG_PTR)DIPROP_APPDATA:
		return sizeof(DIPROPPOINTER);
	default:
		return 0;
	}
}

static void property_text(DIPROPHEADER *header, const WCHAR *text) { lstrcpynW(((DIPROPSTRING *)header)->wsz, text, MAX_PATH); }

/* A property only controllers have; FALSE for one that is every device's. */
static BOOL pad_property(device *owner, ULONG_PTR property, DIPROPHEADER *out, const DIPROPHEADER *in, HRESULT *result)
{
	const DWORD size = owner->kind == DEVICE_GAMEPAD ? pad_property_size(property) : 0;
	int index;
	if (!size)
		return FALSE;
	if (SUCCEEDED(*result = property_object(owner, out ? out : in, size, &index)))
		*result = out ? pad_get_property(owner, property, index, out) : pad_set_property(owner, property, index, in);
	return TRUE;
}

static HRESULT WINAPI device_GetProperty(IDirectInputDevice8W *iface, REFGUID property, DIPROPHEADER *header)
{
	device *owner = impl_from_w(iface);
	EXPECT_BEGUN(owner);
	if (!property || !header)
		return DIERR_INVALIDPARAM;
	const ULONG_PTR number = (ULONG_PTR)property;
	if (HIWORD(number))
		return DIERR_UNSUPPORTED;
	int index;
	HRESULT result;
	EnterCriticalSection(&di_lock);
	if (pad_property(owner, number, header, NULL, &result)) {
		LeaveCriticalSection(&di_lock);
		return result;
	}
	result = property_object(owner, header, property_size(number), &index);
	if (FAILED(result)) {
		LeaveCriticalSection(&di_lock);
		return result;
	}
	const device_object *object = index < 0 ? NULL : &owner->objects[index];
	const BOOL axis = object && (object->type & DIDFT_AXIS);
	DWORD *const value = &((DIPROPDWORD *)header)->dwData;
	result = DIERR_UNSUPPORTED;
	switch (number) {
	case (ULONG_PTR)DIPROP_BUFFERSIZE:
		if (!object)
			*value = owner->buffer_size, result = DI_OK;
		break;
	case (ULONG_PTR)DIPROP_AXISMODE:
		if (!object)
			*value = owner->absolute ? DIPROPAXISMODE_ABS : DIPROPAXISMODE_REL, result = DI_OK;
		break;
	case (ULONG_PTR)DIPROP_FFGAIN:
		if (!object)
			*value = 10000, result = DI_OK;
		break;
	case (ULONG_PTR)DIPROP_GRANULARITY:
		if (axis)
			*value = object->code == 2 ? WHEEL_DELTA : 1, result = DI_OK;
		break;
	case (ULONG_PTR)DIPROP_RANGE:
		if (axis) {
			((DIPROPRANGE *)header)->lMin = DIPROPRANGE_NOMIN;
			((DIPROPRANGE *)header)->lMax = DIPROPRANGE_NOMAX;
			result = DI_OK;
		}
		break;
	case (ULONG_PTR)DIPROP_INSTANCENAME:
	case (ULONG_PTR)DIPROP_PRODUCTNAME:
		if (!object && owner->kind == DEVICE_GAMEPAD)
			property_text(header, (const WCHAR *)owner->pad->last.name), result = DI_OK;
		break;
#ifndef OLDER
	case (ULONG_PTR)DIPROP_KEYNAME:
		if (!object)
			result = DIERR_INVALIDPARAM;
		else if (owner->kind == DEVICE_KEYBOARD)
			object_name(owner, object, ((DIPROPSTRING *)header)->wsz, MAX_PATH), result = DI_OK;
		break;
	case (ULONG_PTR)DIPROP_SCANCODE:
		if (!object)
			result = DIERR_INVALIDPARAM;
		else if (owner->kind == DEVICE_KEYBOARD)
			*value = object->code, result = DI_OK;
		break;
	case (ULONG_PTR)DIPROP_USERNAME:
		/* No action map gave the device to a player. */
		if (!object)
			property_text(header, L""), result = S_FALSE;
		break;
	case (ULONG_PTR)DIPROP_APPDATA:
		if (object && !owner->has_format)
			result = DIERR_NOTINITIALIZED;
		else if (object)
			((DIPROPPOINTER *)header)->uData = object->kept, result = DI_OK;
		break;
#endif
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_SetProperty(IDirectInputDevice8W *iface, REFGUID property, const DIPROPHEADER *header)
{
	device *owner = impl_from_w(iface);
	EXPECT_BEGUN(owner);
	if (!property || !header)
		return DIERR_INVALIDPARAM;
	const ULONG_PTR number = (ULONG_PTR)property;
	if (HIWORD(number))
		return DIERR_UNSUPPORTED;
	int index;
	HRESULT result;
	EnterCriticalSection(&di_lock);
	/* The rest of what controllers tell of themselves cannot be set. */
	if ((number == (ULONG_PTR)DIPROP_RANGE || number == (ULONG_PTR)DIPROP_DEADZONE || number == (ULONG_PTR)DIPROP_SATURATION) &&
		pad_property(owner, number, NULL, header, &result)) {
		LeaveCriticalSection(&di_lock);
		return result;
	}
	result = property_object(owner, header, property_size(number), &index);
	if (FAILED(result)) {
		LeaveCriticalSection(&di_lock);
		return result;
	}
	const DWORD value = ((const DIPROPDWORD *)header)->dwData;
	result = DIERR_UNSUPPORTED;
	switch (number) {
	case (ULONG_PTR)DIPROP_BUFFERSIZE:
		if (index >= 0)
			break;
		result = owner->acquired ? DIERR_ACQUIRED : DI_OK;
		if (result == DI_OK) {
			owner->buffer_size = value;
			owner->held_count = 0;
		}
		break;
	case (ULONG_PTR)DIPROP_AXISMODE:
		if (index >= 0)
			break;
		if (value != DIPROPAXISMODE_ABS && value != DIPROPAXISMODE_REL)
			result = DIERR_INVALIDPARAM;
		else if (owner->acquired)
			result = DIERR_ACQUIRED;
		else
			owner->absolute = value == DIPROPAXISMODE_ABS, result = owner->kind == DEVICE_KEYBOARD ? DI_PROPNOEFFECT : DI_OK;
		break;
	case (ULONG_PTR)DIPROP_DEADZONE:
	case (ULONG_PTR)DIPROP_SATURATION:
		/* A mouse moves by steps, so these change nothing. */
		if (index < 0)
			result = value > 10000 ? DIERR_INVALIDPARAM : DI_OK;
		break;
	case (ULONG_PTR)DIPROP_GRANULARITY:
		if (index >= 0)
			result = DIERR_READONLY;
		break;
#ifndef OLDER
	case (ULONG_PTR)DIPROP_APPDATA:
		if (index >= 0 && !owner->has_format)
			result = DIERR_NOTINITIALIZED;
		else if (index >= 0)
			result = owner->acquired ? DIERR_ACQUIRED : (owner->objects[index].kept = ((const DIPROPPOINTER *)header)->uData, DI_OK);
		break;
#endif
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_Acquire(IDirectInputDevice8W *iface)
{
	device *owner = impl_from_w(iface);
	HRESULT result = DI_OK;
	EnterCriticalSection(&di_lock);
	if (!owner->has_format) {
		result = DIERR_INVALIDPARAM;
	} else if (owner->acquired) {
		result = DI_NOEFFECT;
	} else if ((owner->cooperation & DISCL_FOREGROUND) && !in_foreground(owner)) {
		result = DIERR_OTHERAPPHASPRIO;
	} else if (owner->kind == DEVICE_GAMEPAD && !pad_update(owner)) {
		result = DIERR_UNPLUGGED;
	} else {
		RavenInputState state;
		read_state(owner, &state);
		owner->after = owner->notified = state.sequence;
		owner->totals[0] = owner->seen[0] = state.x;
		owner->totals[1] = owner->seen[1] = state.y;
		owner->totals[2] = owner->seen[2] = state.z;
		owner->acquired = TRUE;
		confine(owner, TRUE);
		watch(owner);
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_Unacquire(IDirectInputDevice8W *iface)
{
	device *owner = impl_from_w(iface);
	EnterCriticalSection(&di_lock);
	const BOOL was = owner->acquired;
	/* What came before stays to be read once the device is acquired again. */
	if (was && owner->buffer_size)
		collect(owner);
	unacquire(owner);
	LeaveCriticalSection(&di_lock);
	return was ? DI_OK : DI_NOEFFECT;
}

static void put_long(void *data, LONG offset, LONG value) { memcpy((BYTE *)data + offset, &value, sizeof value); }

static HRESULT WINAPI device_GetDeviceState(IDirectInputDevice8W *iface, DWORD size, void *data)
{
	device *owner = impl_from_w(iface);
	if (!data)
		return E_POINTER;
	HRESULT result = DI_OK;
	EnterCriticalSection(&di_lock);
	if (!owner->begun) {
		result = DIERR_NOTINITIALIZED;
	} else if (!owner->acquired) {
		result = DIERR_NOTACQUIRED;
	} else if (lost(owner)) {
		result = DIERR_INPUTLOST;
	} else if (size != owner->data_size) {
		result = DIERR_INVALIDPARAM;
	} else if (owner->kind == DEVICE_GAMEPAD && !pad_update(owner)) {
		unacquire(owner);
		result = DIERR_INPUTLOST;
	} else {
		RavenInputState state;
		read_state(owner, &state);
		const INT64 axes[3] = {state.x, state.y, state.z};
		memset(data, 0, size);
		for (DWORD index = 0; index < owner->empty_hat_count; ++index)
			put_long(data, (LONG)owner->empty_hats[index], -1);
		for (DWORD index = 0; index < owner->object_count; ++index) {
			const LONG offset = owner->offsets[index];
			const device_object *object = &owner->objects[index];
			if (offset < 0)
				continue;
			if (owner->kind == DEVICE_GAMEPAD && object->type & DIDFT_BUTTON)
				((BYTE *)data)[offset] = (BYTE)pad_value(owner, object);
			else if (owner->kind == DEVICE_GAMEPAD)
				put_long(data, offset, pad_value(owner, object));
			else if (owner->kind == DEVICE_KEYBOARD)
				((BYTE *)data)[offset] = state.keys[object->code];
			else if (object->type & DIDFT_AXIS)
				put_long(data, offset, (LONG)(owner->absolute ? axes[object->code] : axes[object->code] - owner->seen[object->code]));
			else
				((BYTE *)data)[offset] = (state.buttons >> object->code) & 1 ? 0x80 : 0;
		}
		if (owner->kind == DEVICE_MOUSE)
			memcpy(owner->seen, axes, sizeof axes);
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

/* Puts a change at the end of the buffer. A full one, which has room for one change less than its size, loses the oldest. */
static void hold(device *owner, const DIDEVICEOBJECTDATA *item)
{
	const DWORD most = owner->buffer_size > 1 ? owner->buffer_size - 1 : 1;
	if (owner->held_count >= most) {
		const DWORD gone = owner->held_count - most + 1;
		owner->overflow = TRUE;
		owner->held_count -= gone;
		memmove(owner->held, owner->held + gone, owner->held_count * sizeof *owner->held);
	}
	if (owner->held_count == owner->held_room) {
		const DWORD room = owner->held_room ? owner->held_room * 2 : 32;
		DIDEVICEOBJECTDATA *const more = ALLOC(room * sizeof *more);
		if (!more) {
			owner->overflow = TRUE;
			return;
		}
		if (owner->held) {
			memcpy(more, owner->held, owner->held_count * sizeof *more);
			FREE(owner->held);
		}
		owner->held = more;
		owner->held_room = room;
	}
	owner->held[owner->held_count++] = *item;
}

/* Takes the changes up to now of the objects in the data format into the buffer. */
static void collect(device *owner)
{
	RavenInputRecord records[64], last = {0};
	RavenInputState state;
	DWORD now = 0, number = 0;
	BOOL first = TRUE;
	for (;;) {
		const DWORD read = read_records(owner, owner->after, records, 64, &state);
		if (first) {
			first = FALSE;
			now = state.sequence;
			/* The runtime no longer keeps every change after the last one looked at: what was in between is lost. */
			if (owner->after + 1 < state.oldest) {
				owner->overflow = TRUE;
				owner->totals[0] = state.x;
				owner->totals[1] = state.y;
				owner->totals[2] = state.z;
				owner->after = now;
				return;
			}
		}
		DWORD index = 0;
		for (; index < read && records[index].sequence <= now; ++index) {
			const RavenInputRecord *const record = &records[index];
			const BOOL axis = record->kind == RAVEN_INPUT_AXIS;
			/* What one movement changes along two axes is one change, and says so by its number. */
			if (!(axis && last.kind == RAVEN_INPUT_AXIS && last.sequence + 1 == record->sequence && last.code < record->code && last.time == record->time))
				number = record->sequence;
			last = *record;
			owner->after = record->sequence;
			const int object = object_of(owner, record);
			if (object < 0)
				continue;
			if (axis && owner->kind == DEVICE_MOUSE)
				owner->totals[record->code] += record->value;
			if (owner->offsets[object] < 0)
				continue;
			const LONG value = axis && owner->kind == DEVICE_MOUSE && owner->absolute ? (LONG)owner->totals[record->code] : (LONG)record->value;
			const DIDEVICEOBJECTDATA item = {(DWORD)owner->offsets[object], (DWORD)value, record->time, number, owner->objects[object].kept};
			hold(owner, &item);
		}
		if (index < read || read < 64)
			return;
	}
}

/* Gives at most *count of the changes in the buffer, oldest first, and takes them out of it unless the program only peeks. */
static HRESULT read_buffer(device *owner, DWORD item_size, DIDEVICEOBJECTDATA *items, DWORD *count, BOOL peek)
{
	collect(owner);
	const DWORD given = *count < owner->held_count ? *count : owner->held_count;
	for (DWORD index = 0; items && index < given; ++index)
		memcpy((BYTE *)items + index * item_size, &owner->held[index], item_size);
	if (!peek) {
		owner->held_count -= given;
		memmove(owner->held, owner->held + given, owner->held_count * sizeof *owner->held);
	}
	*count = given;
	const BOOL overflow = owner->overflow;
	owner->overflow = FALSE;
	return overflow ? DI_BUFFEROVERFLOW : DI_OK;
}

static HRESULT WINAPI device_GetDeviceData(IDirectInputDevice8W *iface, DWORD item_size, DIDEVICEOBJECTDATA *items, DWORD *count, DWORD flags)
{
	device *owner = impl_from_w(iface);
	if (!count)
		return E_POINTER;
	EXPECT_BEGUN(owner);
	if ((item_size != sizeof(DIDEVICEOBJECTDATA) && item_size != sizeof(DIDEVICEOBJECTDATA_DX3)) || (flags & ~DIGDD_PEEK))
		return DIERR_INVALIDPARAM;
	HRESULT result;
	EnterCriticalSection(&di_lock);
	if (!owner->buffer_size)
		result = DIERR_NOTBUFFERED;
	else if (!owner->acquired)
		result = DIERR_NOTACQUIRED;
	else if (lost(owner))
		result = DIERR_INPUTLOST;
	else
		result = read_buffer(owner, item_size, items, count, (flags & DIGDD_PEEK) != 0);
	LeaveCriticalSection(&di_lock);
	return result;
}

#define AXIS_MODES (DIDF_ABSAXIS | DIDF_RELAXIS)

/* Matches each entry of the program's data format to the first object it fits that no earlier entry took. */
static HRESULT WINAPI device_SetDataFormat(IDirectInputDevice8W *iface, const DIDATAFORMAT *format)
{
	device *owner = impl_from_w(iface);
	if (!format)
		return E_POINTER;
	EXPECT_BEGUN(owner);
	if (format->dwSize != sizeof(DIDATAFORMAT) || format->dwObjSize != sizeof(DIOBJECTDATAFORMAT) || (format->dwDataSize & 3) ||
		(format->dwFlags & ~AXIS_MODES))
		return DIERR_INVALIDPARAM;
	if (owner->acquired)
		return DIERR_ACQUIRED;
	if ((format->dwNumObjs && !format->rgodf) || (format->dwFlags & AXIS_MODES) == AXIS_MODES)
		return DIERR_INVALIDPARAM;
	LONG offsets[MAX_OBJECTS];
	DWORD empty_hats[4], empty_hat_count = 0;
	for (DWORD index = 0; index < MAX_OBJECTS; ++index)
		offsets[index] = -1;
	for (DWORD entry = 0; entry < format->dwNumObjs; ++entry) {
		const DIOBJECTDATAFORMAT *wanted = &format->rgodf[entry];
		const DWORD types = DIDFT_GETTYPE(wanted->dwType), instance = DIDFT_GETINSTANCE(wanted->dwType);
		const BOOL any = (wanted->dwType & DIDFT_ANYINSTANCE) == DIDFT_ANYINSTANCE;
		const DWORD size = types & (DIDFT_AXIS | DIDFT_POV) ? 4 : 1;
		if (wanted->dwOfs > format->dwDataSize || format->dwDataSize - wanted->dwOfs < size || ((types & DIDFT_AXIS) && (wanted->dwOfs & 3)))
			return DIERR_INVALIDPARAM;
		int found = -1;
		for (DWORD index = 0; index < owner->object_count && found < 0; ++index) {
			const device_object *object = &owner->objects[index];
			if (offsets[index] >= 0 || (types && !(DIDFT_GETTYPE(object->type) & types)) ||
				(any ? object->rare : DIDFT_GETINSTANCE(object->type) != instance) || (wanted->pguid && !same_guid(wanted->pguid, object->guid)))
				continue;
			found = (int)index;
		}
		if (found >= 0)
			offsets[found] = (LONG)wanted->dwOfs;
		else if (!(wanted->dwType & DIDFT_OPTIONAL))
			return DIERR_INVALIDPARAM;
		else if (types == DIDFT_POV && empty_hat_count < 4)
			empty_hats[empty_hat_count++] = wanted->dwOfs;
	}
	HRESULT result = DI_OK;
	EnterCriticalSection(&di_lock);
	if (owner->acquired) {
		result = DIERR_ACQUIRED;
	} else {
		memcpy(owner->offsets, offsets, sizeof offsets);
		memcpy(owner->empty_hats, empty_hats, sizeof empty_hats);
		owner->empty_hat_count = empty_hat_count;
		owner->data_size = format->dwDataSize;
		for (DWORD index = 0; index < owner->object_count; ++index)
			owner->objects[index].kept = (UINT_PTR)-1;
		owner->has_format = TRUE;
		owner->held_count = 0;
		if (format->dwFlags & DIDF_ABSAXIS)
			owner->absolute = TRUE;
		else if (format->dwFlags & DIDF_RELAXIS)
			owner->absolute = FALSE;
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_SetEventNotification(IDirectInputDevice8W *iface, HANDLE event)
{
	device *owner = impl_from_w(iface);
	DWORD about;
	HRESULT result = DI_OK;
	EXPECT_BEGUN(owner);
	EnterCriticalSection(&di_lock);
	/* An event stays until the program takes it back. */
	if (owner->acquired)
		result = DIERR_ACQUIRED;
	else if (event && !GetHandleInformation(event, &about))
		result = E_HANDLE;
	else if (event && owner->event)
		result = DIERR_HANDLEEXISTS;
	else
		owner->event = event;
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_SetCooperativeLevel(IDirectInputDevice8W *iface, HWND window, DWORD flags)
{
	device *owner = impl_from_w(iface);
	const DWORD sharing = flags & (DISCL_EXCLUSIVE | DISCL_NONEXCLUSIVE), focus = flags & (DISCL_FOREGROUND | DISCL_BACKGROUND);
	/* The key of the system's menu is a matter of the seventh version on, and so is a keyboard of a program's own. */
	const DWORD known = DISCL_EXCLUSIVE | DISCL_NONEXCLUSIVE | DISCL_FOREGROUND | DISCL_BACKGROUND | (owner->version < 0x700 ? 0 : DISCL_NOWINKEY);
	EXPECT_BEGUN(owner);
	if ((flags & ~known) || (sharing != DISCL_EXCLUSIVE && sharing != DISCL_NONEXCLUSIVE) || (focus != DISCL_FOREGROUND && focus != DISCL_BACKGROUND))
		return DIERR_INVALIDPARAM;
	if (window ? !IsWindow(window) || (GetWindowLongW(window, GWL_STYLE) & WS_CHILD) : focus == DISCL_FOREGROUND || sharing == DISCL_EXCLUSIVE)
		return E_HANDLE;
	if (owner->kind == DEVICE_KEYBOARD && sharing == DISCL_EXCLUSIVE && owner->version < 0x700)
		return DIERR_INVALIDPARAM;
	/* Windows keeps the system mouse and keyboard from a program that wants them alone without being in front. */
	if (focus == DISCL_BACKGROUND && (sharing == DISCL_EXCLUSIVE ? owner->kind != DEVICE_GAMEPAD : owner->kind == DEVICE_KEYBOARD && (flags & DISCL_NOWINKEY)))
		return DIERR_UNSUPPORTED;
	HRESULT result = DI_OK;
	EnterCriticalSection(&di_lock);
	if (owner->acquired) {
		result = DIERR_ACQUIRED;
	} else {
		owner->window = window;
		owner->cooperation = flags;
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_GetObjectInfo(IDirectInputDevice8W *iface, DIDEVICEOBJECTINSTANCEW *instance, DWORD which, DWORD how)
{
	device *owner = impl_from_w(iface);
	if (!instance)
		return E_POINTER;
	const DWORD size = instance->dwSize;
	if (size != sizeof(DIDEVICEOBJECTINSTANCEW) && size != sizeof(DIDEVICEOBJECTINSTANCE_DX3W))
		return DIERR_INVALIDPARAM;
	if (how == DIPH_DEVICE || how > DIPH_BYUSAGE)
		return DIERR_INVALIDPARAM;
	EXPECT_BEGUN(owner);
	if (how == DIPH_BYUSAGE && owner->kind != DEVICE_GAMEPAD)
		return DIERR_UNSUPPORTED;
	HRESULT result = DI_OK;
	EnterCriticalSection(&di_lock);
	const int index = object_by(owner, which, how);
	if (index < 0) {
		result = DIERR_OBJECTNOTFOUND;
	} else {
		DIDEVICEOBJECTINSTANCEW full;
		object_instance(owner, (DWORD)index, &full);
		memcpy(instance, &full, size);
		instance->dwSize = size;
	}
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT device_begin(device *owner, const GUID *guid, enum device_kind kind, DWORD place, DWORD version)
{
	owner->kind = kind;
	owner->place = place;
	owner->asked = *guid;
	owner->version = version;
	if (kind != DEVICE_GAMEPAD) {
		add_objects(owner);
	} else if (!pad_open(owner)) {
		if (owner->pad)
			FREE(owner->pad);
		owner->pad = NULL;
		return DIERR_DEVICENOTREG;
	}
	owner->begun = TRUE;
	return DI_OK;
}

/* The instance of a device, by the name it was asked by. */
static BOOL own_instance(const device *owner, DIDEVICEINSTANCEW *instance)
{
	if (!owner->begun || !device_instance(owner->kind, owner->place, instance))
		return FALSE;
	if (owner->kind != DEVICE_GAMEPAD)
		instance->guidInstance = owner->asked;
	return TRUE;
}

static HRESULT WINAPI device_GetDeviceInfo(IDirectInputDevice8W *iface, DIDEVICEINSTANCEW *instance)
{
	if (!instance)
		return E_POINTER;
	const DWORD size = instance->dwSize;
	if (size != sizeof(DIDEVICEINSTANCEW) && size != sizeof(DIDEVICEINSTANCE_DX3W))
		return DIERR_INVALIDPARAM;
	DIDEVICEINSTANCEW full;
	if (!own_instance(impl_from_w(iface), &full))
		return impl_from_w(iface)->begun ? DIERR_INPUTLOST : DIERR_NOTINITIALIZED;
	memcpy(instance, &full, size);
	instance->dwSize = size;
	return DI_OK;
}

static HRESULT WINAPI device_RunControlPanel(IDirectInputDevice8W *iface, HWND owner, DWORD flags)
{
	if (flags)
		return DIERR_INVALIDPARAM;
	di_trace("RunControlPanel", " has no control panel to show");
	return DI_OK;
}

static HRESULT WINAPI device_Initialize(IDirectInputDevice8W *iface, HINSTANCE instance, DWORD version, REFGUID guid)
{
	device *owner = impl_from_w(iface);
	enum device_kind kind;
	DWORD place = 0;
	if (!guid)
		return E_POINTER;
	HRESULT result = check_version(instance, version);
	if (FAILED(result))
		return result;
	if (!device_kind_of(guid, &kind, &place))
		return DIERR_DEVICENOTREG;
	EnterCriticalSection(&di_lock);
	/* One that is a device already stays the one it is. */
	if (!owner->begun)
		result = device_begin(owner, guid, kind, place, version);
	LeaveCriticalSection(&di_lock);
	return result;
}

/* No device has force feedback. */

static HRESULT WINAPI device_CreateEffect(IDirectInputDevice8W *iface, REFGUID guid, const DIEFFECT *effect, IDirectInputEffect **out,
	IUnknown *outer)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return DIERR_UNSUPPORTED;
}

static HRESULT WINAPI device_EnumEffects(IDirectInputDevice8W *iface, LPDIENUMEFFECTSCALLBACKW callback, void *context, DWORD type)
{
	return callback ? DI_OK : DIERR_INVALIDPARAM;
}

static HRESULT WINAPI device_GetEffectInfo(IDirectInputDevice8W *iface, DIEFFECTINFOW *info, REFGUID guid)
{
	return info && guid ? DIERR_DEVICENOTREG : E_POINTER;
}

static HRESULT WINAPI device_GetForceFeedbackState(IDirectInputDevice8W *iface, DWORD *state)
{
	if (!state)
		return E_POINTER;
	*state = 0;
	return DIERR_UNSUPPORTED;
}

static HRESULT WINAPI device_SendForceFeedbackCommand(IDirectInputDevice8W *iface, DWORD flags) { return DIERR_UNSUPPORTED; }

static HRESULT WINAPI device_EnumCreatedEffectObjects(IDirectInputDevice8W *iface, LPDIENUMCREATEDEFFECTOBJECTSCALLBACK callback,
	void *context, DWORD flags)
{
	return callback && !flags ? DI_OK : DIERR_INVALIDPARAM;
}

static HRESULT WINAPI device_Escape(IDirectInputDevice8W *iface, DIEFFESCAPE *escape) { return DIERR_UNSUPPORTED; }

/* The mouse and the keyboard report without polling. */
static HRESULT WINAPI device_Poll(IDirectInputDevice8W *iface)
{
	device *owner = impl_from_w(iface);
	HRESULT result;
	EnterCriticalSection(&di_lock);
	result = !owner->begun ? DIERR_NOTINITIALIZED : !owner->acquired ? DIERR_NOTACQUIRED : lost(owner) ? DIERR_INPUTLOST :
		owner->version < 0x700 ? DI_OK : DI_NOEFFECT;
	if (SUCCEEDED(result) && owner->kind == DEVICE_GAMEPAD)
		result = pad_update(owner) ? DI_OK : DIERR_INPUTLOST;
	LeaveCriticalSection(&di_lock);
	return result;
}

static HRESULT WINAPI device_SendDeviceData(IDirectInputDevice8W *iface, DWORD item_size, const DIDEVICEOBJECTDATA *items, DWORD *count,
	DWORD flags)
{
	device *owner = impl_from_w(iface);
	EXPECT_BEGUN(owner);
	if (!count)
		return E_POINTER;
#ifdef OLDER
	if (!*count)
		return DI_OK;
#endif
	return owner->acquired ? di_missing("SendDeviceData") : DIERR_NOTACQUIRED;
}

static HRESULT WINAPI device_EnumEffectsInFile(IDirectInputDevice8W *iface, LPCWSTR file, LPDIENUMEFFECTSINFILECALLBACK callback,
	void *context, DWORD flags)
{
	return di_missing("EnumEffectsInFile");
}

static HRESULT WINAPI device_WriteEffectToFile(IDirectInputDevice8W *iface, LPCWSTR file, DWORD count, DIFILEEFFECT *effects, DWORD flags)
{
	return di_missing("WriteEffectToFile");
}

static HRESULT WINAPI device_BuildActionMap(IDirectInputDevice8W *iface, DIACTIONFORMATW *format, LPCWSTR user, DWORD flags)
{
	return di_missing("BuildActionMap");
}

static HRESULT WINAPI device_SetActionMap(IDirectInputDevice8W *iface, DIACTIONFORMATW *format, LPCWSTR user, DWORD flags)
{
	return di_missing("SetActionMap");
}

static HRESULT WINAPI device_GetImageInfo(IDirectInputDevice8W *iface, DIDEVICEIMAGEINFOHEADERW *header)
{
	return di_missing("GetImageInfo");
}

static const IDirectInputDevice8WVtbl device_vtbl = {
	device_QueryInterface, device_AddRef, device_Release, device_GetCapabilities, device_EnumObjects, device_GetProperty,
	device_SetProperty, device_Acquire, device_Unacquire, device_GetDeviceState, device_GetDeviceData, device_SetDataFormat,
	device_SetEventNotification, device_SetCooperativeLevel, device_GetObjectInfo, device_GetDeviceInfo, device_RunControlPanel,
	device_Initialize, device_CreateEffect, device_EnumEffects, device_GetEffectInfo, device_GetForceFeedbackState,
	device_SendForceFeedbackCommand, device_EnumCreatedEffectObjects, device_Escape, device_Poll, device_SendDeviceData,
	device_EnumEffectsInFile, device_WriteEffectToFile, device_BuildActionMap, device_SetActionMap, device_GetImageInfo,
};

/* The ANSI form: the same device, with the instances and names it passes in the program's code page. */

#define WIDE(iface) (&impl_from_a(iface)->IDirectInputDevice8W_iface)

static HRESULT WINAPI devicea_QueryInterface(IDirectInputDevice8A *iface, REFIID riid, void **out)
{
	return device_QueryInterface(WIDE(iface), riid, out);
}

static ULONG WINAPI devicea_AddRef(IDirectInputDevice8A *iface) { return device_AddRef(WIDE(iface)); }
static ULONG WINAPI devicea_Release(IDirectInputDevice8A *iface) { return device_Release(WIDE(iface)); }

static HRESULT WINAPI devicea_GetCapabilities(IDirectInputDevice8A *iface, DIDEVCAPS *capabilities)
{
	return device_GetCapabilities(WIDE(iface), capabilities);
}

struct ansi_objects {
	LPDIENUMDEVICEOBJECTSCALLBACKA callback;
	void *context;
};

static BOOL CALLBACK enumerate_objects_ansi(const DIDEVICEOBJECTINSTANCEW *wide, void *context)
{
	const struct ansi_objects *enumeration = context;
	DIDEVICEOBJECTINSTANCEA ansi;
	object_instance_ansi(wide, &ansi);
	return enumeration->callback(&ansi, enumeration->context);
}

static HRESULT WINAPI devicea_EnumObjects(IDirectInputDevice8A *iface, LPDIENUMDEVICEOBJECTSCALLBACKA callback, void *context, DWORD flags)
{
	struct ansi_objects enumeration = {callback, context};
	if (!callback)
		return DIERR_INVALIDPARAM;
	return device_EnumObjects(WIDE(iface), enumerate_objects_ansi, &enumeration, flags);
}

/* The string properties are wide in both forms. */
static HRESULT WINAPI devicea_GetProperty(IDirectInputDevice8A *iface, REFGUID property, DIPROPHEADER *header)
{
	return device_GetProperty(WIDE(iface), property, header);
}

static HRESULT WINAPI devicea_SetProperty(IDirectInputDevice8A *iface, REFGUID property, const DIPROPHEADER *header)
{
	return device_SetProperty(WIDE(iface), property, header);
}

static HRESULT WINAPI devicea_Acquire(IDirectInputDevice8A *iface) { return device_Acquire(WIDE(iface)); }
static HRESULT WINAPI devicea_Unacquire(IDirectInputDevice8A *iface) { return device_Unacquire(WIDE(iface)); }

static HRESULT WINAPI devicea_GetDeviceState(IDirectInputDevice8A *iface, DWORD size, void *data)
{
	return device_GetDeviceState(WIDE(iface), size, data);
}

static HRESULT WINAPI devicea_GetDeviceData(IDirectInputDevice8A *iface, DWORD item_size, DIDEVICEOBJECTDATA *items, DWORD *count, DWORD flags)
{
	return device_GetDeviceData(WIDE(iface), item_size, items, count, flags);
}

static HRESULT WINAPI devicea_SetDataFormat(IDirectInputDevice8A *iface, const DIDATAFORMAT *format)
{
	return device_SetDataFormat(WIDE(iface), format);
}

static HRESULT WINAPI devicea_SetEventNotification(IDirectInputDevice8A *iface, HANDLE event)
{
	return device_SetEventNotification(WIDE(iface), event);
}

static HRESULT WINAPI devicea_SetCooperativeLevel(IDirectInputDevice8A *iface, HWND window, DWORD flags)
{
	return device_SetCooperativeLevel(WIDE(iface), window, flags);
}

static HRESULT WINAPI devicea_GetObjectInfo(IDirectInputDevice8A *iface, DIDEVICEOBJECTINSTANCEA *instance, DWORD which, DWORD how)
{
	if (!instance)
		return E_POINTER;
	const DWORD size = instance->dwSize;
	if (size != sizeof(DIDEVICEOBJECTINSTANCEA) && size != sizeof(DIDEVICEOBJECTINSTANCE_DX3A))
		return DIERR_INVALIDPARAM;
	DIDEVICEOBJECTINSTANCEW wide;
	wide.dwSize = sizeof wide;
	const HRESULT result = device_GetObjectInfo(WIDE(iface), &wide, which, how);
	if (FAILED(result))
		return result;
	DIDEVICEOBJECTINSTANCEA full;
	object_instance_ansi(&wide, &full);
	memcpy(instance, &full, size);
	instance->dwSize = size;
	return result;
}

static HRESULT WINAPI devicea_GetDeviceInfo(IDirectInputDevice8A *iface, DIDEVICEINSTANCEA *instance)
{
	if (!instance)
		return E_POINTER;
	const DWORD size = instance->dwSize;
	if (size != sizeof(DIDEVICEINSTANCEA) && size != sizeof(DIDEVICEINSTANCE_DX3A))
		return DIERR_INVALIDPARAM;
	DIDEVICEINSTANCEW wide;
	DIDEVICEINSTANCEA full;
	if (!own_instance(impl_from_a(iface), &wide))
		return impl_from_a(iface)->begun ? DIERR_INPUTLOST : DIERR_NOTINITIALIZED;
	instance_to_ansi(&wide, &full);
	memcpy(instance, &full, size);
	instance->dwSize = size;
	return DI_OK;
}

static HRESULT WINAPI devicea_RunControlPanel(IDirectInputDevice8A *iface, HWND owner, DWORD flags)
{
	return device_RunControlPanel(WIDE(iface), owner, flags);
}

static HRESULT WINAPI devicea_Initialize(IDirectInputDevice8A *iface, HINSTANCE instance, DWORD version, REFGUID guid)
{
	return device_Initialize(WIDE(iface), instance, version, guid);
}

static HRESULT WINAPI devicea_CreateEffect(IDirectInputDevice8A *iface, REFGUID guid, const DIEFFECT *effect, IDirectInputEffect **out,
	IUnknown *outer)
{
	return device_CreateEffect(WIDE(iface), guid, effect, out, outer);
}

static HRESULT WINAPI devicea_EnumEffects(IDirectInputDevice8A *iface, LPDIENUMEFFECTSCALLBACKA callback, void *context, DWORD type)
{
	return callback ? DI_OK : DIERR_INVALIDPARAM;
}

static HRESULT WINAPI devicea_GetEffectInfo(IDirectInputDevice8A *iface, DIEFFECTINFOA *info, REFGUID guid)
{
	return info && guid ? DIERR_DEVICENOTREG : E_POINTER;
}

static HRESULT WINAPI devicea_GetForceFeedbackState(IDirectInputDevice8A *iface, DWORD *state)
{
	return device_GetForceFeedbackState(WIDE(iface), state);
}

static HRESULT WINAPI devicea_SendForceFeedbackCommand(IDirectInputDevice8A *iface, DWORD flags)
{
	return device_SendForceFeedbackCommand(WIDE(iface), flags);
}

static HRESULT WINAPI devicea_EnumCreatedEffectObjects(IDirectInputDevice8A *iface, LPDIENUMCREATEDEFFECTOBJECTSCALLBACK callback,
	void *context, DWORD flags)
{
	return device_EnumCreatedEffectObjects(WIDE(iface), callback, context, flags);
}

static HRESULT WINAPI devicea_Escape(IDirectInputDevice8A *iface, DIEFFESCAPE *escape) { return device_Escape(WIDE(iface), escape); }
static HRESULT WINAPI devicea_Poll(IDirectInputDevice8A *iface) { return device_Poll(WIDE(iface)); }

static HRESULT WINAPI devicea_SendDeviceData(IDirectInputDevice8A *iface, DWORD item_size, const DIDEVICEOBJECTDATA *items, DWORD *count,
	DWORD flags)
{
	return device_SendDeviceData(WIDE(iface), item_size, items, count, flags);
}

static HRESULT WINAPI devicea_EnumEffectsInFile(IDirectInputDevice8A *iface, LPCSTR file, LPDIENUMEFFECTSINFILECALLBACK callback,
	void *context, DWORD flags)
{
	return di_missing("EnumEffectsInFile");
}

static HRESULT WINAPI devicea_WriteEffectToFile(IDirectInputDevice8A *iface, LPCSTR file, DWORD count, DIFILEEFFECT *effects, DWORD flags)
{
	return di_missing("WriteEffectToFile");
}

static HRESULT WINAPI devicea_BuildActionMap(IDirectInputDevice8A *iface, DIACTIONFORMATA *format, LPCSTR user, DWORD flags)
{
	return di_missing("BuildActionMap");
}

static HRESULT WINAPI devicea_SetActionMap(IDirectInputDevice8A *iface, DIACTIONFORMATA *format, LPCSTR user, DWORD flags)
{
	return di_missing("SetActionMap");
}

static HRESULT WINAPI devicea_GetImageInfo(IDirectInputDevice8A *iface, DIDEVICEIMAGEINFOHEADERA *header)
{
	return di_missing("GetImageInfo");
}

static const IDirectInputDevice8AVtbl devicea_vtbl = {
	devicea_QueryInterface, devicea_AddRef, devicea_Release, devicea_GetCapabilities, devicea_EnumObjects, devicea_GetProperty,
	devicea_SetProperty, devicea_Acquire, devicea_Unacquire, devicea_GetDeviceState, devicea_GetDeviceData, devicea_SetDataFormat,
	devicea_SetEventNotification, devicea_SetCooperativeLevel, devicea_GetObjectInfo, devicea_GetDeviceInfo, devicea_RunControlPanel,
	devicea_Initialize, devicea_CreateEffect, devicea_EnumEffects, devicea_GetEffectInfo, devicea_GetForceFeedbackState,
	devicea_SendForceFeedbackCommand, devicea_EnumCreatedEffectObjects, devicea_Escape, devicea_Poll, devicea_SendDeviceData,
	devicea_EnumEffectsInFile, devicea_WriteEffectToFile, devicea_BuildActionMap, devicea_SetActionMap, devicea_GetImageInfo,
};

static device *device_new(void)
{
	device *made = ALLOC(sizeof *made);
	if (!made)
		return NULL;
	made->IDirectInputDevice8W_iface.lpVtbl = &device_vtbl;
	made->IDirectInputDevice8A_iface.lpVtbl = &devicea_vtbl;
	made->ref = 1;
	made->absolute = TRUE;
	hold_library();
	made->cooperation = DISCL_NONEXCLUSIVE | DISCL_BACKGROUND;
	for (DWORD index = 0; index < MAX_OBJECTS; ++index)
		made->offsets[index] = -1;
	EnterCriticalSection(&di_lock);
	made->next = devices;
	devices = made;
	LeaveCriticalSection(&di_lock);
	return made;
}

HRESULT device_create(DWORD version, const GUID *guid, device **out)
{
	enum device_kind kind;
	DWORD place = 0;
	*out = NULL;
	if (!device_kind_of(guid, &kind, &place))
		return DIERR_DEVICENOTREG;
	device *made = device_new();
	if (!made)
		return DIERR_OUTOFMEMORY;
	const HRESULT result = device_begin(made, guid, kind, place, version);
	if (FAILED(result)) {
		device_Release(&made->IDirectInputDevice8W_iface);
		return result;
	}
	*out = made;
	return DI_OK;
}

HRESULT device_unbegun(REFIID riid, void **out)
{
	device *made = device_new();
	if (!made)
		return E_OUTOFMEMORY;
	const HRESULT result = device_QueryInterface(&made->IDirectInputDevice8W_iface, riid, out);
	device_Release(&made->IDirectInputDevice8W_iface);
	return result;
}
