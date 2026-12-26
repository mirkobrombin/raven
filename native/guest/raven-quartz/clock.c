/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the system clock, and the alarms of every clock. */
#include "quartz.h"

struct alarm {
	alarm *next;
	REFERENCE_TIME time, period;
	HANDLE handle;
};

REFERENCE_TIME system_time(void)
{
	static LARGE_INTEGER frequency;
	LARGE_INTEGER now;
	if (!frequency.QuadPart)
		QueryPerformanceFrequency(&frequency);
	QueryPerformanceCounter(&now);
	return now.QuadPart / frequency.QuadPart * 10000000 + now.QuadPart % frequency.QuadPart * 10000000 / frequency.QuadPart;
}

/* ---- alarms ---- */

/* Sets off what is due, and says how many milliseconds the next one has. */
static DWORD ring(alarms *self)
{
	const REFERENCE_TIME now = self->now(self->owner);
	REFERENCE_TIME next = MAXLONGLONG;
	alarm **place = &self->first;
	while (*place) {
		alarm *const one = *place;
		if (one->time <= now && !one->period) {
			SetEvent(one->handle);
			*place = one->next;
			LocalFree(one);
			continue;
		}
		if (one->time <= now) {
			const LONGLONG passed = (now - one->time) / one->period + 1;
			ReleaseSemaphore(one->handle, passed > MAXLONG ? MAXLONG : (LONG)passed, NULL);
			one->time += passed * one->period;
		}
		next = min(next, one->time);
		place = &one->next;
	}
	return next == MAXLONGLONG ? INFINITE : (DWORD)min((next - now + 9999) / 10000, 1000);
}

static DWORD WINAPI watch(void *argument)
{
	alarms *const self = argument;
	for (;;) {
		DWORD wait;
		EnterCriticalSection(&self->lock);
		wait = self->leaving ? 0 : ring(self);
		LeaveCriticalSection(&self->lock);
		if (self->leaving)
			return 0;
		WaitForSingleObject(self->news, wait);
	}
}

void open_alarms(alarms *self, REFERENCE_TIME (*now)(void *owner), void *owner)
{
	memset(self, 0, sizeof *self);
	self->now = now;
	self->owner = owner;
	InitializeCriticalSection(&self->lock);
}

void close_alarms(alarms *self)
{
	self->leaving = TRUE;
	if (self->thread) {
		SetEvent(self->news);
		WaitForSingleObject(self->thread, INFINITE);
		CloseHandle(self->thread);
	}
	if (self->news)
		CloseHandle(self->news);
	while (self->first) {
		alarm *const old = self->first;
		self->first = old->next;
		LocalFree(old);
	}
	DeleteCriticalSection(&self->lock);
}

HRESULT add_alarm(alarms *self, REFERENCE_TIME time, REFERENCE_TIME period, HANDLE handle, DWORD_PTR *cookie)
{
	alarm *made;
	if (!cookie)
		return E_POINTER;
	*cookie = 0;
	if (time < 0 || period < 0)
		return E_INVALIDARG;
	if (!(made = LocalAlloc(LPTR, sizeof *made)))
		return E_OUTOFMEMORY;
	made->time = time;
	made->period = period;
	made->handle = handle;
	EnterCriticalSection(&self->lock);
	if (!self->news)
		self->news = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (self->news && !self->thread)
		self->thread = CreateThread(NULL, 0, watch, self, 0, NULL);
	if (self->thread) {
		made->next = self->first;
		self->first = made;
		*cookie = (DWORD_PTR)made;
	}
	LeaveCriticalSection(&self->lock);
	if (!*cookie) {
		LocalFree(made);
		return E_OUTOFMEMORY;
	}
	SetEvent(self->news);
	return S_OK;
}

HRESULT remove_alarm(alarms *self, DWORD_PTR cookie)
{
	alarm **place, *found;
	EnterCriticalSection(&self->lock);
	for (place = &self->first; *place && (DWORD_PTR)*place != cookie; place = &(*place)->next)
		;
	if ((found = *place)) {
		*place = found->next;
		LocalFree(found);
	}
	LeaveCriticalSection(&self->lock);
	return found ? S_OK : S_FALSE;
}

/* ---- the system clock ---- */

typedef struct {
	IReferenceClock face;
	joint joint;
	alarms alarms;
} system_clock;

static HRESULT query_clock(system_clock *self, REFIID iid, void **out) { return query_joint(&self->joint, iid, out); }
static ULONG reference_clock(system_clock *self) { return reference_joint(&self->joint); }
static ULONG release_clock(system_clock *self) { return release_joint(&self->joint); }

static HRESULT find_in_clock(void *owner, REFIID iid, void **out)
{
	system_clock *const mine = owner;
	if (!same(iid, &IID_IReferenceClock))
		return E_NOINTERFACE;
	*out = &mine->face;
	return reference_clock(mine), S_OK;
}

static void destroy_clock(void *owner)
{
	close_alarms(&((system_clock *)owner)->alarms);
	LocalFree(owner);
}

FACE_OF(system_clock, IReferenceClock, face, query_clock, reference_clock, release_clock)

static HRESULT WINAPI face_time(IReferenceClock *self, REFERENCE_TIME *out)
{
	(void)self;
	return out ? (*out = system_time(), S_OK) : E_POINTER;
}

static HRESULT WINAPI face_advise(IReferenceClock *self, REFERENCE_TIME base, REFERENCE_TIME stream, HEVENT event, DWORD_PTR *cookie)
{
	return add_alarm(&of_face(self)->alarms, base + stream, 0, (HANDLE)event, cookie);
}

static HRESULT WINAPI face_periodic(IReferenceClock *self, REFERENCE_TIME start, REFERENCE_TIME period, HSEMAPHORE semaphore, DWORD_PTR *cookie)
{
	return period > 0 ? add_alarm(&of_face(self)->alarms, start, period, (HANDLE)semaphore, cookie) : E_INVALIDARG;
}

static HRESULT WINAPI face_unadvise(IReferenceClock *self, DWORD_PTR cookie) { return remove_alarm(&of_face(self)->alarms, cookie); }

static IReferenceClockVtbl face_table = {face_query, face_reference, face_release, face_time, face_advise, face_periodic, face_unadvise};

static REFERENCE_TIME now(void *owner)
{
	(void)owner;
	return system_time();
}

HRESULT make_system_clock(IUnknown *outer, REFIID iid, void **out)
{
	system_clock *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	open_joint(&made->joint, made, outer, find_in_clock, destroy_clock);
	open_alarms(&made->alarms, now, made);
	return hand_out(&made->joint, iid, out);
}
