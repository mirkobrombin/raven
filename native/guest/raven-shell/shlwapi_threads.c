/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: threads that hold what started them, memory shared between processes, and the small calls on COM objects. */
#include "items.h"
#include <docobj.h>

#undef IStream_Read
#undef IStream_Write
HRESULT WINAPI IStream_Read(IStream *stream, void *data, ULONG size);
HRESULT WINAPI IStream_Write(IStream *stream, const void *data, ULONG size);
UINT WINAPI GetDpiForSystem(void);

/* ---- references of threads and of the process ---- */

static volatile LONG reference_slot = -1;
static IUnknown *volatile process_reference;

static DWORD slot(void)
{
	if (reference_slot == -1) {
		const DWORD made = TlsAlloc();
		if (InterlockedCompareExchange(&reference_slot, made, -1) != -1)
			TlsFree(made);
	}
	return reference_slot;
}

HRESULT WINAPI SHSetThreadRef(IUnknown *object)
{
	return TlsSetValue(slot(), object) ? S_OK : E_FAIL;
}

HRESULT WINAPI SHGetThreadRef(IUnknown **out)
{
	IUnknown *const object = TlsGetValue(slot());
	*out = object;
	if (!object)
		return E_NOINTERFACE;
	IUnknown_AddRef(object);
	return S_OK;
}

/* Nothing to do: a thread lets its own reference go. */
HRESULT WINAPI SHReleaseThreadRef(void) { return S_OK; }

void WINAPI SetProcessReference(IUnknown *object) { process_reference = object; }

HRESULT WINAPI GetProcessReference(IUnknown **out)
{
	if (!(*out = process_reference))
		return E_FAIL;
	IUnknown_AddRef(*out);
	return S_OK;
}

/* An object that counts into the caller's number and wakes the thread it was made on when nobody holds it. */
typedef struct {
	IUnknown face;
	LONG *count;
	DWORD thread;
} ThreadReference;

static HRESULT WINAPI reference_query(IUnknown *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!IsEqualIID(iid, &IID_IUnknown)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = face;
	IUnknown_AddRef(face);
	return S_OK;
}

static ULONG WINAPI reference_add(IUnknown *face)
{
	return InterlockedIncrement(((ThreadReference *)face)->count);
}

static ULONG WINAPI reference_release(IUnknown *face)
{
	ThreadReference *const self = (ThreadReference *)face;
	const LONG left = InterlockedDecrement(self->count);
	if (!left) {
		PostThreadMessageW(self->thread, WM_NULL, 0, 0);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static const IUnknownVtbl reference_calls = {reference_query, reference_add, reference_release};
