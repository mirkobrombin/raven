/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: what all the objects have in common, and how they are read from files. */
#include "music.h"

/* ---- identity ---- */

HRESULT WINAPI thing_query(thing *self, REFIID iid, void **out)
{
	const IID *const *face;
	void *found = NULL;
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown))
		found = self;
	for (face = self->kind->faces; !found && *face; ++face)
		if (same(iid, *face))
			found = self;
	if (!found && self->kind->load) {
		if (same(iid, &IID_IDirectMusicObject))
			found = &self->object;
		else if (same(iid, &IID_IPersistStream) || same(iid, &IID_IPersist))
			found = &self->persist;
	}
	if (!found && self->kind->other)
		found = self->kind->other(self, iid);
	*out = found;
	if (!found)
		return E_NOINTERFACE;
	thing_reference(self);
	return S_OK;
}

ULONG WINAPI thing_reference(thing *self) { return InterlockedIncrement(&self->references); }

ULONG WINAPI thing_release(thing *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->kind->destroy)
			self->kind->destroy(self);
		LocalFree(self);
	}
	return left;
}

void *known(void *face, const kind *kind)
{
	/* An object of the program has another identity method in the same place. */
	if (!face || ((IUnknown *)face)->lpVtbl->QueryInterface != (HRESULT (WINAPI *)(IUnknown *, REFIID, void **))thing_query)
		return NULL;
	return ((thing *)face)->kind == kind ? face : NULL;
}

HRESULT hand_out(void *made, REFIID iid, void **out)
{
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	status = thing_query(made, iid, out);
	thing_release(made);
	return status;
}

/* ---- IDirectMusicObject ---- */

static thing *of_object(IDirectMusicObject *self) { return CONTAINING_RECORD(self, thing, object); }
static HRESULT WINAPI object_query(IDirectMusicObject *self, REFIID iid, void **out) { return thing_query(of_object(self), iid, out); }
static ULONG WINAPI object_reference(IDirectMusicObject *self) { return thing_reference(of_object(self)); }
static ULONG WINAPI object_release(IDirectMusicObject *self) { return thing_release(of_object(self)); }

static HRESULT WINAPI object_describe(IDirectMusicObject *self, DMUS_OBJECTDESC *out)
{
	if (!out)
		return E_POINTER;
	*out = of_object(self)->about;
	out->dwSize = sizeof *out;
	return S_OK;
}
