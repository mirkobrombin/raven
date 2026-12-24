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

static HRESULT WINAPI clock_once(IReferenceClock *self, REFERENCE_TIME base, REFERENCE_TIME after, HEVENT event, DWORD_PTR *cookie)
{
	(void)self;
	return cookie ? advise(base + after, 0, (HANDLE)event, FALSE, cookie) : E_POINTER;
}

static HRESULT WINAPI clock_again(IReferenceClock *self, REFERENCE_TIME start, REFERENCE_TIME period, HSEMAPHORE semaphore, DWORD_PTR *cookie)
{
	(void)self;
	return !cookie ? E_POINTER : period <= 0 ? E_INVALIDARG : advise(start, period, (HANDLE)semaphore, TRUE, cookie);
}

static HRESULT WINAPI clock_stop(IReferenceClock *self, DWORD_PTR cookie)
{
	(void)self;
	if (!cookie)
		return S_FALSE;
	((advice *)cookie)->over = TRUE;
	drop_advice((advice *)cookie);
	return S_OK;
}

static IReferenceClockVtbl clock_table = {clock_query, clock_reference, clock_release, clock_time, clock_once, clock_again, clock_stop};
static IReferenceClock clock = {&clock_table};

IReferenceClock *the_clock(void) { return &clock; }

/* ---- IDirectMusicBuffer ---- */

/* An event in a buffer: its bytes follow, up to a multiple of eight. */
typedef struct {
	DWORD size, group;
	REFERENCE_TIME after;
	DWORD structured, unused;
} packed_event;

typedef struct {
	thing thing;
	DWORD room, used, at;
	REFERENCE_TIME start;
	GUID format;
	BYTE data[];
} buffer;

static buffer *of_buffer(IDirectMusicBuffer *self) { return (buffer *)self; }
static DWORD step_of(DWORD size) { return sizeof(packed_event) + ((size + 7) & ~7u); }

static HRESULT WINAPI buffer_flush(IDirectMusicBuffer *self)
{
	of_buffer(self)->used = of_buffer(self)->at = 0;
	of_buffer(self)->start = 0;
	return S_OK;
}

static HRESULT WINAPI buffer_total(IDirectMusicBuffer *self, REFERENCE_TIME *out)
{
	const buffer *const mine = of_buffer(self);
	DWORD at = 0;
	if (!out)
		return E_POINTER;
	*out = 0;
	while (at < mine->used) {
		const packed_event *const one = (const packed_event *)(mine->data + at);
		*out = max(*out, one->after);
		at += step_of(one->size);
	}
	return S_OK;
}

static HRESULT pack(buffer *mine, REFERENCE_TIME time, DWORD group, const BYTE *data, DWORD size, BOOL structured)
{
	packed_event *const made = (packed_event *)(mine->data + mine->used);
	if (!size)
		return E_INVALIDARG;
	if (size > mine->room || step_of(size) > mine->room - mine->used)
		return DMUS_E_BUFFER_FULL;
	if (!mine->used)
		mine->start = time;
	made->size = size;
	made->group = group;
	made->after = time - mine->start;
	made->structured = structured;
	memcpy(made + 1, data, size);
	mine->used += step_of(size);
	return S_OK;
}

static HRESULT WINAPI buffer_short(IDirectMusicBuffer *self, REFERENCE_TIME time, DWORD group, DWORD message)
{
	const BYTE status = (BYTE)message;
	if (status < 0x80)
		return DMUS_E_INVALID_EVENT;
	return pack(of_buffer(self), time, group, (const BYTE *)&message, status >= 0xc0 && status < 0xe0 ? 2 : status >= 0xf0 ? 1 : 3, TRUE);
}
