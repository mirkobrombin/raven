/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * avrt: the tasks of the multimedia scheduler, and the queues of Media Foundation that stand for them. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "media_threads_answers.inc"
#endif

static HANDLE(WINAPI *join_a)(LPCSTR, DWORD *);
static HANDLE(WINAPI *join)(LPCWSTR, DWORD *);
static HANDLE(WINAPI *join_two_a)(LPCSTR, LPCSTR, DWORD *);
static HANDLE(WINAPI *join_two)(LPCWSTR, LPCWSTR, DWORD *);
static BOOL(WINAPI *leave)(HANDLE);
static BOOL(WINAPI *raise)(HANDLE, int);
static BOOL(WINAPI *responsiveness)(HANDLE, ULONG *);

static HRESULT(WINAPI *start)(ULONG, DWORD), (WINAPI *stop)(void), (WINAPI *lock_queue)(DWORD), (WINAPI *unlock_queue)(DWORD), (WINAPI *make_queue)(DWORD *),
	(WINAPI *class_of)(DWORD, WCHAR *, DWORD *), (WINAPI *task_of)(DWORD, DWORD *), (WINAPI *priority_of)(DWORD, LONG *), (WINAPI *shared)(const WCHAR *, LONG, DWORD *, DWORD *),
	(WINAPI *begin)(DWORD, const WCHAR *, DWORD, IMFAsyncCallback *, IUnknown *), (WINAPI *begin_with)(DWORD, const WCHAR *, DWORD, LONG, IMFAsyncCallback *, IUnknown *),
	(WINAPI *end)(IMFAsyncResult *, DWORD *), (WINAPI *begin_leaving)(DWORD, IMFAsyncCallback *, IUnknown *), (WINAPI *end_leaving)(IMFAsyncResult *),
	(WINAPI *platform)(const WCHAR *, DWORD *, LONG), (WINAPI *no_platform)(void), (WINAPI *make_result)(IUnknown *, IMFAsyncCallback *, IUnknown *, IMFAsyncResult **),
	(WINAPI *put)(DWORD, IMFAsyncResult *), (WINAPI *wait_for)(HANDLE, LONG, IMFAsyncResult *, MFWORKITEM_KEY *), (WINAPI *cancel)(MFWORKITEM_KEY);

static void find(HMODULE library, const char *name, void *call)
{
	if (!(*(FARPROC *)call = GetProcAddress(library, name)))
		note("no %s\n", name);
}

/* What a failure left; nothing for a call that went well. */
static DWORD left(BOOL done) { return done ? 0 : GetLastError(); }

static void try_task(const WCHAR *name, DWORD index)
{
	DWORD given = index;
	SetLastError(0xdeadbeef);
	const HANDLE task = join(name, &given);
	note("%ls from %lu: %d", name, index, task != NULL);
	note(" %lx", left(task != NULL));
	note(" index %d", given != 0);
	if (!task) {
		note("\n");
		return;
	}
	for (int priority = -3; priority <= 3; ++priority)
		note(" %d", raise(task, priority));
	ULONG value = 77;
	note(" responsive %d", responsiveness(task, &value));
	note(" %lu", value);
	DWORD second = given;
	const HANDLE again = join(name, &second);
	note(" again %d", again != NULL);
	note(" %lx", left(again != NULL));
	note(" same %d", second == given);
	if (again)
		leave(again);
	note(" left %d", leave(task));
	SetLastError(0xdeadbeef);
	note(" twice %d", leave(task));
	note(" %lx\n", GetLastError());
}

typedef struct {
	IMFAsyncCallback face;
	LONG references;
	HANDLE done;
	HRESULT status, ended;
	DWORD task;
	BOOL leaving, only;
} waiter;

static HRESULT WINAPI query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFAsyncCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI add(IMFAsyncCallback *self) { return InterlockedIncrement(&((waiter *)self)->references); }
static ULONG WINAPI release(IMFAsyncCallback *self) { return InterlockedDecrement(&((waiter *)self)->references); }
static HRESULT WINAPI parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }
static HRESULT WINAPI invoke(IMFAsyncCallback *self, IMFAsyncResult *result)
{
	waiter *const own = (waiter *)self;
	own->status = IMFAsyncResult_GetStatus(result);
	if (!own->only)
		own->ended = own->leaving ? end_leaving(result) : end(result, &own->task);
	SetEvent(own->done);
	return S_OK;
}
static IMFAsyncCallbackVtbl waiter_calls = {query, add, release, parameters, invoke};

static void show_queue(const char *what, DWORD queue)
{
	WCHAR name[32] = L"-";
	DWORD length = ARRAYSIZE(name), task = 77;
	LONG priority = 77;
	note("%s", what);
	note(" class %lx", class_of(queue, name, &length));
	note(" %ls %lu", name, length);
	const HRESULT error = task_of(queue, &task);
	note(" task %lx %d", error, task != 0 && task != 77);
	note(" priority %lx", priority_of(queue, &priority));
	note(" %ld\n", priority);
}

static void try_queues(void)
{
	static const DWORD own[] = {0, 1, 2, 3, 4, 5, 6, 7, 0xffffffff, 0x12340000};
	DWORD queue = 0, task = 0, unused;
	waiter one = {{&waiter_calls}, 1, CreateEventW(NULL, FALSE, FALSE, NULL)};
	IMFAsyncResult *result;
	MFWORKITEM_KEY key = 0;
	note("before: lock %lx", lock_queue(1));
	note(" class %lx", class_of(1, NULL, &unused));
	note(" register %lx", begin(1, L"Audio", 0, &one.face, NULL));
	note(" platform %lx", platform(L"Audio", &task, 0));
	note(" leave %lx\n", no_platform());
	note("start %lx\n", start(MF_VERSION, 0));
	for (int at = 0; at < ARRAYSIZE(own); ++at) {
		note("queue %lx", own[at]);
		note(": %lx", lock_queue(own[at]));
		note(" %lx", unlock_queue(own[at]));
		make_result(NULL, &one.face, NULL, &result);
		one.only = TRUE;
		note(" put %lx", put(own[at], result));
		note(" ran %d\n", WaitForSingleObject(one.done, 300) == WAIT_OBJECT_0);
		IMFAsyncResult_Release(result);
	}
	make_result(NULL, &one.face, NULL, &result);
	const HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	note("cancelled %lx", wait_for(event, 0, result, &key));
	note(" %lx", cancel(key));
	note(" ran %d", WaitForSingleObject(one.done, 1000) == WAIT_OBJECT_0);
	note(" status %lx\n", one.status);
	IMFAsyncResult_Release(result);
	one.only = FALSE;
	make_queue(&queue);
	show_queue("own", queue);
	for (int turn = 0; turn < 3; ++turn) {
		static const WCHAR *const names[] = {L"Audio", L"Nobody Has It", L"Pro Audio"};
		one.leaving = FALSE;
		one.task = 77;
		one.status = one.ended = 77;
		note("register %ls", names[turn]);
		note(": %lx", turn == 2 ? begin_with(queue, names[turn], 0, 2, &one.face, NULL) : begin(queue, names[turn], 0, &one.face, NULL));
		note(" told %d", WaitForSingleObject(one.done, 1000) == WAIT_OBJECT_0);
		note(" status %lx end %lx task %d\n", one.status, one.ended, one.task != 0 && one.task != 77);
		show_queue(" now", queue);
		one.leaving = TRUE;
		one.status = one.ended = 77;
		note(" leaving %lx", begin_leaving(queue, &one.face, NULL));
		note(" told %d", WaitForSingleObject(one.done, 1000) == WAIT_OBJECT_0);
		note(" status %lx end %lx\n", one.status, one.ended);
		show_queue(" after", queue);
	}
	note("nobody's queue %lx", begin(0x12340000, L"Audio", 0, &one.face, NULL));
	note(" no name %lx", begin(queue, NULL, 0, &one.face, NULL));
	note(" no callback %lx\n", begin(queue, L"Audio", 0, NULL, NULL));
	task = 0;
	note("platform %lx", platform(L"Audio", &task, 0));
	note(" %d\n", task != 0);
	show_queue(" standard", 1);
	show_queue(" own", queue);
	note("again %lx", platform(L"Pro Audio", &task, 0));
	note(" nobody's %lx", platform(L"Nobody Has It", &task, 0));
	note(" leave %lx", no_platform());
	note(" twice %lx\n", no_platform());
	show_queue(" standard", 1);
	task = 0;
	DWORD first = 0;
	note("shared %lx", shared(L"Audio", 1, &task, &first));
	note(" task %d\n", task != 0);
	show_queue(" shared", first);
	note("stop %lx\n", stop());
}
