/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * rtworkq: the queues of work that Media Foundation runs on, by themselves. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#define __WINESRC__
#include <rtworkq.h>
#undef __WINESRC__

#define RTWQ_CALLBACK_QUEUE_STANDARD 1
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "work_queues_answers.inc"
#endif

DEFINE_GUID(platform_events, 0x63d9255a, 0x7ff1, 0x4b61, 0x8f, 0xaf, 0xed, 0x64, 0x60, 0xda, 0xcf, 0x2b);

#define CALLS(use) \
	use(HRESULT, RtwqStartup, (void)) use(HRESULT, RtwqShutdown, (void)) use(HRESULT, RtwqLockPlatform, (void)) use(HRESULT, RtwqUnlockPlatform, (void)) \
	use(HRESULT, RtwqLockWorkQueue, (DWORD)) use(HRESULT, RtwqUnlockWorkQueue, (DWORD)) use(HRESULT, RtwqAllocateWorkQueue, (RTWQ_WORKQUEUE_TYPE, DWORD *)) \
	use(HRESULT, RtwqAllocateSerialWorkQueue, (DWORD, DWORD *)) use(HRESULT, RtwqLockSharedWorkQueue, (const WCHAR *, LONG, DWORD *, DWORD *)) \
	use(HRESULT, RtwqPutWorkItem, (DWORD, LONG, IRtwqAsyncResult *)) use(HRESULT, RtwqPutWaitingWorkItem, (HANDLE, LONG, IRtwqAsyncResult *, RTWQWORKITEM_KEY *)) \
	use(HRESULT, RtwqScheduleWorkItem, (IRtwqAsyncResult *, INT64, RTWQWORKITEM_KEY *)) use(HRESULT, RtwqCancelWorkItem, (RTWQWORKITEM_KEY)) \
	use(HRESULT, RtwqInvokeCallback, (IRtwqAsyncResult *)) use(HRESULT, RtwqCreateAsyncResult, (IUnknown *, IRtwqAsyncCallback *, IUnknown *, IRtwqAsyncResult **)) \
	use(HRESULT, RtwqAddPeriodicCallback, (RTWQPERIODICCALLBACK, IUnknown *, DWORD *)) use(HRESULT, RtwqRemovePeriodicCallback, (DWORD)) \
	use(HRESULT, RtwqGetWorkQueueMMCSSClass, (DWORD, WCHAR *, DWORD *)) use(HRESULT, RtwqGetWorkQueueMMCSSTaskId, (DWORD, DWORD *)) \
	use(HRESULT, RtwqGetWorkQueueMMCSSPriority, (DWORD, LONG *)) use(HRESULT, RtwqSetLongRunning, (DWORD, BOOL)) use(HRESULT, RtwqSetDeadline, (DWORD, LONGLONG, HANDLE *)) \
	use(HRESULT, RtwqSetDeadline2, (DWORD, LONGLONG, LONGLONG, HANDLE *)) use(HRESULT, RtwqCancelDeadline, (HANDLE)) use(HRESULT, RtwqJoinWorkQueue, (DWORD, HANDLE, HANDLE *)) \
	use(HRESULT, RtwqUnjoinWorkQueue, (DWORD, HANDLE)) use(HRESULT, RtwqRegisterPlatformEvents, (IRtwqPlatformEvents *)) \
	use(HRESULT, RtwqUnregisterPlatformEvents, (IRtwqPlatformEvents *)) use(HRESULT, RtwqRegisterPlatformWithMMCSS, (const WCHAR *, DWORD *, LONG)) \
	use(HRESULT, RtwqUnregisterPlatformFromMMCSS, (void)) use(HRESULT, RtwqBeginRegisterWorkQueueWithMMCSS, (DWORD, const WCHAR *, DWORD, LONG, IRtwqAsyncCallback *, IUnknown *)) \
	use(HRESULT, RtwqEndRegisterWorkQueueWithMMCSS, (IRtwqAsyncResult *, DWORD *)) use(HRESULT, RtwqBeginUnregisterWorkQueueWithMMCSS, (DWORD, IRtwqAsyncCallback *, IUnknown *)) \
	use(HRESULT, RtwqEndUnregisterWorkQueueWithMMCSS, (IRtwqAsyncResult *))
#define DECLARE(type, name, arguments) static type(WINAPI *call_##name) arguments;
#define FIND(type, name, arguments) {#name, &call_##name},
CALLS(DECLARE)

typedef struct {
	IRtwqAsyncCallback face;
	volatile LONG references, invoked;
	DWORD queue, thread, order;
	HRESULT parameters;
	HANDLE done;
} worker;

static LONG turns;

static HRESULT WINAPI query(IRtwqAsyncCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IRtwqAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IRtwqAsyncCallback_AddRef(self);
	return S_OK;
}
static ULONG WINAPI add(IRtwqAsyncCallback *self) { return InterlockedIncrement(&((worker *)self)->references); }
static ULONG WINAPI release(IRtwqAsyncCallback *self) { return InterlockedDecrement(&((worker *)self)->references); }
static HRESULT WINAPI parameters(IRtwqAsyncCallback *self, DWORD *flags, DWORD *queue)
{
	*flags = 0;
	*queue = ((worker *)self)->queue;
	return ((worker *)self)->parameters;
}
static HRESULT WINAPI invoke(IRtwqAsyncCallback *self, IRtwqAsyncResult *result)
{
	worker *const own = (worker *)self;
	own->thread = GetCurrentThreadId();
	own->order = InterlockedIncrement(&turns);
	InterlockedIncrement(&own->invoked);
	SetEvent(own->done);
	return S_OK;
}
static IRtwqAsyncCallbackVtbl worker_calls = {query, add, release, parameters, invoke};

static LONG ticks;
static void WINAPI tick(IUnknown *context) { InterlockedIncrement(&ticks); }

static void make(worker *out)
{
	ZeroMemory(out, sizeof *out);
	out->face.lpVtbl = &worker_calls;
	out->references = 1;
	out->parameters = E_NOTIMPL;
	out->done = CreateEventW(NULL, FALSE, FALSE, NULL);
}

/* The thread that ran the last of its work may still hold it. */
static void leave(const worker *own)
{
	for (int tries = 0; own->references > 1 && tries < 2000; ++tries)
		Sleep(1);
	CloseHandle(own->done);
}

static void before(void)
{
	DWORD queue = 77, task = 77;
	IRtwqAsyncResult *result = NULL;
	worker one;
	make(&one);
	note("before: allocate %lx", call_RtwqAllocateWorkQueue(RTWQ_STANDARD_WORKQUEUE, &queue));
	note(" serial %lx", call_RtwqAllocateSerialWorkQueue(RTWQ_CALLBACK_QUEUE_STANDARD, &queue));
	note(" shared %lx", call_RtwqLockSharedWorkQueue(L"Audio", 0, &task, &queue));
	note(" lock %lx", call_RtwqLockWorkQueue(RTWQ_CALLBACK_QUEUE_STANDARD));
	note(" result %lx", call_RtwqCreateAsyncResult(NULL, &one.face, NULL, &result));
	if (result) {
		note(" put %lx", call_RtwqPutWorkItem(RTWQ_CALLBACK_QUEUE_STANDARD, 0, result));
		note(" schedule %lx", call_RtwqScheduleWorkItem(result, -10, NULL));
		note(" invoke %lx", call_RtwqInvokeCallback(result));
		note(" ran %d", WaitForSingleObject(one.done, 200) == WAIT_OBJECT_0);
		IRtwqAsyncResult_Release(result);
	}
	note(" periodic %lx\n", call_RtwqAddPeriodicCallback(tick, NULL, &task));
	note("lock platform %lx", call_RtwqLockPlatform());
	note(" unlock %lx", call_RtwqUnlockPlatform());
	note(" shut down %lx\n", call_RtwqShutdown());
	leave(&one);
}

static void results(void)
{
	static const struct {
		const char *name;
		const GUID *iid;
	} faces[] = {{"IUnknown", &IID_IUnknown}, {"IRtwqAsyncResult", &IID_IRtwqAsyncResult}, {"IRtwqAsyncCallback", &IID_IRtwqAsyncCallback}, {"IMarshal", &IID_IMarshal}};
	IRtwqAsyncResult *result = NULL;
	IUnknown *out;
	worker one;
	make(&one);
	note("result: %lx", call_RtwqCreateAsyncResult((IUnknown *)&one.face, &one.face, (IUnknown *)&one.face, &result));
	note(" references %ld", one.references);
	for (int at = 0; at < ARRAYSIZE(faces); ++at) {
		out = NULL;
		note(" %s", faces[at].name);
		note(" %lx", IRtwqAsyncResult_QueryInterface(result, faces[at].iid, (void **)&out));
		if (out)
			IUnknown_Release(out);
	}
	note("\n status %lx", IRtwqAsyncResult_GetStatus(result));
	note(" %lx", IRtwqAsyncResult_SetStatus(result, E_FAIL));
	note(" %lx", IRtwqAsyncResult_GetStatus(result));
	note(" state %lx", IRtwqAsyncResult_GetState(result, &out));
	note(" object %lx", IRtwqAsyncResult_GetObject(result, &out));
	note(" borrowed %d", IRtwqAsyncResult_GetStateNoAddRef(result) == (IUnknown *)&one.face);
	note(" references %ld", one.references);
	const RTWQASYNCRESULT *const inside = (const RTWQASYNCRESULT *)result;
	note(" inside %lx %d event %d", inside->hrStatusResult, inside->pCallback == &one.face, inside->hEvent != NULL);
	note(" gone %lu", IRtwqAsyncResult_Release(result));
	note(" references %ld\n", one.references);
	note("nothing: %lx", call_RtwqCreateAsyncResult(NULL, NULL, NULL, &result));
	note(" state %lx", IRtwqAsyncResult_GetState(result, &out));
	note(" object %lx\n", IRtwqAsyncResult_GetObject(result, &out));
	IRtwqAsyncResult_Release(result);
	leave(&one);
}

static void queues(void)
{
	static const DWORD own[] = {0, 1, 2, 3, 4, 5, 6, 0x7fffffff, 0xffffffff, 0xfffffffe, 0x12340000};
	DWORD queue, task;
	for (int at = 0; at < ARRAYSIZE(own); ++at) {
		IRtwqAsyncResult *result;
		WCHAR name[64] = L"-";
		DWORD length = ARRAYSIZE(name);
		LONG priority = 77;
		worker one;
		make(&one);
		task = 77;
		note("queue %lx", own[at]);
		note(": lock %lx", call_RtwqLockWorkQueue(own[at]));
		note(" unlock %lx", call_RtwqUnlockWorkQueue(own[at]));
		note(" class %lx", call_RtwqGetWorkQueueMMCSSClass(own[at], name, &length));
		note(" %ls %lu", name, length);
		note(" task %lx", call_RtwqGetWorkQueueMMCSSTaskId(own[at], &task));
		note(" %lu", task);
		note(" priority %lx", call_RtwqGetWorkQueueMMCSSPriority(own[at], &priority));
		note(" %ld", priority);
		note(" long %lx", call_RtwqSetLongRunning(own[at], TRUE));
		call_RtwqSetLongRunning(own[at], FALSE);
		call_RtwqCreateAsyncResult(NULL, &one.face, NULL, &result);
		note(" put %lx", call_RtwqPutWorkItem(own[at], 0, result));
		note(" ran %d", WaitForSingleObject(one.done, 300) == WAIT_OBJECT_0);
		note(" here %d\n", one.thread == GetCurrentThreadId());
		IRtwqAsyncResult_Release(result);
		leave(&one);
	}
	for (int type = 0; type < 5; ++type) {
		queue = 0;
		const HRESULT error = call_RtwqAllocateWorkQueue(type, &queue);
		note("type %d: %lx own %d", type, error, (queue & 0xffff0000) != 0);
		if (error == S_OK) {
			note(" lock %lx", call_RtwqLockWorkQueue(queue));
			note(" unlock %lx", call_RtwqUnlockWorkQueue(queue));
			note(" unlock %lx", call_RtwqUnlockWorkQueue(queue));
			note(" unlock %lx", call_RtwqUnlockWorkQueue(queue));
		}
		note("\n");
	}
	static const WCHAR *const classes[] = {L"Audio", L"", NULL, L"Nobody Has It"};
	for (int at = 0; at < ARRAYSIZE(classes); ++at) {
		DWORD first = 0, second = 0;
		WCHAR name[64] = L"-";
		DWORD length = ARRAYSIZE(name);
		task = 0;
		note("shared %ls", classes[at] ? classes[at] : L"(none)");
		note(": %lx", call_RtwqLockSharedWorkQueue(classes[at], 0, &task, &first));
		note(" again %lx", call_RtwqLockSharedWorkQueue(classes[at], 0, &task, &second));
		note(" same %d", first == second);
		if (first) {
			note(" class %lx", call_RtwqGetWorkQueueMMCSSClass(first, name, &length));
			note(" %ls %lu", name, length);
			length = 2;
			note(" small %lx", call_RtwqGetWorkQueueMMCSSClass(first, name, &length));
			note(" %lu", length);
			call_RtwqUnlockWorkQueue(first);
			call_RtwqUnlockWorkQueue(second);
		}
		note("\n");
	}
}

static void order(void)
{
	enum { ITEMS = 6 };
	DWORD serial = 0, queue = 0;
	IRtwqAsyncResult *made[ITEMS];
	worker workers[ITEMS];
	note("serial of a queue nobody has %lx", call_RtwqAllocateSerialWorkQueue(0x12340000, &serial));
	note(" of the standard %lx\n", call_RtwqAllocateSerialWorkQueue(RTWQ_CALLBACK_QUEUE_STANDARD, &serial));
	turns = 0;
	for (int at = 0; at < ITEMS; ++at) {
		make(&workers[at]);
		call_RtwqCreateAsyncResult(NULL, &workers[at].face, NULL, &made[at]);
	}
	for (int at = 0; at < ITEMS; ++at)
		call_RtwqPutWorkItem(serial, 0, made[at]);
	for (int at = 0; at < ITEMS; ++at)
		WaitForSingleObject(workers[at].done, 2000);
	note("in order:");
	for (int at = 0; at < ITEMS; ++at)
		note(" %lu", workers[at].order);
	/* A result invoked goes to the queue its callback names. */
	call_RtwqAllocateWorkQueue(RTWQ_WINDOW_WORKQUEUE, &queue);
	workers[0].parameters = S_OK;
	workers[0].queue = serial;
	workers[0].order = 0;
	note("\ninvoke %lx", call_RtwqInvokeCallback(made[0]));
	note(" ran %d", WaitForSingleObject(workers[0].done, 2000) == WAIT_OBJECT_0);
	note(" elsewhere %d\n", workers[0].thread != GetCurrentThreadId());
	for (int at = 0; at < ITEMS; ++at)
		IRtwqAsyncResult_Release(made[at]);
	call_RtwqUnlockWorkQueue(serial);
	call_RtwqUnlockWorkQueue(queue);
	for (int at = 0; at < ITEMS; ++at)
		leave(&workers[at]);
}

static void waiting(void)
{
	const HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	IRtwqAsyncResult *result;
	RTWQWORKITEM_KEY key = 0;
	DWORD periodic = 0;
	/* What waits for nothing keeps it until the platform ends. */
	static worker one;
	make(&one);
	call_RtwqCreateAsyncResult(NULL, &one.face, NULL, &result);
	note("waiting %lx", call_RtwqPutWaitingWorkItem(event, 0, result, &key));
	note(" key %d", key != 0);
	note(" early %d", WaitForSingleObject(one.done, 50) == WAIT_OBJECT_0);
	SetEvent(event);
	note(" ran %d", WaitForSingleObject(one.done, 2000) == WAIT_OBJECT_0);
	Sleep(20);
	note(" cancel after %lx\n", call_RtwqCancelWorkItem(key));
	note("cancelled %lx", call_RtwqPutWaitingWorkItem(event, 0, result, &key));
	note(" %lx", call_RtwqCancelWorkItem(key));
	SetEvent(event);
	note(" ran %d", WaitForSingleObject(one.done, 200) == WAIT_OBJECT_0);
	note(" status %lx\n", IRtwqAsyncResult_GetStatus(result));
	ResetEvent(event);
	note("scheduled %lx", call_RtwqScheduleWorkItem(result, -50, &key));
	note(" ran %d", WaitForSingleObject(one.done, 2000) == WAIT_OBJECT_0);
	note(" far %lx", call_RtwqScheduleWorkItem(result, -500000, &key));
	note(" cancel %lx", call_RtwqCancelWorkItem(key));
	note(" again %lx", call_RtwqCancelWorkItem(key));
	note(" no key %lx\n", call_RtwqCancelWorkItem(0));
	note("nothing: %lx", call_RtwqPutWaitingWorkItem(NULL, 0, result, &key));
	note(" ran %d\n", WaitForSingleObject(one.done, 200) == WAIT_OBJECT_0);
	note("periodic %lx", call_RtwqAddPeriodicCallback(tick, NULL, &periodic));
	Sleep(300);
	note(" ticked %d", ticks > 5);
	note(" remove %lx", call_RtwqRemovePeriodicCallback(periodic));
	note(" again %lx\n", call_RtwqRemovePeriodicCallback(periodic));
	IRtwqAsyncResult_Release(result);
}

static void media_classes(void)
{
	IRtwqAsyncResult *result;
	WCHAR name[64] = L"-";
	DWORD queue = 0, task = 0, length = ARRAYSIZE(name);
	LONG priority = 77;
	HANDLE request = NULL, cookie = NULL;
	worker one;
	make(&one);
	call_RtwqAllocateWorkQueue(RTWQ_STANDARD_WORKQUEUE, &queue);
	call_RtwqCreateAsyncResult(NULL, &one.face, NULL, &result);
	note("register %lx", call_RtwqBeginRegisterWorkQueueWithMMCSS(queue, L"Audio", 0, 1, &one.face, NULL));
	note(" told %d", WaitForSingleObject(one.done, 2000) == WAIT_OBJECT_0);
	note(" class %lx", call_RtwqGetWorkQueueMMCSSClass(queue, name, &length));
	note(" %ls %lu", name, length);
	note(" task %lx", call_RtwqGetWorkQueueMMCSSTaskId(queue, &task));
	note(" %d", task != 0);
	note(" priority %lx", call_RtwqGetWorkQueueMMCSSPriority(queue, &priority));
	note(" %ld", priority);
	note(" unregister %lx", call_RtwqBeginUnregisterWorkQueueWithMMCSS(queue, &one.face, NULL));
	note(" told %d\n", WaitForSingleObject(one.done, 2000) == WAIT_OBJECT_0);
	note("platform %lx", call_RtwqRegisterPlatformWithMMCSS(L"Audio", &task, 0));
	note(" %lx", call_RtwqUnregisterPlatformFromMMCSS());
	note(" nobody's %lx\n", call_RtwqRegisterPlatformWithMMCSS(L"Nobody Has It", &task, 0));
	note("deadline %lx", call_RtwqSetDeadline(queue, 100000, &request));
	note(" given %d", request != NULL);
	note(" cancel %lx", call_RtwqCancelDeadline(request));
	note(" second %lx", call_RtwqSetDeadline2(queue, 100000, 50000, &request));
	note(" cancel %lx", call_RtwqCancelDeadline(request));
	note(" nothing %lx\n", call_RtwqCancelDeadline(NULL));
	note("join %lx", call_RtwqJoinWorkQueue(queue, INVALID_HANDLE_VALUE, &cookie));
	note(" unjoin %lx\n", call_RtwqUnjoinWorkQueue(queue, cookie));
	call_RtwqUnlockWorkQueue(queue);
	IRtwqAsyncResult_Release(result);
	leave(&one);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	static const struct {
		const char *name;
		void *call;
	} names[] = {CALLS(FIND)};
	const HMODULE library = LoadLibraryA("rtworkq.dll");
	for (int at = 0; at < ARRAYSIZE(names); ++at)
		if (!(*(FARPROC *)names[at].call = GetProcAddress(library, names[at].name)))
			note("no %s\n", names[at].name);
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	before();
	note("start %lx", call_RtwqStartup());
	note(" again %lx", call_RtwqStartup());
	note(" shut down %lx\n", call_RtwqShutdown());
	results();
	queues();
	order();
	waiting();
	media_classes();
	note("shut down %lx", call_RtwqShutdown());
	note(" once more %lx\n", call_RtwqShutdown());
	before();
	measured_end();
}
