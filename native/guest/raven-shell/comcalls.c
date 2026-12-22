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

HRESULT WINAPI CoSetState(IUnknown *state)
{
	thread_record *own = record();
	if (!own)
		return E_OUTOFMEMORY;
	IUnknown *old = own->state;
	if (state)
		IUnknown_AddRef(state);
	own->state = state;
	if (old)
		IUnknown_Release(old);
	return S_OK;
}

HRESULT WINAPI CoEnableCallCancellation(void *reserved)
{
	thread_record *own = record();
	if (reserved)
		return E_INVALIDARG;
	if (!own)
		return E_OUTOFMEMORY;
	++own->cancellation;
	return S_OK;
}

HRESULT WINAPI CoDisableCallCancellation(void *reserved)
{
	thread_record *own = record();
	if (reserved)
		return E_INVALIDARG;
	if (!own || !own->cancellation)
		return CO_E_CANCEL_DISABLED;
	--own->cancellation;
	return S_OK;
}

/* The hooks of a process see the calls that leave its machine, and none does. */
HRESULT WINAPI CoRegisterChannelHook(REFGUID extension, IChannelHook *hook)
{
	if (!extension || !hook)
		return E_INVALIDARG;
	IChannelHook_AddRef(hook);
	return S_OK;
}

/* Any program may bring its window to the front here, so there is no right to pass on. */
HRESULT WINAPI CoAllowSetForegroundWindow(IUnknown *object, void *reserved)
{
	return object && !reserved ? S_OK : E_INVALIDARG;
}

/* --- Proxies. --- */

HRESULT WINAPI CoQueryProxyBlanket(IUnknown *proxy, DWORD *authentication, DWORD *authorization, LPOLESTR *principal, DWORD *level, DWORD *impersonation, void **identity,
	DWORD *capabilities)
{
	IClientSecurity *security;
	if (!proxy)
		return E_INVALIDARG;
	HRESULT result = IUnknown_QueryInterface(proxy, &IID_IClientSecurity, (void **)&security);
	if (FAILED(result))
		return result;
	result = IClientSecurity_QueryBlanket(security, proxy, authentication, authorization, principal, level, impersonation, identity, capabilities);
	IClientSecurity_Release(security);
	return result;
}

HRESULT WINAPI CoCopyProxy(IUnknown *proxy, IUnknown **copy)
{
	IClientSecurity *security;
	if (!proxy || !copy)
		return E_INVALIDARG;
	*copy = NULL;
	HRESULT result = IUnknown_QueryInterface(proxy, &IID_IClientSecurity, (void **)&security);
	if (FAILED(result))
		return result;
	result = IClientSecurity_CopyProxy(security, proxy, copy);
	IClientSecurity_Release(security);
	return result;
}

/* An object that can be loaded without running is connected while it runs; any other is as long as it exists. */
BOOL WINAPI CoIsHandlerConnected(IUnknown *object)
{
	IRunnableObject *runnable;
	if (!object)
		return FALSE;
	if (FAILED(IUnknown_QueryInterface(object, &IID_IRunnableObject, (void **)&runnable)))
		return TRUE;
	const BOOL running = IRunnableObject_IsRunning(runnable);
	IRunnableObject_Release(runnable);
	return running;
}
