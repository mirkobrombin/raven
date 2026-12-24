/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: how a filter that shows samples waits for their time, and for the end. */
#include "quartz.h"

void open_pacer(pacer *self, filter *owner)
{
	self->owner = owner;
	self->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
	self->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
}

void close_pacer(pacer *self)
{
	CloseHandle(self->wake);
	CloseHandle(self->ready);
}

void begin_pace(pacer *self, pin *input)
{
	input->ended = FALSE;
	self->until = 0;
	if (input->peer)
		ResetEvent(self->ready);
	else
		SetEvent(self->ready);
}

void change_pace(pacer *self) { SetEvent(self->wake); }

void flush_pace(pacer *self, BOOL begins)
{
	if (begins) {
		ResetEvent(self->ready);
		SetEvent(self->wake);
	} else
		self->until = 0;
}

HRESULT settle_pace(pacer *self, DWORD timeout) { return WaitForSingleObject(self->ready, timeout) == WAIT_OBJECT_0 ? S_OK : VFW_S_STATE_INTERMEDIATE; }

HRESULT wait_pace(pacer *self, const pin *input, REFERENCE_TIME time)
{
	filter *const owner = self->owner;
	for (;;) {
		REFERENCE_TIME left = 100000, now;
		if (owner->state == State_Stopped)
			return VFW_E_WRONG_STATE;
		if (input->flushing)
			return S_FALSE;
		if (owner->state == State_Running) {
			IReferenceClock *clock;
			EnterCriticalSection(&owner->lock);
			if ((clock = owner->clock))
				IReferenceClock_AddRef(clock);
			LeaveCriticalSection(&owner->lock);
			if (!clock)
				return S_OK;
			IReferenceClock_GetTime(clock, &now);
			IReferenceClock_Release(clock);
			if ((left = owner->started + time - now) <= 0)
				return S_OK;
		}
		WaitForSingleObject(self->wake, (DWORD)min((left + 9999) / 10000, 100));
	}
}

void end_pace(pacer *self, const pin *input)
{
	SetEvent(self->ready);
	if (wait_pace(self, input, self->until) == S_OK)
		tell_graph(self->owner, EC_COMPLETE, S_OK, (LONG_PTR)&self->owner->face);
}
