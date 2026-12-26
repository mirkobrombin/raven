/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* rtworkq.dll: the work queues of Media Foundation by themselves. They are those of mfplat.dll, whose results and callbacks have the same
 * layout and identifiers, so what is asked here goes there. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <stddef.h>

#define EXPORT __declspec(dllexport)

/* What the programs of a platform's events implement; the kind of interface is IUnknown's with three more calls. */
typedef struct platform_events platform_events;
typedef struct {
	HRESULT(WINAPI *query)(platform_events *, REFIID, void **);
	ULONG(WINAPI *add)(platform_events *);
	ULONG(WINAPI *release)(platform_events *);
	HRESULT(WINAPI *initialized)(platform_events *);
	HRESULT(WINAPI *ending)(platform_events *);
	HRESULT(WINAPI *ended)(platform_events *);
} platform_events_calls;
struct platform_events {
	const platform_events_calls *calls;
};

typedef struct listener {
	struct listener *next;
	platform_events *events;
} listener;

static SRWLOCK lock = SRWLOCK_INIT;
static listener *listeners;
static LONG users;

/* ---- the platform ---- */

/* The listeners are told without the lock, on which they may call back. */
static void tell(size_t call)
{
	platform_events *heard[16];
	DWORD count = 0;
	AcquireSRWLockShared(&lock);
	for (const listener *each = listeners; each && count < ARRAYSIZE(heard); each = each->next)
		(heard[count++] = each->events)->calls->add(each->events);
	ReleaseSRWLockShared(&lock);
	for (DWORD at = 0; at < count; ++at) {
		(*(HRESULT(WINAPI *const *)(platform_events *))((const BYTE *)heard[at]->calls + call))(heard[at]);
		heard[at]->calls->release(heard[at]);
	}
}

EXPORT HRESULT WINAPI RtwqStartup(void)
{
	const HRESULT error = MFStartup(MF_VERSION, MFSTARTUP_LITE);
	if (SUCCEEDED(error) && InterlockedIncrement(&users) == 1)
		tell(offsetof(platform_events_calls, initialized));
	return error;
}

/* One more than there were starts does nothing. */
EXPORT HRESULT WINAPI RtwqShutdown(void)
{
	AcquireSRWLockExclusive(&lock);
	const BOOL counted = users > 0, last = users == 1;
	if (counted && !last)
		--users;
	ReleaseSRWLockExclusive(&lock);
	if (!counted)
		return S_OK;
	if (last) {
		tell(offsetof(platform_events_calls, ending));
		InterlockedDecrement(&users);
	}
	const HRESULT error = MFShutdown();
	if (last)
		tell(offsetof(platform_events_calls, ended));
	return error;
}

EXPORT HRESULT WINAPI RtwqLockPlatform(void) { return MFLockPlatform(); }
EXPORT HRESULT WINAPI RtwqUnlockPlatform(void) { return MFUnlockPlatform(); }

EXPORT HRESULT WINAPI RtwqRegisterPlatformEvents(platform_events *events)
{
	listener *made;
	if (!events)
		return E_POINTER;
	if (!(made = HeapAlloc(GetProcessHeap(), 0, sizeof *made)))
		return E_OUTOFMEMORY;
	made->events = events;
	events->calls->add(events);
	AcquireSRWLockExclusive(&lock);
	made->next = listeners;
	listeners = made;
	ReleaseSRWLockExclusive(&lock);
	return S_OK;
}

EXPORT HRESULT WINAPI RtwqUnregisterPlatformEvents(platform_events *events)
{
	AcquireSRWLockExclusive(&lock);
	listener **place = &listeners;
	while (*place && (*place)->events != events)
		place = &(*place)->next;
	listener *const found = *place;
	if (found)
		*place = found->next;
	ReleaseSRWLockExclusive(&lock);
	if (found) {
		events->calls->release(events);
		HeapFree(GetProcessHeap(), 0, found);
	}
	return S_OK;
}

/* ---- results and queues ---- */

EXPORT HRESULT WINAPI RtwqCreateAsyncResult(IUnknown *object, IMFAsyncCallback *callback, IUnknown *state, IMFAsyncResult **out) { return MFCreateAsyncResult(object, callback, state, out); }
EXPORT HRESULT WINAPI RtwqInvokeCallback(IMFAsyncResult *result) { return MFInvokeCallback(result); }
EXPORT HRESULT WINAPI RtwqPutWorkItem(DWORD queue, LONG priority, IMFAsyncResult *result) { return MFPutWorkItemEx2(queue, priority, result); }
EXPORT HRESULT WINAPI RtwqPutWaitingWorkItem(HANDLE event, LONG priority, IMFAsyncResult *result, MFWORKITEM_KEY *key) { return MFPutWaitingWorkItem(event, priority, result, key); }
EXPORT HRESULT WINAPI RtwqScheduleWorkItem(IMFAsyncResult *result, INT64 timeout, MFWORKITEM_KEY *key) { return MFScheduleWorkItemEx(result, timeout, key); }
EXPORT HRESULT WINAPI RtwqCancelWorkItem(MFWORKITEM_KEY key) { return MFCancelWorkItem(key); }
EXPORT HRESULT WINAPI RtwqAddPeriodicCallback(void *callback, IUnknown *context, DWORD *key) { return MFAddPeriodicCallback((MFPERIODICCALLBACK)callback, context, key); }
EXPORT HRESULT WINAPI RtwqRemovePeriodicCallback(DWORD key) { return MFRemovePeriodicCallback(key); }
EXPORT HRESULT WINAPI RtwqAllocateWorkQueue(DWORD type, DWORD *queue) { return MFAllocateWorkQueueEx((MFASYNC_WORKQUEUE_TYPE)type, queue); }
EXPORT HRESULT WINAPI RtwqAllocateSerialWorkQueue(DWORD target, DWORD *queue) { return MFAllocateSerialWorkQueue(target, queue); }
EXPORT HRESULT WINAPI RtwqLockWorkQueue(DWORD queue) { return MFLockWorkQueue(queue); }
EXPORT HRESULT WINAPI RtwqUnlockWorkQueue(DWORD queue) { return MFUnlockWorkQueue(queue); }
EXPORT HRESULT WINAPI RtwqLockSharedWorkQueue(PCWSTR class, LONG priority, DWORD *task, DWORD *queue) { return MFLockSharedWorkQueue(class, priority, task, queue); }

/* Media Foundation has no function of its own for it. */
EXPORT HRESULT WINAPI RtwqSetLongRunning(DWORD queue, BOOL longer)
{
	HRESULT(WINAPI *const set)(DWORD, BOOL) = (HRESULT(WINAPI *)(DWORD, BOOL))(void *)GetProcAddress(GetModuleHandleW(L"mfplat.dll"), "RavenSetLongRunning");
	return set ? set(queue, longer) : E_NOTIMPL;
}

/* ---- the scheduler ---- */

EXPORT HRESULT WINAPI RtwqBeginRegisterWorkQueueWithMMCSS(DWORD queue, PCWSTR class, DWORD task, LONG priority, IMFAsyncCallback *callback, IUnknown *state)
{
	return MFBeginRegisterWorkQueueWithMMCSSEx(queue, class, task, priority, callback, state);
}
EXPORT HRESULT WINAPI RtwqEndRegisterWorkQueueWithMMCSS(IMFAsyncResult *result, DWORD *task) { return MFEndRegisterWorkQueueWithMMCSS(result, task); }
EXPORT HRESULT WINAPI RtwqBeginUnregisterWorkQueueWithMMCSS(DWORD queue, IMFAsyncCallback *callback, IUnknown *state) { return MFBeginUnregisterWorkQueueWithMMCSS(queue, callback, state); }
EXPORT HRESULT WINAPI RtwqEndUnregisterWorkQueueWithMMCSS(IMFAsyncResult *result) { return MFEndUnregisterWorkQueueWithMMCSS(result); }
EXPORT HRESULT WINAPI RtwqGetWorkQueueMMCSSClass(DWORD queue, PWSTR name, DWORD *length) { return MFGetWorkQueueMMCSSClass(queue, name, length); }
EXPORT HRESULT WINAPI RtwqGetWorkQueueMMCSSTaskId(DWORD queue, DWORD *task) { return MFGetWorkQueueMMCSSTaskId(queue, task); }
EXPORT HRESULT WINAPI RtwqGetWorkQueueMMCSSPriority(DWORD queue, LONG *priority) { return MFGetWorkQueueMMCSSPriority(queue, priority); }
EXPORT HRESULT WINAPI RtwqRegisterPlatformWithMMCSS(PCWSTR class, DWORD *task, LONG priority) { return MFRegisterPlatformWithMMCSS(class, task, priority); }
EXPORT HRESULT WINAPI RtwqUnregisterPlatformFromMMCSS(void) { return MFUnregisterPlatformFromMMCSS(); }

/* The time by which the work of a queue should be done: a hint for a scheduler that wakes the machine for it, and there is none here. */
EXPORT HRESULT WINAPI RtwqSetDeadline2(DWORD queue, LONGLONG deadline, LONGLONG before, HANDLE *request)
{
	(void)deadline;
	(void)before;
	LONG priority;
	if (!request)
		return E_POINTER;
	const HRESULT error = MFGetWorkQueueMMCSSPriority(queue, &priority);
	if (FAILED(error))
		return error;
	return (*request = HeapAlloc(GetProcessHeap(), 0, 1)) ? S_OK : E_OUTOFMEMORY;
}

EXPORT HRESULT WINAPI RtwqSetDeadline(DWORD queue, LONGLONG deadline, HANDLE *request) { return RtwqSetDeadline2(queue, deadline, 0, request); }

EXPORT HRESULT WINAPI RtwqCancelDeadline(HANDLE request)
{
	if (!request)
		return E_POINTER;
	HeapFree(GetProcessHeap(), 0, request);
	return S_OK;
}

/* ---- files whose operations end in a queue ---- */

/* What a program starts an operation on a file with: the overlapped structure is inside the result, right behind its table. */
typedef struct joined {
	struct joined *next;
	DWORD queue;
} joined;

static HANDLE port;
static joined *files;

static DWORD WINAPI watch(void *unused)
{
	(void)unused;
	for (;;) {
		DWORD bytes = 0;
		ULONG_PTR key = 0;
		OVERLAPPED *operation = NULL;
		const BOOL done = GetQueuedCompletionStatus(port, &bytes, &key, &operation, INFINITE);
		if (!operation)
			continue;
		const DWORD error = done ? ERROR_SUCCESS : GetLastError();
		IMFAsyncResult *const result = (IMFAsyncResult *)((BYTE *)operation - offsetof(MFASYNCRESULT, overlapped));
		((MFASYNCRESULT *)result)->dwBytesTransferred = bytes;
		IMFAsyncResult_SetStatus(result, HRESULT_FROM_WIN32(error));
		MFPutWorkItemEx((DWORD)key, result);
	}
	return 0;
}

EXPORT HRESULT WINAPI RtwqJoinWorkQueue(DWORD queue, HANDLE file, HANDLE *cookie)
{
	HRESULT error = S_OK;
	if (!cookie)
		return E_POINTER;
	*cookie = NULL;
	if (FAILED(error = MFLockWorkQueue(queue)))
		return error;
	joined *const made = HeapAlloc(GetProcessHeap(), 0, sizeof *made);
	AcquireSRWLockExclusive(&lock);
	if (made && !port && (port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1))) {
		const HANDLE thread = CreateThread(NULL, 0, watch, NULL, 0, NULL);
		if (thread)
			CloseHandle(thread);
	}
	if (!made)
		error = E_OUTOFMEMORY;
	else if (file == INVALID_HANDLE_VALUE)
		error = HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
	else if (!port || !CreateIoCompletionPort(file, port, queue, 0))
		error = HRESULT_FROM_WIN32(GetLastError());
	if (SUCCEEDED(error)) {
		made->queue = queue;
		made->next = files;
		files = made;
		*cookie = made;
	}
	ReleaseSRWLockExclusive(&lock);
	if (FAILED(error)) {
		HeapFree(GetProcessHeap(), 0, made);
		MFUnlockWorkQueue(queue);
	}
	return error;
}

EXPORT HRESULT WINAPI RtwqUnjoinWorkQueue(DWORD queue, HANDLE cookie)
{
	AcquireSRWLockExclusive(&lock);
	joined **place = &files;
	while (*place && ((HANDLE)*place != cookie || (*place)->queue != queue))
		place = &(*place)->next;
	joined *const found = *place;
	if (found)
		*place = found->next;
	ReleaseSRWLockExclusive(&lock);
	if (!found)
		return MF_E_NOT_FOUND;
	HeapFree(GetProcessHeap(), 0, found);
	return MFUnlockWorkQueue(queue);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
