/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven core messaging component: the dispatcher queues of the Windows Runtime (Windows.System.DispatcherQueue and its controller), on
 * which programs post work to run on one thread, and CreateDispatcherQueueController, which gives desktop programs one for the thread
 * that calls it or for a thread of its own.
 *
 * A queue is a message-only window of its thread: work posted to it arrives as a message and runs when the thread's message loop
 * dispatches it, in the order posted, and a timer of the queue is a timer of that window. Shutting a queue down stops it taking work
 * and, for a thread the queue started, ends that thread's loop; the operation it answers has completed by the time it is returned. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <stddef.h>
#include <windows.h>
#include <winstring.h>
#include <activation.h>
#include <asyncinfo.h>
#include <windows.system.h>
#include "../raven-winrt/weak.h"

#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)
#endif
#ifndef E_ILLEGAL_DELEGATE_ASSIGNMENT
#define E_ILLEGAL_DELEGATE_ASSIGNMENT ((HRESULT)0x80000018L)
#endif

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))

typedef __x_ABI_CWindows_CSystem_CIDispatcherQueue queue1;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueue2 queue2;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueController controller_iface;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueTimer timer_iface;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueHandler work_handler;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueStatics queue_statics;
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueControllerStatics controller_statics;
typedef __x_ABI_CWindows_CFoundation_CIAsyncAction action_iface;
typedef __x_ABI_CWindows_CFoundation_CIAsyncActionCompletedHandler action_handler;
typedef __x_ABI_CWindows_CFoundation_CTimeSpan time_span;
typedef EventRegistrationToken token;

/* The thread kinds and apartments CreateDispatcherQueueController takes, from dispatcherqueue.h. */
enum { DQTYPE_THREAD_DEDICATED = 1, DQTYPE_THREAD_CURRENT = 2 };
enum { DQTAT_COM_NONE = 0, DQTAT_COM_ASTA = 1, DQTAT_COM_STA = 2 };

typedef struct DispatcherQueueOptions {
	DWORD dwSize;
	DWORD threadType;
	DWORD apartmentType;
} DispatcherQueueOptions;

#define WM_QUEUE_WORK (WM_APP + 0x51)
#define WM_QUEUE_SHUTDOWN (WM_APP + 0x52)
#define WM_QUEUE_EXIT_LOOP (WM_APP + 0x53)
#define WM_QUEUE_TIMER (WM_APP + 0x54)

static const WCHAR queue_class[] = L"Windows.System.DispatcherQueue";
static const WCHAR controller_class[] = L"Windows.System.DispatcherQueueController";
static const WCHAR timer_class[] = L"Windows.System.DispatcherQueueTimer";
static const WCHAR window_class[] = L"RavenDispatcherQueue";

/* Microsoft.UI.Dispatching, the Windows App SDK's dispatcher queues: the same queues, its interfaces laid out as Windows.System's, with
 * IDispatcherQueue3, IDispatcherQueueController2 and DispatcherExitDeferral besides. */
static const WCHAR ms_queue_class[] = L"Microsoft.UI.Dispatching.DispatcherQueue";
static const WCHAR ms_controller_class[] = L"Microsoft.UI.Dispatching.DispatcherQueueController";
static const WCHAR ms_timer_class[] = L"Microsoft.UI.Dispatching.DispatcherQueueTimer";
static const WCHAR ms_deferral_class[] = L"Microsoft.UI.Dispatching.DispatcherExitDeferral";
static const IID ms_queue_iid = {0xf6ebf8fa, 0xbe1c, 0x5bf6, {0xa4, 0x67, 0x73, 0xda, 0x28, 0x73, 0x8a, 0xe8}};
static const IID ms_queue2_iid = {0x0cf48751, 0xf1ac, 0x59b8, {0xba, 0x52, 0x6c, 0xe7, 0xa1, 0x44, 0x4d, 0x6f}};
static const IID ms_queue3_iid = {0x14a7a175, 0x5c27, 0x5a35, {0xb0, 0x79, 0x21, 0x96, 0x0c, 0xf7, 0x64, 0xa8}};
static const IID ms_controller_iid = {0xbce8178d, 0x2183, 0x584c, {0x9e, 0x5b, 0xf9, 0x36, 0x6f, 0x6a, 0xe4, 0x84}};
static const IID ms_controller2_iid = {0x4c68ee2a, 0x1cb1, 0x5591, {0xa3, 0xa2, 0x9b, 0x59, 0x0b, 0x8f, 0x8b, 0x9a}};
static const IID ms_timer_iid = {0xad4d63fd, 0x88fe, 0x541f, {0xac, 0x11, 0xbf, 0x2d, 0xc1, 0xed, 0x2c, 0xe5}};
static const IID ms_starting_iid = {0x32519be5, 0x072b, 0x5660, {0xa7, 0x0e, 0x88, 0x35, 0xc9, 0xb8, 0x15, 0x7d}};
static const IID ms_queue_statics_iid = {0xcd3382ea, 0xa455, 0x5124, {0xb6, 0x3a, 0xca, 0x40, 0xd3, 0x4c, 0xa2, 0x3c}};
static const IID ms_controller_statics_iid = {0xf18d6145, 0x722b, 0x593d, {0xbc, 0xf2, 0xa6, 0x1e, 0x71, 0x3f, 0x00, 0x37}};
static const IID ms_exit_deferral_iid = {0x910b5aac, 0x3310, 0x563e, {0x84, 0x18, 0xf3, 0x00, 0x55, 0x79, 0x72, 0x9e}};
static LONG objects, tokens;
static HINSTANCE module;

static HRESULT inspectable_iids(ULONG *count, IID **iids)
{
	if (!count || !iids)
		return E_POINTER;
	*count = 0;
	*iids = NULL;
	return S_OK;
}

static HRESULT inspectable_name(const WCHAR *name, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	return WindowsCreateString(name, lstrlenW(name), out);
}

static HRESULT inspectable_trust(TrustLevel *level)
{
	if (!level)
		return E_POINTER;
	*level = BaseTrust;
	return S_OK;
}

/* Handlers of an event: kept with the token each was added under. */
struct handlers {
	CRITICAL_SECTION lock;
	struct handler_entry {
		IUnknown *handler;
		INT64 token;
	} *entries;
	UINT count, capacity;
};

static HRESULT handlers_add(struct handlers *list, void *handler, token *out)
{
	if (!handler || !out)
		return E_POINTER;
	EnterCriticalSection(&list->lock);
	if (list->count == list->capacity) {
		UINT capacity = list->capacity ? list->capacity * 2 : 4;
		struct handler_entry *grown = list->entries ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, list->entries, capacity * sizeof *grown) :
			ALLOC(capacity * sizeof *grown);
		if (!grown) {
			LeaveCriticalSection(&list->lock);
			return E_OUTOFMEMORY;
		}
		list->entries = grown;
		list->capacity = capacity;
	}
	IUnknown_AddRef((IUnknown *)handler);
	list->entries[list->count].handler = handler;
	list->entries[list->count].token = out->value = InterlockedIncrement(&tokens);
	list->count++;
	LeaveCriticalSection(&list->lock);
	return S_OK;
}

static HRESULT handlers_remove(struct handlers *list, token value)
{
	IUnknown *removed = NULL;
	EnterCriticalSection(&list->lock);
	for (UINT index = 0; index < list->count; index++)
		if (list->entries[index].token == value.value) {
			removed = list->entries[index].handler;
			list->entries[index] = list->entries[--list->count];
			break;
		}
	LeaveCriticalSection(&list->lock);
	if (removed)
		IUnknown_Release(removed);
	return S_OK;
}

/* A copy of the handlers, each with a reference, so that they run outside the lock and may add or remove handlers themselves. */
static IUnknown **handlers_take(struct handlers *list, UINT *count)
{
	EnterCriticalSection(&list->lock);
	IUnknown **taken = list->count ? ALLOC(list->count * sizeof *taken) : NULL;
	*count = taken ? list->count : 0;
	for (UINT index = 0; index < *count; index++) {
		taken[index] = list->entries[index].handler;
		IUnknown_AddRef(taken[index]);
	}
	LeaveCriticalSection(&list->lock);
	return taken;
}

static void handlers_init(struct handlers *list)
{
	InitializeCriticalSection(&list->lock);
}

static void handlers_free(struct handlers *list)
{
	for (UINT index = 0; index < list->count; index++)
		IUnknown_Release(list->entries[index].handler);
	FREE(list->entries);
	DeleteCriticalSection(&list->lock);
}

/* TypedEventHandler<TSender, TResult>::Invoke, whatever the two types: the table is IUnknown's followed by Invoke. */
typedef struct typed_handler typed_handler;
struct typed_handler_table {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(typed_handler *, REFIID, void **);
	ULONG (STDMETHODCALLTYPE *AddRef)(typed_handler *);
	ULONG (STDMETHODCALLTYPE *Release)(typed_handler *);
	HRESULT (STDMETHODCALLTYPE *Invoke)(typed_handler *, void *sender, void *args);
};
struct typed_handler {
	const struct typed_handler_table *lpVtbl;
};

static void raise_event(struct handlers *list, void *sender, void *args)
{
	UINT count;
	IUnknown **taken = handlers_take(list, &count);
	for (UINT index = 0; index < count; index++) {
		typed_handler *handler = (typed_handler *)taken[index];
		handler->lpVtbl->Invoke(handler, sender, args);
		IUnknown_Release(taken[index]);
	}
	FREE(taken);
}

/* The queue: IDispatcherQueue and IDispatcherQueue2 on one object. */
struct queue {
	queue1 one;
	queue2 two;
	struct queue *next;
	LONG refs;
	HWND window;
	DWORD thread;
	/* 0 while it runs, 1 while its shutdown waits on deferrals, 2 once it has shut down. */
	LONG shut;
	BOOL dedicated;
	struct handlers starting, completed;
	/* The operations to complete when it has shut down, each holding a reference; under queues_lock. */
	struct action *waiting;
	/* Its Microsoft.UI.Dispatching object while one lives, which holds a reference to the queue; under queues_lock. */
	struct ms_queue *face;
	/* How many RunEventLoop calls run on its thread. */
	LONG loops;
	struct winrt_weak_source source;
};

#define QUEUE(iface, member) ((struct queue *)((char *)(iface) - offsetof(struct queue, member)))

/* IDispatcherQueue3 of Microsoft.UI.Dispatching. */
typedef struct ms_queue3 ms_queue3;
struct ms_queue3 {
	const struct ms_queue3_table {
		HRESULT (WINAPI *query)(ms_queue3 *, REFIID, void **);
		ULONG (WINAPI *reference)(ms_queue3 *);
		ULONG (WINAPI *release)(ms_queue3 *);
		HRESULT (WINAPI *iids)(ms_queue3 *, ULONG *, IID **);
		HRESULT (WINAPI *name)(ms_queue3 *, HSTRING *);
		HRESULT (WINAPI *trust)(ms_queue3 *, TrustLevel *);
		HRESULT (WINAPI *enqueue_exit)(ms_queue3 *);
		HRESULT (WINAPI *ensure_system)(ms_queue3 *);
		HRESULT (WINAPI *run)(ms_queue3 *);
		HRESULT (WINAPI *run_with)(ms_queue3 *, UINT32, IInspectable *);
		HRESULT (WINAPI *add_framework_starting)(ms_queue3 *, void *, token *);
		HRESULT (WINAPI *remove_framework_starting)(ms_queue3 *, token);
		HRESULT (WINAPI *add_framework_completed)(ms_queue3 *, void *, token *);
		HRESULT (WINAPI *remove_framework_completed)(ms_queue3 *, token);
	} *lpVtbl;
};

/* A queue as Microsoft.UI.Dispatching hands it out, an object of its own as on Windows, with the handlers of its own events. */
struct ms_queue {
	queue1 one;
	queue2 two;
	ms_queue3 three;
	LONG refs;
	struct queue *queue;
	struct handlers starting, completed, framework_starting, framework_completed;
	struct winrt_weak_source source;
};

#define FACE(iface, member) ((struct ms_queue *)((char *)(iface) - offsetof(struct ms_queue, member)))

/* The live queues, so that a thread finds its own: a queue leaves the list under the lock as its last reference goes, so a reference
 * taken under the lock is never one to a queue being freed. */
static CRITICAL_SECTION queues_lock;
static struct queue *queues;

static struct queue *queue_of_thread(DWORD thread)
{
	EnterCriticalSection(&queues_lock);
	struct queue *found = queues;
	while (found && (found->thread != thread || found->shut == 2))
		found = found->next;
	if (found)
		InterlockedIncrement(&found->refs);
	LeaveCriticalSection(&queues_lock);
	return found;
}

/* A timer of a queue: while it runs it holds a reference to itself, which the window's timer of the same identity stands for. */
struct timer {
	timer_iface iface;
	LONG refs;
	struct queue *queue;
	INT64 interval;
	BOOL running, repeating, microsoft;
	struct handlers tick;
};

#define TIMER(iface) ((struct timer *)((char *)(iface) - offsetof(struct timer, iface)))

static LRESULT CALLBACK queue_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
static void shutdown_start(struct queue *queue);
static void shutdown_finish(struct queue *queue);
static struct ms_queue *living_face(struct queue *queue);
static ULONG face_release(struct ms_queue *self);

static HRESULT queue_query(struct queue *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, &IID___x_ABI_CWindows_CSystem_CIDispatcherQueue))
		*out = &self->one;
	else if (IsEqualIID(iid, &IID___x_ABI_CWindows_CSystem_CIDispatcherQueue2))
		*out = &self->two;
	else if (IsEqualIID(iid, &IID_IWeakReferenceSource))
		*out = &self->source.iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG queue_reference(struct queue *self)
{
	return InterlockedIncrement(&self->refs);
}

static ULONG queue_release(struct queue *self)
{
	EnterCriticalSection(&queues_lock);
	ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs)
		for (struct queue **link = &queues; *link; link = &(*link)->next)
			if (*link == self) {
				*link = self->next;
				break;
			}
	LeaveCriticalSection(&queues_lock);
	if (!refs) {
		winrt_weak_source_end(&self->source);
		// The window belongs to the queue's thread; a thread that has ended took it along.
		if (self->window && GetCurrentThreadId() == self->thread)
			DestroyWindow(self->window);
		else if (self->window)
			PostMessageW(self->window, WM_CLOSE, 0, 0);
		handlers_free(&self->starting);
		handlers_free(&self->completed);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

static HRESULT WINAPI one_query(queue1 *iface, REFIID iid, void **out) { return queue_query(QUEUE(iface, one), iid, out); }
static ULONG WINAPI one_reference(queue1 *iface) { return queue_reference(QUEUE(iface, one)); }
static ULONG WINAPI one_release(queue1 *iface) { return queue_release(QUEUE(iface, one)); }
static HRESULT WINAPI one_iids(queue1 *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI one_name(queue1 *iface, HSTRING *name) { return inspectable_name(queue_class, name); }
static HRESULT WINAPI one_trust(queue1 *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT new_timer(struct queue *queue, BOOL microsoft, timer_iface **out);

static HRESULT WINAPI one_create_timer(queue1 *iface, timer_iface **out)
{
	if (!out)
		return E_POINTER;
	return new_timer(QUEUE(iface, one), FALSE, out);
}

// The work keeps a reference until it has run; a queue that is shutting down takes no more, and answers FALSE.
static HRESULT enqueue(struct queue *self, work_handler *work, boolean *out)
{
	if (!work || !out)
		return E_POINTER;
	*out = FALSE;
	if (self->shut == 2)
		return S_OK;
	work->lpVtbl->AddRef(work);
	if (!PostMessageW(self->window, WM_QUEUE_WORK, 0, (LPARAM)work)) {
		work->lpVtbl->Release(work);
		return S_OK;
	}
	*out = TRUE;
	return S_OK;
}

static HRESULT WINAPI one_enqueue(queue1 *iface, work_handler *work, boolean *out) { return enqueue(QUEUE(iface, one), work, out); }

// Priorities order the work of one queue; posted in order, all of it runs in the order it came.
static HRESULT WINAPI one_enqueue_priority(queue1 *iface, __x_ABI_CWindows_CSystem_CDispatcherQueuePriority priority, work_handler *work,
	boolean *out)
{
	return enqueue(QUEUE(iface, one), work, out);
}

static HRESULT WINAPI one_add_starting(queue1 *iface, void *handler, token *out) { return handlers_add(&QUEUE(iface, one)->starting, handler, out); }
static HRESULT WINAPI one_remove_starting(queue1 *iface, token value) { return handlers_remove(&QUEUE(iface, one)->starting, value); }
static HRESULT WINAPI one_add_completed(queue1 *iface, void *handler, token *out) { return handlers_add(&QUEUE(iface, one)->completed, handler, out); }
static HRESULT WINAPI one_remove_completed(queue1 *iface, token value) { return handlers_remove(&QUEUE(iface, one)->completed, value); }

static HRESULT WINAPI two_query(queue2 *iface, REFIID iid, void **out) { return queue_query(QUEUE(iface, two), iid, out); }
static ULONG WINAPI two_reference(queue2 *iface) { return queue_reference(QUEUE(iface, two)); }
static ULONG WINAPI two_release(queue2 *iface) { return queue_release(QUEUE(iface, two)); }
static HRESULT WINAPI two_iids(queue2 *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI two_name(queue2 *iface, HSTRING *name) { return inspectable_name(queue_class, name); }
static HRESULT WINAPI two_trust(queue2 *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI two_access(queue2 *iface, boolean *out)
{
	if (!out)
		return E_POINTER;
	*out = GetCurrentThreadId() == QUEUE(iface, two)->thread;
	return S_OK;
}

static const __x_ABI_CWindows_CSystem_CIDispatcherQueueVtbl one_table = {one_query, one_reference, one_release, one_iids, one_name,
	one_trust, one_create_timer, one_enqueue, one_enqueue_priority, (void *)one_add_starting, one_remove_starting,
	(void *)one_add_completed, one_remove_completed};
static const __x_ABI_CWindows_CSystem_CIDispatcherQueue2Vtbl two_table = {two_query, two_reference, two_release, two_iids, two_name,
	two_trust, two_access};

/* A queue for the calling thread, with its window, in the list GetForCurrentThread looks in. */
static struct queue *new_queue(void)
{
	struct queue *self = ALLOC(sizeof *self);
	if (!self)
		return NULL;
	self->one.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueueVtbl *)&one_table;
	self->two.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueue2Vtbl *)&two_table;
	self->refs = 1;
	winrt_weak_source_init(&self->source, (IUnknown *)&self->one, &self->refs);
	self->thread = GetCurrentThreadId();
	handlers_init(&self->starting);
	handlers_init(&self->completed);
	self->window = CreateWindowExW(0, window_class, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, module, NULL);
	if (!self->window) {
		handlers_free(&self->starting);
		handlers_free(&self->completed);
		FREE(self);
		return NULL;
	}
	SetWindowLongPtrW(self->window, GWLP_USERDATA, (LONG_PTR)self);
	EnterCriticalSection(&queues_lock);
	self->next = queues;
	queues = self;
	LeaveCriticalSection(&queues_lock);
	InterlockedIncrement(&objects);
	return self;
}

/* The timer. */

static HRESULT WINAPI timer_query(timer_iface *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, TIMER(iface)->microsoft ? &ms_timer_iid : &IID___x_ABI_CWindows_CSystem_CIDispatcherQueueTimer)) {
		*out = iface;
		InterlockedIncrement(&TIMER(iface)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI timer_reference(timer_iface *iface) { return InterlockedIncrement(&TIMER(iface)->refs); }

static ULONG WINAPI timer_release(timer_iface *iface)
{
	struct timer *self = TIMER(iface);
	ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		handlers_free(&self->tick);
		queue_release(self->queue);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

static HRESULT WINAPI timer_iids(timer_iface *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI timer_name(timer_iface *iface, HSTRING *name)
{
	return inspectable_name(TIMER(iface)->microsoft ? ms_timer_class : timer_class, name);
}
static HRESULT WINAPI timer_trust(timer_iface *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI timer_get_interval(timer_iface *iface, time_span *out)
{
	if (!out)
		return E_POINTER;
	out->Duration = TIMER(iface)->interval;
	return S_OK;
}

// The interval is in units of 100 ns; the window's timer counts milliseconds, and a running timer takes the new interval at once.
static UINT interval_ms(const struct timer *self)
{
	INT64 ms = self->interval / 10000;
	return ms < USER_TIMER_MINIMUM ? USER_TIMER_MINIMUM : ms > USER_TIMER_MAXIMUM ? USER_TIMER_MAXIMUM : (UINT)ms;
}

/* A window's timer belongs to the window's thread, so a timer started, changed or stopped on another thread has the queue's thread
 * set it as it then stands. Lifetime: the message holds a reference to the timer until the queue's thread has handled it. */
static void timer_post(struct timer *self)
{
	self->iface.lpVtbl->AddRef(&self->iface);
	if (!PostMessageW(self->queue->window, WM_QUEUE_TIMER, (WPARAM)self, 0))
		self->iface.lpVtbl->Release(&self->iface);
}

static BOOL timer_here(const struct timer *self)
{
	return GetCurrentThreadId() == self->queue->thread;
}

static HRESULT WINAPI timer_put_interval(timer_iface *iface, time_span value)
{
	struct timer *self = TIMER(iface);
	if (value.Duration < 0)
		return E_INVALIDARG;
	self->interval = value.Duration;
	if (self->running && timer_here(self))
		SetTimer(self->queue->window, (UINT_PTR)self, interval_ms(self), NULL);
	else if (self->running)
		timer_post(self);
	return S_OK;
}

static HRESULT WINAPI timer_get_running(timer_iface *iface, boolean *out)
{
	if (!out)
		return E_POINTER;
	*out = TIMER(iface)->running;
	return S_OK;
}

static HRESULT WINAPI timer_get_repeating(timer_iface *iface, boolean *out)
{
	if (!out)
		return E_POINTER;
	*out = TIMER(iface)->repeating;
	return S_OK;
}

static HRESULT WINAPI timer_put_repeating(timer_iface *iface, boolean value)
{
	TIMER(iface)->repeating = value != 0;
	return S_OK;
}

static HRESULT WINAPI timer_start(timer_iface *iface)
{
	struct timer *self = TIMER(iface);
	const BOOL here = timer_here(self);
	if (here && !SetTimer(self->queue->window, (UINT_PTR)self, interval_ms(self), NULL))
		return HRESULT_FROM_WIN32(GetLastError());
	if (!self->running) {
		self->running = TRUE;
		InterlockedIncrement(&self->refs);
	}
	if (!here)
		timer_post(self);
	return S_OK;
}

static HRESULT WINAPI timer_stop(timer_iface *iface)
{
	struct timer *self = TIMER(iface);
	if (!self->running)
		return S_OK;
	self->running = FALSE;
	if (timer_here(self))
		KillTimer(self->queue->window, (UINT_PTR)self);
	else
		timer_post(self);
	timer_release(iface);
	return S_OK;
}

static HRESULT WINAPI timer_add_tick(timer_iface *iface, void *handler, token *out) { return handlers_add(&TIMER(iface)->tick, handler, out); }
static HRESULT WINAPI timer_remove_tick(timer_iface *iface, token value) { return handlers_remove(&TIMER(iface)->tick, value); }

static const __x_ABI_CWindows_CSystem_CIDispatcherQueueTimerVtbl timer_table = {timer_query, timer_reference, timer_release, timer_iids,
	timer_name, timer_trust, timer_get_interval, timer_put_interval, timer_get_running, timer_get_repeating, timer_put_repeating,
	timer_start, timer_stop, (void *)timer_add_tick, timer_remove_tick};

static HRESULT new_timer(struct queue *queue, BOOL microsoft, timer_iface **out)
{
	struct timer *self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueueTimerVtbl *)&timer_table;
	self->refs = 1;
	self->queue = queue;
	self->repeating = TRUE;
	self->microsoft = microsoft;
	queue_reference(queue);
	handlers_init(&self->tick);
	InterlockedIncrement(&objects);
	*out = &self->iface;
	return S_OK;
}

// A tick: a timer that does not repeat stops first, so that a handler may start it again.
static void tick(struct timer *self)
{
	self->iface.lpVtbl->AddRef(&self->iface);
	if (!self->repeating)
		timer_stop(&self->iface);
	raise_event(&self->tick, &self->iface, NULL);
	self->iface.lpVtbl->Release(&self->iface);
}

static LRESULT CALLBACK queue_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_QUEUE_WORK) {
		work_handler *work = (work_handler *)lparam;
		work->lpVtbl->Invoke(work);
		work->lpVtbl->Release(work);
		return 0;
	}
	if (message == WM_TIMER && wparam) {
		tick((struct timer *)wparam);
		return 0;
	}
	if (message == WM_QUEUE_TIMER) {
		struct timer *timer = (struct timer *)wparam;
		if (timer->running)
			SetTimer(window, (UINT_PTR)timer, interval_ms(timer), NULL);
		else
			KillTimer(window, (UINT_PTR)timer);
		timer->iface.lpVtbl->Release(&timer->iface);
		return 0;
	}
	if (message == WM_QUEUE_SHUTDOWN) {
		struct queue *queue = (struct queue *)lparam;
		if (wparam)
			shutdown_finish(queue);
		else
			shutdown_start(queue);
		queue_release(queue);
		return 0;
	}
	if (message == WM_CLOSE) {
		DestroyWindow(window);
		return 0;
	}
	return DefWindowProcW(window, message, wparam, lparam);
}

/* The operation ShutdownQueueAsync answers, IAsyncAction with IAsyncInfo: it completes when the queue has shut down. Its handler runs
 * once, on the thread that completes it or, set after that, on the thread that sets it. */
struct action {
	action_iface action;
	IAsyncInfo info;
	LONG refs;
	action_handler *handler;
	BOOL closed;
	LONG done, invoked;
	struct action *next;
	/* Set when it completes, for a caller that waits on it; the action's own. */
	HANDLE signal;
};

#define ACTION(iface, member) ((struct action *)((char *)(iface) - offsetof(struct action, member)))

static HRESULT action_query(struct action *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, &IID___x_ABI_CWindows_CFoundation_CIAsyncAction))
		*out = &self->action;
	else if (IsEqualIID(iid, &IID_IAsyncInfo))
		*out = &self->info;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG action_release(struct action *self)
{
	ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		if (self->handler)
			self->handler->lpVtbl->Release(self->handler);
		if (self->signal)
			CloseHandle(self->signal);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

static HRESULT WINAPI action_query_one(action_iface *iface, REFIID iid, void **out) { return action_query(ACTION(iface, action), iid, out); }
static ULONG WINAPI action_reference(action_iface *iface) { return InterlockedIncrement(&ACTION(iface, action)->refs); }
static ULONG WINAPI action_release_one(action_iface *iface) { return action_release(ACTION(iface, action)); }
static HRESULT WINAPI action_iids(action_iface *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI action_name(action_iface *iface, HSTRING *name)
{
	return inspectable_name(L"Windows.Foundation.IAsyncAction", name);
}
static HRESULT WINAPI action_trust(action_iface *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI action_put_completed(action_iface *iface, action_handler *handler)
{
	struct action *self = ACTION(iface, action);
	if (self->closed)
		return E_ILLEGAL_METHOD_CALL;
	if (!handler)
		return S_OK;
	handler->lpVtbl->AddRef(handler);
	if (InterlockedCompareExchangePointer((void **)&self->handler, handler, NULL)) {
		handler->lpVtbl->Release(handler);
		return E_ILLEGAL_DELEGATE_ASSIGNMENT;
	}
	if (self->done && !InterlockedExchange(&self->invoked, 1))
		return handler->lpVtbl->Invoke(handler, iface, Completed);
	return S_OK;
}

static void finish_action(struct action *self)
{
	InterlockedExchange(&self->done, 1);
	if (self->signal)
		SetEvent(self->signal);
	if (self->handler && !InterlockedExchange(&self->invoked, 1))
		self->handler->lpVtbl->Invoke(self->handler, &self->action, Completed);
}

static HRESULT WINAPI action_get_completed(action_iface *iface, action_handler **out)
{
	struct action *self = ACTION(iface, action);
	if (!out)
		return E_POINTER;
	*out = self->handler;
	if (*out)
		(*out)->lpVtbl->AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI action_results(action_iface *iface) { return ACTION(iface, action)->closed ? E_ILLEGAL_METHOD_CALL : S_OK; }

static const __x_ABI_CWindows_CFoundation_CIAsyncActionVtbl action_table = {action_query_one, action_reference, action_release_one,
	action_iids, action_name, action_trust, action_put_completed, action_get_completed, action_results};

static HRESULT WINAPI info_query(IAsyncInfo *iface, REFIID iid, void **out) { return action_query(ACTION(iface, info), iid, out); }
static ULONG WINAPI info_reference(IAsyncInfo *iface) { return InterlockedIncrement(&ACTION(iface, info)->refs); }
static ULONG WINAPI info_release(IAsyncInfo *iface) { return action_release(ACTION(iface, info)); }
static HRESULT WINAPI info_iids(IAsyncInfo *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI info_name(IAsyncInfo *iface, HSTRING *name) { return inspectable_name(L"Windows.Foundation.IAsyncAction", name); }
static HRESULT WINAPI info_trust(IAsyncInfo *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI info_id(IAsyncInfo *iface, unsigned int *out)
{
	if (!out)
		return E_POINTER;
	*out = 1;
	return S_OK;
}

static HRESULT WINAPI info_status(IAsyncInfo *iface, AsyncStatus *out)
{
	if (!out)
		return E_POINTER;
	*out = ACTION(iface, info)->done ? Completed : Started;
	return S_OK;
}

static HRESULT WINAPI info_error(IAsyncInfo *iface, HRESULT *out)
{
	if (!out)
		return E_POINTER;
	*out = S_OK;
	return S_OK;
}

static HRESULT WINAPI info_cancel(IAsyncInfo *iface) { return S_OK; }

static HRESULT WINAPI info_close(IAsyncInfo *iface)
{
	ACTION(iface, info)->closed = TRUE;
	return S_OK;
}

static const IAsyncInfoVtbl info_table = {info_query, info_reference, info_release, info_iids, info_name, info_trust, info_id, info_status,
	info_error, info_cancel, info_close};

static struct action *new_action(void)
{
	struct action *self = ALLOC(sizeof *self);
	if (!self)
		return NULL;
	self->action.lpVtbl = (__x_ABI_CWindows_CFoundation_CIAsyncActionVtbl *)&action_table;
	self->info.lpVtbl = (IAsyncInfoVtbl *)&info_table;
	self->refs = 1;
	InterlockedIncrement(&objects);
	return self;
}

/* A shutdown, as ShutdownStarting's handlers receive it: each deferral they take holds it back, and the queue goes on running its work,
 * until the deferral is completed. */
typedef __x_ABI_CWindows_CSystem_CIDispatcherQueueShutdownStartingEventArgs starting_args;
typedef __x_ABI_CWindows_CFoundation_CIDeferral deferral_iface;

struct shutdown {
	starting_args iface;
	LONG refs, pending;
	struct queue *queue;
};

struct deferral {
	deferral_iface iface;
	__x_ABI_CWindows_CFoundation_CIClosable closable;
	LONG refs, completed;
	struct shutdown *shutdown;
};

#define SHUTDOWN(iface) ((struct shutdown *)((char *)(iface) - offsetof(struct shutdown, iface)))
#define DEFERRAL(iface, member) ((struct deferral *)((char *)(iface) - offsetof(struct deferral, member)))

static ULONG shutdown_release(struct shutdown *self)
{
	const ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		queue_release(self->queue);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

/* A step of the shutdown sent to the queue's thread, which the message holds a reference for. */
static void post_shutdown(struct queue *queue, BOOL finish)
{
	queue_reference(queue);
	if (!PostMessageW(queue->window, WM_QUEUE_SHUTDOWN, finish, (LPARAM)queue))
		queue_release(queue);
}

/* The last deferral lets the shutdown finish, on the queue's thread. */
static void shutdown_step(struct shutdown *self)
{
	if (InterlockedDecrement(&self->pending))
		return;
	if (GetCurrentThreadId() == self->queue->thread)
		shutdown_finish(self->queue);
	else
		post_shutdown(self->queue, TRUE);
}

static HRESULT deferral_query(struct deferral *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, &IID___x_ABI_CWindows_CFoundation_CIDeferral))
		*out = &self->iface;
	else if (IsEqualIID(iid, &IID___x_ABI_CWindows_CFoundation_CIClosable))
		*out = &self->closable;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG deferral_release(struct deferral *self)
{
	ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		shutdown_release(self->shutdown);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

// Completing and closing are the same, and only the first counts.
static HRESULT deferral_complete(struct deferral *self)
{
	if (!InterlockedExchange(&self->completed, 1))
		shutdown_step(self->shutdown);
	return S_OK;
}

static HRESULT WINAPI deferral_query_one(deferral_iface *iface, REFIID iid, void **out) { return deferral_query(DEFERRAL(iface, iface), iid, out); }
static ULONG WINAPI deferral_reference(deferral_iface *iface) { return InterlockedIncrement(&DEFERRAL(iface, iface)->refs); }
static ULONG WINAPI deferral_release_one(deferral_iface *iface) { return deferral_release(DEFERRAL(iface, iface)); }
static HRESULT WINAPI deferral_iids(deferral_iface *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI deferral_name(deferral_iface *iface, HSTRING *name) { return inspectable_name(L"Windows.Foundation.Deferral", name); }
static HRESULT WINAPI deferral_trust(deferral_iface *iface, TrustLevel *level) { return inspectable_trust(level); }
static HRESULT WINAPI deferral_complete_one(deferral_iface *iface) { return deferral_complete(DEFERRAL(iface, iface)); }

static HRESULT WINAPI closable_query(__x_ABI_CWindows_CFoundation_CIClosable *iface, REFIID iid, void **out)
{
	return deferral_query(DEFERRAL(iface, closable), iid, out);
}
static ULONG WINAPI closable_reference(__x_ABI_CWindows_CFoundation_CIClosable *iface) { return InterlockedIncrement(&DEFERRAL(iface, closable)->refs); }
static ULONG WINAPI closable_release(__x_ABI_CWindows_CFoundation_CIClosable *iface) { return deferral_release(DEFERRAL(iface, closable)); }
static HRESULT WINAPI closable_close(__x_ABI_CWindows_CFoundation_CIClosable *iface) { return deferral_complete(DEFERRAL(iface, closable)); }

static const __x_ABI_CWindows_CFoundation_CIDeferralVtbl deferral_table = {deferral_query_one, deferral_reference, deferral_release_one,
	deferral_iids, deferral_name, deferral_trust, deferral_complete_one};
static const __x_ABI_CWindows_CFoundation_CIClosableVtbl closable_table = {closable_query, closable_reference, closable_release,
	(void *)deferral_iids, (void *)deferral_name, (void *)deferral_trust, closable_close};

static HRESULT WINAPI starting_query(starting_args *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IInspectable) && !IsEqualIID(iid, &IID_IAgileObject) &&
		!IsEqualIID(iid, &IID___x_ABI_CWindows_CSystem_CIDispatcherQueueShutdownStartingEventArgs) && !IsEqualIID(iid, &ms_starting_iid)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = iface;
	InterlockedIncrement(&SHUTDOWN(iface)->refs);
	return S_OK;
}
static ULONG WINAPI starting_reference(starting_args *iface) { return InterlockedIncrement(&SHUTDOWN(iface)->refs); }
static ULONG WINAPI starting_release(starting_args *iface)
{
	return shutdown_release(SHUTDOWN(iface));
}
static HRESULT WINAPI starting_iids(starting_args *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI starting_name(starting_args *iface, HSTRING *name)
{
	return inspectable_name(L"Windows.System.DispatcherQueueShutdownStartingEventArgs", name);
}
static HRESULT WINAPI starting_trust(starting_args *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI starting_deferral(starting_args *iface, deferral_iface **out)
{
	struct shutdown *shutdown = SHUTDOWN(iface);
	if (!out)
		return E_POINTER;
	struct deferral *self = ALLOC(sizeof *self);
	*out = self ? &self->iface : NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = (__x_ABI_CWindows_CFoundation_CIDeferralVtbl *)&deferral_table;
	self->closable.lpVtbl = (__x_ABI_CWindows_CFoundation_CIClosableVtbl *)&closable_table;
	self->refs = 1;
	self->shutdown = shutdown;
	InterlockedIncrement(&shutdown->refs);
	InterlockedIncrement(&shutdown->pending);
	InterlockedIncrement(&objects);
	return S_OK;
}

static const __x_ABI_CWindows_CSystem_CIDispatcherQueueShutdownStartingEventArgsVtbl starting_table = {starting_query, starting_reference,
	starting_release, starting_iids, starting_name, starting_trust, starting_deferral};

/* On the queue's thread: it stops taking work, its handlers hear that it has shut down, the operations waiting on that complete, and a
 * thread of its own leaves its loop once the work already posted has run. */
static void shutdown_finish(struct queue *queue)
{
	EnterCriticalSection(&queues_lock);
	queue->shut = 2;
	struct action *waiting = queue->waiting;
	queue->waiting = NULL;
	LeaveCriticalSection(&queues_lock);
	struct ms_queue *face = living_face(queue);
	if (face)
		raise_event(&face->framework_completed, &face->one, NULL);
	raise_event(&queue->completed, &queue->one, NULL);
	if (face) {
		raise_event(&face->completed, &face->one, NULL);
		face_release(face);
	}
	while (waiting) {
		struct action *next = waiting->next;
		finish_action(waiting);
		action_release(waiting);
		waiting = next;
	}
	if (queue->dedicated)
		PostQuitMessage(0);
}

/* On the queue's thread: its handlers hear that it is shutting down, and it finishes once they have completed their deferrals. */
static void shutdown_start(struct queue *queue)
{
	if (InterlockedCompareExchange(&queue->shut, 1, 0))
		return;
	struct shutdown *self = ALLOC(sizeof *self);
	if (!self) {
		raise_event(&queue->starting, &queue->one, NULL);
		shutdown_finish(queue);
		return;
	}
	self->iface.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueueShutdownStartingEventArgsVtbl *)&starting_table;
	self->refs = self->pending = 1;
	self->queue = queue;
	queue_reference(queue);
	InterlockedIncrement(&objects);
	raise_event(&queue->starting, &queue->one, &self->iface);
	struct ms_queue *face = living_face(queue);
	if (face) {
		raise_event(&face->starting, &face->one, &self->iface);
		raise_event(&face->framework_starting, &face->one, &self->iface);
		face_release(face);
	}
	shutdown_step(self);
	shutdown_release(self);
}

/* The shutdown runs on the queue's thread, at once when that is the caller's; the action, given a reference, completes with it. */
static void shutdown_request(struct queue *queue, struct action *action)
{
	EnterCriticalSection(&queues_lock);
	const BOOL over = queue->shut == 2;
	if (action && !over) {
		InterlockedIncrement(&action->refs);
		action->next = queue->waiting;
		queue->waiting = action;
	}
	LeaveCriticalSection(&queues_lock);
	if (over) {
		if (action)
			finish_action(action);
	} else if (GetCurrentThreadId() == queue->thread)
		shutdown_start(queue);
	else
		post_shutdown(queue, FALSE);
}

/* The Microsoft.UI.Dispatching object of a queue, made the first time it is asked for and given a reference. */
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueVtbl face_one_table;
static const __x_ABI_CWindows_CSystem_CIDispatcherQueue2Vtbl face_two_table;
static const struct ms_queue3_table face_three_table;

static struct ms_queue *living_face(struct queue *queue)
{
	EnterCriticalSection(&queues_lock);
	struct ms_queue *face = queue->face;
	if (face)
		InterlockedIncrement(&face->refs);
	LeaveCriticalSection(&queues_lock);
	return face;
}

static struct ms_queue *face_of(struct queue *queue)
{
	struct ms_queue *face = living_face(queue), *made = NULL;
	if (face || !(made = ALLOC(sizeof *made)))
		return face;
	made->one.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueueVtbl *)&face_one_table;
	made->two.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueue2Vtbl *)&face_two_table;
	made->three.lpVtbl = &face_three_table;
	made->refs = 1;
	winrt_weak_source_init(&made->source, (IUnknown *)&made->one, &made->refs);
	made->queue = queue;
	handlers_init(&made->starting);
	handlers_init(&made->completed);
	handlers_init(&made->framework_starting);
	handlers_init(&made->framework_completed);
	EnterCriticalSection(&queues_lock);
	if ((face = queue->face))
		InterlockedIncrement(&face->refs);
	else
		queue->face = made;
	LeaveCriticalSection(&queues_lock);
	if (face) {
		handlers_free(&made->starting);
		handlers_free(&made->completed);
		handlers_free(&made->framework_starting);
		handlers_free(&made->framework_completed);
		FREE(made);
		return face;
	}
	queue_reference(queue);
	InterlockedIncrement(&objects);
	return made;
}

static ULONG face_release(struct ms_queue *self)
{
	EnterCriticalSection(&queues_lock);
	const ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs)
		self->queue->face = NULL;
	LeaveCriticalSection(&queues_lock);
	if (!refs) {
		winrt_weak_source_end(&self->source);
		handlers_free(&self->starting);
		handlers_free(&self->completed);
		handlers_free(&self->framework_starting);
		handlers_free(&self->framework_completed);
		queue_release(self->queue);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

static HRESULT face_query(struct ms_queue *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, &ms_queue_iid))
		*out = &self->one;
	else if (IsEqualIID(iid, &ms_queue2_iid))
		*out = &self->two;
	else if (IsEqualIID(iid, &ms_queue3_iid))
		*out = &self->three;
	else if (IsEqualIID(iid, &IID_IWeakReferenceSource))
		*out = &self->source.iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static HRESULT WINAPI face_one_query(queue1 *iface, REFIID iid, void **out) { return face_query(FACE(iface, one), iid, out); }
static ULONG WINAPI face_one_reference(queue1 *iface) { return InterlockedIncrement(&FACE(iface, one)->refs); }
static ULONG WINAPI face_one_release(queue1 *iface) { return face_release(FACE(iface, one)); }
static HRESULT WINAPI face_one_name(queue1 *iface, HSTRING *name) { return inspectable_name(ms_queue_class, name); }

static HRESULT WINAPI face_create_timer(queue1 *iface, timer_iface **out)
{
	return out ? new_timer(FACE(iface, one)->queue, TRUE, out) : E_POINTER;
}

static HRESULT WINAPI face_enqueue(queue1 *iface, work_handler *work, boolean *out) { return enqueue(FACE(iface, one)->queue, work, out); }

static HRESULT WINAPI face_enqueue_priority(queue1 *iface, __x_ABI_CWindows_CSystem_CDispatcherQueuePriority priority, work_handler *work,
	boolean *out)
{
	return enqueue(FACE(iface, one)->queue, work, out);
}

static HRESULT WINAPI face_add_starting(queue1 *iface, void *handler, token *out) { return handlers_add(&FACE(iface, one)->starting, handler, out); }
static HRESULT WINAPI face_remove_starting(queue1 *iface, token value) { return handlers_remove(&FACE(iface, one)->starting, value); }
static HRESULT WINAPI face_add_completed(queue1 *iface, void *handler, token *out) { return handlers_add(&FACE(iface, one)->completed, handler, out); }
static HRESULT WINAPI face_remove_completed(queue1 *iface, token value) { return handlers_remove(&FACE(iface, one)->completed, value); }

static HRESULT WINAPI face_two_query(queue2 *iface, REFIID iid, void **out) { return face_query(FACE(iface, two), iid, out); }
static ULONG WINAPI face_two_reference(queue2 *iface) { return InterlockedIncrement(&FACE(iface, two)->refs); }
static ULONG WINAPI face_two_release(queue2 *iface) { return face_release(FACE(iface, two)); }
static HRESULT WINAPI face_two_name(queue2 *iface, HSTRING *name) { return inspectable_name(ms_queue_class, name); }

static HRESULT WINAPI face_access(queue2 *iface, boolean *out)
{
	if (!out)
		return E_POINTER;
	*out = GetCurrentThreadId() == FACE(iface, two)->queue->thread;
	return S_OK;
}

static const __x_ABI_CWindows_CSystem_CIDispatcherQueueVtbl face_one_table = {face_one_query, face_one_reference, face_one_release,
	(void *)one_iids, face_one_name, (void *)one_trust, face_create_timer, face_enqueue, face_enqueue_priority, (void *)face_add_starting,
	face_remove_starting, (void *)face_add_completed, face_remove_completed};
static const __x_ABI_CWindows_CSystem_CIDispatcherQueue2Vtbl face_two_table = {face_two_query, face_two_reference, face_two_release,
	(void *)two_iids, face_two_name, (void *)two_trust, face_access};

/* DispatcherExitDeferral: while one given to RunEventLoop is not completed, the loop runs on after it has been asked to end. */
typedef struct exit_deferral exit_deferral;
struct exit_deferral {
	const struct exit_deferral_table {
		HRESULT (WINAPI *query)(exit_deferral *, REFIID, void **);
		ULONG (WINAPI *reference)(exit_deferral *);
		ULONG (WINAPI *release)(exit_deferral *);
		HRESULT (WINAPI *iids)(exit_deferral *, ULONG *, IID **);
		HRESULT (WINAPI *name)(exit_deferral *, HSTRING *);
		HRESULT (WINAPI *trust)(exit_deferral *, TrustLevel *);
		HRESULT (WINAPI *complete)(exit_deferral *);
	} *lpVtbl;
	LONG refs, completed;
	/* The thread whose loop waits on it, woken when it completes. */
	DWORD thread;
};

static HRESULT WINAPI exit_deferral_query(exit_deferral *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IInspectable) && !IsEqualIID(iid, &IID_IAgileObject) &&
		!IsEqualIID(iid, &ms_exit_deferral_iid)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = self;
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG WINAPI exit_deferral_reference(exit_deferral *self) { return InterlockedIncrement(&self->refs); }

static ULONG WINAPI exit_deferral_release(exit_deferral *self)
{
	const ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

static HRESULT WINAPI exit_deferral_iids(exit_deferral *self, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI exit_deferral_name(exit_deferral *self, HSTRING *name) { return inspectable_name(ms_deferral_class, name); }
static HRESULT WINAPI exit_deferral_trust(exit_deferral *self, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI exit_deferral_complete(exit_deferral *self)
{
	if (!InterlockedExchange(&self->completed, 1) && self->thread)
		PostThreadMessageW(self->thread, WM_NULL, 0, 0);
	return S_OK;
}

static const struct exit_deferral_table exit_deferral_table = {exit_deferral_query, exit_deferral_reference, exit_deferral_release,
	exit_deferral_iids, exit_deferral_name, exit_deferral_trust, exit_deferral_complete};

static HRESULT new_exit_deferral(IInspectable **out)
{
	exit_deferral *self = ALLOC(sizeof *self);
	*out = (IInspectable *)self;
	if (!self)
		return E_OUTOFMEMORY;
	self->lpVtbl = &exit_deferral_table;
	self->refs = 1;
	InterlockedIncrement(&objects);
	return S_OK;
}

enum { continue_on_quit = 1, quit_only_local_loop = 2 };

/* RunEventLoop: the thread's messages until EnqueueEventLoopExit's request reaches this loop, the innermost, or WM_QUIT does unless the
 * options say to go on; then until the deferral, if any, completes. A quit goes on to the loops outside unless the options keep it here. */
static HRESULT run_loop(struct queue *queue, UINT32 options, exit_deferral *deferral)
{
	if (GetCurrentThreadId() != queue->thread)
		return RPC_E_WRONG_THREAD;
	BOOL quitting = FALSE, got;
	WPARAM quit = 0;
	MSG message;
	queue->loops++;
	while ((got = GetMessageW(&message, NULL, 0, 0)) != -1) {
		if (!got) {
			if (options & continue_on_quit)
				continue;
			quitting = TRUE;
			quit = message.wParam;
			break;
		}
		if (message.hwnd == queue->window && message.message == WM_QUEUE_EXIT_LOOP)
			break;
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	if (deferral)
		deferral->thread = queue->thread;
	while (deferral && !deferral->completed && (got = GetMessageW(&message, NULL, 0, 0)) != -1) {
		if (!got) {
			quitting = TRUE;
			quit = message.wParam;
			continue;
		}
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	queue->loops--;
	if (quitting && !(options & quit_only_local_loop))
		PostQuitMessage((int)quit);
	return S_OK;
}

static HRESULT WINAPI face_three_query(ms_queue3 *iface, REFIID iid, void **out) { return face_query(FACE(iface, three), iid, out); }
static ULONG WINAPI face_three_reference(ms_queue3 *iface) { return InterlockedIncrement(&FACE(iface, three)->refs); }
static ULONG WINAPI face_three_release(ms_queue3 *iface) { return face_release(FACE(iface, three)); }
static HRESULT WINAPI face_three_iids(ms_queue3 *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI face_three_name(ms_queue3 *iface, HSTRING *name) { return inspectable_name(ms_queue_class, name); }
static HRESULT WINAPI face_three_trust(ms_queue3 *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI face_enqueue_exit(ms_queue3 *iface)
{
	struct queue *queue = FACE(iface, three)->queue;
	return queue->shut == 2 || PostMessageW(queue->window, WM_QUEUE_EXIT_LOOP, 0, 0) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

/* The thread's Windows.System queue is this same queue. */
static HRESULT WINAPI face_ensure_system(ms_queue3 *iface) { return S_OK; }

static HRESULT WINAPI face_run(ms_queue3 *iface) { return run_loop(FACE(iface, three)->queue, 0, NULL); }

static HRESULT WINAPI face_run_with(ms_queue3 *iface, UINT32 options, IInspectable *given)
{
	exit_deferral *deferral = NULL;
	if (given && FAILED(IInspectable_QueryInterface(given, &ms_exit_deferral_iid, (void **)&deferral)))
		return E_INVALIDARG;
	const HRESULT result = run_loop(FACE(iface, three)->queue, options, deferral);
	if (deferral)
		deferral->lpVtbl->release(deferral);
	return result;
}

static HRESULT WINAPI face_add_framework_starting(ms_queue3 *iface, void *handler, token *out)
{
	return handlers_add(&FACE(iface, three)->framework_starting, handler, out);
}

static HRESULT WINAPI face_remove_framework_starting(ms_queue3 *iface, token value)
{
	return handlers_remove(&FACE(iface, three)->framework_starting, value);
}

static HRESULT WINAPI face_add_framework_completed(ms_queue3 *iface, void *handler, token *out)
{
	return handlers_add(&FACE(iface, three)->framework_completed, handler, out);
}

static HRESULT WINAPI face_remove_framework_completed(ms_queue3 *iface, token value)
{
	return handlers_remove(&FACE(iface, three)->framework_completed, value);
}

static const struct ms_queue3_table face_three_table = {face_three_query, face_three_reference, face_three_release, face_three_iids,
	face_three_name, face_three_trust, face_enqueue_exit, face_ensure_system, face_run, face_run_with, face_add_framework_starting,
	face_remove_framework_starting, face_add_framework_completed, face_remove_framework_completed};

/* The controller: the queue it made, and the thread it started for it when it is a dedicated one. */
/* IDispatcherQueueController2 of Microsoft.UI.Dispatching. */
typedef struct controller2 controller2;
struct controller2 {
	const struct controller2_table {
		HRESULT (WINAPI *query)(controller2 *, REFIID, void **);
		ULONG (WINAPI *reference)(controller2 *);
		ULONG (WINAPI *release)(controller2 *);
		HRESULT (WINAPI *iids)(controller2 *, ULONG *, IID **);
		HRESULT (WINAPI *name)(controller2 *, HSTRING *);
		HRESULT (WINAPI *trust)(controller2 *, TrustLevel *);
		HRESULT (WINAPI *shutdown_queue)(controller2 *);
	} *lpVtbl;
};

/* A controller of Microsoft.UI.Dispatching answers its interfaces and hands out the queue's object of that namespace. */
struct controller {
	controller_iface iface;
	controller2 second;
	LONG refs;
	struct queue *queue;
	HANDLE thread;
	BOOL microsoft;
};

#define CONTROLLER(iface) ((struct controller *)((char *)(iface) - offsetof(struct controller, iface)))
#define CONTROLLER2(iface) ((struct controller *)((char *)(iface) - offsetof(struct controller, second)))

static HRESULT WINAPI controller_query(controller_iface *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	struct controller *self = CONTROLLER(iface);
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, self->microsoft ? &ms_controller_iid : &IID___x_ABI_CWindows_CSystem_CIDispatcherQueueController))
		*out = iface;
	else if (self->microsoft && IsEqualIID(iid, &ms_controller2_iid))
		*out = &self->second;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG WINAPI controller_reference(controller_iface *iface) { return InterlockedIncrement(&CONTROLLER(iface)->refs); }

static ULONG WINAPI controller_release(controller_iface *iface)
{
	struct controller *self = CONTROLLER(iface);
	ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		queue_release(self->queue);
		if (self->thread)
			CloseHandle(self->thread);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return refs;
}

static HRESULT WINAPI controller_iids(controller_iface *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI controller_name(controller_iface *iface, HSTRING *name)
{
	return inspectable_name(CONTROLLER(iface)->microsoft ? ms_controller_class : controller_class, name);
}
static HRESULT WINAPI controller_trust(controller_iface *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI controller_queue(controller_iface *iface, queue1 **out)
{
	if (!out)
		return E_POINTER;
	struct controller *self = CONTROLLER(iface);
	if (self->microsoft) {
		struct ms_queue *face = face_of(self->queue);
		*out = face ? &face->one : NULL;
		return face ? S_OK : E_OUTOFMEMORY;
	}
	*out = &self->queue->one;
	queue_reference(self->queue);
	return S_OK;
}

static HRESULT WINAPI controller_shutdown(controller_iface *iface, action_iface **out)
{
	if (!out)
		return E_POINTER;
	struct action *action = new_action();
	*out = action ? &action->action : NULL;
	if (!action)
		return E_OUTOFMEMORY;
	shutdown_request(CONTROLLER(iface)->queue, action);
	return S_OK;
}

static const __x_ABI_CWindows_CSystem_CIDispatcherQueueControllerVtbl controller_table = {controller_query, controller_reference,
	controller_release, controller_iids, controller_name, controller_trust, controller_queue, controller_shutdown};

static HRESULT WINAPI second_query(controller2 *iface, REFIID iid, void **out) { return controller_query(&CONTROLLER2(iface)->iface, iid, out); }
static ULONG WINAPI second_reference(controller2 *iface) { return controller_reference(&CONTROLLER2(iface)->iface); }
static ULONG WINAPI second_release(controller2 *iface) { return controller_release(&CONTROLLER2(iface)->iface); }
static HRESULT WINAPI second_iids(controller2 *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI second_name(controller2 *iface, HSTRING *name) { return inspectable_name(ms_controller_class, name); }
static HRESULT WINAPI second_trust(controller2 *iface, TrustLevel *level) { return inspectable_trust(level); }

/* ShutdownQueue returns once the queue has shut down: on its own thread it runs the queue's work meanwhile, which may complete the
 * deferrals its handlers took. */
static HRESULT WINAPI second_shutdown(controller2 *iface)
{
	struct queue *queue = CONTROLLER2(iface)->queue;
	struct action *action = new_action();
	if (!action || !(action->signal = CreateEventW(NULL, TRUE, FALSE, NULL))) {
		if (action)
			action_release(action);
		return E_OUTOFMEMORY;
	}
	shutdown_request(queue, action);
	if (GetCurrentThreadId() != queue->thread)
		WaitForSingleObject(action->signal, INFINITE);
	MSG message;
	BOOL got = 1;
	while (!action->done && (got = GetMessageW(&message, NULL, 0, 0)) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	if (!got)
		PostQuitMessage((int)message.wParam);
	action_release(action);
	return S_OK;
}

static const struct controller2_table second_table = {second_query, second_reference, second_release, second_iids, second_name,
	second_trust, second_shutdown};

/* A dedicated thread: it makes its queue, hands it over, and runs its message loop until the queue is shut down. */
struct start {
	HANDLE ready;
	struct queue *queue;
	DWORD apartment;
};

static DWORD WINAPI dedicated_thread(void *context)
{
	struct start *start = context;
	HRESULT (WINAPI *initialize)(void *, DWORD) = NULL;
	HMODULE ole = start->apartment != DQTAT_COM_NONE ? LoadLibraryW(L"ole32.dll") : NULL;
	if (ole && (initialize = (void *)GetProcAddress(ole, "CoInitializeEx")))
		initialize(NULL, COINIT_APARTMENTTHREADED);
	struct queue *queue = new_queue();
	if (queue)
		queue_reference(queue);
	start->queue = queue;
	SetEvent(start->ready);
	if (!queue)
		return 1;
	queue->dedicated = TRUE;
	MSG message;
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}
	DestroyWindow(queue->window);
	queue->window = NULL;
	queue_release(queue);
	return 0;
}

static HRESULT new_controller(DWORD type, DWORD apartment, BOOL microsoft, controller_iface **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	struct controller *self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = (__x_ABI_CWindows_CSystem_CIDispatcherQueueControllerVtbl *)&controller_table;
	self->second.lpVtbl = &second_table;
	self->microsoft = microsoft;
	self->refs = 1;
	if (type == DQTYPE_THREAD_CURRENT) {
		// A thread has one queue.
		struct queue *existing = queue_of_thread(GetCurrentThreadId());
		if (existing) {
			queue_release(existing);
			FREE(self);
			return RPC_E_WRONG_THREAD;
		}
		self->queue = new_queue();
	} else {
		struct start start = {CreateEventW(NULL, TRUE, FALSE, NULL), NULL, apartment};
		if (start.ready && (self->thread = CreateThread(NULL, 0, dedicated_thread, &start, 0, NULL)))
			WaitForSingleObject(start.ready, INFINITE);
		if (start.ready)
			CloseHandle(start.ready);
		self->queue = start.queue;
	}
	if (!self->queue) {
		if (self->thread)
			CloseHandle(self->thread);
		FREE(self);
		return E_OUTOFMEMORY;
	}
	InterlockedIncrement(&objects);
	*out = &self->iface;
	return S_OK;
}

/* The options come by value, as the declaration in dispatcherqueue.h has them. */
__declspec(dllexport) HRESULT WINAPI CreateDispatcherQueueController(DispatcherQueueOptions options, controller_iface **out)
{
	if (options.dwSize != sizeof options || (options.threadType != DQTYPE_THREAD_DEDICATED && options.threadType != DQTYPE_THREAD_CURRENT) ||
		options.apartmentType > DQTAT_COM_STA)
		return E_INVALIDARG;
	return new_controller(options.threadType, options.apartmentType, FALSE, out);
}

/* The activation factories: DispatcherQueue's statics give the calling thread's queue, the controller's make one on a thread of its own. */
struct factory {
	IActivationFactory iface;
	const WCHAR *name;
	const IID *statics_iid;
	const void *statics;
	/* What ActivateInstance makes, for the one class that has a default constructor. */
	HRESULT (*activate)(IInspectable **);
};

static HRESULT WINAPI factory_query(IActivationFactory *iface, REFIID iid, void **out);
static ULONG WINAPI factory_reference(IActivationFactory *iface) { return 2; }
static ULONG WINAPI factory_release(IActivationFactory *iface) { return 1; }
static HRESULT WINAPI factory_iids(IActivationFactory *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI factory_name(IActivationFactory *iface, HSTRING *name) { return inspectable_name(((struct factory *)iface)->name, name); }
static HRESULT WINAPI factory_trust(IActivationFactory *iface, TrustLevel *level) { return inspectable_trust(level); }
static HRESULT WINAPI factory_activate(IActivationFactory *iface, IInspectable **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	const struct factory *self = (struct factory *)iface;
	return self->activate ? self->activate(out) : E_NOTIMPL;
}

static IActivationFactoryVtbl factory_table = {factory_query, factory_reference, factory_release, factory_iids, factory_name, factory_trust,
	factory_activate};

static HRESULT WINAPI statics_query(void *iface, REFIID iid, void **out);
static ULONG WINAPI statics_reference(void *iface) { return 2; }
static ULONG WINAPI statics_release(void *iface) { return 1; }
static HRESULT WINAPI statics_iids(void *iface, ULONG *count, IID **iids) { return inspectable_iids(count, iids); }
static HRESULT WINAPI statics_trust(void *iface, TrustLevel *level) { return inspectable_trust(level); }

static HRESULT WINAPI queue_statics_name(queue_statics *iface, HSTRING *name) { return inspectable_name(queue_class, name); }

// The queue of the calling thread, or none: a thread without a queue answers NULL with success.
static HRESULT WINAPI queue_statics_current(queue_statics *iface, queue1 **out)
{
	if (!out)
		return E_POINTER;
	struct queue *queue = queue_of_thread(GetCurrentThreadId());
	*out = queue ? &queue->one : NULL;
	return S_OK;
}

static HRESULT WINAPI controller_statics_name(controller_statics *iface, HSTRING *name) { return inspectable_name(controller_class, name); }

static HRESULT WINAPI controller_statics_create(controller_statics *iface, controller_iface **out)
{
	return new_controller(DQTYPE_THREAD_DEDICATED, DQTAT_COM_NONE, FALSE, out);
}

static HRESULT WINAPI ms_queue_statics_name(queue_statics *iface, HSTRING *name) { return inspectable_name(ms_queue_class, name); }

static HRESULT WINAPI ms_queue_statics_current(queue_statics *iface, queue1 **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	struct queue *queue = queue_of_thread(GetCurrentThreadId());
	if (!queue)
		return S_OK;
	struct ms_queue *face = face_of(queue);
	queue_release(queue);
	*out = face ? &face->one : NULL;
	return face ? S_OK : E_OUTOFMEMORY;
}

/* IDispatcherQueueControllerStatics of Microsoft.UI.Dispatching, which can also give the calling thread a queue. */
typedef struct ms_controller_statics ms_controller_statics;
struct ms_controller_statics {
	const struct ms_controller_statics_table {
		HRESULT (WINAPI *query)(void *, REFIID, void **);
		ULONG (WINAPI *reference)(void *);
		ULONG (WINAPI *release)(void *);
		HRESULT (WINAPI *iids)(void *, ULONG *, IID **);
		HRESULT (WINAPI *name)(ms_controller_statics *, HSTRING *);
		HRESULT (WINAPI *trust)(void *, TrustLevel *);
		HRESULT (WINAPI *create_dedicated)(ms_controller_statics *, controller_iface **);
		HRESULT (WINAPI *create_current)(ms_controller_statics *, controller_iface **);
	} *lpVtbl;
};

static HRESULT WINAPI ms_controller_statics_name(ms_controller_statics *iface, HSTRING *name)
{
	return inspectable_name(ms_controller_class, name);
}

static HRESULT WINAPI ms_controller_statics_dedicated(ms_controller_statics *iface, controller_iface **out)
{
	return new_controller(DQTYPE_THREAD_DEDICATED, DQTAT_COM_NONE, TRUE, out);
}

static HRESULT WINAPI ms_controller_statics_current(ms_controller_statics *iface, controller_iface **out)
{
	return new_controller(DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE, TRUE, out);
}

static const __x_ABI_CWindows_CSystem_CIDispatcherQueueStaticsVtbl queue_statics_table = {(void *)statics_query, (void *)statics_reference,
	(void *)statics_release, (void *)statics_iids, queue_statics_name, (void *)statics_trust, queue_statics_current};
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueControllerStaticsVtbl controller_statics_table = {(void *)statics_query,
	(void *)statics_reference, (void *)statics_release, (void *)statics_iids, controller_statics_name, (void *)statics_trust,
	controller_statics_create};
static queue_statics queue_statics_object = {(__x_ABI_CWindows_CSystem_CIDispatcherQueueStaticsVtbl *)&queue_statics_table};
static controller_statics controller_statics_object = {(__x_ABI_CWindows_CSystem_CIDispatcherQueueControllerStaticsVtbl *)&controller_statics_table};
static const __x_ABI_CWindows_CSystem_CIDispatcherQueueStaticsVtbl ms_queue_statics_table = {(void *)statics_query, (void *)statics_reference,
	(void *)statics_release, (void *)statics_iids, ms_queue_statics_name, (void *)statics_trust, ms_queue_statics_current};
static const struct ms_controller_statics_table ms_controller_statics_table = {statics_query, statics_reference, statics_release,
	statics_iids, ms_controller_statics_name, statics_trust, ms_controller_statics_dedicated, ms_controller_statics_current};
static queue_statics ms_queue_statics_object = {(__x_ABI_CWindows_CSystem_CIDispatcherQueueStaticsVtbl *)&ms_queue_statics_table};
static ms_controller_statics ms_controller_statics_object = {&ms_controller_statics_table};

static struct factory factories[] = {
	{{&factory_table}, queue_class, &IID___x_ABI_CWindows_CSystem_CIDispatcherQueueStatics, &queue_statics_object},
	{{&factory_table}, controller_class, &IID___x_ABI_CWindows_CSystem_CIDispatcherQueueControllerStatics, &controller_statics_object},
	{{&factory_table}, ms_queue_class, &ms_queue_statics_iid, &ms_queue_statics_object},
	{{&factory_table}, ms_controller_class, &ms_controller_statics_iid, &ms_controller_statics_object},
	{{&factory_table}, ms_deferral_class, NULL, NULL, new_exit_deferral},
};

static HRESULT WINAPI factory_query(IActivationFactory *iface, REFIID iid, void **out)
{
	struct factory *self = (struct factory *)iface;
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IInspectable) || IsEqualIID(iid, &IID_IAgileObject) ||
		IsEqualIID(iid, &IID_IActivationFactory)) {
		*out = iface;
		return S_OK;
	}
	if (self->statics_iid && IsEqualIID(iid, self->statics_iid)) {
		*out = (void *)self->statics;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

// The statics answer for their factory: the factory whose statics object this is.
static HRESULT WINAPI statics_query(void *iface, REFIID iid, void **out)
{
	for (UINT index = 0; index < ARRAYSIZE(factories); index++)
		if (factories[index].statics == iface)
			return factory_query(&factories[index].iface, iid, out);
	return E_NOINTERFACE;
}

__declspec(dllexport) HRESULT WINAPI DllGetActivationFactory(HSTRING name, IActivationFactory **out)
{
	UINT32 length = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	for (UINT index = 0; index < ARRAYSIZE(factories); index++)
		if (length == (UINT32)lstrlenW(factories[index].name) && CompareStringOrdinal(text, (int)length, factories[index].name, -1, FALSE) == CSTR_EQUAL) {
			*out = &factories[index].iface;
			return S_OK;
		}
	return CLASS_E_CLASSNOTAVAILABLE;
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		module = instance;
		DisableThreadLibraryCalls(instance);
		InitializeCriticalSection(&queues_lock);
		WNDCLASSW kind = {0};
		kind.lpfnWndProc = queue_window;
		kind.hInstance = instance;
		kind.lpszClassName = window_class;
		RegisterClassW(&kind);
	} else if (reason == DLL_PROCESS_DETACH && !reserved) {
		UnregisterClassW(window_class, instance);
		DeleteCriticalSection(&queues_lock);
	}
	return TRUE;
}
