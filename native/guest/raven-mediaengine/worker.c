/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The thread of an engine: it opens the film, moves the player and tells the program, one thing after the other. */
#include "engine.h"

enum { TICK = 250 };

static const GUID by_time;

BOOL ask(engine *self, deed what, DWORD number, DWORD_PTR first, DWORD second)
{
	job *const added = grab(sizeof *added);
	if (!added)
		return FALSE;
	*added = (job){NULL, what, number, first, second};
	EnterCriticalSection(&self->guard);
	if (self->last)
		self->last->next = added;
	else
		self->jobs = added;
	self->last = added;
	LeaveCriticalSection(&self->guard);
	SetEvent(self->bell);
	return TRUE;
}

static BOOL take(engine *self, job *out)
{
	job *first;
	EnterCriticalSection(&self->guard);
	if ((first = self->jobs) && !(self->jobs = first->next))
		self->last = NULL;
	LeaveCriticalSection(&self->guard);
	if (!first)
		return FALSE;
	*out = *first;
	drop(first);
	return TRUE;
}

static void tell(engine *self, DWORD event, DWORD_PTR first, DWORD second)
{
	if (!self->shut)
		IMFMediaEngineNotify_EventNotify(self->callback, event, first, second);
}

static LONGLONG units(double seconds) { return (LONGLONG)(seconds * 10000000.0 + 0.5); }

/* ---- Opening ---- */

typedef struct {
	IMFAsyncCallback face;
	LONG references;
	HANDLE done;
	IMFAsyncResult *result;
} opened;

static HRESULT WINAPI opened_query(IMFAsyncCallback *face, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFAsyncCallback) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(face);
	return S_OK;
}
static ULONG WINAPI opened_reference(IMFAsyncCallback *face) { return InterlockedIncrement(&((opened *)face)->references); }
static ULONG WINAPI opened_release(IMFAsyncCallback *face)
{
	opened *const self = (opened *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	if (self->result)
		IMFAsyncResult_Release(self->result);
	CloseHandle(self->done);
	drop(self);
	return 0;
}
static HRESULT WINAPI opened_parameters(IMFAsyncCallback *face, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }
static HRESULT WINAPI opened_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	opened *const self = (opened *)face;
	IMFAsyncResult_AddRef(self->result = result);
	SetEvent(self->done);
	return S_OK;
}
static IMFAsyncCallbackVtbl opened_table = {opened_query, opened_reference, opened_release, opened_parameters, opened_invoke};
