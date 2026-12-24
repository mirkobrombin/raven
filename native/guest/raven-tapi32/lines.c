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
