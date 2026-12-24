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
