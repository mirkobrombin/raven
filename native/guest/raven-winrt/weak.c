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

static HRESULT STDMETHODCALLTYPE weak_resolve(IWeakReference *iface, REFIID iid, IInspectable **out)
{
	struct winrt_weak *self = WEAK(iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	AcquireSRWLockShared(&self->lock);
	IUnknown *owner = self->owner && raise_if_alive(self->strong) ? self->owner : NULL;
	ReleaseSRWLockShared(&self->lock);
	if (!owner)
		return S_OK;
	const HRESULT result = owner->lpVtbl->QueryInterface(owner, iid, (void **)out);
	owner->lpVtbl->Release(owner);
	return result;
}

static const IWeakReferenceVtbl weak_table = {weak_query, weak_add_ref, weak_release, weak_resolve};

static HRESULT STDMETHODCALLTYPE source_query(IWeakReferenceSource *iface, REFIID iid, void **out)
{
	IUnknown *owner = SOURCE(iface)->owner;
	return owner->lpVtbl->QueryInterface(owner, iid, out);
}

static ULONG STDMETHODCALLTYPE source_add_ref(IWeakReferenceSource *iface)
{
	IUnknown *owner = SOURCE(iface)->owner;
	return owner->lpVtbl->AddRef(owner);
}

static ULONG STDMETHODCALLTYPE source_release(IWeakReferenceSource *iface)
{
	IUnknown *owner = SOURCE(iface)->owner;
	return owner->lpVtbl->Release(owner);
}

static HRESULT STDMETHODCALLTYPE source_get(IWeakReferenceSource *iface, IWeakReference **out)
{
	struct winrt_weak_source *source = SOURCE(iface);
	if (!out)
		return E_POINTER;
	struct winrt_weak *weak = source->weak;
	if (!weak) {
		struct winrt_weak *made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*made));
		if (!made) {
			*out = NULL;
			return E_OUTOFMEMORY;
		}
		made->iface.lpVtbl = (IWeakReferenceVtbl *)&weak_table;
		made->refs = 1;
		InitializeSRWLock(&made->lock);
		made->owner = source->owner;
		made->strong = source->refs;
		/* Two first requests at once: one made reference stays, the other goes. */
		weak = InterlockedCompareExchangePointer((void **)&source->weak, made, NULL);
		if (weak)
			HeapFree(GetProcessHeap(), 0, made);
		else
			weak = made;
	}
	InterlockedIncrement(&weak->refs);
	*out = &weak->iface;
	return S_OK;
}

static const IWeakReferenceSourceVtbl source_table = {source_query, source_add_ref, source_release, source_get};

void winrt_weak_source_init(struct winrt_weak_source *source, IUnknown *owner, LONG *refs)
{
	source->iface.lpVtbl = (IWeakReferenceSourceVtbl *)&source_table;
	source->owner = owner;
	source->refs = refs;
	source->weak = NULL;
}

void winrt_weak_source_end(struct winrt_weak_source *source)
{
	struct winrt_weak *weak = source->weak;
	if (!weak)
		return;
	AcquireSRWLockExclusive(&weak->lock);
	weak->owner = NULL;
	ReleaseSRWLockExclusive(&weak->lock);
	source->weak = NULL;
	weak_release(&weak->iface);
}
