/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven tapi32 component: starting and stopping telephony. */
#include "telephony.h"

/* Both kinds of functions have the same failures under numbers of their own. */
#define FAILURE(name) (phones ? (LONG)PHONEERR_##name : (LONG)LINEERR_##name)

enum { APPLICATIONS = 32, FIRST = 0x8000, LOWEST_VERSION = 0x00010003, HIGHEST_VERSION = 0x00030001 };

typedef struct {
	BOOL used, phones;
	/* Signalled when a message waits, which never happens, and when the program stops. */
	HANDLE event;
	BOOL given;
} application;

static application applications[APPLICATIONS];
static CRITICAL_SECTION lock;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		InitializeCriticalSection(&lock);
	}
	return TRUE;
}

BOOL knows_application(DWORD handle, BOOL phones)
{
	const DWORD index = handle - FIRST;
	return index < APPLICATIONS && applications[index].used && applications[index].phones == phones;
}

/* `options` are those of LINEINITIALIZEEXPARAMS, which PHONEINITIALIZEEXPARAMS is laid out like. */
static LONG start(DWORD *out, void *callback, DWORD *devices, DWORD *version, LINEINITIALIZEEXPARAMS *options, BOOL phones)
{
	const DWORD how = options ? options->dwOptions & 3 : LINEINITIALIZEEXOPTION_USEHIDDENWINDOW;
	application *made = NULL;
	DWORD index;
	if (!out || !devices || IsBadWritePtr(out, sizeof *out) || IsBadWritePtr(devices, sizeof *devices))
		return FAILURE(INVALPOINTER);
	if (how == LINEINITIALIZEEXOPTION_USEHIDDENWINDOW && !callback)
		return FAILURE(INVALPOINTER);
	if (options && options->dwTotalSize < sizeof *options)
		return FAILURE(STRUCTURETOOSMALL);
	if (version && (*version < 0x00020000 || !how))
		return !how ? FAILURE(INVALPARAM) : FAILURE(INCOMPATIBLEAPIVERSION);
	EnterCriticalSection(&lock);
	for (index = 0; index < APPLICATIONS && !made; ++index)
		if (!applications[index].used)
			made = applications + index;
	if (made) {
		made->event = CreateEventW(NULL, TRUE, FALSE, NULL);
		made->used = TRUE;
		made->phones = phones;
		made->given = how == LINEINITIALIZEEXOPTION_USEEVENT;
		*out = FIRST + (DWORD)(made - applications);
	}
	LeaveCriticalSection(&lock);
	if (!made)
		return FAILURE(NOMEM);
	*devices = 0;
	if (version)
		*version = HIGHEST_VERSION;
	if (options) {
		options->dwNeededSize = options->dwUsedSize = sizeof *options;
		if (made->given)
			options->Handles.hEvent = made->event;
	}
	return 0;
}

static LONG stop(DWORD handle, BOOL phones)
{
	const BOOL known = knows_application(handle, phones);
	if (known) {
		application *const self = applications + (handle - FIRST);
		EnterCriticalSection(&lock);
		self->used = FALSE;
		/* Whoever waits for a message learns of it; the handle stays, as that thread may still look at it. */
		SetEvent(self->event);
		LeaveCriticalSection(&lock);
	}
	return known ? 0 : FAILURE(INVALAPPHANDLE);
}

static LONG wait_message(DWORD handle, DWORD time, BOOL phones)
{
	if (!knows_application(handle, phones))
		return FAILURE(INVALAPPHANDLE);
	if (WaitForSingleObject(applications[handle - FIRST].event, time) == WAIT_TIMEOUT)
		return FAILURE(OPERATIONFAILED);
	return FAILURE(INVALAPPHANDLE);
}

LONG WINAPI lineInitialize(HLINEAPP *out, HINSTANCE instance, LINECALLBACK callback, LPCSTR name, DWORD *devices)
{
	return start((DWORD *)out, callback, devices, NULL, NULL, FALSE);
}

LONG WINAPI lineInitializeExW(HLINEAPP *out, HINSTANCE instance, LINECALLBACK callback, LPCWSTR name, DWORD *devices, DWORD *version,
	LINEINITIALIZEEXPARAMS *options)
{
	return version ? start((DWORD *)out, callback, devices, version, options, FALSE) : LINEERR_INVALPOINTER;
}

LONG WINAPI lineInitializeExA(HLINEAPP *out, HINSTANCE instance, LINECALLBACK callback, LPCSTR name, DWORD *devices, DWORD *version,
	LINEINITIALIZEEXPARAMS *options)
{
	return lineInitializeExW(out, instance, callback, NULL, devices, version, options);
}

LONG WINAPI lineShutdown(HLINEAPP handle) { return stop((DWORD)(ULONG_PTR)handle, FALSE); }

LONG WINAPI lineGetMessage(HLINEAPP handle, LINEMESSAGE *out, DWORD time) { return wait_message((DWORD)(ULONG_PTR)handle, time, FALSE); }

LONG WINAPI phoneInitialize(HPHONEAPP *out, HINSTANCE instance, PHONECALLBACK callback, LPCSTR name, DWORD *devices)
{
	return start((DWORD *)out, callback, devices, NULL, NULL, TRUE);
}

LONG WINAPI phoneInitializeExW(HPHONEAPP *out, HINSTANCE instance, PHONECALLBACK callback, LPCWSTR name, DWORD *devices, DWORD *version,
	PHONEINITIALIZEEXPARAMS *options)
{
	return version ? start((DWORD *)out, callback, devices, version, (LINEINITIALIZEEXPARAMS *)options, TRUE) : PHONEERR_INVALPOINTER;
}

LONG WINAPI phoneInitializeExA(HPHONEAPP *out, HINSTANCE instance, PHONECALLBACK callback, LPCSTR name, DWORD *devices, DWORD *version,
	PHONEINITIALIZEEXPARAMS *options)
{
	return phoneInitializeExW(out, instance, callback, NULL, devices, version, options);
}

LONG WINAPI phoneShutdown(HPHONEAPP handle) { return stop((DWORD)(ULONG_PTR)handle, TRUE); }

LONG WINAPI phoneGetMessage(HPHONEAPP handle, PHONEMESSAGE *out, DWORD time) { return wait_message((DWORD)(ULONG_PTR)handle, time, TRUE); }

/* No device has a number. */
LONG WINAPI lineNegotiateAPIVersion(HLINEAPP handle, DWORD device, DWORD lowest, DWORD highest, DWORD *version, LINEEXTENSIONID *extension)
{
	return knows_application((DWORD)(ULONG_PTR)handle, FALSE) ? LINEERR_BADDEVICEID : LINEERR_INVALAPPHANDLE;
}

LONG WINAPI phoneNegotiateAPIVersion(HPHONEAPP handle, DWORD device, DWORD lowest, DWORD highest, DWORD *version, PHONEEXTENSIONID *extension)
{
	return knows_application((DWORD)(ULONG_PTR)handle, TRUE) ? PHONEERR_BADDEVICEID : PHONEERR_INVALAPPHANDLE;
}

/* A program that offers to make the calls others ask for gets none: the host makes them. */
LONG WINAPI lineRegisterRequestRecipient(HLINEAPP handle, DWORD registration, DWORD modes, DWORD enable)
{
	return knows_application((DWORD)(ULONG_PTR)handle, FALSE) ? 0 : LINEERR_INVALAPPHANDLE;
}

LONG WINAPI lineGetProviderListW(DWORD version, LINEPROVIDERLIST *out)
{
	const DWORD room = out ? out->dwTotalSize : 0;
	if (!out)
		return LINEERR_INVALPOINTER;
	if (version < LOWEST_VERSION || version > HIGHEST_VERSION)
		return LINEERR_INCOMPATIBLEAPIVERSION;
	if (room < sizeof *out)
		return LINEERR_STRUCTURETOOSMALL;
	ZeroMemory(out, sizeof *out);
	out->dwTotalSize = room;
	out->dwNeededSize = out->dwUsedSize = sizeof *out;
	return 0;
}

LONG WINAPI lineGetProviderListA(DWORD version, LINEPROVIDERLIST *out) { return lineGetProviderListW(version, out); }
