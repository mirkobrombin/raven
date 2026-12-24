/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the clock, the buffers of messages and the port that plays them, and the IDirectMusic object that makes them. */
#include "music.h"

/* ---- the clock ---- */

static HRESULT WINAPI clock_query(IReferenceClock *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IReferenceClock) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

/* There is one clock, which is never gone. */
static ULONG WINAPI clock_reference(IReferenceClock *self)
{
	(void)self;
	return 2;
}

static ULONG WINAPI clock_release(IReferenceClock *self)
{
	(void)self;
	return 1;
}

REFERENCE_TIME clock_now(void)
{
	LARGE_INTEGER count, rate;
	QueryPerformanceCounter(&count);
	QueryPerformanceFrequency(&rate);
	return count.QuadPart / rate.QuadPart * SECOND + count.QuadPart % rate.QuadPart * SECOND / rate.QuadPart;
}

static HRESULT WINAPI clock_time(IReferenceClock *self, REFERENCE_TIME *out)
{
	(void)self;
	return out ? (*out = clock_now(), S_OK) : E_POINTER;
}

typedef struct {
	REFERENCE_TIME due, period;
	HANDLE event;
	BOOL semaphore;
	volatile LONG over;
	LONG references;
} advice;

static void drop_advice(advice *self)
{
	if (!InterlockedDecrement(&self->references))
		LocalFree(self);
}

static DWORD WINAPI advise_main(void *parameter)
{
	advice *const self = parameter;
	while (!self->over) {
		const REFERENCE_TIME left = self->due - clock_now();
		if (left > 0) {
			Sleep((DWORD)min(left / 10000 + 1, 50LL));
			continue;
		}
		if (self->semaphore)
			ReleaseSemaphore(self->event, 1, NULL);
		else
			SetEvent(self->event);
		if (!self->period)
			break;
		self->due += self->period;
	}
	drop_advice(self);
	return 0;
}

static HRESULT advise(REFERENCE_TIME due, REFERENCE_TIME period, HANDLE event, BOOL semaphore, DWORD_PTR *cookie)
{
	advice *const made = LocalAlloc(LPTR, sizeof *made);
	HANDLE thread;
	if (!made)
		return E_OUTOFMEMORY;
	made->due = due;
	made->period = period;
	made->event = event;
	made->semaphore = semaphore;
	made->references = 2;
	if (!(thread = CreateThread(NULL, 0, advise_main, made, 0, NULL))) {
		LocalFree(made);
		return E_OUTOFMEMORY;
	}
	CloseHandle(thread);
	*cookie = (DWORD_PTR)made;
	return S_OK;
}
