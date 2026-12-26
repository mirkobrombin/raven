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
	/* One for all who name its class. */
	BOOL shared;
	queue_class class;
} work_queue;

static SRWLOCK queues_lock = SRWLOCK_INIT;
static work_queue *queues;
static DWORD last_queue;

static void free_queue(work_queue *queue)
{
	CloseHandle(queue->ready);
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

/* With the lock held. */
static work_queue *add_queue(DWORD id, DWORD limit, BOOL window)
{
	work_queue *queue = LocalAlloc(LPTR, sizeof *queue);
	if (!queue)
		return NULL;
	if (!(queue->ready = CreateSemaphoreW(NULL, 0, MAXLONG, NULL))) {
		LocalFree(queue);
		return NULL;
	}
	queue->id = id;
	queue->references = 1;
	queue->limit = limit;
	queue->window = window;
	queue->next = queues;
	queues = queue;
	return queue;
}

/* With the lock held. The platform's own queues are there from the start; they are made at their first use. */
static work_queue *find_queue(DWORD id)
{
	work_queue *queue = queues;
	while (queue && queue->id != id)
		queue = queue->next;
	if (queue || id > MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION)
		return queue;
	return add_queue(id, id == MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION ? LONG_FUNCTION_THREADS : SHARED_THREADS, FALSE);
}

/* The queue takes a reference on the result. */
static HRESULT put_item(DWORD id, LONG priority, IMFAsyncResult *result)
{
	work_item *item, **place;
	work_queue *queue;
	HRESULT status = S_OK;
	if (!result || !((MFASYNCRESULT *)result)->pCallback)
		return E_INVALIDARG;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	item->result = result;
	item->priority = priority;
	AcquireSRWLockExclusive(&queues_lock);
	if (!(queue = find_queue(id)))
		status = MF_E_INVALID_WORKQUEUE;
	else if (queue->threads - queue->busy <= queue->waiting && queue->threads < queue->limit) {
		HANDLE thread = CreateThread(NULL, 0, work, queue, 0, NULL);
		if (thread) {
			++queue->threads;
			CloseHandle(thread);
		} else if (!queue->threads)
			status = E_OUTOFMEMORY;
	}
	if (SUCCEEDED(status)) {
		IMFAsyncResult_AddRef(result);
		for (place = &queue->first; *place && (*place)->priority >= priority; place = &(*place)->next)
			;
		item->next = *place;
		*place = item;
		++queue->waiting;
		ReleaseSemaphore(queue->ready, 1, NULL);
	}
	ReleaseSRWLockExclusive(&queues_lock);
	if (FAILED(status))
		LocalFree(item);
	return status;
}

static HRESULT put_callback(DWORD id, LONG priority, IMFAsyncCallback *callback, IUnknown *state)
{
	IMFAsyncResult *result;
	HRESULT status = callback ? MFCreateAsyncResult(NULL, callback, state, &result) : E_INVALIDARG;
	if (FAILED(status))
		return status;
	status = put_item(id, priority, result);
	IMFAsyncResult_Release(result);
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFPutWorkItem(DWORD queue, IMFAsyncCallback *callback, IUnknown *state) { return put_callback(queue, 0, callback, state); }
__declspec(dllexport) HRESULT WINAPI MFPutWorkItem2(DWORD queue, LONG priority, IMFAsyncCallback *callback, IUnknown *state) { return put_callback(queue, priority, callback, state); }
__declspec(dllexport) HRESULT WINAPI MFPutWorkItemEx(DWORD queue, IMFAsyncResult *result) { return put_item(queue, 0, result); }
__declspec(dllexport) HRESULT WINAPI MFPutWorkItemEx2(DWORD queue, LONG priority, IMFAsyncResult *result) { return put_item(queue, priority, result); }

/* The queue a callback asks to run on; most do not say and get the standard one. */
static DWORD queue_of(IMFAsyncResult *result)
{
	IMFAsyncCallback *callback = ((MFASYNCRESULT *)result)->pCallback;
	DWORD flags = 0, queue = MFASYNC_CALLBACK_QUEUE_STANDARD;
	if (!callback || FAILED(IMFAsyncCallback_GetParameters(callback, &flags, &queue)) || queue == MFASYNC_CALLBACK_QUEUE_UNDEFINED)
		return MFASYNC_CALLBACK_QUEUE_STANDARD;
	return queue;
}

__declspec(dllexport) HRESULT WINAPI MFInvokeCallback(IMFAsyncResult *result)
{
	return result ? put_item(queue_of(result), 0, result) : E_INVALIDARG;
}

static HRESULT make_queue(DWORD limit, BOOL window, DWORD *out)
{
	work_queue *queue;
	if (!out)
		return E_POINTER;
	*out = 0;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	queue = add_queue(last_queue + 0x10000, limit, window);
	if (queue)
		*out = last_queue = queue->id;
	ReleaseSRWLockExclusive(&queues_lock);
	return queue ? S_OK : E_OUTOFMEMORY;
}

__declspec(dllexport) HRESULT WINAPI MFAllocateWorkQueueEx(MFASYNC_WORKQUEUE_TYPE type, DWORD *out)
{
	if (type != MF_STANDARD_WORKQUEUE && type != MF_WINDOW_WORKQUEUE && type != MF_MULTITHREADED_WORKQUEUE)
		return E_INVALIDARG;
	return make_queue(type == MF_MULTITHREADED_WORKQUEUE ? SHARED_THREADS : 1, type == MF_WINDOW_WORKQUEUE, out);
}

__declspec(dllexport) HRESULT WINAPI MFAllocateWorkQueue(DWORD *out) { return make_queue(1, FALSE, out); }

/* A queue whose items run one after the other, whatever queue is below it: this one has a thread of its own. */
__declspec(dllexport) HRESULT WINAPI MFAllocateSerialWorkQueue(DWORD target, DWORD *out)
{
	work_queue *queue;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	queue = find_queue(target);
	ReleaseSRWLockExclusive(&queues_lock);
	return queue ? make_queue(1, FALSE, out) : MF_E_INVALID_WORKQUEUE;
}

__declspec(dllexport) HRESULT WINAPI MFLockWorkQueue(DWORD id)
{
	work_queue *queue;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	if ((queue = find_queue(id)))
		++queue->references;
	ReleaseSRWLockExclusive(&queues_lock);
	return queue ? S_OK : MF_E_INVALID_WORKQUEUE;
}

/* The items still in a queue nobody holds any more run before its threads end. */
__declspec(dllexport) HRESULT WINAPI MFUnlockWorkQueue(DWORD id)
{
	work_queue *queue, **place;
	AcquireSRWLockExclusive(&queues_lock);
	queue = find_queue(id);
	if (queue && queue->id & MFASYNC_CALLBACK_QUEUE_PRIVATE_MASK && !--queue->references) {
		for (place = &queues; *place != queue; place = &(*place)->next)
			;
		*place = queue->next;
		queue->closed = TRUE;
		if (queue->threads)
			ReleaseSemaphore(queue->ready, (LONG)queue->threads, NULL);
		else
			free_queue(queue);
	}
	ReleaseSRWLockExclusive(&queues_lock);
	return queue ? S_OK : MF_E_INVALID_WORKQUEUE;
}

/* The queue of a class of the multimedia scheduler, one for all who name the class. */
__declspec(dllexport) HRESULT WINAPI MFLockSharedWorkQueue(PCWSTR class, LONG priority, DWORD *task, DWORD *out)
{
	work_queue *queue;
	DWORD id = 0;
	HRESULT error;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	if (!class || !task || !out)
		return E_POINTER;
	if (!*class)
		return E_INVALIDARG;
	if (FAILED(error = task_of_class(class, &id)))
		return error;
	AcquireSRWLockExclusive(&queues_lock);
	for (queue = queues; queue; queue = queue->next)
		if (queue->shared && !lstrcmpiW(queue->class.name, class) && queue->class.priority == priority && (!*task || *task == queue->class.task))
			break;
	if (queue)
		++queue->references;
	else if ((queue = add_queue(last_queue + 0x10000, SHARED_THREADS, FALSE))) {
		last_queue = queue->id;
		queue->shared = TRUE;
		lstrcpynW(queue->class.name, class, ARRAYSIZE(queue->class.name));
		queue->class.task = *task ? *task : id;
		queue->class.priority = priority;
	}
	*out = queue ? queue->id : 0;
	if (queue)
		*task = queue->class.task;
	ReleaseSRWLockExclusive(&queues_lock);
	return queue ? S_OK : E_OUTOFMEMORY;
}

/* ---- the class of a queue, for the scheduler ---- */

HRESULT queue_exists(DWORD id)
{
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	const BOOL found = find_queue(id) != NULL;
	ReleaseSRWLockExclusive(&queues_lock);
	return found ? S_OK : MF_E_INVALID_WORKQUEUE;
}

HRESULT set_queue_class(DWORD id, const WCHAR *name, DWORD task, LONG priority)
{
	HRESULT error = S_OK;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	work_queue *const queue = find_queue(id);
	if (!queue)
		error = MF_E_INVALID_WORKQUEUE;
	else if (!name && !queue->class.task)
		error = MF_E_NOT_INITIALIZED;
	else {
		lstrcpynW(queue->class.name, name ? name : L"", ARRAYSIZE(queue->class.name));
		queue->class.task = task;
		queue->class.priority = priority;
	}
	ReleaseSRWLockExclusive(&queues_lock);
	return error;
}

HRESULT get_queue_class(DWORD id, queue_class *out)
{
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	const work_queue *const queue = find_queue(id);
	if (queue)
		*out = queue->class;
	ReleaseSRWLockExclusive(&queues_lock);
	if (!queue)
		return MF_E_INVALID_WORKQUEUE;
	if (!out->task)
		*out = class_of_platform();
	return S_OK;
}

/* Work that takes long gets more threads, so that the rest does not wait for it. */
__declspec(dllexport) HRESULT WINAPI RavenSetLongRunning(DWORD id, BOOL longer)
{
	if (!platform_running())
		return MF_E_SHUTDOWN;
	AcquireSRWLockExclusive(&queues_lock);
	work_queue *const queue = find_queue(id);
	if (queue && !queue->window && queue->limit > 1)
		queue->limit = longer || id == MFASYNC_CALLBACK_QUEUE_LONG_FUNCTION ? LONG_FUNCTION_THREADS : SHARED_THREADS;
	ReleaseSRWLockExclusive(&queues_lock);
	return queue ? S_OK : MF_E_INVALID_WORKQUEUE;
}

/* Work that waits for a time or an event --------------------------------------------------------------------- */

/* The header declares this without the calling convention Windows gives it. */
typedef void (CALLBACK *period_callback)(IUnknown *context);

typedef struct waiting_item {
	struct waiting_item *next;
	DWORD key;
	HANDLE wait;
	IMFAsyncResult *result;
	DWORD queue;
	BOOL timed;
	period_callback periodic;
	IUnknown *context;
} waiting_item;

enum { PERIOD_MILLISECONDS = 10 };

static SRWLOCK waiting_lock = SRWLOCK_INIT;
static waiting_item *waiting;
static DWORD last_key;
static HANDLE never; /* an event nobody sets, for the items that wait for a time only */

static waiting_item *take_waiting(DWORD key)
{
	waiting_item *item, **place;
	AcquireSRWLockExclusive(&waiting_lock);
	for (place = &waiting; *place && (*place)->key != key; place = &(*place)->next)
		;
	if ((item = *place))
		*place = item->next;
	ReleaseSRWLockExclusive(&waiting_lock);
	return item;
}

static void free_waiting(waiting_item *item)
{
	if (item->result)
		IMFAsyncResult_Release(item->result);
	if (item->context)
		IUnknown_Release(item->context);
	LocalFree(item);
}

static void CALLBACK waiting_over(void *parameter, BOOLEAN timed_out)
{
	waiting_item *item = take_waiting((DWORD)(ULONG_PTR)parameter);
	(void)timed_out;
	if (!item)
		return;
	put_item(item->queue, 0, item->result);
	UnregisterWaitEx(item->wait, NULL);
	free_waiting(item);
}

static HRESULT wait_for(HANDLE event, DWORD milliseconds, DWORD queue, IMFAsyncResult *result, MFWORKITEM_KEY *key)
{
	waiting_item *item;
	BOOL registered;
	if (!result)
		return E_INVALIDARG;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	item->result = result;
	item->queue = queue;
	item->timed = milliseconds != INFINITE;
	/* The lock keeps the item from being taken before it knows its wait. */
	AcquireSRWLockExclusive(&waiting_lock);
	if (!event && !never)
		never = CreateEventW(NULL, TRUE, FALSE, NULL);
	item->key = ++last_key ? last_key : ++last_key;
	registered = RegisterWaitForSingleObject(&item->wait, event ? event : never, waiting_over, (void *)(ULONG_PTR)item->key, milliseconds, WT_EXECUTEONLYONCE);
	if (registered) {
		IMFAsyncResult_AddRef(result);
		item->next = waiting;
		waiting = item;
		if (key)
			*key = item->key;
	}
	ReleaseSRWLockExclusive(&waiting_lock);
	if (!registered)
		LocalFree(item);
	return registered ? S_OK : E_OUTOFMEMORY;
}

/* A time is given in milliseconds below zero. */
__declspec(dllexport) HRESULT WINAPI MFScheduleWorkItemEx(IMFAsyncResult *result, INT64 timeout, MFWORKITEM_KEY *key)
{
	const UINT64 wait = (UINT64)(timeout < 0 ? -timeout : timeout);
	return wait_for(NULL, wait >= INFINITE ? INFINITE - 1 : (DWORD)wait, MFASYNC_CALLBACK_QUEUE_TIMER, result, key);
}

__declspec(dllexport) HRESULT WINAPI MFScheduleWorkItem(IMFAsyncCallback *callback, IUnknown *state, INT64 timeout, MFWORKITEM_KEY *key)
{
	IMFAsyncResult *result;
	HRESULT status = callback ? MFCreateAsyncResult(NULL, callback, state, &result) : E_INVALIDARG;
	if (FAILED(status))
		return status;
	status = MFScheduleWorkItemEx(result, timeout, key);
	IMFAsyncResult_Release(result);
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFPutWaitingWorkItem(HANDLE event, LONG priority, IMFAsyncResult *result, MFWORKITEM_KEY *key)
{
	(void)priority;
	return result ? wait_for(event, INFINITE, queue_of(result), result, key) : E_INVALIDARG;
}

/* The callback of what waits for an event is still told when that is cancelled, with it as the outcome; one that waits for a time is not. */
__declspec(dllexport) HRESULT WINAPI MFCancelWorkItem(MFWORKITEM_KEY key)
{
	waiting_item *item = key >> 32 ? NULL : take_waiting((DWORD)key);
	if (!item)
		return MF_E_NOT_FOUND;
	UnregisterWaitEx(item->wait, NULL);
	if (item->result && !item->timed) {
		IMFAsyncResult_SetStatus(item->result, MF_E_OPERATION_CANCELLED);
		put_item(item->queue, 0, item->result);
	}
	free_waiting(item);
	return S_OK;
}

static void CALLBACK period_over(void *parameter, BOOLEAN timed_out)
{
	const DWORD key = (DWORD)(ULONG_PTR)parameter;
	period_callback callback = NULL;
	IUnknown *context = NULL;
	waiting_item *item;
	(void)timed_out;
	AcquireSRWLockShared(&waiting_lock);
	for (item = waiting; item && item->key != key; item = item->next)
		;
	if (item) {
		callback = item->periodic;
		if ((context = item->context))
			IUnknown_AddRef(context);
	}
	ReleaseSRWLockShared(&waiting_lock);
	if (callback)
		callback(context);
	if (context)
		IUnknown_Release(context);
}

__declspec(dllexport) HRESULT WINAPI MFAddPeriodicCallback(MFPERIODICCALLBACK callback, IUnknown *context, DWORD *key)
{
	waiting_item *item;
	BOOL started;
	if (!callback)
		return E_INVALIDARG;
	if (!platform_running())
		return MF_E_SHUTDOWN;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	item->periodic = (period_callback)callback;
	AcquireSRWLockExclusive(&waiting_lock);
	item->key = ++last_key ? last_key : ++last_key;
	started = CreateTimerQueueTimer(&item->wait, NULL, period_over, (void *)(ULONG_PTR)item->key, PERIOD_MILLISECONDS, PERIOD_MILLISECONDS, WT_EXECUTEDEFAULT);
	if (started) {
		if ((item->context = context))
			IUnknown_AddRef(context);
		item->next = waiting;
		waiting = item;
		if (key)
			*key = item->key;
	}
	ReleaseSRWLockExclusive(&waiting_lock);
	if (!started)
		LocalFree(item);
	return started ? S_OK : E_OUTOFMEMORY;
}

__declspec(dllexport) HRESULT WINAPI MFRemovePeriodicCallback(DWORD key)
{
	waiting_item *item = take_waiting(key);
	if (!item)
		return MF_E_NOT_FOUND;
	DeleteTimerQueueTimer(NULL, item->wait, NULL);
	free_waiting(item);
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFGetTimerPeriodicity(DWORD *period)
{
	if (!period)
		return E_POINTER;
	*period = PERIOD_MILLISECONDS;
	return S_OK;
}

void cancel_waiting_items(void)
{
	waiting_item *items, *next;
	AcquireSRWLockExclusive(&waiting_lock);
	items = waiting;
	waiting = NULL;
	ReleaseSRWLockExclusive(&waiting_lock);
	for (; items; items = next) {
		next = items->next;
		if (items->periodic)
			DeleteTimerQueueTimer(NULL, items->wait, NULL);
		else
			UnregisterWaitEx(items->wait, NULL);
		free_waiting(items);
	}
}

/* The clock of the platform, in units of 100 nanoseconds. */
__declspec(dllexport) MFTIME WINAPI MFGetSystemTime(void)
{
	LARGE_INTEGER now, frequency;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&frequency);
	return now.QuadPart / frequency.QuadPart * 10000000 + now.QuadPart % frequency.QuadPart * 10000000 / frequency.QuadPart;
}
