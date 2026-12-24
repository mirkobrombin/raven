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

static HRESULT WINAPI sink_notify(IMediaEventSink *self, LONG code, LONG_PTR first, LONG_PTR second)
{
	graph *const mine = of_sink(self);
	if (code == EC_COMPLETE) {
		/* The media is over once every filter that shows it says so. */
		const BOOL last = InterlockedIncrement(&mine->complete) >= mine->renderers;
		if (!mine->completes_itself) {
			if (second)
				IUnknown_AddRef((IUnknown *)second);
			return queue(mine, code, first, second);
		}
		if (!last)
			return S_OK;
		end(mine, code);
		return queue(mine, code, S_OK, 0);
	}
	if (code == EC_ERRORABORT || code == EC_USERABORT)
		end(mine, code);
	return queue(mine, code, first, second);
}

static IMediaEventSinkVtbl sink_table = {sink_query, sink_reference, sink_release, sink_notify};

/* ---- IMediaEventEx ---- */

FACE_OF(graph, IMediaEventEx, events, query_graph, reference_graph, release_graph)
NO_DISPATCH(IMediaEventEx, events)

static HRESULT WINAPI events_handle(IMediaEventEx *self, OAEVENT *out) { return out ? (*out = (OAEVENT)of_events(self)->event, S_OK) : E_POINTER; }

static HRESULT WINAPI events_get(IMediaEventEx *self, LONG *code, LONG_PTR *first, LONG_PTR *second, LONG timeout)
{
	graph *const mine = of_events(self);
	notice *taken;
	if (!code || !first || !second)
		return E_POINTER;
	*code = 0;
	*first = *second = 0;
	if (wait_answering(mine->event, timeout) != WAIT_OBJECT_0)
		return E_ABORT;
	EnterCriticalSection(&mine->event_lock);
	if ((taken = mine->first) && !(mine->first = taken->next)) {
		mine->last = NULL;
		ResetEvent(mine->event);
	}
	LeaveCriticalSection(&mine->event_lock);
	if (!taken)
		return E_ABORT;
	*code = taken->code;
	*first = taken->first;
	*second = taken->second;
	LocalFree(taken);
	return S_OK;
}

static HRESULT WINAPI events_wait(IMediaEventEx *self, LONG timeout, LONG *out)
{
	graph *const mine = of_events(self);
	if (!out)
		return E_POINTER;
	*out = 0;
	if (mine->state != State_Running)
		return VFW_E_WRONG_STATE;
	if (wait_answering(mine->over, timeout) != WAIT_OBJECT_0)
		return E_ABORT;
	*out = mine->outcome;
	return S_OK;
}

/* What the graph does itself about an event: only the end of the media is something a program can see to instead. */
static HRESULT handle_itself(graph *self, LONG code, BOOL itself)
{
	if (code != EC_COMPLETE)
		return code == EC_REPAINT || code == EC_CLOCK_CHANGED ? S_OK : S_FALSE;
	self->completes_itself = itself;
	return S_OK;
}

static HRESULT WINAPI events_cancel(IMediaEventEx *self, LONG code) { return handle_itself(of_events(self), code, FALSE); }
static HRESULT WINAPI events_restore(IMediaEventEx *self, LONG code) { return handle_itself(of_events(self), code, TRUE); }

static HRESULT WINAPI events_free(IMediaEventEx *self, LONG code, LONG_PTR first, LONG_PTR second)
{
	(void)self;
	release_parameters(code, first, second);
	return S_OK;
}

static HRESULT WINAPI events_listen(IMediaEventEx *self, OAHWND window, LONG message, LONG_PTR context)
{
	graph *const mine = of_events(self);
	EnterCriticalSection(&mine->event_lock);
	mine->listener = (HWND)window;
	mine->message = message;
	mine->context = context;
	/* What came before is not lost on the window. */
	if (window && mine->first && !mine->silent)
		PostMessageW(mine->listener, message, 0, context);
	LeaveCriticalSection(&mine->event_lock);
	return S_OK;
}

static HRESULT WINAPI events_set_flags(IMediaEventEx *self, LONG flags)
{
	if (flags & ~AM_MEDIAEVENT_NONOTIFY)
		return E_INVALIDARG;
	of_events(self)->silent = flags;
	return S_OK;
}

static HRESULT WINAPI events_flags(IMediaEventEx *self, LONG *out) { return out ? (*out = of_events(self)->silent, S_OK) : E_POINTER; }

static IMediaEventExVtbl events_table = {events_query, events_reference, events_release, events_type_count, events_type, events_names, events_invoke,
	events_handle, events_get, events_wait, events_cancel, events_restore, events_free, events_listen, events_set_flags, events_flags};

void set_event_tables(graph *self)
{
	self->sink.lpVtbl = &sink_table;
	self->events.lpVtbl = &events_table;
}
