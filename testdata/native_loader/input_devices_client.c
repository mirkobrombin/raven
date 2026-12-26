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
