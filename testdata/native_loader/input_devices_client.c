/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Both generations of DirectInput as games use them: how dinput.dll and dinput8.dll make their objects, tell their devices and their parts, take
 * formats, properties and levels, and report what is typed and moved. */
#define CINTERFACE
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <ole2.h>
#include <initguid.h>
#include <dinput.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "input_devices_answers.inc"
#endif

typedef HRESULT (WINAPI *create_older)(HINSTANCE, DWORD, void **, IUnknown *);
typedef HRESULT (WINAPI *create_named)(HINSTANCE, DWORD, REFIID, void **, IUnknown *);
typedef HRESULT (WINAPI *class_object)(REFCLSID, REFIID, void **);

static HINSTANCE self;
static HWND window, child;
static const GUID no_id;

struct named { const char *name; const GUID *id; };
static const struct named faces[] = {
	{"unknown", &IID_IUnknown}, {"input a", &IID_IDirectInputA}, {"input w", &IID_IDirectInputW}, {"input2 a", &IID_IDirectInput2A},
	{"input2 w", &IID_IDirectInput2W}, {"input7 a", &IID_IDirectInput7A}, {"input7 w", &IID_IDirectInput7W}, {"input8 a", &IID_IDirectInput8A},
	{"input8 w", &IID_IDirectInput8W}, {"device a", &IID_IDirectInputDeviceA}, {"device w", &IID_IDirectInputDeviceW},
	{"device2 a", &IID_IDirectInputDevice2A}, {"device2 w", &IID_IDirectInputDevice2W}, {"device7 a", &IID_IDirectInputDevice7A},
	{"device7 w", &IID_IDirectInputDevice7W}, {"device8 a", &IID_IDirectInputDevice8A}, {"device8 w", &IID_IDirectInputDevice8W},
	{"factory", &IID_IClassFactory}, {"none", &no_id},
};
static const struct named things[] = {
	{"mouse", &GUID_SysMouse}, {"keyboard", &GUID_SysKeyboard}, {"mouse em", &GUID_SysMouseEm}, {"mouse em2", &GUID_SysMouseEm2},
	{"keyboard em", &GUID_SysKeyboardEm}, {"keyboard em2", &GUID_SysKeyboardEm2}, {"joystick", &GUID_Joystick}, {"x", &GUID_XAxis}, {"y", &GUID_YAxis},
	{"z", &GUID_ZAxis}, {"rx", &GUID_RxAxis}, {"slider", &GUID_Slider}, {"button", &GUID_Button}, {"key", &GUID_Key}, {"pov", &GUID_POV},
	{"other", &GUID_Unknown}, {"none", &no_id},
};

static BOOL same(const GUID *left, const GUID *right)
{
	for (int at = 0; at < 4; ++at)
		if (((const DWORD *)left)[at] != ((const DWORD *)right)[at])
			return FALSE;
	return TRUE;
}

static const char *thing(const GUID *id)
{
	for (UINT at = 0; at < ARRAYSIZE(things); ++at)
		if (same(id, things[at].id))
			return things[at].name;
	return "unlisted";
}

/* A call that faults answers this, and the next one goes on. */
#define FAULTED 0x0badfa17
#define GUARD(...) (faulted = FALSE, keep_handlers(), RtlCaptureContext(&back), faulted ? (HRESULT)FAULTED : (__VA_ARGS__))
static CONTEXT back;
static volatile BOOL faulted;
#ifdef __i386__
static DWORD handlers;
static void keep_handlers(void) { handlers = __readfsdword(0); }
#else
static void keep_handlers(void) {}
#endif

static LONG WINAPI fault(EXCEPTION_POINTERS *pointers)
{
	if (pointers->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || faulted)
		return EXCEPTION_CONTINUE_SEARCH;
	faulted = TRUE;
#ifdef __i386__
	__writefsdword(0, handlers);
#endif
	*pointers->ContextRecord = back;
	return EXCEPTION_CONTINUE_EXECUTION;
}

static ULONG drop(void *object) { return object ? IUnknown_Release((IUnknown *)object) : 99; }

static void every_face(const char *what, void *object)
{
	for (UINT at = 0; at < ARRAYSIZE(faces); ++at) {
		void *found = (void *)1;
		const HRESULT result = GUARD(IUnknown_QueryInterface((IUnknown *)object, faces[at].id, &found));
		note("%s as %s %08lx %s\n", what, faces[at].name, result, !found ? "none" : found == object ? "itself" : found == (void *)1 ? "left" : "another");
		if (SUCCEEDED(result))
			drop(found);
	}
	const HRESULT nowhere = GUARD(IUnknown_QueryInterface((IUnknown *)object, &IID_IUnknown, NULL));
	note("%s into nothing %08lx\n", what, nowhere);
}

/* Only the system's own devices: a machine's game controllers are its own. */
static BOOL CALLBACK tell_device(const DIDEVICEINSTANCEW *instance, void *context)
{
	if (same(&instance->guidInstance, &GUID_SysMouse) || same(&instance->guidInstance, &GUID_SysKeyboard)) {
		note("  size %d", instance->dwSize);
		note(" %s", thing(&instance->guidInstance));
		note(" %s", thing(&instance->guidProduct));
		note(" type %08lx", instance->dwDevType);
		note(" [%ls] [%ls]", instance->tszInstanceName, instance->tszProductName);
		note(" driver %s", thing(&instance->guidFFDriver));
		note(" usage %d", instance->wUsagePage);
		note(" %d", instance->wUsage);
		note("\n");
	}
	return context ? DIENUM_STOP : DIENUM_CONTINUE;
}

static BOOL CALLBACK tell_device_ansi(const DIDEVICEINSTANCEA *instance, void *context)
{
	if (same(&instance->guidInstance, &GUID_SysMouse) || same(&instance->guidInstance, &GUID_SysKeyboard))
		{
			note("  size %d", instance->dwSize);
			note(" %s", thing(&instance->guidInstance));
			note(" [%s", instance->tszInstanceName);
			note("] [%s", instance->tszProductName);
			note("]\n");
		}
	return DIENUM_CONTINUE;
}

static BOOL CALLBACK tell_object(const DIDEVICEOBJECTINSTANCEW *instance, void *context)
{
	/* A mouse of a machine may have more buttons, and a key's name is the layout's. */
	const BOOL button = instance->dwType & DIDFT_BUTTON;
	note("  size %d", instance->dwSize);
	note(" %s", thing(&instance->guidType));
	note(" at %d", instance->dwOfs);
	note(" type %08lx", instance->dwType);
	note(" flags %lx", instance->dwFlags);
	note(" [%ls]", context && button ? L"" : instance->tszName);
	note(" force %d %d usage %d %d", instance->dwFFMaxForce, instance->dwFFForceResolution, instance->wUsagePage, instance->wUsage);
	note(" set %d %d exponent %d report %d\n", instance->wCollectionNumber, instance->wDesignatorIndex, instance->dwDimension, instance->wExponent);
	return DIENUM_CONTINUE;
}

static BOOL CALLBACK count_object(const DIDEVICEOBJECTINSTANCEW *instance, void *context)
{
	++*(int *)context;
	return DIENUM_CONTINUE;
}

static void property(IDirectInputDevice8W *device, const char *what, const GUID *id, DWORD size, DWORD object, DWORD how)
{
	struct { DIPROPHEADER head; LONG value[600]; } all;
	memset(&all, 0x55, sizeof all);
	all.head.dwSize = size;
	all.head.dwHeaderSize = sizeof all.head;
	all.head.dwObj = object;
	all.head.dwHow = how;
	const HRESULT result = GUARD(IDirectInputDevice8_GetProperty(device, id, &all.head));
	note("%s of %lx by %d %08lx", what, object, how, result);
	if (size == sizeof(DIPROPSTRING) && SUCCEEDED(result))
		note(" [%ls]\n", (WCHAR *)all.value);
	else
		note(" %ld %ld\n", all.value[0], all.value[1]);
}

static void set_property(IDirectInputDevice8W *device, const char *what, const GUID *id, DWORD size, DWORD object, DWORD how, LONG first, LONG second)
{
	DIPROPRANGE range = {{size, sizeof range.diph, object, how}, first, second};
	const HRESULT result = GUARD(IDirectInputDevice8_SetProperty(device, id, &range.diph));
	note("set %s of %lx by %d to %ld %ld %08lx\n", what, object, how, first, second, result);
}

static void properties(IDirectInputDevice8W *device, BOOL mouse)
{
	static const struct named all[] = {
		{"buffer", DIPROP_BUFFERSIZE}, {"axis mode", DIPROP_AXISMODE}, {"granularity", DIPROP_GRANULARITY}, {"range", DIPROP_RANGE},
		{"dead zone", DIPROP_DEADZONE}, {"saturation", DIPROP_SATURATION}, {"force gain", DIPROP_FFGAIN}, {"force load", DIPROP_FFLOAD},
		{"centering", DIPROP_AUTOCENTER}, {"calibration mode", DIPROP_CALIBRATIONMODE}, {"calibration", DIPROP_CALIBRATION},
		{"instance name", DIPROP_INSTANCENAME}, {"product name", DIPROP_PRODUCTNAME}, {"joystick id", DIPROP_JOYSTICKID}, {"port", DIPROP_GETPORTDISPLAYNAME},
		{"physical range", DIPROP_PHYSICALRANGE}, {"logical range", DIPROP_LOGICALRANGE}, {"key name", DIPROP_KEYNAME}, {"points", DIPROP_CPOINTS},
		{"app data", DIPROP_APPDATA}, {"scan code", DIPROP_SCANCODE}, {"vid pid", DIPROP_VIDPID}, {"user name", DIPROP_USERNAME}, {"type name", DIPROP_TYPENAME},
	};
	const DWORD part = mouse ? DIDFT_RELAXIS : DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(30);
	for (UINT at = 0; at < ARRAYSIZE(all); ++at) {
		const DWORD value = (ULONG_PTR)all[at].id;
		const BOOL text = value == 13 || value == 14 || value == 16 || value == 20 || value == 25 || value == 26;
		const DWORD size = value == 4 || value == 18 || value == 19 ? sizeof(DIPROPRANGE) : text ? sizeof(DIPROPSTRING) : value == 22 ? sizeof(DIPROPPOINTER) :
			value == 11 ? sizeof(DIPROPCAL) : value == 21 ? sizeof(DIPROPCPOINTS) : sizeof(DIPROPDWORD);
		property(device, all[at].name, all[at].id, size, 0, DIPH_DEVICE);
		/* The names of keys are the layout's. */
		if (value != 20)
			property(device, all[at].name, all[at].id, size, part, DIPH_BYID);
		property(device, all[at].name, all[at].id, size, 0, DIPH_BYOFFSET);
	}
	property(device, "granularity", DIPROP_GRANULARITY, sizeof(DIPROPDWORD), 8, DIPH_BYOFFSET);
	property(device, "granularity", DIPROP_GRANULARITY, sizeof(DIPROPDWORD), 12, DIPH_BYOFFSET);
	property(device, "granularity", DIPROP_GRANULARITY, sizeof(DIPROPDWORD), 4000, DIPH_BYOFFSET);
	property(device, "granularity", DIPROP_GRANULARITY, sizeof(DIPROPDWORD), 0x10030, DIPH_BYUSAGE);
	property(device, "granularity", DIPROP_GRANULARITY, sizeof(DIPROPDWORD), 0, 7);
	property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPRANGE), 0, DIPH_DEVICE);
	property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 5, DIPH_DEVICE);
	property(device, "unnamed", (const GUID *)200, sizeof(DIPROPDWORD), 0, DIPH_DEVICE);
	property(device, "unknown", &GUID_XAxis, sizeof(DIPROPDWORD), 0, DIPH_DEVICE);
	HRESULT result = GUARD(IDirectInputDevice8_GetProperty(device, DIPROP_BUFFERSIZE, NULL));
	note("property into nothing %08lx\n", result);
	result = GUARD(IDirectInputDevice8_SetProperty(device, DIPROP_BUFFERSIZE, NULL));
	note("property from nothing %08lx\n", result);
	set_property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 40, 0);
	property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE);
	set_property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, -1, 0);
	property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE);
	set_property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 100000, 0);
	property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE);
	set_property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 0, 0);
	set_property(device, "axis mode", DIPROP_AXISMODE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, DIPROPAXISMODE_ABS, 0);
	property(device, "axis mode", DIPROP_AXISMODE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE);
	set_property(device, "axis mode", DIPROP_AXISMODE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 2, 0);
	set_property(device, "axis mode", DIPROP_AXISMODE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, DIPROPAXISMODE_REL, 0);
	set_property(device, "range", DIPROP_RANGE, sizeof(DIPROPRANGE), 0, DIPH_DEVICE, -100, 100);
	set_property(device, "range", DIPROP_RANGE, sizeof(DIPROPRANGE), 0, DIPH_BYOFFSET, -100, 100);
	set_property(device, "dead zone", DIPROP_DEADZONE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 100, 0);
	set_property(device, "saturation", DIPROP_SATURATION, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 100, 0);
	set_property(device, "granularity", DIPROP_GRANULARITY, sizeof(DIPROPDWORD), 0, DIPH_BYOFFSET, 1, 0);
	set_property(device, "instance name", DIPROP_INSTANCENAME, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 1, 0);
	set_property(device, "centering", DIPROP_AUTOCENTER, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 1, 0);
	set_property(device, "unnamed", (const GUID *)200, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 1, 0);
}

static void object_info(IDirectInputDevice8W *device, DWORD size, DWORD object, DWORD how, BOOL button)
{
	DIDEVICEOBJECTINSTANCEW found;
	memset(&found, 0, sizeof found);
	found.dwSize = size;
	const HRESULT result = GUARD(IDirectInputDevice8_GetObjectInfo(device, &found, object, how));
	note("object %lx by %d of size %d %08lx\n", object, how, size == sizeof found ? 1 : size == sizeof(DIDEVICEOBJECTINSTANCE_DX3W) ? 3 : 0, result);
	if (SUCCEEDED(result))
		tell_object(&found, button ? "" : NULL);
}

static const DIDATAFORMAT *mouse_format(void) { return &c_dfDIMouse; }

static void formats(IDirectInputDevice8W *device, BOOL mouse)
{
	DIOBJECTDATAFORMAT parts[4] = {{mouse ? &GUID_XAxis : &GUID_Key, 0, (mouse ? DIDFT_AXIS : DIDFT_BUTTON) | DIDFT_ANYINSTANCE, 0}, {NULL, 4, DIDFT_BUTTON | DIDFT_ANYINSTANCE, 0},
		{NULL, 5, DIDFT_BUTTON | DIDFT_ANYINSTANCE, 0}, {&GUID_POV, 8, DIDFT_POV | DIDFT_ANYINSTANCE | 0x80000000, 0}};
	const DIDATAFORMAT good = {sizeof good, sizeof *parts, DIDF_RELAXIS, 16, 4, parts};
	DIDATAFORMAT format = good;
	HRESULT result;
#define TRY(what) (result = GUARD(IDirectInputDevice8_SetDataFormat(device, &format)), note("format %s %08lx\n", what, result), format = good)
	result = GUARD(IDirectInputDevice8_SetDataFormat(device, NULL));
	note("format none %08lx\n", result);
	format.dwSize = 8; TRY("short");
	format.dwObjSize = 8; TRY("short parts");
	format.dwDataSize = 15; TRY("odd size");
	format.dwDataSize = 8; TRY("small size");
	format.dwNumObjs = 0; TRY("empty");
	format.dwFlags = DIDF_ABSAXIS | DIDF_RELAXIS; TRY("both");
	format.dwFlags = 0; TRY("no mode");
	format.dwFlags = 16; TRY("other mode");
	parts[1].dwOfs = 3; TRY("overlap"); parts[1].dwOfs = 4;
	parts[0].dwOfs = 2; TRY("odd place"); parts[0].dwOfs = 0;
	parts[3].dwType = DIDFT_POV | DIDFT_ANYINSTANCE; TRY("hat asked"); parts[3].dwType |= 0x80000000;
	parts[1].dwType = DIDFT_BUTTON | DIDFT_MAKEINSTANCE(250); TRY("button asked"); parts[1].dwType = DIDFT_BUTTON | DIDFT_ANYINSTANCE;
	TRY("good");
	TRY("again");
#undef TRY
}

static void level(IDirectInputDevice8W *device, const char *what, HWND owner, DWORD flags)
{
	const HRESULT result = GUARD(IDirectInputDevice8_SetCooperativeLevel(device, owner, flags));
	note("level %s %lx %08lx\n", what, flags, result);
}

static void levels(IDirectInputDevice8W *device)
{
	for (DWORD flags = 0; flags < 32; ++flags)
		level(device, "window", window, flags);
	for (DWORD flags = 0; flags < 16; ++flags)
		level(device, "nobody", NULL, flags);
	level(device, "child", child, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
	level(device, "desktop", GetDesktopWindow(), DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
	level(device, "stray", (HWND)(ULONG_PTR)0x1234, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
	level(device, "stray", (HWND)(ULONG_PTR)0x1234, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND);
	level(device, "window", window, 32 | DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
	level(device, "window", window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
}

static void pump(void)
{
	MSG message;
	for (int turn = 0; turn < 40; ++turn) {
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
			DispatchMessageW(&message);
		Sleep(10);
	}
}

static void press(WORD key, WORD scan, DWORD flags)
{
	INPUT input = {INPUT_KEYBOARD};
	input.ki.wVk = key;
	input.ki.wScan = scan;
	input.ki.dwFlags = flags;
	SendInput(1, &input, sizeof input);
}

static void move(LONG x, LONG y, LONG wheel, DWORD flags)
{
	INPUT input = {INPUT_MOUSE};
	input.mi.dx = x;
	input.mi.dy = y;
	input.mi.mouseData = wheel;
	input.mi.dwFlags = flags;
	SendInput(1, &input, sizeof input);
}

static void data(IDirectInputDevice8W *device, const char *what, DWORD size, DWORD room, BOOL store, DWORD flags)
{
	DIDEVICEOBJECTDATA items[16];
	DWORD count = room;
	memset(items, 0, sizeof items);
	const HRESULT result = GUARD(IDirectInputDevice8_GetDeviceData(device, size, store ? items : NULL, &count, flags));
	note("data %s %d %lx %08lx %ld:", what, room, flags, result, count);
	DWORD before = 0;
	for (DWORD at = 0; store && SUCCEEDED(result) && at < count && at < room; ++at) {
		const DIDEVICEOBJECTDATA *item = (const DIDEVICEOBJECTDATA *)((const BYTE *)items + at * size);
		note(" %d=%ld%s", item->dwOfs, item->dwData, at && item->dwSequence == before ? "=" : at && (LONG)(item->dwSequence - before) <= 0 ? "!" : "");
		before = item->dwSequence;
		if (size == sizeof *item)
			note("%s", item->uAppData == 0 ? "" : item->uAppData == (UINT_PTR)-1 ? "~" : "?");
	}
	note("\n");
}

static void state(IDirectInputDevice8W *device, const char *what, DWORD size)
{
	BYTE bytes[256];
	memset(bytes, 0xcc, sizeof bytes);
	const HRESULT result = GUARD(IDirectInputDevice8_GetDeviceState(device, size, bytes));
	note("state %s %d %08lx:", what, size, result);
	for (DWORD at = 0; at < size && SUCCEEDED(result); ++at)
		if (bytes[at])
			note(" %d=%d", at, bytes[at]);
	note("\n");
}

static void acquire(IDirectInputDevice8W *device, const char *what)
{
	const HRESULT result = GUARD(IDirectInputDevice8_Acquire(device));
	note("acquire %s %08lx\n", what, result);
}

static void unacquire(IDirectInputDevice8W *device, const char *what)
{
	const HRESULT result = GUARD(IDirectInputDevice8_Unacquire(device));
	note("release %s %08lx\n", what, result);
}

static void poll(IDirectInputDevice8W *device, const char *what)
{
	const HRESULT result = GUARD(IDirectInputDevice8_Poll(device));
	note("poll %s %08lx\n", what, result);
}

/* What is typed and moved while the device listens. */
static void hear(IDirectInputDevice8W *device, BOOL mouse)
{
	const DWORD size = mouse ? sizeof(DIMOUSESTATE) : 256, item = sizeof(DIDEVICEOBJECTDATA);
	const HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	HRESULT result = GUARD(IDirectInputDevice8_SetDataFormat(device, mouse ? mouse_format() : &c_dfDIKeyboard));
	note("own format %08lx\n", result);
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, event));
	note("event %08lx\n", result);
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, event));
	note("event again %08lx\n", result);
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, (HANDLE)(ULONG_PTR)0xdead0));
	note("event stray %08lx\n", result);
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, event));
	note("event once more %08lx\n", result);
	state(device, "before", size);
	data(device, "before", item, 16, TRUE, 0);
	poll(device, "before");
	acquire(device, "first");
	acquire(device, "again");
	poll(device, "held");
	data(device, "without a buffer", item, 16, TRUE, 0);
	state(device, "of another size", size - 4);
	state(device, "of a larger size", size == 256 ? 252 : 20);
	set_property(device, "buffer held", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 6, 0);
	set_property(device, "axis mode held", DIPROP_AXISMODE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, DIPROPAXISMODE_ABS, 0);
	formats(device, mouse);
	level(device, "held", window, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, NULL));
	note("event held %08lx\n", result);
	unacquire(device, "first");
	unacquire(device, "again");
	set_property(device, "buffer", DIPROP_BUFFERSIZE, sizeof(DIPROPDWORD), 0, DIPH_DEVICE, 6, 0);
	result = GUARD(IDirectInputDevice8_SetDataFormat(device, mouse ? mouse_format() : &c_dfDIKeyboard));
	note("own format %08lx\n", result);
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, event));
	note("event %08lx\n", result);
	acquire(device, "with a buffer");
	data(device, "of an odd size", item - 4, 16, TRUE, 0);
	data(device, "nothing yet", item, 16, TRUE, 0);
	ResetEvent(event);
	if (mouse) {
		move(5, -3, 0, MOUSEEVENTF_MOVE);
		pump();
		move(0, 0, 0, MOUSEEVENTF_MIDDLEDOWN);
		move(0, 0, 120, MOUSEEVENTF_WHEEL);
	} else {
		press('A', 0x1e, 0);
		pump();
		press('A', 0x1e, KEYEVENTF_KEYUP);
		press(VK_UP, 0x48, KEYEVENTF_EXTENDEDKEY);
	}
	pump();
	note("told %ld\n", WaitForSingleObject(event, 0));
	note("told once %ld\n", WaitForSingleObject(event, 0));
	data(device, "peeked", item, 16, TRUE, DIGDD_PEEK);
	data(device, "counted", item, INFINITE, FALSE, DIGDD_PEEK);
	data(device, "in part", item, 2, TRUE, 0);
	data(device, "rest", item, 16, TRUE, 0);
	data(device, "none left", item, 16, TRUE, 0);
	state(device, "after", size);
	state(device, "after again", size);
	if (mouse) {
		move(0, 0, 0, MOUSEEVENTF_MIDDLEUP);
		for (int turn = 0; turn < 5; ++turn) {
			move(1 + turn, 2, 0, MOUSEEVENTF_MOVE);
			pump();
		}
	} else {
		press(VK_UP, 0x48, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP);
		for (int turn = 0; turn < 4; ++turn) {
			press('B', 0x30, 0);
			press('B', 0x30, KEYEVENTF_KEYUP);
		}
	}
	pump();
	data(device, "too many", item, 16, TRUE, DIGDD_PEEK);
	data(device, "too many read", item, 16, TRUE, 0);
	data(device, "after too many", item, 16, TRUE, 0);
	if (!mouse)
		press('C', 0x2e, 0), press('C', 0x2e, KEYEVENTF_KEYUP);
	else
		move(0, 0, 0, MOUSEEVENTF_MIDDLEDOWN), move(0, 0, 0, MOUSEEVENTF_MIDDLEUP);
	pump();
	data(device, "flushed", item, INFINITE, FALSE, 0);
	data(device, "after the flush", item, 16, TRUE, 0);
	if (!mouse)
		press('C', 0x2e, 0), press('C', 0x2e, KEYEVENTF_KEYUP);
	else
		move(0, 0, 0, MOUSEEVENTF_MIDDLEDOWN), move(0, 0, 0, MOUSEEVENTF_MIDDLEUP);
	pump();
	unacquire(device, "at last");
	data(device, "let go", item, 16, TRUE, 0);
	state(device, "let go", size);
	poll(device, "let go");
	acquire(device, "once more");
	data(device, "from before", item, 16, TRUE, 0);
	unacquire(device, "the end");
	result = GUARD(IDirectInputDevice8_SetEventNotification(device, NULL));
	note("event gone %08lx\n", result);
	CloseHandle(event);
}

static void a_device(void *input, BOOL eighth, BOOL mouse, DWORD version)
{
	IDirectInputDevice8W *device = NULL;
	HRESULT result = GUARD(IDirectInput8_CreateDevice((IDirectInput8W *)input, mouse ? &GUID_SysMouse : &GUID_SysKeyboard, &device, NULL));
	note("%s %08lx\n", mouse ? "mouse" : "keyboard", result);
	if (!device)
		return;
	every_face("device", device);
	for (int turn = 0; turn < 4; ++turn) {
		DIDEVCAPS about;
		memset(&about, 0x11, sizeof about);
		about.dwSize = turn == 0 ? sizeof about : turn == 1 ? sizeof(DIDEVCAPS_DX3) : turn == 2 ? 0 : sizeof about + 4;
		result = GUARD(IDirectInputDevice8_GetCapabilities(device, &about));
		note("abilities %08lx %d flags %lx type %lx %d %d %d force %lx %lx versions %lx %lx %lx\n", result, about.dwSize, about.dwFlags, about.dwDevType, about.dwAxes,
			mouse ? about.dwButtons > 2 : about.dwButtons, about.dwPOVs, about.dwFFSamplePeriod, about.dwFFMinTimeResolution, about.dwFirmwareRevision, about.dwHardwareRevision,
			about.dwFFDriverVersion);
	}
	result = GUARD(IDirectInputDevice8_GetCapabilities(device, NULL));
	note("abilities nowhere %08lx\n", result);
	for (int turn = 0; turn < 3; ++turn) {
		DIDEVICEINSTANCEW about;
		memset(&about, 0, sizeof about);
		about.dwSize = turn == 0 ? sizeof about : turn == 1 ? sizeof(DIDEVICEINSTANCE_DX3W) : 12;
		result = GUARD(IDirectInputDevice8_GetDeviceInfo(device, &about));
		note("info %08lx\n", result);
		if (SUCCEEDED(result))
			tell_device(&about, NULL);
	}
	int count = 0;
	result = GUARD(IDirectInputDevice8_EnumObjects(device, mouse ? tell_object : count_object, mouse ? NULL : (void *)&count, DIDFT_AXIS));
	note("axes %08lx %d\n", result, count);
	static const DWORD kinds[] = {DIDFT_ALL, DIDFT_RELAXIS, DIDFT_ABSAXIS, DIDFT_PSHBUTTON, DIDFT_TGLBUTTON, DIDFT_BUTTON, DIDFT_POV, DIDFT_COLLECTION, DIDFT_NODATA, 0x8000,
		DIDFT_FFACTUATOR, DIDFT_OUTPUT, DIDFT_ALIAS, DIDFT_VENDORDEFINED, DIDFT_ENUMCOLLECTION(1), DIDFT_NOCOLLECTION, 0x20000000};
	for (UINT at = 0; at < ARRAYSIZE(kinds); ++at) {
		count = 0;
		result = GUARD(IDirectInputDevice8_EnumObjects(device, count_object, &count, kinds[at]));
		note("objects of %lx %08lx %d\n", kinds[at], result, mouse && count > 3 ? 4 : count);
	}
	result = GUARD(IDirectInputDevice8_EnumObjects(device, NULL, NULL, 0));
	note("objects to nobody %08lx\n", result);
	if (!mouse) {
		static BYTE there[256];
		char line[140];
		for (int code = 0; code < 256; ++code) {
			DIDEVICEOBJECTINSTANCEW found = {sizeof found};
			there[code] = SUCCEEDED(IDirectInputDevice8_GetObjectInfo(device, &found, DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(code), DIPH_BYID));
		}
		for (int row = 0; row < 4; ++row) {
			for (int at = 0; at < 64; ++at)
				line[at] = there[row * 64 + at] ? '1' : '0';
			line[64] = 0;
			note("keys %s\n", line);
		}
	}
	for (int turn = 0; turn < 2; ++turn) {
		const DWORD size = turn ? sizeof(DIDEVICEOBJECTINSTANCE_DX3W) : sizeof(DIDEVICEOBJECTINSTANCEW);
		object_info(device, size, 0, DIPH_DEVICE, FALSE);
		object_info(device, size, mouse ? 4 : 30, DIPH_BYOFFSET, !mouse);
		object_info(device, size, mouse ? 12 : 200, DIPH_BYOFFSET, TRUE);
		object_info(device, size, mouse ? DIDFT_RELAXIS | DIDFT_MAKEINSTANCE(2) : DIDFT_PSHBUTTON | DIDFT_MAKEINSTANCE(30), DIPH_BYID, !mouse);
		object_info(device, size, DIDFT_POV, DIPH_BYID, FALSE);
		object_info(device, size, mouse ? DIDFT_AXIS : DIDFT_BUTTON | DIDFT_MAKEINSTANCE(30), DIPH_BYID, !mouse);
		object_info(device, size, mouse ? DIDFT_ABSAXIS : DIDFT_TGLBUTTON | DIDFT_MAKEINSTANCE(30), DIPH_BYID, !mouse);
		object_info(device, size, 0x10030, DIPH_BYUSAGE, FALSE);
		object_info(device, size, 5000, DIPH_BYOFFSET, FALSE);
	}
	object_info(device, 20, 0, DIPH_BYOFFSET, FALSE);
	acquire(device, "without a format");
	properties(device, mouse);
	formats(device, mouse);
	object_info(device, sizeof(DIDEVICEOBJECTINSTANCEW), 4, DIPH_BYOFFSET, TRUE);
	object_info(device, sizeof(DIDEVICEOBJECTINSTANCEW), 8, DIPH_BYOFFSET, TRUE);
	result = GUARD(IDirectInputDevice8_SetDataFormat(device, mouse ? mouse_format() : &c_dfDIKeyboard));
	note("own format %08lx\n", result);
	properties(device, mouse);
	acquire(device, "without a level");
	unacquire(device, "without a level");
	levels(device);
	result = GUARD(IDirectInputDevice8_Initialize(device, self, version, &GUID_SysMouse));
	note("begun as mouse %08lx\n", result);
	result = GUARD(IDirectInputDevice8_Initialize(device, NULL, version, &GUID_SysMouse));
	note("begun without program %08lx\n", result);
	result = GUARD(IDirectInputDevice8_Initialize(device, self, 0, &GUID_SysMouse));
	note("begun without version %08lx\n", result);
	result = GUARD(IDirectInputDevice8_Initialize(device, self, version, &GUID_XAxis));
	note("begun as nothing %08lx\n", result);
	if (eighth || version >= 0x500) {
		DWORD answer = 7;
		IDirectInputEffect *effect = (IDirectInputEffect *)1;
		result = GUARD(IDirectInputDevice8_CreateEffect(device, &GUID_ConstantForce, NULL, &effect, NULL));
		note("effect %08lx %d\n", result, effect ? 1 : 0);
		result = GUARD(IDirectInputDevice8_EnumEffects(device, (LPDIENUMEFFECTSCALLBACKW)count_object, &answer, 0));
		note("effects %08lx\n", result);
		DIEFFECTINFOW effect_info = {sizeof effect_info};
		result = GUARD(IDirectInputDevice8_GetEffectInfo(device, &effect_info, &GUID_ConstantForce));
		note("effect info %08lx\n", result);
		result = GUARD(IDirectInputDevice8_GetForceFeedbackState(device, &answer));
		note("force state %08lx %ld\n", result, answer);
		result = GUARD(IDirectInputDevice8_SendForceFeedbackCommand(device, DISFFC_RESET));
		note("force command %08lx\n", result);
		result = GUARD(IDirectInputDevice8_EnumCreatedEffectObjects(device, (LPDIENUMCREATEDEFFECTOBJECTSCALLBACK)count_object, &answer, 0));
		note("effects made %08lx\n", result);
		DIEFFESCAPE escape = {sizeof escape};
		result = GUARD(IDirectInputDevice8_Escape(device, &escape));
		note("escape %08lx\n", result);
		DWORD sent = 0;
		result = GUARD(IDirectInputDevice8_SendDeviceData(device, sizeof(DIDEVICEOBJECTDATA), NULL, &sent, 0));
		note("sent %08lx\n", result);
	}
	hear(device, mouse);
	note("device left %ld\n", drop(device));
}

static void an_input(void *input, BOOL eighth, DWORD version)
{
	IDirectInput8W *const face = input;
	every_face("input", input);
	static const DWORD kinds[] = {0, 1, 2, 3, 4, 5, 6, 0x10, 0x11, 0x12, 0x13, 0x14, 0x1c, 0x1d, 0x102, 0x203, 0x10000};
	HRESULT result;
	for (UINT at = 0; at < ARRAYSIZE(kinds); ++at) {
		result = GUARD(IDirectInput8_EnumDevices(face, kinds[at], tell_device, NULL, DIEDFL_ATTACHEDONLY));
		note("devices of %lx %08lx\n", kinds[at], result);
	}
	static const DWORD flags[] = {0, 2, DIEDFL_FORCEFEEDBACK, DIEDFL_INCLUDEALIASES, DIEDFL_INCLUDEPHANTOMS, DIEDFL_INCLUDEHIDDEN, 0x100000};
	for (UINT at = 0; at < ARRAYSIZE(flags); ++at) {
		result = GUARD(IDirectInput8_EnumDevices(face, 0, tell_device, NULL, flags[at]));
		note("devices with %lx %08lx\n", flags[at], result);
	}
	result = GUARD(IDirectInput8_EnumDevices(face, 0, tell_device, (void *)1, 0));
	note("first device %08lx\n", result);
	result = GUARD(IDirectInput8_EnumDevices(face, 0, NULL, NULL, 0));
	note("devices to nobody %08lx\n", result);
	for (UINT at = 0; at < 8; ++at) {
		void *device = (void *)1;
		result = GUARD(IDirectInput8_GetDeviceStatus(face, things[at].id));
		note("status %s %08lx\n", things[at].name, result);
		result = GUARD(IDirectInput8_CreateDevice(face, things[at].id, (void *)&device, NULL));
		note("device %s %08lx %s\n", things[at].name, result, device ? "some" : "none");
		if (SUCCEEDED(result)) {
			DIDEVICEINSTANCEW about = {sizeof about};
			result = GUARD(IDirectInputDevice8_GetDeviceInfo((IDirectInputDevice8W *)device, &about));
			note("  %08lx", result);
			note(" %s", thing(&about.guidInstance));
			note(" %s", thing(&about.guidProduct));
			note(" %lx", about.dwDevType);
			note("\n");
			drop(device);
		}
	}
	void *device = (void *)1;
	result = GUARD(IDirectInput8_CreateDevice(face, NULL, (void *)&device, NULL));
	note("device of nothing %08lx\n", result);
	result = GUARD(IDirectInput8_CreateDevice(face, &GUID_SysMouse, NULL, NULL));
	note("device nowhere %08lx\n", result);
	device = (void *)1;
	result = GUARD(IDirectInput8_CreateDevice(face, &GUID_SysMouse, (void *)&device, (IUnknown *)face));
	note("device within %08lx %s\n", result, device ? "some" : "none");
	result = GUARD(IDirectInput8_GetDeviceStatus(face, NULL));
	note("status of nothing %08lx\n", result);
	result = GUARD(IDirectInput8_RunControlPanel(face, NULL, 5));
	note("panel %08lx\n", result);
	static const DWORD versions[] = {0, 1, 0x300, 0x301, 0x400, 0x500, 0x501, 0x50a, 0x5b2, 0x600, 0x602, 0x61a, 0x700, 0x701, 0x800, 0x801, 0x900};
	for (UINT at = 0; at < ARRAYSIZE(versions); ++at) {
		result = GUARD(IDirectInput8_Initialize(face, self, versions[at]));
		note("begun %lx %08lx\n", versions[at], result);
	}
	result = GUARD(IDirectInput8_Initialize(face, NULL, version));
	note("begun by nobody %08lx\n", result);
	result = GUARD(IDirectInput8_Initialize(face, self, version));
	note("begun again %08lx\n", result);
	if (eighth || version >= 0x500) {
		GUID found = GUID_XAxis;
		result = GUARD(IDirectInput8_FindDevice(face, &GUID_SysMouse, L"nothing", &found));
		note("found %08lx", result);
		note(" %s", thing(&found));
		note("\n");
		result = GUARD(IDirectInput8_FindDevice(face, NULL, L"nothing", &found));
		note("found by nothing %08lx\n", result);
	}
	if (!eighth && version >= 0x700)
		for (UINT at = 0; at < ARRAYSIZE(faces); ++at) {
			device = (void *)1;
			result = GUARD(IDirectInput7_CreateDeviceEx((IDirectInput7W *)face, &GUID_SysKeyboard, faces[at].id, &device, NULL));
			note("device as %s %08lx %s\n", faces[at].name, result, device ? "some" : "none");
			if (SUCCEEDED(result))
				drop(device);
		}
	a_device(input, eighth, TRUE, version);
	a_device(input, eighth, FALSE, version);
	note("input left %ld\n", drop(input));
}

static void classes(const char *library, class_object get)
{
	static const struct named all[] = {{"input", &CLSID_DirectInput}, {"device", &CLSID_DirectInputDevice}, {"input8", &CLSID_DirectInput8},
		{"device8", &CLSID_DirectInputDevice8}, {"other", &no_id}};
	for (UINT at = 0; at < ARRAYSIZE(all); ++at) {
		IClassFactory *factory = (IClassFactory *)1;
		HRESULT result = GUARD(get(all[at].id, &IID_IClassFactory, (void **)&factory));
		note("%s class %s %08lx %d\n", library, all[at].name, result, factory ? 1 : 0);
		if (FAILED(result))
			continue;
		for (UINT face = 0; face < ARRAYSIZE(faces); ++face) {
			void *made = (void *)1;
			result = GUARD(IClassFactory_CreateInstance(factory, NULL, faces[face].id, &made));
			note("%s of %s as %s %08lx %s\n", library, all[at].name, faces[face].name, result, made ? "some" : "none");
			if (FAILED(result))
				continue;
			if (at == 0 || at == 2) {
				IDirectInput8W *const input = made;
				if (face == 2 || face == 8) {
					IDirectInputDevice8W *device = NULL;
					result = GUARD(IDirectInput8_CreateDevice(input, &GUID_SysMouse, &device, NULL));
					note("  unbegun device %08lx\n", result);
					result = GUARD(IDirectInput8_EnumDevices(input, 0, tell_device, NULL, 0));
					note("  unbegun devices %08lx\n", result);
					result = GUARD(IDirectInput8_GetDeviceStatus(input, &GUID_SysMouse));
					note("  unbegun status %08lx\n", result);
					result = GUARD(IDirectInput8_RunControlPanel(input, NULL, 0x10));
					note("  unbegun panel %08lx\n", result);
					result = GUARD(IDirectInput8_Initialize(input, self, at ? 0x800 : 0x700));
					note("  begun %08lx\n", result);
					result = GUARD(IDirectInput8_CreateDevice(input, &GUID_SysMouse, &device, NULL));
					note("  begun device %08lx\n", result);
					if (device)
						drop(device);
				}
			} else if (face == 10 || face == 16) {
				IDirectInputDevice8W *const device = made;
				DIDEVCAPS about = {sizeof about};
				result = GUARD(IDirectInputDevice8_GetCapabilities(device, &about));
				note("  unbegun abilities %08lx\n", result);
				result = GUARD(IDirectInputDevice8_SetDataFormat(device, &c_dfDIMouse));
				note("  unbegun format %08lx\n", result);
				acquire(device, "unbegun");
				unacquire(device, "unbegun");
				result = GUARD(IDirectInputDevice8_Initialize(device, self, at == 3 ? 0x800 : 0x700, &GUID_SysMouse));
				note("  begun %08lx\n", result);
				result = GUARD(IDirectInputDevice8_GetCapabilities(device, &about));
				note("  begun abilities %08lx %lx\n", result, about.dwDevType);
			}
			note("  left %ld\n", drop(made));
		}
		void *made = (void *)1;
		result = GUARD(IClassFactory_CreateInstance(factory, (IUnknown *)factory, &IID_IUnknown, &made));
		note("%s of %s within %08lx %d\n", library, all[at].name, result, made ? 1 : 0);
		drop(factory);
	}
	IUnknown *found = (IUnknown *)1;
	const HRESULT result = GUARD(get(&CLSID_DirectInput, &IID_IDirectInputA, (void **)&found));
	note("%s class as input %08lx %d\n", library, result, found ? 1 : 0);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	SetUnhandledExceptionFilter(fault);
	CoInitialize(NULL);
	self = GetModuleHandleW(NULL);
	window = CreateWindowExW(0, L"STATIC", L"input", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 10, 10, 200, 200, NULL, NULL, self, NULL);
	child = CreateWindowExW(0, L"STATIC", L"part", WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, window, NULL, self, NULL);
	static int straight[3];
	SystemParametersInfoW(SPI_SETMOUSE, 0, straight, 0);
	pump();
	const HMODULE older = LoadLibraryW(L"dinput.dll"), newer = LoadLibraryW(L"dinput8.dll");
	const create_older ansi = (create_older)GetProcAddress(older, "DirectInputCreateA"), wide = (create_older)GetProcAddress(older, "DirectInputCreateW");
	const create_named named = (create_named)GetProcAddress(older, "DirectInputCreateEx"), eighth = (create_named)GetProcAddress(newer, "DirectInput8Create");
	note("entries %d %d %d %d\n", ansi != NULL, wide != NULL, named != NULL, eighth != NULL);
	static const DWORD versions[] = {0, 1, 0x2ff, 0x300, 0x301, 0x400, 0x500, 0x501, 0x50a, 0x5b2, 0x600, 0x602, 0x61a, 0x700, 0x701, 0x7ff, 0x800, 0x801, 0x900};
	for (UINT at = 0; at < ARRAYSIZE(versions); ++at) {
		void *first = (void *)1, *second = (void *)1, *third = (void *)1, *fourth = (void *)1;
		const HRESULT a = ansi(self, versions[at], &first, NULL), w = wide(self, versions[at], &second, NULL);
		const HRESULT x = named(self, versions[at], &IID_IDirectInput7W, &third, NULL), e = eighth(self, versions[at], &IID_IDirectInput8W, &fourth, NULL);
		note("version %lx %08lx %d %08lx %d %08lx %d %08lx %d\n", versions[at], a, !!first, w, !!second, x, !!third, e, !!fourth);
		if (SUCCEEDED(a)) drop(first);
		if (SUCCEEDED(w)) drop(second);
		if (SUCCEEDED(x)) drop(third);
		if (SUCCEEDED(e)) drop(fourth);
	}
	for (UINT at = 0; at < ARRAYSIZE(faces); ++at) {
		void *third = (void *)1, *fourth = (void *)1;
		const HRESULT x = named(self, 0x700, faces[at].id, &third, NULL), e = eighth(self, 0x800, faces[at].id, &fourth, NULL);
		note("made as %s %08lx %d %08lx %d\n", faces[at].name, x, !!third, e, !!fourth);
		if (SUCCEEDED(x)) drop(third);
		if (SUCCEEDED(e)) drop(fourth);
	}
	void *input = (void *)1;
	HRESULT result = GUARD(wide(NULL, 0x700, &input, NULL));
	note("by nobody %08lx %d\n", result, !!input);
	result = GUARD(wide(self, 0x700, NULL, NULL));
	note("nowhere %08lx\n", result);
	input = (void *)1;
	result = GUARD(wide(self, 0x700, &input, (IUnknown *)&input));
	note("within %08lx %d\n", result, !!input);
	input = (void *)1;
	result = GUARD(eighth(NULL, 0x800, &IID_IDirectInput8W, &input, NULL));
	note("eighth by nobody %08lx %d\n", result, !!input);
	result = GUARD(eighth(self, 0x800, &IID_IDirectInput8W, NULL, NULL));
	note("eighth nowhere %08lx\n", result);
	input = (void *)1;
	result = GUARD(eighth(self, 0x800, &IID_IDirectInput8W, &input, (IUnknown *)&input));
	note("eighth within %08lx %d\n", result, !!input);

	classes("older", (class_object)GetProcAddress(older, "DllGetClassObject"));
	classes("newer", (class_object)GetProcAddress(newer, "DllGetClassObject"));

	input = NULL;
	ansi(self, 0x700, &input, NULL);
	if (input) {
		result = GUARD(IDirectInput_EnumDevices((IDirectInputA *)input, 0, (void *)tell_device_ansi, NULL, 0));
		note("ansi devices %08lx\n", result);
		drop(input);
	}
	static const DWORD tried[] = {0x300, 0x500, 0x700};
	for (UINT at = 0; at < ARRAYSIZE(tried); ++at) {
		input = NULL;
		if (tried[at] == 0x700)
			result = GUARD(named(self, tried[at], &IID_IDirectInput7W, &input, NULL));
		else
			result = GUARD(wide(self, tried[at], &input, NULL));
		note("== version %lx %08lx\n", tried[at], result);
		if (input)
			an_input(input, FALSE, tried[at]);
	}
	input = NULL;
	result = GUARD(eighth(self, 0x800, &IID_IDirectInput8W, &input, NULL));
	note("== version 800 %08lx\n", result);
	if (input)
		an_input(input, TRUE, 0x800);
	measured_end();
}
