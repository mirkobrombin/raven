/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the factories of the classes. */
#include "classes.h"

typedef struct {
	IClassFactory face;
	LONG references;
	const class_entry *entry;
} factory;

static LONG locks;

BOOL locked(void) { return locks != 0; }

static ULONG reference_factory(factory *self) { return InterlockedIncrement(&self->references); }

static ULONG release_factory(factory *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left)
		LocalFree(self);
	return left;
}

static HRESULT query_factory(factory *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IClassFactory) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	reference_factory(self);
	return S_OK;
}

FACE_OF(factory, IClassFactory, face, query_factory, reference_factory, release_factory)

static HRESULT WINAPI face_make(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	const class_entry *const entry = of_face(self)->entry;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!outer || entry->joins == OVERLOOKS)
		return entry->make(entry->identity, NULL, iid, out);
	if (entry->joins == STANDS_ALONE)
		return CLASS_E_NOAGGREGATION;
	/* An object that joins another one is known to it by its own IUnknown. */
	if (!same(iid, &IID_IUnknown))
		return entry->joins == JOINS ? E_NOINTERFACE : CLASS_E_NOAGGREGATION;
	return entry->make(entry->identity, outer, iid, out);
}

static HRESULT WINAPI face_lock(IClassFactory *self, BOOL lock)
{
	(void)self;
	if (lock)
		InterlockedIncrement(&locks);
	else
		InterlockedDecrement(&locks);
	return S_OK;
}

static IClassFactoryVtbl face_table = {face_query, face_reference, face_release, face_make, face_lock};

HRESULT give_class(const class_entry *classes, ULONG count, REFCLSID identity, REFIID iid, void **out)
{
	factory *made;
	HRESULT status;
	ULONG index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (index = 0; index < count && !same(classes[index].identity, identity); ++index)
		;
	if (index == count)
		return CLASS_E_CLASSNOTAVAILABLE;
	if (!(made = LocalAlloc(LPTR, sizeof *made)))
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &face_table;
	made->references = 1;
	made->entry = &classes[index];
	status = query_factory(made, iid, out);
	release_factory(made);
	return status;
}
