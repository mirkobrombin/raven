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
