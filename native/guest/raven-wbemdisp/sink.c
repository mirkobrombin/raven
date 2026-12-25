/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wbemdisp component: the object scripts hear the answers of their calls from. What it has to tell waits in a queue: on a thread with
 * messages it is told when the thread next takes them, and on any other at once. */
#include "wbemdisp.h"
#include "../raven-dual/events.h"

enum { OBJECT_READY = 1, COMPLETED, PROGRESS, OBJECT_PUT };
enum { TELL = WM_APP, WATCH_TIMER = 1, WATCH_PERIOD = 100 };

typedef struct news news;
struct news {
	news *next;
	DISPID what;
	HRESULT status;
	IDispatch *object, *context;
};

typedef struct {
	IDispatch *events, *context;
	BOOL stopped;
} watching;

typedef struct {
	thing base;
	event_part events;
	/* Where a thread with messages is told; without one, calls are made at once and events are awaited on threads. */
	HWND window;
	CRITICAL_SECTION lock;
	news *first, *last;
	watching *watched[32];
} sink;

static const event_name sink_events_names[] = {{L"OnObjectReady", OBJECT_READY, 2}, {L"OnCompleted", COMPLETED, 3}, {L"OnProgress", PROGRESS, 4},
	{L"OnObjectPut", OBJECT_PUT, 2}};
static const event_kind sink_events_kind = {&DIID_ISWbemSinkEvents, sink_events_names, ARRAYSIZE(sink_events_names)};

static void set_object(VARIANT *value, IDispatch *object)
{
	V_VT(value) = VT_DISPATCH;
	V_DISPATCH(value) = object;
}

static void tell_one(sink *self, const news *one)
{
	VARIANT values[3];
	int count = 0;
	if (one->what == COMPLETED) {
		V_VT(&values[count]) = VT_I4;
		V_I4(&values[count++]) = one->status;
	}
	set_object(&values[count++], one->object);
	set_object(&values[count++], one->context);
	events_tell_all(&self->events, one->what, values, count);
}

/* Tells all that waits, one after the other also when a listener makes more of it. */
static void tell_waiting(sink *self)
{
	for (;;) {
		news *one;
		EnterCriticalSection(&self->lock);
		if ((one = self->first) && !(self->first = one->next))
			self->last = NULL;
		LeaveCriticalSection(&self->lock);
		if (!one)
			return;
		tell_one(self, one);
		if (one->object)
			IDispatch_Release(one->object);
		if (one->context)
			IDispatch_Release(one->context);
		release_memory(one);
		thing_Release(self);
	}
}

static void put_news(sink *self, DISPID what, HRESULT status, IDispatch *object, IDispatch *context)
{
	news *const one = allocate(sizeof *one);
	if (!one)
		return;
	one->what = what;
	one->status = status;
	if ((one->object = object))
		IDispatch_AddRef(object);
	if ((one->context = context))
		IDispatch_AddRef(context);
	/* A sink the script has let go of still tells what it was given. */
	thing_AddRef(self);
	EnterCriticalSection(&self->lock);
	if (self->last)
		self->last->next = one;
	else
		self->first = one;
	self->last = one;
	LeaveCriticalSection(&self->lock);
	if (self->window)
		PostMessageW(self->window, TELL, 0, 0);
	else
		tell_waiting(self);
}

/* ---- events awaited ---- */

static HRESULT next_event(watching *one, LONG timeout, IDispatch **out)
{
	return ISWbemEventSource_NextEvent((ISWbemEventSource *)one->events, timeout, (ISWbemObject **)out);
}

static void watch_free(sink *self, watching *one)
{
	IDispatch_Release(one->events);
	if (one->context)
		IDispatch_Release(one->context);
	release_memory(one);
	thing_Release(self);
}

/* Takes the events that have come; tells whether the watch goes on. */
static BOOL take_events(sink *self, watching *one, LONG timeout)
{
	IDispatch *object;
	HRESULT status = S_OK;
	while (!one->stopped && SUCCEEDED(status = next_event(one, timeout, &object))) {
		put_news(self, OBJECT_READY, S_OK, object, one->context);
		IDispatch_Release(object);
	}
	SetErrorInfo(0, NULL);
	if (one->stopped)
		put_news(self, COMPLETED, wbemErrCallCancelled, NULL, one->context);
	else if (status != (HRESULT)wbemErrTimedout)
		put_news(self, COMPLETED, status, NULL, one->context);
	else
		return TRUE;
	return FALSE;
}

static void look_at_all(sink *self)
{
	int index, left = 0;
	for (index = 0; index < (int)ARRAYSIZE(self->watched); ++index) {
		watching *const one = self->watched[index];
		if (!one)
			continue;
		if (take_events(self, one, 0)) {
			++left;
		} else {
			self->watched[index] = NULL;
			watch_free(self, one);
		}
	}
	if (!left)
		KillTimer(self->window, WATCH_TIMER);
}

typedef struct {
	sink *self;
	int index;
} awaited;

static DWORD WINAPI wait_for_events(void *argument)
{
	awaited *const given = argument;
	sink *const self = given->self;
	watching *const one = self->watched[given->index];
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	while (take_events(self, one, WATCH_PERIOD))
		;
	EnterCriticalSection(&self->lock);
	self->watched[given->index] = NULL;
	LeaveCriticalSection(&self->lock);
	watch_free(self, one);
	release_memory(given);
	CoUninitialize();
	return 0;
}

static LRESULT CALLBACK sink_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	sink *const self = (sink *)GetWindowLongPtrW(window, GWLP_USERDATA);
	if (self && (message == TELL || message == WM_TIMER)) {
		thing_AddRef(self);
		if (message == WM_TIMER)
			look_at_all(self);
		tell_waiting(self);
		thing_Release(self);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* ---- what the calls give ---- */

static sink *sink_of(IDispatch *face)
{
	sink *found = NULL;
	return face && SUCCEEDED(IDispatch_QueryInterface(face, &IID_ISWbemSink, (void **)&found)) ? found : NULL;
}

static HRESULT give(IDispatch *face, DISPID what, HRESULT status, IDispatch *object, IDispatch *context)
{
	sink *const self = sink_of(face);
	if (!self)
		return tell(WBEM_E_INVALID_PARAMETER);
	put_news(self, what, status, object, context);
	thing_Release(self);
	return S_OK;
}

HRESULT sink_object(IDispatch *face, IDispatch *object, IDispatch *context) { return give(face, OBJECT_READY, S_OK, object, context); }
HRESULT sink_path(IDispatch *face, IDispatch *path, IDispatch *context) { return give(face, OBJECT_PUT, S_OK, path, context); }

HRESULT sink_done(IDispatch *face, HRESULT status, IDispatch *context)
{
	/* The failure is told to the sink, not to the one who called. */
	SetErrorInfo(0, NULL);
	return give(face, COMPLETED, status, NULL, context);
}

HRESULT sink_list(IDispatch *face, HRESULT status, IDispatch *set, IDispatch *context)
{
	IDispatch *object;
	LONG count = 0;
	int index;
	if (SUCCEEDED(status) && SUCCEEDED(status = ISWbemObjectSet_get_Count((ISWbemObjectSet *)set, &count)))
		for (index = 0; index < count && (object = set_at(set, index)); ++index) {
			sink_object(face, object, context);
			IDispatch_Release(object);
		}
	if (set)
		IDispatch_Release(set);
	return sink_done(face, status, context);
}

HRESULT sink_events(IDispatch *face, IDispatch *events, IDispatch *context)
{
	sink *const self = sink_of(face);
	watching *one = allocate(sizeof *one);
	awaited *given;
	HANDLE thread;
	int index;
	if (!self || !one) {
		release_memory(one);
		if (self)
			thing_Release(self);
		return self ? E_OUTOFMEMORY : tell(WBEM_E_INVALID_PARAMETER);
	}
	one->events = events;
	IDispatch_AddRef(events);
	if ((one->context = context))
		IDispatch_AddRef(context);
	EnterCriticalSection(&self->lock);
	for (index = 0; index < (int)ARRAYSIZE(self->watched) && self->watched[index]; ++index)
		;
	if (index < (int)ARRAYSIZE(self->watched))
		self->watched[index] = one;
	LeaveCriticalSection(&self->lock);
	/* The watch keeps the reference to the sink from here on. */
	if (index == (int)ARRAYSIZE(self->watched)) {
		watch_free(self, one);
		return tell(WBEM_E_OUT_OF_MEMORY);
	}
	if (self->window)
		return SetTimer(self->window, WATCH_TIMER, WATCH_PERIOD, NULL) ? S_OK : E_FAIL;
	if ((given = allocate(sizeof *given))) {
		given->self = self;
		given->index = index;
		if ((thread = CreateThread(NULL, 0, wait_for_events, given, 0, NULL))) {
			CloseHandle(thread);
			return S_OK;
		}
		release_memory(given);
	}
	self->watched[index] = NULL;
	watch_free(self, one);
	return E_OUTOFMEMORY;
}

/* ---- the object ---- */

static HRESULT WINAPI sink_Cancel(sink *self)
{
	int index;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < (int)ARRAYSIZE(self->watched); ++index)
		if (self->watched[index])
			self->watched[index]->stopped = TRUE;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static const void *const sink_methods[] = {BASE, sink_Cancel};
static const member sink_members[] = {{L"Cancel", 7, METHOD, "", 0, 0, 1}};

static void sink_end(thing *face)
{
	sink *const self = (sink *)face;
	if (self->window)
		DestroyWindow(self->window);
	events_end(&self->events);
	DeleteCriticalSection(&self->lock);
}

static HRESULT sink_more(thing *face, REFIID riid, void **out) { return events_more(&((sink *)face)->events, riid, out); }

static const thing_kind sink_kind = KIND(SWbemSink, sink_members, sink_end, sink_more, NULL);

HRESULT sink_create(IDispatch **out)
{
	WNDCLASSW class = {.lpfnWndProc = sink_window, .hInstance = GetModuleHandleW(L"wbemdisp.dll"), .lpszClassName = L"RavenWbemSink"};
	APTTYPE apartment;
	APTTYPEQUALIFIER more;
	sink *const made = thing_new(sizeof *made, sink_methods, &sink_kind);
	*out = (IDispatch *)made;
	if (!made)
		return E_OUTOFMEMORY;
	InitializeCriticalSection(&made->lock);
	events_start(&made->events, made, &sink_events_kind);
	if (SUCCEEDED(CoGetApartmentType(&apartment, &more)) && (apartment == APTTYPE_STA || apartment == APTTYPE_MAINSTA)) {
		RegisterClassW(&class);
		made->window = CreateWindowExW(0, class.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, class.hInstance, NULL);
		if (made->window)
			SetWindowLongPtrW(made->window, GWLP_USERDATA, (LONG_PTR)made);
	}
	return S_OK;
}
