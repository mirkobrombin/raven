/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what every filter does. */
#include "quartz.h"

HRESULT list_pins(filter *owner, IEnumPins **out);

ULONG reference_filter(filter *self) { return InterlockedIncrement(&self->references); }

ULONG release_filter(filter *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	pin *old;
	if (left)
		return left;
	/* The parts of the filter may still take and drop references while it goes. */
	self->references = 1 << 30;
	if (self->class->destroy)
		self->class->destroy(self);
	remove_pins(self, 0);
	for (; (old = self->retired); LocalFree(old))
		self->retired = old->retired;
	LocalFree(self->pins);
	if (self->clock)
		IReferenceClock_Release(self->clock);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

HRESULT query_filter(filter *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IPersist) && !same(iid, &IID_IMediaFilter) && !same(iid, &IID_IBaseFilter))
		return self->class->query ? self->class->query(self, iid, out) : E_NOINTERFACE;
	*out = &self->face;
	reference_filter(self);
	return S_OK;
}

FACE_OF(filter, IBaseFilter, face, query_filter, reference_filter, release_filter)

static HRESULT WINAPI face_class(IBaseFilter *self, CLSID *out) { return out ? (*out = of_face(self)->identity, S_OK) : E_POINTER; }

static HRESULT do_step(filter *self, HRESULT (*step)(filter *), FILTER_STATE after)
{
	const HRESULT status = step ? step(self) : S_OK;
	if (SUCCEEDED(status))
		InterlockedExchange(&self->state, after);
	return status;
}

/* The filter counts as stopped before its threads end, so what they still deliver to it is turned away. */
static HRESULT WINAPI face_stop(IBaseFilter *self)
{
	filter *const mine = of_face(self);
	if (mine->state == State_Stopped)
		return S_OK;
	InterlockedExchange(&mine->state, State_Stopped);
	return mine->class->stop ? mine->class->stop(mine) : S_OK;
}

/* And as paused before its threads start, as the first samples may come at once. */
static HRESULT WINAPI face_pause(IBaseFilter *self)
{
	filter *const mine = of_face(self);
	HRESULT status = S_OK;
	if (mine->state == State_Running)
		status = do_step(mine, mine->class->hold, State_Paused);
	else if (mine->state == State_Stopped) {
		InterlockedExchange(&mine->state, State_Paused);
		if (mine->class->pause && FAILED(status = mine->class->pause(mine)))
			InterlockedExchange(&mine->state, State_Stopped);
	}
	return FAILED(status) || !mine->class->settled ? status : mine->class->settled(mine, 0) == S_OK ? S_OK : S_FALSE;
}

static HRESULT WINAPI face_run(IBaseFilter *self, REFERENCE_TIME start)
{
	filter *const mine = of_face(self);
	HRESULT status = S_OK;
	if (mine->state == State_Running)
		return S_OK;
	if (mine->state == State_Stopped && FAILED(status = IBaseFilter_Pause(self)))
		return status;
	mine->started = start;
	if (mine->class->run && FAILED(status = mine->class->run(mine, start)))
		return status;
	InterlockedExchange(&mine->state, State_Running);
	return S_OK;
}
