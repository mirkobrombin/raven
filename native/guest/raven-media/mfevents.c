/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: media events and the queues that hand them out. */
#include "mfplat.h"

/* Events ----------------------------------------------------------------------------------------------------- */

typedef struct {
	IMFMediaEvent face;
	IMFAttributes *attributes;
	LONG references;
	MediaEventType type;
	GUID extended;
	HRESULT status;
	PROPVARIANT value;
} media_event;

FORWARD_ATTRIBUTES(event, IMFMediaEvent, media_event)

static HRESULT WINAPI event_query(IMFMediaEvent *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFAttributes) && !guid_equal(iid, &IID_IMFMediaEvent))
		return E_NOINTERFACE;
	*out = self;
	IMFMediaEvent_AddRef(self);
	return S_OK;
}

static ULONG WINAPI event_reference(IMFMediaEvent *self) { return (ULONG)InterlockedIncrement(&((media_event *)self)->references); }

static ULONG WINAPI event_release(IMFMediaEvent *self)
{
	media_event *event = (media_event *)self;
	const LONG left = InterlockedDecrement(&event->references);
	if (left)
		return (ULONG)left;
	PropVariantClear(&event->value);
	IMFAttributes_Release(event->attributes);
	LocalFree(event);
	return 0;
}

static HRESULT WINAPI event_type(IMFMediaEvent *self, MediaEventType *out)
{
	*out = ((media_event *)self)->type;
	return S_OK;
}

static HRESULT WINAPI event_extended(IMFMediaEvent *self, GUID *out)
{
	*out = ((media_event *)self)->extended;
	return S_OK;
}

static HRESULT WINAPI event_status(IMFMediaEvent *self, HRESULT *out)
{
	*out = ((media_event *)self)->status;
	return S_OK;
}

static HRESULT WINAPI event_value(IMFMediaEvent *self, PROPVARIANT *out) { return PropVariantCopy(out, &((media_event *)self)->value); }

static IMFMediaEventVtbl event_table = {
	event_query, event_reference, event_release, ATTRIBUTE_METHODS(event), event_type, event_extended, event_status, event_value
};

__declspec(dllexport) HRESULT WINAPI MFCreateMediaEvent(MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value, IMFMediaEvent **out)
{
	media_event *event;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(event = LocalAlloc(LPTR, sizeof *event)))
		return E_OUTOFMEMORY;
	status = MFCreateAttributes(&event->attributes, 0);
	if (SUCCEEDED(status) && value && FAILED(status = PropVariantCopy(&event->value, value)))
		IMFAttributes_Release(event->attributes);
	if (FAILED(status)) {
		LocalFree(event);
		return status;
	}
	event->face.lpVtbl = &event_table;
	event->references = 1;
	event->type = type;
	if (extended)
		event->extended = *extended;
	event->status = code;
	*out = &event->face;
	return S_OK;
}

/* Queues ----------------------------------------------------------------------------------------------------- */

typedef struct queued_event {
	struct queued_event *next;
	IMFMediaEvent *event;
} queued_event;

typedef struct {
	IMFMediaEventQueue face;
	LONG references;
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE filled;
	queued_event *first, **last;
	IMFAsyncResult *subscriber; /* who asked for the next event, until they take it */
	BOOL notified, closed;
} event_queue;

static event_queue *queue_of_events(IMFMediaEventQueue *self) { return (event_queue *)self; }

static HRESULT WINAPI queue_query(IMFMediaEventQueue *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFMediaEventQueue))
		return E_NOINTERFACE;
	*out = self;
	IMFMediaEventQueue_AddRef(self);
	return S_OK;
}

static ULONG WINAPI queue_reference(IMFMediaEventQueue *self) { return (ULONG)InterlockedIncrement(&queue_of_events(self)->references); }

static void free_events(queued_event *item)
{
	queued_event *next;
	for (; item; item = next) {
		next = item->next;
		IMFMediaEvent_Release(item->event);
		LocalFree(item);
	}
}

static ULONG WINAPI queue_release(IMFMediaEventQueue *self)
{
	event_queue *queue = queue_of_events(self);
	const LONG left = InterlockedDecrement(&queue->references);
	if (left)
		return (ULONG)left;
	free_events(queue->first);
	if (queue->subscriber)
		IMFAsyncResult_Release(queue->subscriber);
	DeleteCriticalSection(&queue->lock);
	LocalFree(queue);
	return 0;
}

/* With the lock held and an event there. */
static IMFMediaEvent *take_event(event_queue *queue)
{
	queued_event *item = queue->first;
	IMFMediaEvent *event = item->event;
	if (!(queue->first = item->next))
		queue->last = &queue->first;
	LocalFree(item);
	return event;
}

/* With the lock held: the subscriber to tell, once, that it can take an event. The caller tells it after letting the lock go. */
static IMFAsyncResult *subscriber_to_tell(event_queue *queue)
{
	if (!queue->subscriber || queue->notified || (!queue->first && !queue->closed))
		return NULL;
	queue->notified = TRUE;
	IMFAsyncResult_AddRef(queue->subscriber);
	return queue->subscriber;
}

static void tell(IMFAsyncResult *subscriber)
{
	if (!subscriber)
		return;
	MFInvokeCallback(subscriber);
	IMFAsyncResult_Release(subscriber);
}

static HRESULT WINAPI queue_get(IMFMediaEventQueue *self, DWORD flags, IMFMediaEvent **out)
{
	event_queue *queue = queue_of_events(self);
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&queue->lock);
	if (!queue->closed && queue->subscriber)
		status = MF_E_MULTIPLE_SUBSCRIBERS;
	else {
		while (!queue->first && !queue->closed && !(flags & MF_EVENT_FLAG_NO_WAIT))
			SleepConditionVariableCS(&queue->filled, &queue->lock, INFINITE);
		if (queue->closed)
			status = MF_E_SHUTDOWN;
		else if (queue->first)
			*out = take_event(queue);
		else
			status = MF_E_NO_EVENTS_AVAILABLE;
	}
	LeaveCriticalSection(&queue->lock);
	return status;
}

static HRESULT WINAPI queue_begin(IMFMediaEventQueue *self, IMFAsyncCallback *callback, IUnknown *state)
{
	event_queue *queue = queue_of_events(self);
	IMFAsyncResult *told = NULL;
	HRESULT status;
	if (!callback)
		return E_INVALIDARG;
	EnterCriticalSection(&queue->lock);
	if (queue->closed)
		status = MF_E_SHUTDOWN;
	else if (queue->subscriber) {
		if (((MFASYNCRESULT *)queue->subscriber)->pCallback != callback)
			status = MF_E_MULTIPLE_SUBSCRIBERS;
		else
			status = IMFAsyncResult_GetStateNoAddRef(queue->subscriber) == state ? MF_S_MULTIPLE_BEGIN : MF_E_MULTIPLE_BEGIN;
	} else if (SUCCEEDED(status = MFCreateAsyncResult(NULL, callback, state, &queue->subscriber))) {
		queue->notified = FALSE;
		told = subscriber_to_tell(queue);
	}
	LeaveCriticalSection(&queue->lock);
	tell(told);
	return status;
}

static HRESULT WINAPI queue_end(IMFMediaEventQueue *self, IMFAsyncResult *result, IMFMediaEvent **out)
{
	event_queue *queue = queue_of_events(self);
	IMFAsyncResult *done = NULL;
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&queue->lock);
	if (queue->closed)
		status = MF_E_SHUTDOWN;
	else if (!result || result != queue->subscriber || !queue->first)
		status = E_FAIL;
	else {
		*out = take_event(queue);
		done = queue->subscriber;
		queue->subscriber = NULL;
	}
	LeaveCriticalSection(&queue->lock);
	if (done)
		IMFAsyncResult_Release(done);
	return status;
}

static HRESULT WINAPI queue_put(IMFMediaEventQueue *self, IMFMediaEvent *event)
{
	event_queue *queue = queue_of_events(self);
	IMFAsyncResult *told = NULL;
	queued_event *item;
	HRESULT status = S_OK;
	if (!event)
		return E_POINTER;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	item->event = event;
	EnterCriticalSection(&queue->lock);
	if (queue->closed)
		status = MF_E_SHUTDOWN;
	else {
		IMFMediaEvent_AddRef(event);
		*queue->last = item;
		queue->last = &item->next;
		told = subscriber_to_tell(queue);
	}
	LeaveCriticalSection(&queue->lock);
	WakeConditionVariable(&queue->filled);
	tell(told);
	if (FAILED(status))
		LocalFree(item);
	return status;
}

static HRESULT WINAPI queue_put_value(IMFMediaEventQueue *self, MediaEventType type, REFGUID extended, HRESULT code, const PROPVARIANT *value)
{
	IMFMediaEvent *event;
	HRESULT status = MFCreateMediaEvent(type, extended, code, value, &event);
	if (FAILED(status))
		return status;
	status = IMFMediaEventQueue_QueueEvent(self, event);
	IMFMediaEvent_Release(event);
	return status;
}

static HRESULT WINAPI queue_put_unknown(IMFMediaEventQueue *self, MediaEventType type, REFGUID extended, HRESULT code, IUnknown *object)
{
	PROPVARIANT value;
	PropVariantInit(&value);
	value.vt = VT_UNKNOWN;
	value.punkVal = object;
	return queue_put_value(self, type, extended, code, &value);
}

/* Whoever waits for an event learns there will be none. */
static HRESULT WINAPI queue_shutdown(IMFMediaEventQueue *self)
{
	event_queue *queue = queue_of_events(self);
	IMFAsyncResult *told;
	queued_event *events;
	EnterCriticalSection(&queue->lock);
	if (queue->closed) {
		LeaveCriticalSection(&queue->lock);
		return MF_E_SHUTDOWN;
	}
	queue->closed = TRUE;
	told = subscriber_to_tell(queue);
	events = queue->first;
	queue->first = NULL;
	queue->last = &queue->first;
	LeaveCriticalSection(&queue->lock);
	WakeAllConditionVariable(&queue->filled);
	free_events(events);
	tell(told);
	return S_OK;
}

static IMFMediaEventQueueVtbl queue_table = {
	queue_query, queue_reference, queue_release, queue_get, queue_begin, queue_end, queue_put, queue_put_value, queue_put_unknown, queue_shutdown
};

__declspec(dllexport) HRESULT WINAPI MFCreateEventQueue(IMFMediaEventQueue **out)
{
	event_queue *queue;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(queue = LocalAlloc(LPTR, sizeof *queue)))
		return E_OUTOFMEMORY;
	queue->face.lpVtbl = &queue_table;
	queue->references = 1;
	queue->last = &queue->first;
	InitializeCriticalSection(&queue->lock);
	InitializeConditionVariable(&queue->filled);
	*out = &queue->face;
	return S_OK;
}
