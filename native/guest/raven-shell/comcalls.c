/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the small calls of COM about the calling thread, libraries, times and proxies. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

/* The version of the last COM library that had one, which it kept from then on. */
#define COM_VERSION MAKELONG(639, 23)

/* What COM keeps for a thread; it lasts as long as the process. */
typedef struct {
	GUID identity;
	IUnknown *state;
	LONG cancellation;
} thread_record;

static INIT_ONCE slot_once = INIT_ONCE_STATIC_INIT;
static DWORD slot = TLS_OUT_OF_INDEXES;

static BOOL CALLBACK make_slot(INIT_ONCE *once, void *parameter, void **context)
{
	slot = TlsAlloc();
	return slot != TLS_OUT_OF_INDEXES;
}

static thread_record *record(void)
{
	if (!InitOnceExecuteOnce(&slot_once, make_slot, NULL, NULL))
		return NULL;
	thread_record *own = TlsGetValue(slot);
	if (!own && (own = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *own)) != NULL) {
		CoCreateGuid(&own->identity);
		TlsSetValue(slot, own);
	}
	return own;
}

DWORD WINAPI CoBuildVersion(void)
{
	return COM_VERSION;
}

DWORD WINAPI OleBuildVersion(void)
{
	return COM_VERSION;
}

/* --- Threads and calls. --- */

DWORD WINAPI CoGetCurrentProcess(void)
{
	return GetCurrentThreadId();
}

HRESULT WINAPI CoGetCurrentLogicalThreadId(GUID *identity)
{
	thread_record *own = record();
	if (!identity)
		return E_INVALIDARG;
	*identity = own ? own->identity : GUID_NULL;
	return own ? S_OK : E_OUTOFMEMORY;
}

/* A call served now comes from another process, whose threads have no number here. */
HRESULT WINAPI CoGetCallerTID(DWORD *thread)
{
	IUnknown *context = NULL;
	if (!thread)
		return E_INVALIDARG;
	*thread = 0;
	const HRESULT result = CoGetCallContext(&IID_IUnknown, (void **)&context);
	if (FAILED(result))
		return result;
	IUnknown_Release(context);
	return S_FALSE;
}

HRESULT WINAPI CoGetState(IUnknown **state)
{
	thread_record *own = record();
	if (!state)
		return E_INVALIDARG;
	*state = own ? own->state : NULL;
	if (*state)
		IUnknown_AddRef(*state);
	return *state ? S_OK : S_FALSE;
}
