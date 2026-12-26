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
