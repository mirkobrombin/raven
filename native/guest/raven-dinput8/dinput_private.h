/* SPDX-License-Identifier: MIT
 *
 * dinput8.dll for each width: DirectInput 8 with the system keyboard and mouse, Raven code on the public headers. The devices read the
 * runtime's record of the keyboard and the mouse (raven_input.h): its state for GetDeviceState, and its numbered changes for the buffers
 * GetDeviceData empties, so no input thread or hook runs in the guest.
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

/* The heap functions need the guest RTL component, which a build may not provision; LocalAlloc is always served. */
#define ALLOC(size) LocalAlloc(LPTR, (size))
#define FREE(block) LocalFree(block)

static inline BOOL same_guid(const GUID *first, const GUID *second) { return !memcmp(first, second, sizeof(GUID)); }

/* Every object of the component is guarded by this one lock. */
extern CRITICAL_SECTION di_lock;

/* Writes "dinput8: <what><detail>" to the runtime's trace, for the calls this component does not serve. */
void di_trace(const char *what, const char *detail);
HRESULT di_missing(const char *method);

enum device_kind { DEVICE_MOUSE, DEVICE_KEYBOARD };

/* An object of a device: an axis, a button or a key, as DIDFT_ type bits with its instance, and its place in the device's own format. */
typedef struct device_object {
	const GUID *guid;
	DWORD type;
	DWORD flags;
	/* The offset in the native format (DIMOUSESTATE2 or the 256 keys), the key code or the axis or button number. */
	DWORD native;
	DWORD code;
	WORD usage_page, usage;
} device_object;

#define MAX_OBJECTS 160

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
	directinput *parent;
	enum device_kind kind;
	device_object objects[MAX_OBJECTS];
	DWORD object_count;
	/* The program's data format: each object's offset in it, or -1 for an object it leaves out. */
	BOOL has_format;
	DWORD data_size;
	LONG offsets[MAX_OBJECTS];
	BOOL absolute;
	HWND window;
	DWORD cooperation;
	BOOL acquired, clipped;
	DWORD buffer_size;
	HANDLE event;
	/* The last change the buffer gave or dropped; the changes from lost_after to lost_through were dropped as the buffer was full. */
	DWORD after, lost_after, lost_through;
	BOOL overflow;
	/* The movement along each axis as of the change numbered after, and as of the last GetDeviceState. */
	INT64 totals[3], seen[3];
	/* The change the event was last set for. */
	DWORD notified;
	struct device *next;
} device;

HRESULT device_create(directinput *parent, const GUID *guid, device **out);
/* The instance a device enumerates as, for the system mouse or keyboard. */
void device_instance(enum device_kind kind, DIDEVICEINSTANCEW *instance);
void instance_to_ansi(const DIDEVICEINSTANCEW *wide, DIDEVICEINSTANCEA *ansi);
/* The device a GUID names: the system mouse or keyboard, or their emulated variants. */
BOOL device_kind_of(const GUID *guid, enum device_kind *kind);

static inline void to_ansi(const WCHAR *text, char *out, int size)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, out, size, NULL, NULL) && size)
		out[0] = 0;
}
