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
