/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* rtworkq.dll: the work queues of Media Foundation by themselves. They are those of mfplat.dll, whose results and callbacks have the same
 * layout and identifiers, so what is asked here goes there. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <stddef.h>

#define EXPORT __declspec(dllexport)

/* What the programs of a platform's events implement; the kind of interface is IUnknown's with three more calls. */
typedef struct platform_events platform_events;
typedef struct {
	HRESULT(WINAPI *query)(platform_events *, REFIID, void **);
	ULONG(WINAPI *add)(platform_events *);
	ULONG(WINAPI *release)(platform_events *);
	HRESULT(WINAPI *initialized)(platform_events *);
	HRESULT(WINAPI *ending)(platform_events *);
	HRESULT(WINAPI *ended)(platform_events *);
} platform_events_calls;
struct platform_events {
	const platform_events_calls *calls;
};

typedef struct listener {
	struct listener *next;
	platform_events *events;
} listener;

static SRWLOCK lock = SRWLOCK_INIT;
static listener *listeners;
static LONG users;

/* ---- the platform ---- */

/* The listeners are told without the lock, on which they may call back. */
static void tell(size_t call)
{
	platform_events *heard[16];
	DWORD count = 0;
	AcquireSRWLockShared(&lock);
	for (const listener *each = listeners; each && count < ARRAYSIZE(heard); each = each->next)
		(heard[count++] = each->events)->calls->add(each->events);
	ReleaseSRWLockShared(&lock);
	for (DWORD at = 0; at < count; ++at) {
		(*(HRESULT(WINAPI *const *)(platform_events *))((const BYTE *)heard[at]->calls + call))(heard[at]);
		heard[at]->calls->release(heard[at]);
	}
}

EXPORT HRESULT WINAPI RtwqStartup(void)
{
	const HRESULT error = MFStartup(MF_VERSION, MFSTARTUP_LITE);
	if (SUCCEEDED(error) && InterlockedIncrement(&users) == 1)
		tell(offsetof(platform_events_calls, initialized));
	return error;
}

/* One more than there were starts does nothing. */
EXPORT HRESULT WINAPI RtwqShutdown(void)
{
	AcquireSRWLockExclusive(&lock);
	const BOOL counted = users > 0, last = users == 1;
	if (counted && !last)
		--users;
	ReleaseSRWLockExclusive(&lock);
	if (!counted)
		return S_OK;
	if (last) {
		tell(offsetof(platform_events_calls, ending));
		InterlockedDecrement(&users);
	}
	const HRESULT error = MFShutdown();
	if (last)
		tell(offsetof(platform_events_calls, ended));
	return error;
}

EXPORT HRESULT WINAPI RtwqLockPlatform(void) { return MFLockPlatform(); }
EXPORT HRESULT WINAPI RtwqUnlockPlatform(void) { return MFUnlockPlatform(); }
