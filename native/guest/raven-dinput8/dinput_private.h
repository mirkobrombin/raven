/* SPDX-License-Identifier: MIT
 *
 * dinput8.dll and, with OLDER, dinput.dll for each width: DirectInput with the system keyboard and mouse and the host's game controllers,
 * Raven code on the public headers. The objects of the versions up to the seventh are those of the eighth with fewer methods, other names
 * and other numbers for the kinds of devices. The keyboard and the mouse read the runtime's record of them (raven_input.h): its state for GetDeviceState, and its numbered
 * changes for the buffers GetDeviceData empties, so no input thread or hook runs in the guest. A controller (raven_gamepad.h) makes such
 * records of its own as it is read.
 */
#pragma once

#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define CONST_VTABLE
#define DIRECTINPUT_VERSION 0x0800
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <dinput.h>
#include <stddef.h>
#include <string.h>

#include "../../nt/raven_input.h"
#include "../../nt/raven_gamepad.h"

/* The heap functions need the guest RTL component, which a build may not provision; LocalAlloc is always served. */
#define ALLOC(size) LocalAlloc(LPTR, (size))
#define FREE(block) LocalFree(block)

static inline BOOL same_guid(const GUID *first, const GUID *second) { return !memcmp(first, second, sizeof(GUID)); }

/* The names the objects of each library go by, and the kinds of its devices. */
#ifdef OLDER
#define IS_INPUT_W(id) (same_guid(id, &IID_IDirectInputW) || same_guid(id, &IID_IDirectInput2W) || same_guid(id, &IID_IDirectInput7W))
#define IS_INPUT_A(id) (same_guid(id, &IID_IDirectInputA) || same_guid(id, &IID_IDirectInput2A) || same_guid(id, &IID_IDirectInput7A))
#define IS_DEVICE_W(id) (same_guid(id, &IID_IDirectInputDeviceW) || same_guid(id, &IID_IDirectInputDevice2W) || same_guid(id, &IID_IDirectInputDevice7W))
#define IS_DEVICE_A(id) (same_guid(id, &IID_IDirectInputDeviceA) || same_guid(id, &IID_IDirectInputDevice2A) || same_guid(id, &IID_IDirectInputDevice7A))
/* DIDEVTYPE_MOUSE, _KEYBOARD and _JOYSTICK, which the headers name only for programs of those versions. */
#define TYPE_MOUSE 0x0102u
#define TYPE_KEYBOARD 0x0403u
#define TYPE_GAMEPAD 0x0404u
#define TYPE_JOYSTICK 0x0204u
#else
#define IS_INPUT_W(id) same_guid(id, &IID_IDirectInput8W)
#define IS_INPUT_A(id) same_guid(id, &IID_IDirectInput8A)
#define IS_DEVICE_W(id) same_guid(id, &IID_IDirectInputDevice8W)
#define IS_DEVICE_A(id) same_guid(id, &IID_IDirectInputDevice8A)
#define TYPE_MOUSE (DI8DEVTYPE_MOUSE | (DI8DEVTYPEMOUSE_UNKNOWN << 8))
#define TYPE_KEYBOARD (DI8DEVTYPE_KEYBOARD | (DI8DEVTYPEKEYBOARD_PCENH << 8))
#define TYPE_GAMEPAD (DI8DEVTYPE_GAMEPAD | (DI8DEVTYPEGAMEPAD_STANDARD << 8))
#define TYPE_JOYSTICK (DI8DEVTYPE_JOYSTICK | (DI8DEVTYPEJOYSTICK_STANDARD << 8))
#endif

/* Every object of the component is guarded by this one lock. */
extern CRITICAL_SECTION di_lock;

/* Writes "dinput8: <what><detail>" to the runtime's trace, for the calls this component does not serve. */
void di_trace(const char *what, const char *detail);
HRESULT di_missing(const char *method);

enum device_kind { DEVICE_MOUSE, DEVICE_KEYBOARD, DEVICE_GAMEPAD };

/* An object of a device: an axis, a button or a key, as DIDFT_ type bits with its instance, and its place in the device's own format. */
typedef struct device_object {
	const GUID *guid;
	DWORD type;
	DWORD flags;
	/* The offset in the native format (DIMOUSESTATE2 or the 256 keys), the key code or the axis or button number. */
	DWORD native;
	DWORD code;
	WORD usage_page, usage;
	/* What the program keeps with it and gets back with each change. */
	UINT_PTR kept;
	/* A key that only some keyboards have: it works, but a program that asks what there is does not hear of it. */
	BOOL rare;
} device_object;

#define MAX_OBJECTS 160

/* How many changes of a controller are kept, and the kind of a record for a hat, beside RAVEN_INPUT_AXIS and RAVEN_INPUT_BUTTON. */
#define PAD_KEPT 256u
#define PAD_HAT 3u

typedef struct pad_ring {
	RavenGamepad last;
	DWORD sequence;
	RavenInputRecord records[PAD_KEPT];
	/* The range, dead zone and saturation of each axis; the last two in ten thousandths. */
	LONG low[RAVEN_AXES], high[RAVEN_AXES];
	DWORD dead[RAVEN_AXES], saturation[RAVEN_AXES];
} pad_ring;

typedef struct directinput {
	IDirectInput8W IDirectInput8W_iface;
	IDirectInput8A IDirectInput8A_iface;
	LONG ref;
	DWORD version;
} directinput;

typedef struct device {
	IDirectInputDevice8W IDirectInputDevice8W_iface;
	IDirectInputDevice8A IDirectInputDevice8A_iface;
	LONG ref;
	/* FALSE for one its class made, until Initialize says which device it is. */
	BOOL begun;
	DWORD version;
	enum device_kind kind;
	/* The name it was asked by. */
	GUID asked;
	/* A controller's place among the host's, and what was read of it. */
	DWORD place;
	pad_ring *pad;
	device_object objects[MAX_OBJECTS];
	DWORD object_count;
	/* The program's data format: each object's offset in it, or -1 for an object it leaves out. */
	BOOL has_format;
	DWORD data_size;
	LONG offsets[MAX_OBJECTS];
	/* Where the format wants hats the device has not: they read as centred. */
	DWORD empty_hats[4], empty_hat_count;
	BOOL absolute;
	HWND window;
	DWORD cooperation;
	BOOL acquired, clipped;
	DWORD buffer_size;
	HANDLE event;
	/* The changes the program has not read yet, oldest first, and the last one that was looked at. They outlive Unacquire. */
	DIDEVICEOBJECTDATA *held;
	DWORD held_count, held_room, after;
	BOOL overflow;
	/* The movement along each axis as of the change numbered after, and as of the last GetDeviceState. */
	INT64 totals[3], seen[3];
	/* The change the event was last set for. */
	DWORD notified;
	struct device *next;
} device;

HRESULT device_create(DWORD version, const GUID *guid, device **out);
/* A device its class makes, with no kind yet. */
HRESULT device_unbegun(REFIID riid, void **out);
/* Whether the library serves programs of a version, and what stands against one that asks for it. */
HRESULT check_version(HINSTANCE instance, DWORD version);
void hold_library(void);
void drop_library(void);
/* The instance a device enumerates as; FALSE for a controller that is not there. */
BOOL device_instance(enum device_kind kind, DWORD place, DIDEVICEINSTANCEW *instance);
void instance_to_ansi(const DIDEVICEINSTANCEW *wide, DIDEVICEINSTANCEA *ansi);
/* The device a GUID names: the system mouse or keyboard, their emulated variants, or a controller with its place. */
BOOL device_kind_of(const GUID *guid, enum device_kind *kind, DWORD *place);
void add_object(device *made, const GUID *guid, DWORD type, DWORD flags, DWORD native, DWORD code, WORD page, WORD usage);

BOOL pad_place(const GUID *guid, DWORD *place);
BOOL pad_instance(DWORD place, DIDEVICEINSTANCEW *instance);
BOOL pad_open(device *made);
BOOL pad_update(device *owner);
DWORD pad_records(device *owner, DWORD after, RavenInputRecord *records, DWORD capacity, RavenInputState *state);
LONG pad_value(const device *owner, const device_object *object);
void pad_object_name(const device_object *object, WCHAR *name, int size);
DWORD pad_property_size(ULONG_PTR property);
HRESULT pad_get_property(const device *owner, ULONG_PTR property, int index, DIPROPHEADER *header);
HRESULT pad_set_property(device *owner, ULONG_PTR property, int index, const DIPROPHEADER *header);

static inline void to_ansi(const WCHAR *text, char *out, int size)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, size, NULL, NULL) && size)
		out[0] = 0;
}
