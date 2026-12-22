/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: asynchronous results and the work queues their callbacks run on. */
#include "mfplat.h"

/* Results ---------------------------------------------------------------------------------------------------- */

typedef struct {
	MFASYNCRESULT face; /* the layout programs read the callback and the event from */
	LONG references;
	IUnknown *object, *state;
} async_result;

static HRESULT WINAPI result_query(IMFAsyncResult *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!guid_equal(iid, &IID_IUnknown) && !guid_equal(iid, &IID_IMFAsyncResult))
		return E_NOINTERFACE;
	*out = self;
	IMFAsyncResult_AddRef(self);
	return S_OK;
}

static ULONG WINAPI result_reference(IMFAsyncResult *self) { return (ULONG)InterlockedIncrement(&((async_result *)self)->references); }

static ULONG WINAPI result_release(IMFAsyncResult *self)
{
	async_result *result = (async_result *)self;
	const LONG left = InterlockedDecrement(&result->references);
	if (left)
		return (ULONG)left;
	if (result->face.pCallback)
		IMFAsyncCallback_Release(result->face.pCallback);
	if (result->object)
		IUnknown_Release(result->object);
	if (result->state)
		IUnknown_Release(result->state);
	if (result->face.hEvent)
		CloseHandle(result->face.hEvent);
	LocalFree(result);
	return 0;
}

static HRESULT give(IUnknown *from, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	*out = from;
	if (!from)
		return E_POINTER;
	IUnknown_AddRef(from);
	return S_OK;
}

static HRESULT WINAPI result_state(IMFAsyncResult *self, IUnknown **out) { return give(((async_result *)self)->state, out); }
static HRESULT WINAPI result_object(IMFAsyncResult *self, IUnknown **out) { return give(((async_result *)self)->object, out); }
static HRESULT WINAPI result_status(IMFAsyncResult *self) { return ((async_result *)self)->face.hrStatusResult; }
static IUnknown *WINAPI result_state_borrowed(IMFAsyncResult *self) { return ((async_result *)self)->state; }

static HRESULT WINAPI result_set_status(IMFAsyncResult *self, HRESULT status)
{
	((async_result *)self)->face.hrStatusResult = status;
	return S_OK;
}

static IMFAsyncResultVtbl result_table = {
	result_query, result_reference, result_release, result_state, result_status, result_set_status, result_object, result_state_borrowed
};

__declspec(dllexport) HRESULT WINAPI MFCreateAsyncResult(IUnknown *object, IMFAsyncCallback *callback, IUnknown *state, IMFAsyncResult **out)
{
	async_result *result;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(result = LocalAlloc(LPTR, sizeof *result)))
		return E_OUTOFMEMORY;
	result->face.AsyncResult.lpVtbl = &result_table;
	result->references = 1;
	if ((result->face.pCallback = callback))
		IMFAsyncCallback_AddRef(callback);
	if ((result->object = object))
		IUnknown_AddRef(object);
	if ((result->state = state))
		IUnknown_AddRef(state);
	*out = &result->face.AsyncResult;
	return S_OK;
}

/* Queues ----------------------------------------------------------------------------------------------------- */

enum { IDLE_MILLISECONDS = 10000, SHARED_THREADS = 4, LONG_FUNCTION_THREADS = 16 };

typedef struct work_item {
	struct work_item *next;
	IMFAsyncResult *result;
	LONG priority;
} work_item;

typedef struct work_queue {
	struct work_queue *next;
	DWORD id;
	LONG references;
	DWORD limit, threads, busy, waiting;
	HANDLE ready; /* a semaphore, raised once for every item */
	work_item *first;
	BOOL window, closed;
	WCHAR *class;
} work_queue;

static SRWLOCK queues_lock = SRWLOCK_INIT;
static work_queue *queues;
static DWORD last_queue;

static void free_queue(work_queue *queue)
{
	CloseHandle(queue->ready);
	LocalFree(queue->class);
	LocalFree(queue);
}

static void pump_messages(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
}

static DWORD WINAPI work(void *parameter)
{
	work_queue *queue = parameter;
	const HRESULT apartment = CoInitializeEx(NULL, queue->window ? COINIT_APARTMENTTHREADED : COINIT_MULTITHREADED);
	for (;;) {
		const DWORD woken = queue->window ? MsgWaitForMultipleObjects(1, &queue->ready, FALSE, INFINITE, QS_ALLINPUT)
			: WaitForSingleObject(queue->ready, IDLE_MILLISECONDS);
		work_item *item;
		BOOL last;
		if (queue->window && woken == WAIT_OBJECT_0 + 1) {
			pump_messages();
			continue;
		}
		AcquireSRWLockExclusive(&queues_lock);
		if ((item = queue->first)) {
			queue->first = item->next;
			--queue->waiting;
			++queue->busy;
		} else if (woken == WAIT_OBJECT_0 && !queue->closed) {
			/* Another thread took the item this one was woken for. */
			ReleaseSRWLockExclusive(&queues_lock);
			continue;
		} else {
			last = !--queue->threads && queue->closed;
			ReleaseSRWLockExclusive(&queues_lock);
			if (last)
				free_queue(queue);
			break;
		}
		ReleaseSRWLockExclusive(&queues_lock);
		IMFAsyncCallback_Invoke(((MFASYNCRESULT *)item->result)->pCallback, item->result);
		IMFAsyncResult_Release(item->result);
		LocalFree(item);
		AcquireSRWLockExclusive(&queues_lock);
		--queue->busy;
		ReleaseSRWLockExclusive(&queues_lock);
	}
	if (SUCCEEDED(apartment))
		CoUninitialize();
	return 0;
}
