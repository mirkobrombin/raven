/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Weak references: the object's IWeakReferenceSource hands out one IWeakReference, made on the first request, that the object and
 * every holder share; it resolves while the object's count is above zero. */
#include "weak.h"

struct winrt_weak {
	IWeakReference iface;
	LONG refs;
	SRWLOCK lock;
	/* The object while it lives; NULL once its count has reached zero. Under lock. */
	IUnknown *owner;
	LONG *strong;
};


#define WEAK(iface) ((struct winrt_weak *)(iface))
#define SOURCE(iface) ((struct winrt_weak_source *)(iface))

static HRESULT STDMETHODCALLTYPE weak_query(IWeakReference *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IWeakReference)) {
		*out = iface;
		InterlockedIncrement(&WEAK(iface)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE weak_add_ref(IWeakReference *iface)
{
	return InterlockedIncrement(&WEAK(iface)->refs);
}

static ULONG STDMETHODCALLTYPE weak_release(IWeakReference *iface)
{
	const ULONG refs = InterlockedDecrement(&WEAK(iface)->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, iface);
	return refs;
}

/* A count of zero never rises again: the object is being freed. */
static BOOL raise_if_alive(LONG *count)
{
	for (LONG seen = *count; seen > 0;) {
		const LONG before = InterlockedCompareExchange(count, seen + 1, seen);
		if (before == seen)
			return TRUE;
		seen = before;
	}
	return FALSE;
}

