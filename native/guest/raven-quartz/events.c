/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the events of a filter graph. */
#include "graph.h"

/* ---- the queue ---- */

static void release_parameters(LONG code, LONG_PTR first, LONG_PTR second)
{
	if (code == EC_STATUS || code == EC_OLE_EVENT) {
		SysFreeString((BSTR)first);
		SysFreeString((BSTR)second);
	} else if (code == EC_COMPLETE && second)
		IUnknown_Release((IUnknown *)second);
}

static void drop(graph *self, BOOL all, LONG code)
{
	notice **at, *old, *dropped = NULL;
	EnterCriticalSection(&self->event_lock);
	self->last = NULL;
	for (at = &self->first; (old = *at);)
		if (all || old->code == code) {
			*at = old->next;
			old->next = dropped;
			dropped = old;
		} else {
			self->last = old;
			at = &old->next;
		}
	if (!self->first)
		ResetEvent(self->event);
	LeaveCriticalSection(&self->event_lock);
	while ((old = dropped)) {
		dropped = old->next;
		release_parameters(old->code, old->first, old->second);
		LocalFree(old);
	}
}

void drop_events(graph *self) { drop(self, TRUE, 0); }

void forget_end(graph *self)
{
	InterlockedExchange(&self->complete, 0);
	self->outcome = 0;
	ResetEvent(self->over);
	drop(self, FALSE, EC_COMPLETE);
}

static HRESULT queue(graph *self, LONG code, LONG_PTR first, LONG_PTR second)
{
	notice *const made = LocalAlloc(LMEM_FIXED, sizeof *made);
	HWND listener;
	if (!made)
		return E_OUTOFMEMORY;
	*made = (notice){NULL, code, first, second};
	EnterCriticalSection(&self->event_lock);
	if (self->last)
		self->last->next = made;
	else
		self->first = made;
	self->last = made;
	SetEvent(self->event);
	listener = self->silent ? NULL : self->listener;
	if (listener)
		PostMessageW(listener, self->message, 0, self->context);
	LeaveCriticalSection(&self->event_lock);
	return S_OK;
}

static void end(graph *self, LONG code)
{
	self->outcome = code;
	SetEvent(self->over);
}

/* ---- IMediaEventSink ---- */

FACE_OF(graph, IMediaEventSink, sink, query_graph, reference_graph, release_graph)
