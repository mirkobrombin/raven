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
