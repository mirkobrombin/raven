/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the objects that make a source, a sink or a transform later, from the attributes they carry. */
#include "mfplat.h"
#include "mfactivate.h"

typedef struct {
	IMFActivate face;
	LONG references;
	IMFAttributes *attributes;
	const maker *maker;
	IUnknown *with;
	CRITICAL_SECTION lock;
	/* Made at the first activation and given again until it is shut down or detached. */
	IUnknown *made;
} activator;

static HRESULT WINAPI activator_QueryInterface(IMFActivate *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFAttributes) || guid_equal(iid, &IID_IMFActivate) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFActivate_AddRef(self);
	return S_OK;
}

static ULONG WINAPI activator_AddRef(IMFActivate *self) { return (ULONG)InterlockedIncrement(&((activator *)self)->references); }

static ULONG WINAPI activator_Release(IMFActivate *face)
{
	activator *const self = (activator *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	if (self->made)
		IUnknown_Release(self->made);
	if (self->with)
		IUnknown_Release(self->with);
	IMFAttributes_Release(self->attributes);
	DeleteCriticalSection(&self->lock);
	LocalFree(self);
	return 0;
}

FORWARD_ATTRIBUTES(activator, IMFActivate, activator)

static HRESULT WINAPI activator_ActivateObject(IMFActivate *face, REFIID iid, void **out)
{
	activator *const self = (activator *)face;
	HRESULT status = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	if (!self->made)
		status = self->maker->make(self->attributes, self->with, &self->made);
	if (SUCCEEDED(status))
		status = IUnknown_QueryInterface(self->made, iid, out);
	LeaveCriticalSection(&self->lock);
	return status;
}

static IUnknown *detach(activator *self)
{
	IUnknown *made;
	EnterCriticalSection(&self->lock);
	made = self->made;
	self->made = NULL;
	LeaveCriticalSection(&self->lock);
	return made;
}

static HRESULT WINAPI activator_ShutdownObject(IMFActivate *face)
{
	activator *const self = (activator *)face;
	IUnknown *const made = detach(self);
	if (made) {
		self->maker->shut(made);
		IUnknown_Release(made);
	}
	return S_OK;
}

static HRESULT WINAPI activator_DetachObject(IMFActivate *self)
{
	IUnknown *const made = detach((activator *)self);
	if (made)
		IUnknown_Release(made);
	return S_OK;
}

static IMFActivateVtbl activator_table = {
	activator_QueryInterface, activator_AddRef, activator_Release, ATTRIBUTE_METHODS(activator), activator_ActivateObject, activator_ShutdownObject,
	activator_DetachObject
};

HRESULT make_activate(IMFAttributes *attributes, const maker *maker, IUnknown *with, IMFActivate **out)
{
	activator *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	if (FAILED(status = MFCreateAttributes(&self->attributes, 4)) ||
		(attributes && FAILED(status = IMFAttributes_CopyAllItems(attributes, self->attributes)))) {
		if (self->attributes)
			IMFAttributes_Release(self->attributes);
		LocalFree(self);
		return status;
	}
	self->face.lpVtbl = &activator_table;
	self->references = 1;
	self->maker = maker;
	if ((self->with = with))
		IUnknown_AddRef(with);
	InitializeCriticalSection(&self->lock);
	*out = &self->face;
	return S_OK;
}
