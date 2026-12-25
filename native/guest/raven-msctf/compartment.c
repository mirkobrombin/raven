/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Values with a name: whether the keyboard is open, for instance. The program, a thread, a document and a context each have their own. */
#include "msctf.h"

struct compartment {
	ITfCompartment ITfCompartment_iface;
	LONG references;
	ITfSource ITfSource_iface;
	compartment *next;
	GUID name;
	VARIANT value;
	BOOL gone;                      /* cleared: whoever still holds it gets nothing */
	listeners sinks;
};

/* The program's values belong to all its threads. Nothing foreign is released while it is held. */
static SRWLOCK lock = SRWLOCK_INIT;

static void compartment_free(compartment *self)
{
	VariantClear(&self->value);
	drop_listeners(&self->sinks);
	FREE(self);
}

static const interface_place compartment_places[] = {
	{&IID_IUnknown, offsetof(compartment, ITfCompartment_iface)},
	{&IID_ITfCompartment, offsetof(compartment, ITfCompartment_iface)},
	{&IID_ITfSource, offsetof(compartment, ITfSource_iface)},
};

UNKNOWN(compartment, compartment, ITfCompartment_iface, ITfCompartment)
UNKNOWN(compartment, compartment, ITfSource_iface, ITfSource)

static HRESULT WINAPI compartment_set(ITfCompartment *iface, TfClientId client, const VARIANT *value)
{
	compartment *const self = OWNER(compartment, ITfCompartment_iface, iface);
	if (!value || (value->vt != VT_I4 && value->vt != VT_BSTR && value->vt != VT_UNKNOWN))
		return E_INVALIDARG;
	VARIANT before, after = {.vt = VT_EMPTY};
	if (self->gone)
		return E_UNEXPECTED;
	const HRESULT result = copy_value(&after, value);
	if (FAILED(result))
		return result;
	CALL(iface, AddRef);
	AcquireSRWLockExclusive(&lock);
	before = self->value;
	self->value = after;
	ReleaseSRWLockExclusive(&lock);
	VariantClear(&before);
	FOR_LISTENERS(ITfCompartmentEventSink, sink, &self->sinks, &IID_ITfCompartmentEventSink)
		CALL(sink, OnChange, &self->name);
	CALL(iface, Release);
	return S_OK;
}

static HRESULT WINAPI compartment_get(ITfCompartment *iface, VARIANT *out)
{
	compartment *const self = OWNER(compartment, ITfCompartment_iface, iface);
	if (!out)
		return E_INVALIDARG;
	if (self->gone)
		return E_UNEXPECTED;
	VariantInit(out);
	AcquireSRWLockShared(&lock);
	const HRESULT result = self->value.vt == VT_EMPTY ? S_FALSE : copy_value(out, &self->value);
	ReleaseSRWLockShared(&lock);
	return result;
}

static HRESULT WINAPI compartment_listen(ITfSource *iface, REFIID iid, IUnknown *sink, DWORD *cookie)
{
	static const IID *const known[] = {&IID_ITfCompartmentEventSink};
	return add_listener(&OWNER(compartment, ITfSource_iface, iface)->sinks, known, COUNT(known), iid, sink, cookie);
}

static HRESULT WINAPI compartment_deafen(ITfSource *iface, DWORD cookie)
{
	return drop_listener(&OWNER(compartment, ITfSource_iface, iface)->sinks, cookie);
}

static ITfCompartmentVtbl compartment_methods = {compartment_ITfCompartment_iface_query, compartment_ITfCompartment_iface_add,
	compartment_ITfCompartment_iface_release, compartment_set, compartment_get};
static ITfSourceVtbl compartment_source_methods = {compartment_ITfSource_iface_query, compartment_ITfSource_iface_add,
	compartment_ITfSource_iface_release, compartment_listen, compartment_deafen};

static compartment *find(const compartments *self, REFGUID name)
{
	compartment *one = self->first;
	while (one && !IsEqualGUID(&one->name, name))
		one = one->next;
	return one;
}

HRESULT compartments_get(compartments *self, IUnknown *owner, REFGUID name, ITfCompartment **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!name)
		return E_INVALIDARG;
	AcquireSRWLockExclusive(&lock);
	compartment *one = find(self, name);
	if (!one && (one = ALLOC(sizeof *one))) {
		*one = (compartment){{&compartment_methods}, 1, {&compartment_source_methods}, self->first, *name};
		InterlockedIncrement(&objects);
		self->first = one;
	}
	if (one) {
		CALL(&one->ITfCompartment_iface, AddRef);
		*out = &one->ITfCompartment_iface;
	}
	ReleaseSRWLockExclusive(&lock);
	return one ? S_OK : E_OUTOFMEMORY;
}

/* A value that is cleared leaves its owner; whoever still holds it finds it empty. */
HRESULT compartments_clear(compartments *self, TfClientId client, REFGUID name)
{
	compartment **place = &self->first;
	if (!name)
		return E_INVALIDARG;
	VARIANT before = {.vt = VT_EMPTY};
	AcquireSRWLockExclusive(&lock);
	while (*place && !IsEqualGUID(&(*place)->name, name))
		place = &(*place)->next;
	compartment *const one = *place;
	if (one) {
		*place = one->next;
		before = one->value;
		one->gone = TRUE;
		one->value = (VARIANT){.vt = VT_EMPTY};
	}
	ReleaseSRWLockExclusive(&lock);
	if (!one)
		return CONNECT_E_NOCONNECTION;
	VariantClear(&before);
	CALL(&one->ITfCompartment_iface, Release);
	return S_OK;
}

HRESULT compartments_list(const compartments *self, IEnumGUID **out)
{
	GUID *names = NULL;
	ULONG count = 0, room = 0;
	AcquireSRWLockShared(&lock);
	for (const compartment *one = self->first; one; one = one->next) {
		GUID *const place = grow((void **)&names, &count, &room, sizeof *names);
		if (place)
			*place = one->name;
	}
	ReleaseSRWLockShared(&lock);
	const HRESULT result = create_list(LIST_GUIDS, names, count, (void **)out);
	FREE(names);
	return result;
}

void compartments_free(compartments *self)
{
	while (self->first) {
		compartment *const one = self->first;
		self->first = one->next;
		CALL(&one->ITfCompartment_iface, Release);
	}
}

/* ---- the values of the whole program ---- */

static compartments shared;

static HRESULT WINAPI shared_query(ITfCompartmentMgr *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {{&IID_IUnknown, 0}, {&IID_ITfCompartmentMgr, 0}};
	return find_interface(iface, places, COUNT(places), riid, out);
}

static ULONG WINAPI shared_add(ITfCompartmentMgr *iface) { return 2; }
static ULONG WINAPI shared_release(ITfCompartmentMgr *iface) { return 1; }

static HRESULT WINAPI shared_get(ITfCompartmentMgr *iface, REFGUID name, ITfCompartment **out)
{
	return compartments_get(&shared, (IUnknown *)iface, name, out);
}

static HRESULT WINAPI shared_clear(ITfCompartmentMgr *iface, TfClientId client, REFGUID name)
{
	return compartments_clear(&shared, client, name);
}

static HRESULT WINAPI shared_list(ITfCompartmentMgr *iface, IEnumGUID **out) { return compartments_list(&shared, out); }

HRESULT global_compartments(ITfCompartmentMgr **out)
{
	static ITfCompartmentMgrVtbl methods = {shared_query, shared_add, shared_release, shared_get, shared_clear, shared_list};
	static ITfCompartmentMgr own = {&methods};
	if (!out)
		return E_INVALIDARG;
	*out = &own;
	return S_OK;
}
